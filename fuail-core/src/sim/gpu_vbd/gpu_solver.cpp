// The GPU cloth solver (D3, D5, ADR 0004, ADR 0008): uploads the model in the layouts vbd.wgsl
// reads and records each frame as one compute pass (split only to copy a moving body's next
// substep in). The topology (colouring, nodes, bodies) is the CPU solver's (topology.hpp), and the
// cloth's edges, seams and the body's pseudo-normals are collision.hpp's, so both solvers sweep
// the vertices in the same order and see the same contact geometry.
//
// Buffers, all bound to every entry point (11 bindings, 8 of them storage: WebGPU's default limit
// per stage on D3D12, Metal and Vulkan):
//   Globals (uniform): step settings, counts and the base of each table;
//   Loop (uniform, two dynamic offsets): one 256-byte slot per colour (its node range), per
//     iteration (its index and Chebyshev omega), for the end and the start of a substep, and per
//     spread pass of a detection;
//   State: vec4 arrays per vertex (vbd.wgsl, S);
//   Topo: every table as u32 words, f32 values as bits;
//   Colliders: planes, spheres and the body this substep;
//   Contact atomics, Contact work, Records (vbd.wgsl, A, K, R);
//   Work (per-chunk partial sums, per-body rigid state, the common move), Flags (atomics: frame
//   speed, contact counters, Chebyshev guard, closed sewing pairs).
#include "collision.hpp"
#include "embedded_shader.hpp"
#include "state_bytes.hpp"
#include "topology.hpp"

#include <fuail/sim/gpu_solver.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace fuail::sim {
namespace {

constexpr std::uint32_t workgroup = 64;          // every entry point's @workgroup_size
constexpr std::uint64_t slot_bytes = 256;        // minUniformBufferOffsetAlignment
constexpr std::uint32_t chunk_items = workgroup; // items per chunk: one workgroup each
constexpr std::uint32_t partials_per_chunk = 27; // the rigid step's gradient and Hessian
constexpr std::uint32_t body_state_floats = 12;  // vbd.wgsl, W
constexpr std::uint32_t changes_capacity = pattern::max_iterations; // Chebyshev guard slots
constexpr double min_friction_speed = 1e-6;                         // m/s, as the CPU solver
// Contact (vbd.wgsl): Flags words before the Chebyshev guard, and the counters read back.
constexpr std::uint32_t flag_counters = 24;
constexpr std::uint32_t f_overflow = 8;
constexpr std::uint32_t f_detections = 9;
constexpr std::uint32_t f_pairs = 4;       // vertex-triangle, edge-edge, vertex-body, body-vertex
constexpr std::uint32_t list_entries = 96; // per vertex, vbd.wgsl LIST (ADR 0008)
constexpr std::size_t entry_words = 10;    // a grid entry (vbd.wgsl, ENTRY)
constexpr std::uint32_t spread_passes = 4; // vbd.wgsl, SPREAD_PASSES
constexpr std::uint32_t record_words = 6;  // vbd.wgsl, R
constexpr std::uint32_t records_per_vertex =
    1024; // at most: one binding holds them (see make_contact_buffers)
constexpr std::uint32_t kept_per_vertex = 16;
// Grid-stride passes over records, whose count only the GPU knows: this many workgroups (more
// cost more in the iterations that do not detect). Over vertices and items, one thread each up
// to the dispatch limit.
constexpr std::uint32_t record_groups = 256;
constexpr std::uint32_t max_groups = 65535; // WebGPU's default maxComputeWorkgroupsPerDimension
constexpr std::uint32_t scan_block = 256;   // buckets per workgroup of the offsets' scan
constexpr double body_depth = 0.02;         // m, vbd.wgsl DEPTH_BODY (ProximitySettings)
constexpr float unbounded = 3.0e38F;        // vbd.wgsl, BIG
// Record sizes in Topo, words (vbd.wgsl).
constexpr std::uint32_t triangle_words = 16;
constexpr std::uint32_t hinge_words = 10;
constexpr std::uint32_t vertex_words = 9;
constexpr std::uint32_t spring_words = 6;
constexpr std::uint32_t body_words = 8;
constexpr std::uint32_t chunk_words = 4;
// A timed step's dispatches per query set: two timestamps each, 4096 a set (WebGPU's limit).
constexpr std::uint32_t timed_per_set = 2048;
constexpr std::size_t counter_bytes = std::size_t{flag_counters} * sizeof(std::uint32_t);
// Element indices in incidence entries keep 27 bits, body items 29.
constexpr std::uint32_t max_element = (1U << 27U) - 1U;

struct Globals {
    std::array<float, 4> g_h{};
    std::array<float, 4> misc{};
    std::array<float, 4> sew{};
    std::array<std::uint32_t, 4> counts{};
    std::array<std::uint32_t, 4> colliders{};
    std::array<std::uint32_t, 4> tb0{};
    std::array<std::uint32_t, 4> tb1{};
    std::array<std::uint32_t, 4> tb2{};
    std::array<std::uint32_t, 4> tb3{};
    std::array<std::uint32_t, 4> tb4{};
    std::array<std::uint32_t, 4> tb5{};
    std::array<std::uint32_t, 4> work{};
    std::array<float, 4> ct{};
    std::array<std::uint32_t, 4> cf{};
    std::array<std::uint32_t, 4> cb{};
    std::array<std::uint32_t, 4> tables{};
    std::array<std::uint32_t, 4> ka{};
    std::array<std::uint32_t, 4> kk0{};
    std::array<std::uint32_t, 4> kk1{};
    std::array<std::uint32_t, 4> kr{};
};
static_assert(sizeof(Globals) == 320 && std::is_trivially_copyable_v<Globals>);

using Vec4 = std::array<float, 4>;

// vbd.wgsl, S: x, x at the substep start and the two Chebyshev positions are each two arrays
// (h on a 2^-20 m grid, and the rest l), then v, y and the lagged friction; for contact x as
// committed and at the last detection (two arrays each), the reference move and bound, and the
// predicted move and query radius.
constexpr std::size_t state_arrays = 17;

// A garment-local coordinate as vbd.wgsl's Pos: h on the 2^-20 m grid, l the rest.
std::array<float, 2> split_position(double v) {
    const double h = std::round(v * 1048576.0) / 1048576.0;
    return {static_cast<float>(h),
            static_cast<float>(v - static_cast<double>(static_cast<float>(h)))};
}

// Writes p (garment-local) as a Pos at index i of the array pair starting at `first`.
void put_position(std::vector<Vec4>& state, std::size_t n, std::size_t first, std::size_t i,
                  Vec3d p) {
    const auto x = split_position(p.x);
    const auto y = split_position(p.y);
    const auto z = split_position(p.z);
    state[first * n + i] = {x[0], y[0], z[0], 0.0F};
    state[(first + 1) * n + i] = {x[1], y[1], z[1], 0.0F};
}

std::uint32_t bits(float f) {
    return std::bit_cast<std::uint32_t>(f);
}

std::uint32_t u32(std::size_t n) {
    if (n > std::numeric_limits<std::uint32_t>::max()) {
        throw std::invalid_argument("sim: the mesh is too large for the GPU solver");
    }
    return static_cast<std::uint32_t>(n);
}

std::uint32_t groups(std::size_t count) {
    return u32((count + workgroup - 1) / workgroup);
}

// Workgroups of a grid-stride pass over `count` items.
std::uint32_t strided(std::size_t count) {
    return std::min(groups(count), max_groups);
}

// The smallest power of two of at least twice `items`, and at least 64: a hash table's size.
std::uint32_t table_size(std::size_t items) {
    std::uint32_t size = 64;
    while (size < 2 * items) {
        size *= 2;
    }
    return size;
}

double chebyshev_omega(int k, double rho, double previous) {
    if (k == 1) {
        return 1.0;
    }
    if (k == 2) {
        return 2.0 / (2.0 - rho * rho);
    }
    return 4.0 / (4.0 - rho * rho * previous);
}

std::string to_string(wgpu::StringView text) {
    return std::string(std::string_view(text));
}

// The topology and parameters as vbd.wgsl reads them, and where each table starts.
struct Packed {
    std::vector<std::uint32_t> words{};
    std::array<std::uint32_t, 4> tb0{};
    std::array<std::uint32_t, 4> tb1{};
    std::array<std::uint32_t, 4> tb2{};
    std::array<std::uint32_t, 4> tb3{};
    std::array<std::uint32_t, 4> tb4{}; // edges, triangle flags, edge and triangle counts
    std::array<std::uint32_t, 4> tb5{}; // seam offsets, seams
    std::uint32_t chunks = 0;
    bool any_movable = false;
};

void put_triangle(std::uint32_t* w, const std::array<std::uint32_t, 3>& v,
                  const TriangleParams& t) {
    const std::array<std::uint32_t, triangle_words> r{v[0],
                                                      v[1],
                                                      v[2],
                                                      bits(t.drag),
                                                      bits(t.rest[0]),
                                                      bits(t.rest[1]),
                                                      bits(t.rest[2]),
                                                      bits(t.rest[3]),
                                                      bits(t.area),
                                                      bits(t.stretch_warp),
                                                      bits(t.stretch_weft),
                                                      bits(t.shear),
                                                      bits(t.compression),
                                                      bits(t.strain_limit),
                                                      bits(t.limit_stiffness),
                                                      bits(t.damping)};
    std::copy(r.begin(), r.end(), w);
}

void put_hinge_params(std::uint32_t* w, const HingeParams& h) {
    w[0] = bits(h.stiffness);
    w[1] = bits(h.stiffening);
    w[2] = bits(h.rest_angle);
    w[3] = bits(h.damping);
}

void put_vertex_params(std::uint32_t* w, const VertexParams& v) {
    w[0] = bits(v.mass);
    w[1] = bits(v.thickness);
    w[2] = bits(v.friction);
    w[3] = bits(v.friction_cloth);
}

// Triangle f's flags (vbd.wgsl, tri_flags): bit 0 says its piece faces the body back to front; a
// border corner k is bit 1 + k.
std::uint32_t triangle_flags(const SimMesh& mesh, const detail::ClothTopology& cloth,
                             std::uint32_t f) {
    std::uint32_t flags = cloth.facing[f] < 0 ? 1U : 0U;
    for (std::uint32_t k = 0; k < 3; ++k) {
        flags |= cloth.border[mesh.triangles[f][k]] != 0 ? 1U << (1 + k) : 0U;
    }
    return flags;
}

void put_spring(std::uint32_t* r, const detail::PointSpring& s) {
    r[0] = s.first;
    r[1] = s.count;
    r[2] = bits(static_cast<float>(s.stiffness));
    r[3] = bits(static_cast<float>(s.target.x));
    r[4] = bits(static_cast<float>(s.target.y));
    r[5] = bits(static_cast<float>(s.target.z));
}

Packed pack(const SimMesh& mesh, const ElementParams& params, const ConstraintSet& constraints,
            const std::vector<std::uint8_t>& frozen, const detail::Topology& topo,
            const detail::ClothTopology& cloth) {
    Packed p;
    std::vector<std::uint32_t>& w = p.words;
    const auto at = [&w] { return u32(w.size()); };
    const auto grow = [&w](std::size_t n) {
        const std::size_t first = w.size();
        w.resize(first + n, 0);
        return w.data() + first;
    };
    const std::size_t n = mesh.positions.size();

    p.tb0[0] = at();
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
        put_triangle(grow(triangle_words), mesh.triangles[t], params.triangles[t]);
    }
    p.tb0[1] = at();
    for (std::size_t h = 0; h < mesh.hinges.size(); ++h) {
        std::uint32_t* r = grow(hinge_words);
        const Hinge& hg = mesh.hinges[h];
        std::copy(hg.v.begin(), hg.v.end(), r);
        r[4] = hg.seam_pairs[0];
        r[5] = hg.seam_pairs[1];
        put_hinge_params(r + 6, params.hinges[h]);
    }
    // Per vertex: its node's colour and its piece's layer (ADR 0008).
    std::vector<std::uint32_t> colour(n, 0);
    for (std::uint32_t c = 0; c + 1 < topo.colour_offset.size(); ++c) {
        for (std::uint32_t k = topo.colour_offset[c]; k < topo.colour_offset[c + 1]; ++k) {
            const std::uint32_t node = topo.colour_nodes[k];
            for (std::uint32_t j = topo.node_offset[node]; j < topo.node_offset[node + 1]; ++j) {
                colour[topo.node_vertices[j]] = c;
            }
        }
    }
    std::vector<std::uint32_t> layer(n, 0);
    for (std::size_t piece = 0;
         piece < mesh.layers.size() && piece + 1 < mesh.piece_vertex_offset.size(); ++piece) {
        for (std::uint32_t i = mesh.piece_vertex_offset[piece];
             i < mesh.piece_vertex_offset[piece + 1]; ++i) {
            layer[i] = mesh.layers[piece];
        }
    }
    p.tb0[2] = at();
    for (std::size_t i = 0; i < n; ++i) {
        std::uint32_t* r = grow(vertex_words);
        put_vertex_params(r, params.vertices[i]);
        r[4] = frozen[i] != 0 ? 1U : 0U;
        r[5] = topo.body_of[i];
        r[6] = topo.node_of[i];
        r[7] = colour[i];
        r[8] = layer[i];
    }
    p.tb0[3] = at();
    for (const SewingPair& s : constraints.sewing) {
        w.insert(w.end(), {s.a, s.b, s.welded ? 1U : 0U});
    }
    p.tb1[0] = at();
    for (const detail::PointSpring& s : topo.springs) {
        put_spring(grow(spring_words), s);
    }
    p.tb1[1] = at();
    for (const detail::Term& t : topo.terms) {
        w.insert(w.end(), {t.vertex, bits(static_cast<float>(t.coefficient))});
    }
    p.tb1[2] = at();
    w.insert(w.end(), topo.incidence_offset.begin(), topo.incidence_offset.end());
    p.tb1[3] = at();
    for (const detail::Incidence& inc : topo.incidence) {
        if (inc.element > max_element || inc.local > 7) {
            throw std::invalid_argument("sim: the mesh is too large for the GPU solver");
        }
        w.push_back(inc.element << 5U | static_cast<std::uint32_t>(inc.kind) << 3U | inc.local);
    }
    p.tb2[0] = at();
    w.insert(w.end(), topo.node_offset.begin(), topo.node_offset.end());
    p.tb2[1] = at();
    w.insert(w.end(), topo.node_vertices.begin(), topo.node_vertices.end());
    p.tb2[2] = at();
    w.insert(w.end(), topo.colour_nodes.begin(), topo.colour_nodes.end());

    // Each body's items, its vertices then its elements, cut into chunks of one workgroup.
    std::vector<std::uint32_t> items;
    std::vector<std::array<std::uint32_t, chunk_words>> chunks;
    std::vector<std::array<std::uint32_t, body_words>> bodies;
    for (std::uint32_t b = 0; b < topo.bodies.size(); ++b) {
        const detail::Body& body = topo.bodies[b];
        std::array<std::uint32_t, body_words> r{};
        r[0] = u32(items.size());
        for (std::uint32_t k = body.first_vertex; k < body.last_vertex; ++k) {
            items.push_back(topo.body_vertices[k]);
        }
        for (std::uint32_t k = body.first_element; k < body.last_element; ++k) {
            const detail::Incidence& e = topo.body_elements[k];
            if (e.element > max_element) {
                throw std::invalid_argument("sim: the mesh is too large for the GPU solver");
            }
            items.push_back((static_cast<std::uint32_t>(e.kind) + 1U) << 29U | e.element);
        }
        r[1] = u32(items.size());
        r[2] = u32(chunks.size());
        for (std::uint32_t first = r[0]; first < r[1]; first += chunk_items) {
            chunks.push_back({b, first, std::min(chunk_items, r[1] - first), 0});
        }
        r[3] = u32(chunks.size());
        r[4] = body.first_vertex;
        r[5] = body.last_vertex;
        r[6] = body.movable ? 1U : 0U;
        p.any_movable = p.any_movable || body.movable;
        bodies.push_back(r);
    }
    p.tb2[3] = at();
    for (const auto& r : bodies) {
        w.insert(w.end(), r.begin(), r.end());
    }
    p.tb3[0] = at();
    p.tb3[3] = u32(topo.body_vertices.size());
    w.insert(w.end(), topo.body_vertices.begin(), topo.body_vertices.end());
    p.tb3[1] = at();
    w.insert(w.end(), items.begin(), items.end());
    p.tb3[2] = at();
    for (const auto& r : chunks) {
        w.insert(w.end(), r.begin(), r.end());
    }
    p.chunks = u32(chunks.size());
    // The cloth's edges, and per triangle its flags and the triangle across each edge
    // (collision.hpp, ClothTopology).
    p.tb4[0] = at();
    for (const auto& e : cloth.edges) {
        w.insert(w.end(), {e[0], e[1]});
    }
    p.tb4[1] = at();
    for (std::uint32_t f = 0; f < mesh.triangles.size(); ++f) {
        w.push_back(triangle_flags(mesh, cloth, f));
        w.insert(w.end(), cloth.neighbour[f].begin(), cloth.neighbour[f].end());
    }
    p.tb4[2] = u32(cloth.edges.size());
    p.tb4[3] = u32(mesh.triangles.size());
    const detail::SeamLines seam = detail::seam_lines(n, mesh, constraints.sewing);
    p.tb5[0] = at();
    w.insert(w.end(), seam.offset.begin(), seam.offset.end());
    p.tb5[1] = at();
    for (const detail::SeamSide& s : seam.seams) {
        w.insert(w.end(), {s.side, s.partner, s.pair});
    }
    if (w.empty()) {
        w.push_back(0);
    }
    return p;
}

// The body in the solver's frame: its triangles' pseudo-normals and where it is.
struct BodyState {
    detail::Obstacle obstacle{};
    std::vector<detail::Vd> now{};    // where the body is now, garment-local
    std::vector<detail::Vd> target{}; // where it is at the end of the next step
    double mean_edge = 0.0;           // m

    [[nodiscard]] bool empty() const { return obstacle.empty(); }
    [[nodiscard]] bool moving() const {
        return !std::ranges::equal(now, target, [](const detail::Vd& a, const detail::Vd& b) {
            return a.x == b.x && a.y == b.y && a.z == b.z;
        });
    }
};

// The body as vbd.wgsl reads it from Colliders after the planes and spheres: per vertex its end
// position (h, then l), its move over the substep and its pseudo-normal; per triangle its normal;
// per triangle its three edges' pseudo-normals.
void put_body(std::vector<Vec4>& c, const detail::Obstacle& o) {
    const std::size_t nv = o.end.size();
    const std::size_t nt = o.triangles.size();
    const std::size_t first = c.size();
    c.resize(first + 4 * nv + 4 * nt, Vec4{});
    const auto f = [](double v) { return static_cast<float>(v); };
    for (std::size_t j = 0; j < nv; ++j) {
        const auto x = split_position(o.end[j].x);
        const auto y = split_position(o.end[j].y);
        const auto z = split_position(o.end[j].z);
        c[first + j] = {x[0], y[0], z[0], 0.0F};
        c[first + nv + j] = {x[1], y[1], z[1], 0.0F};
        const detail::Vd m = o.end[j] - o.start[j];
        c[first + 2 * nv + j] = {f(m.x), f(m.y), f(m.z), 0.0F};
        const detail::Vd n = o.vertex_normal[j];
        c[first + 3 * nv + j] = {f(n.x), f(n.y), f(n.z), 0.0F};
    }
    for (std::size_t t = 0; t < nt; ++t) {
        const detail::Vd n = o.face_normal[t];
        c[first + 4 * nv + t] = {f(n.x), f(n.y), f(n.z), 0.0F};
        for (std::size_t k = 0; k < 3; ++k) {
            const detail::Vd e = o.edge_normal[t][k];
            c[first + 4 * nv + nt + 3 * t + k] = {f(e.x), f(e.y), f(e.z), 0.0F};
        }
    }
}

constexpr std::uint32_t bindings = 11;

// The entry points of vbd.wgsl, compiled.
struct Pipelines {
    wgpu::BindGroupLayout layout;
    wgpu::ComputePipeline predict, start_energy, start_choose, start_clamp, rigid_gather,
        rigid_solve, rigid_energy, rigid_apply, rigid_move, snapshot, colour, commit, chebyshev,
        finish, latch, lag_pairs, common_partials, plan, prep, count, scan_blocks, scan_sums,
        scan_offsets, fill, hooks, draws, near, edges, sides, spread, reference, bound, keep,
        finalize;
    std::vector<std::pair<WGPUComputePipeline, std::string>> entry_names;
};

class Shaders final : public GpuShaders {
public:
    explicit Shaders(const wgpu::Device& device) : instance_(device.GetAdapter().GetInstance()) {
        device.PushErrorScope(wgpu::ErrorFilter::Validation);
        std::array<wgpu::BindGroupLayoutEntry, bindings> entries{};
        for (std::uint32_t b = 0; b < entries.size(); ++b) {
            entries[b].binding = b;
            entries[b].visibility = wgpu::ShaderStage::Compute;
        }
        entries[0].buffer.type = wgpu::BufferBindingType::Uniform;
        entries[0].buffer.minBindingSize = sizeof(Globals);
        for (const std::uint32_t b : {1U, 2U}) {
            entries[b].buffer.type = wgpu::BufferBindingType::Uniform;
            entries[b].buffer.hasDynamicOffset = true;
            entries[b].buffer.minBindingSize = 16;
        }
        for (const std::uint32_t b : {3U, 6U, 7U, 8U, 9U, 10U}) {
            entries[b].buffer.type = wgpu::BufferBindingType::Storage;
        }
        for (const std::uint32_t b : {4U, 5U}) {
            entries[b].buffer.type = wgpu::BufferBindingType::ReadOnlyStorage;
        }
        wgpu::BindGroupLayoutDescriptor layout_descriptor;
        layout_descriptor.entryCount = entries.size();
        layout_descriptor.entries = entries.data();
        pipelines_.layout = device.CreateBindGroupLayout(&layout_descriptor);
        wgpu::PipelineLayoutDescriptor pipeline_layout_descriptor;
        pipeline_layout_descriptor.bindGroupLayoutCount = 1;
        pipeline_layout_descriptor.bindGroupLayouts = &pipelines_.layout;
        const wgpu::PipelineLayout pipeline_layout =
            device.CreatePipelineLayout(&pipeline_layout_descriptor);

        const std::string_view code = detail::vbd_wgsl();
        wgpu::ShaderSourceWGSL source;
        source.code = {code.data(), code.size()};
        wgpu::ShaderModuleDescriptor module_descriptor;
        module_descriptor.nextInChain = &source;
        module_descriptor.label = "fuail vbd.wgsl";
        const wgpu::ShaderModule module = device.CreateShaderModule(&module_descriptor);
        const auto pipeline = [&](wgpu::ComputePipeline Pipelines::* made, const char* entry) {
            wgpu::ComputePipelineDescriptor descriptor;
            descriptor.label = entry;
            descriptor.layout = pipeline_layout;
            descriptor.compute.module = module;
            descriptor.compute.entryPoint = entry;
            futures_.push_back(device.CreateComputePipelineAsync(
                &descriptor, wgpu::CallbackMode::WaitAnyOnly,
                [this, made, entry](wgpu::CreatePipelineAsyncStatus status,
                                    wgpu::ComputePipeline pipeline, wgpu::StringView message) {
                    if (status != wgpu::CreatePipelineAsyncStatus::Success) {
                        error_ = to_string(message);
                        return;
                    }
                    pipelines_.entry_names.emplace_back(pipeline.Get(), entry);
                    pipelines_.*made = std::move(pipeline);
                }));
        };
        pipeline(&Pipelines::predict, "predict");
        pipeline(&Pipelines::start_energy, "start_energy");
        pipeline(&Pipelines::start_choose, "start_choose");
        pipeline(&Pipelines::start_clamp, "start_clamp");
        pipeline(&Pipelines::rigid_gather, "rigid_gather");
        pipeline(&Pipelines::rigid_solve, "rigid_solve");
        pipeline(&Pipelines::rigid_energy, "rigid_energy");
        pipeline(&Pipelines::rigid_apply, "rigid_apply");
        pipeline(&Pipelines::rigid_move, "rigid_move");
        pipeline(&Pipelines::snapshot, "snapshot");
        pipeline(&Pipelines::colour, "colour_solve");
        pipeline(&Pipelines::commit, "commit");
        pipeline(&Pipelines::chebyshev, "chebyshev");
        pipeline(&Pipelines::finish, "finish");
        pipeline(&Pipelines::latch, "latch");
        pipeline(&Pipelines::lag_pairs, "lag_pairs");
        pipeline(&Pipelines::common_partials, "common_partials");
        pipeline(&Pipelines::plan, "plan");
        pipeline(&Pipelines::prep, "prep");
        pipeline(&Pipelines::count, "count");
        pipeline(&Pipelines::scan_blocks, "scan_blocks");
        pipeline(&Pipelines::scan_sums, "scan_sums");
        pipeline(&Pipelines::scan_offsets, "scan_offsets");
        pipeline(&Pipelines::fill, "fill");
        pipeline(&Pipelines::hooks, "hooks");
        pipeline(&Pipelines::draws, "draws");
        pipeline(&Pipelines::near, "near");
        pipeline(&Pipelines::edges, "edges");
        pipeline(&Pipelines::sides, "sides");
        pipeline(&Pipelines::spread, "spread");
        pipeline(&Pipelines::reference, "reference");
        pipeline(&Pipelines::bound, "bound");
        pipeline(&Pipelines::keep, "keep");
        pipeline(&Pipelines::finalize, "finalize");
        futures_.push_back(
            device.PopErrorScope(wgpu::CallbackMode::WaitAnyOnly,
                                 [this](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type,
                                        wgpu::StringView message) {
                                     if (status != wgpu::PopErrorScopeStatus::Success) {
                                         error_ = "the device was lost";
                                     } else if (type != wgpu::ErrorType::NoError) {
                                         error_ = to_string(message);
                                     }
                                 }));
    }

    // Its callbacks hold its address.
    Shaders(const Shaders&) = delete;
    Shaders& operator=(const Shaders&) = delete;
    Shaders(Shaders&&) = delete;
    Shaders& operator=(Shaders&&) = delete;
    // A callback still to come would find it gone.
    ~Shaders() override { finish(std::numeric_limits<std::uint64_t>::max()); }

    [[nodiscard]] bool ready() override { return finish(0); }

    // Waits for them; throws std::runtime_error, with the device's message, when they did not
    // compile.
    [[nodiscard]] const Pipelines& get() {
        if (!finish(std::numeric_limits<std::uint64_t>::max())) {
            throw std::runtime_error("sim: waiting for the GPU failed");
        }
        if (!error_.empty()) {
            throw std::runtime_error(error_);
        }
        return pipelines_;
    }

private:
    // Whether every pipeline is done, waiting up to timeout_ns for each.
    bool finish(std::uint64_t timeout_ns) {
        while (!futures_.empty() &&
               instance_.WaitAny(futures_.back(), timeout_ns) == wgpu::WaitStatus::Success) {
            futures_.pop_back();
        }
        return futures_.empty();
    }

    wgpu::Instance instance_;
    Pipelines pipelines_;
    std::string error_;
    std::vector<wgpu::Future> futures_;
};

class GpuSolver final : public ISolver {
public:
    GpuSolver(const wgpu::Device& device, Shaders& shaders, PassTimes* times)
        : device_(device), queue_(device.GetQueue()), instance_(device.GetAdapter().GetInstance()),
          times_(times) {
        if (device_.GetLimits(&limits_) != wgpu::Status::Success) {
            throw std::runtime_error("could not read the device's limits");
        }
        if (times_ != nullptr && !device_.HasFeature(wgpu::FeatureName::TimestampQuery)) {
            throw std::invalid_argument("sim: the device has no timestamp queries");
        }
        pipelines_ = shaders.get();
        globals_buffer_ = make_buffer(sizeof(Globals), wgpu::BufferUsage::Uniform, "fuail globals");
        counters_readback_ =
            make_buffer(counter_bytes, wgpu::BufferUsage::MapRead, "fuail counters readback");
    }

    void build(const SimMesh& mesh, const ElementParams& params,
               const ConstraintSet& constraints) override {
        const std::size_t n = mesh.positions.size();
        if (params.triangles.size() != mesh.triangles.size() ||
            params.hinges.size() != mesh.hinges.size() || params.vertices.size() != n) {
            throw std::invalid_argument("sim: element parameters do not match the mesh");
        }
        mesh_ = mesh;
        params_ = params;
        n_ = u32(n);
        if (groups(n) > limits_.maxComputeWorkgroupsPerDimension ||
            std::uint64_t{n} * state_arrays * sizeof(Vec4) > limits_.maxStorageBufferBindingSize) {
            throw std::invalid_argument("sim: the mesh is too large for the GPU solver");
        }
        std::vector<Vec4> state(state_arrays * std::size_t{n_}, Vec4{});
        for (std::size_t i = 0; i < n; ++i) {
            const Vec3f& p = mesh.positions[i];
            const Vec3d x{p.x, p.y, p.z};
            // x, x_prev, x(k-1), x(k-2), x as committed and at the last detection.
            for (const std::size_t first : {0U, 2U, 6U, 8U, 11U, 13U}) {
                put_position(state, n, first, i, x);
            }
            state[5 * n + i] = {p.x, p.y, p.z, 0.0F};          // y
            state[15 * n + i] = {0.0F, 0.0F, 0.0F, unbounded}; // no bound before a detection
        }
        state_ = make_buffer(std::max<std::size_t>(state.size(), 1) * sizeof(Vec4),
                             wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc, "fuail state",
                             state.data());
        positions_readback_ = make_buffer(std::max<std::size_t>(2 * n, 1) * sizeof(Vec4),
                                          wgpu::BufferUsage::MapRead, "fuail position readback");
        cloth_ = detail::build_cloth_topology(mesh_);
        mean_edge_ = 0.0;
        for (const auto& e : cloth_.edges) {
            const Vec3f& a = mesh_.positions[e[0]];
            const Vec3f& b = mesh_.positions[e[1]];
            mean_edge_ += std::hypot(static_cast<double>(b.x) - a.x, static_cast<double>(b.y) - a.y,
                                     static_cast<double>(b.z) - a.z);
        }
        if (!cloth_.edges.empty()) {
            mean_edge_ /= static_cast<double>(cloth_.edges.size());
        }
        simulated_ = 0.0;
        max_speed_ = 0.0;
        set_body();
        upload_colliders();
        flags_ = nullptr; // a new mesh's seams all start open
        faced_ = false;
        updateConstraints(constraints);
        face_pieces();
    }

    void updateParams(std::span<const ElementParamPatch> patches) override {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> changed; // words: first, end
        changed.reserve(patches.size());
        for (const ElementParamPatch& patch : patches) {
            std::visit(
                [this, &changed](const auto& p) {
                    using P = std::decay_t<decltype(p)>;
                    std::uint32_t first = 0;
                    std::uint32_t count = 0;
                    if constexpr (std::is_same_v<P, TrianglePatch>) {
                        params_.triangles.at(p.index) = p.params;
                        first = packed_.tb0[0] + triangle_words * p.index;
                        count = triangle_words;
                        put_triangle(&packed_.words[first], mesh_.triangles[p.index], p.params);
                    } else if constexpr (std::is_same_v<P, HingePatch>) {
                        params_.hinges.at(p.index) = p.params;
                        first = packed_.tb0[1] + hinge_words * p.index + 6;
                        count = 4;
                        put_hinge_params(&packed_.words[first], p.params);
                    } else {
                        params_.vertices.at(p.index) = p.params;
                        first = packed_.tb0[2] + vertex_words * p.index;
                        count = 4;
                        put_vertex_params(&packed_.words[first], p.params);
                    }
                    changed.emplace_back(first, first + count);
                },
                patch);
        }
        // One write for each run of changes, with the short gaps in it, not one for each patch: a
        // stroke may change every element of a piece (NFR-PERF-05).
        constexpr std::uint32_t gap_words = 1024;
        std::sort(changed.begin(), changed.end());
        for (std::size_t i = 0; i < changed.size();) {
            const std::uint32_t first = changed[i].first;
            std::uint32_t end = changed[i].second;
            for (++i; i < changed.size() && changed[i].first <= end + gap_words; ++i) {
                end = std::max(end, changed[i].second);
            }
            queue_.WriteBuffer(topo_, std::uint64_t{first} * 4, &packed_.words[first],
                               std::size_t{end - first} * 4);
        }
    }

    void updateConstraints(const ConstraintSet& constraints) override {
        if (!constraints.frozen.empty() && constraints.frozen.size() != n_) {
            throw std::invalid_argument("sim: frozen flags do not match the mesh");
        }
        // A welded pair that has closed stays closed while the seams are unchanged (sim.hpp), as
        // when a pin, a grab or a frozen piece changes: the flags buffer is kept.
        const bool same_seams = flags_ != nullptr && constraints.sewing == constraints_.sewing;
        constraints_ = constraints;
        std::vector<std::uint8_t> frozen(n_, 0);
        if (!constraints.frozen.empty()) {
            frozen = constraints.frozen;
        }
        topo_cpu_ = detail::build_topology(mesh_, constraints_, frozen);
        carry_pins();
        packed_ = pack(mesh_, params_, constraints_, frozen, topo_cpu_, cloth_);
        if (packed_.words.size() * 4 > limits_.maxStorageBufferBindingSize ||
            packed_.chunks > limits_.maxComputeWorkgroupsPerDimension) {
            throw std::invalid_argument("sim: the mesh is too large for the GPU solver");
        }
        topo_ = make_buffer(packed_.words.size() * 4, wgpu::BufferUsage::Storage, "fuail topology",
                            packed_.words.data());
        colours_ = u32(topo_cpu_.colour_offset.size() - 1);
        plan_colour_passes();
        // W: the rigid step's partials and body states, then the common move and its partials.
        const std::size_t rigid = std::size_t{packed_.chunks} * partials_per_chunk +
                                  topo_cpu_.bodies.size() * body_state_floats;
        globals_.work[3] = u32(rigid);
        work_ = make_buffer((rigid + 4 + 4 * std::size_t{groups(n_)}) * 4,
                            wgpu::BufferUsage::Storage, "fuail work");
        // New seams start open, as in the CPU solver; latch() closes those already shut.
        pairs_ = u32(constraints_.sewing.size());
        if (!same_seams) {
            sides_known_ = false;
            flags_ =
                make_buffer(flag_words() * 4,
                            wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc, "fuail flags");
        }
        loop_iterations_ = -1; // the loop slots are rewritten on the next step
        write_loop(0, 0.0F);
        bind_group_ = nullptr;
        write_globals();
        const wgpu::CommandEncoder encoder = device_.CreateCommandEncoder();
        wgpu::ComputePassEncoder pass = encoder.BeginComputePass();
        dispatch(pass, pipelines_.latch, groups(pairs_), 0, plain_slot());
        pass.End();
        const wgpu::CommandBuffer commands = encoder.Finish();
        queue_.Submit(1, &commands);
    }

    void setColliders(const ColliderSet& colliders) override {
        colliders_ = colliders;
        set_body();
        upload_colliders();
        face_pieces();
    }

    // Which way each piece faces the body (collision.hpp, face_pieces), as the CPU solver: once
    // per build, from the cloth where it is when a body is first there.
    void face_pieces() {
        if (faced_ || !colliders_.body || !detail::layered(mesh_) ||
            cloth_.facing.size() != mesh_.triangles.size()) {
            return;
        }
        const BodyDistance body(*colliders_.body);
        detail::face_pieces(cloth_, mesh_, local_x(), body);
        faced_ = true;
        sides_known_ = false;
        write_facing();
    }

    void write_facing() {
        const std::uint32_t first = packed_.tb4[1];
        for (std::uint32_t f = 0; f < mesh_.triangles.size(); ++f) {
            packed_.words[first + 4 * f] = triangle_flags(mesh_, cloth_, f);
        }
        queue_.WriteBuffer(topo_, std::uint64_t{first} * 4, &packed_.words[first],
                           mesh_.triangles.size() * 4 * 4);
    }

    void step(float dt, const StepSettings& settings) override {
        const auto start = std::chrono::steady_clock::now();
        const bool moving = !body_.empty() && body_.moving();
        const int substeps =
            moving ? detail::contact_substeps(std::max(1, settings.substeps), settings.iterations,
                                              std::max(1, settings.body_steps), body_.now,
                                              body_.target, local_x())
                   : std::max(1, settings.substeps);
        substeps_ = substeps;
        const int iterations = std::max(0, settings.iterations);
        if (iterations > static_cast<int>(changes_capacity)) {
            throw std::invalid_argument("sim: too many iterations for the GPU solver");
        }
        const double h = dt / static_cast<double>(substeps);
        globals_.g_h = {settings.gravity.x, settings.gravity.y, settings.gravity.z,
                        static_cast<float>(h)};
        globals_.misc = {
            static_cast<float>(1.0 / (1.0 + settings.global_damping * h)),
            settings.contact_stiffness,
            static_cast<float>(
                std::max(static_cast<double>(settings.friction_speed), min_friction_speed) * h),
            settings.air_damping};
        globals_.colliders[2] = moving ? 1U : 0U;
        globals_.colliders[3] = static_cast<std::uint32_t>(iterations);
        // Contact (ADR 0008), as the CPU solver's step.
        const bool self = settings.self_collision && !mesh_.triangles.empty();
        const bool contact = self || !body_.empty();
        double thickest = 0.0;
        for (const VertexParams& v : params_.vertices) {
            thickest = std::max(thickest, static_cast<double>(v.thickness));
        }
        const double query_base =
            std::max(2.0 * std::max(thickest, static_cast<double>(settings.min_contact_distance)),
                     0.5 * mean_edge_);
        globals_.ct = {
            static_cast<float>(query_base), settings.min_contact_distance,
            static_cast<float>(std::max({mean_edge_, query_base, 1e-3})),
            static_cast<float>(std::max({body_.mean_edge, 0.5 * (query_base + body_depth), 1e-3}))};
        globals_.cf = {contact ? 1U : 0U, self ? 1U : 0U, std::max<std::uint32_t>(1, n_ / 100),
                       static_cast<std::uint32_t>(std::max(0, settings.collision_period))};
        if (!sides_known_) {
            any_astray_ = false;
        }
        if (!sides_known_ && detail::layered(mesh_)) {
            const std::vector<std::uint8_t> astray =
                detail::started_wrong(cloth_, mesh_, local_x());
            const std::vector<std::uint32_t> flags(astray.begin(), astray.end());
            any_astray_ = std::any_of(flags.begin(), flags.end(),
                                      [](std::uint32_t flag) { return flag != 0; });
            queue_.WriteBuffer(flags_, (globals_.work[2] + std::uint64_t{pairs_}) * 4, flags.data(),
                               flags.size() * 4);
        }
        sides_known_ = true;
        globals_.cf[1] |= self && any_astray_ ? 2U : 0U;
        write_globals();
        write_loop(iterations, settings.chebyshev_rho);
        const std::uint32_t zero = 0;
        queue_.WriteBuffer(flags_, 0, &zero, 4);                             // the fastest speed
        queue_.WriteBuffer(flags_, std::uint64_t{f_overflow} * 4, &zero, 4); // overflow this step
        queue_.WriteBuffer(flags_, std::uint64_t{f_detections} * 4, &zero,
                           4); // detections this step
        if (!moving && body_region_moving_) {
            upload_colliders(); // the body has stopped: its region at rest
        }
        device_.PushErrorScope(wgpu::ErrorFilter::OutOfMemory);
        device_.PushErrorScope(wgpu::ErrorFilter::Validation);
        int batch_end = moving ? std::min(substeps, staged_substeps()) : substeps;
        if (moving) {
            upload_moving_body(0, batch_end, substeps);
        }

        const std::uint32_t vgroups = groups(n_);
        wgpu::CommandEncoder encoder = device_.CreateCommandEncoder();
        if (times_ != nullptr) {
            timing_encoder_ = encoder;
            timed_.clear();
        }
        wgpu::ComputePassEncoder pass = encoder.BeginComputePass();
        const auto bodies = u32(topo_cpu_.bodies.size());
        const std::uint64_t body_offset =
            (colliders_.planes.size() + colliders_.spheres.size()) * sizeof(Vec4);
        // Every later substep's predict runs in the finish of the one before.
        dispatch(pass, pipelines_.predict, vgroups, 0, plain_slot());
        for (int sub = 0; sub < substeps; ++sub) {
            if (moving) {
                // The body at this substep's start and end.
                if (sub == batch_end) {
                    submit(encoder, pass);
                    batch_end = std::min(substeps, sub + staged_substeps());
                    upload_moving_body(sub, batch_end, substeps);
                }
                pass.End();
                const auto staged = static_cast<std::uint64_t>(sub % staged_substeps());
                encoder.CopyBufferToBuffer(body_stage_, staged * body_region_bytes(),
                                           colliders_buffer_, body_offset, body_region_bytes());
                if (carries_pins()) {
                    encoder.CopyBufferToBuffer(pin_stage_, staged * pin_bytes(), topo_,
                                               std::uint64_t{packed_.tb1[0]} * 4, pin_bytes());
                }
                pass = encoder.BeginComputePass();
            }
            if (contact) {
                dispatch(pass, pipelines_.common_partials, vgroups, 0, plain_slot());
                detect(pass, start_slot(), self);
            }
            dispatch(pass, pipelines_.start_energy, packed_.chunks, 0, plain_slot());
            dispatch(pass, pipelines_.start_choose, bodies, 0, plain_slot());
            if (contact) {
                dispatch(pass, pipelines_.start_clamp, vgroups, 0, plain_slot());
            }
            for (int it = 0; it < iterations; ++it) {
                const auto slot = static_cast<std::uint32_t>(it);
                if (contact) {
                    detect(pass, slot, self);
                    dispatch(pass, pipelines_.lag_pairs, record_groups, 0, slot);
                }
                // Lags friction for every vertex and gathers the rigid step's system.
                dispatch(pass, pipelines_.rigid_gather, packed_.chunks, 0, slot);
                if (packed_.any_movable) {
                    dispatch(pass, pipelines_.rigid_solve, bodies, 0, slot);
                    dispatch(pass, pipelines_.rigid_energy, packed_.chunks, 0, slot);
                    dispatch(pass, pipelines_.rigid_apply, bodies, 0, slot);
                    dispatch(pass, pipelines_.rigid_move, groups(packed_.tb3[3]), 0, slot);
                }
                if (contact) {
                    dispatch(pass, pipelines_.snapshot, vgroups, 0, slot);
                }
                for (std::uint32_t c = 0; c < colours_; ++c) {
                    const std::uint32_t nodes =
                        topo_cpu_.colour_offset[c + 1] - topo_cpu_.colour_offset[c];
                    // Pass 0 only when a node has more than one vertex.
                    for (std::uint32_t p = colour_passes_[c] > 1 ? 0 : 1; p <= colour_passes_[c];
                         ++p) {
                        dispatch(pass, pipelines_.colour, nodes, colour_slot_[c] + p, slot);
                    }
                    if (contact) {
                        dispatch(pass, pipelines_.commit, groups(nodes), colour_slot_[c], slot);
                    }
                }
                // The last iteration's Chebyshev step runs in finish.
                if (settings.chebyshev_rho > 0.0F && it + 1 < iterations) {
                    dispatch(pass, pipelines_.chebyshev, vgroups, 0, slot);
                }
                submit(encoder, pass);
            }
            dispatch(pass, pipelines_.finish, vgroups, 0,
                     sub + 1 == substeps ? record_slot() : plain_slot());
            dispatch(pass, pipelines_.latch, groups(pairs_), 0, plain_slot());
        }
        pass.End();
        encoder.CopyBufferToBuffer(flags_, 0, counters_readback_, 0, counter_bytes);
        if (times_ != nullptr) {
            resolve_times(encoder);
        }
        const wgpu::CommandBuffer commands = encoder.Finish();
        queue_.Submit(1, &commands);
        // Refused work leaves the cloth where it was without a word: it must not pass for a step.
        std::string refused = scope_error();
        const std::string no_memory = scope_error();
        if (refused.empty()) {
            refused = no_memory;
        }
        if (!refused.empty()) {
            throw std::runtime_error("sim: the GPU refused the step: " + refused);
        }
        map_read(counters_readback_, counter_bytes, counters_.data());
        if (times_ != nullptr) {
            add_times();
        }
        max_speed_ = std::bit_cast<float>(counters_[0]);
        if (moving) {
            body_.now = body_.target;
        }
        simulated_ += dt;
        last_step_ms_ =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count();
    }

    void readPositions(std::span<Vec3f> out) override {
        check_size(out.size());
        if (n_ == 0) {
            return;
        }
        const std::vector<Vec4> x = read_x();
        const Vec3d& o = mesh_.origin;
        for (std::size_t i = 0; i < n_; ++i) {
            const Vec4& h = x[i];
            const Vec4& l = x[n_ + i];
            out[i] = {static_cast<float>(o.x + h[0] + l[0]), static_cast<float>(o.y + h[1] + l[1]),
                      static_cast<float>(o.z + h[2] + l[2])};
        }
    }

    // x's two parts, h for every vertex then l.
    [[nodiscard]] std::vector<Vec4> read_x() const {
        const std::size_t bytes = 2 * std::size_t{n_} * sizeof(Vec4);
        const wgpu::CommandEncoder encoder = device_.CreateCommandEncoder();
        encoder.CopyBufferToBuffer(state_, 0, positions_readback_, 0, bytes);
        const wgpu::CommandBuffer commands = encoder.Finish();
        queue_.Submit(1, &commands);
        std::vector<Vec4> x(2 * std::size_t{n_});
        map_read(positions_readback_, bytes, x.data());
        return x;
    }

    void writePositions(std::span<const Vec3f> positions) override {
        check_size(positions.size());
        if (n_ == 0) {
            return;
        }
        const Vec3d& o = mesh_.origin;
        std::vector<Vec4> x(2 * std::size_t{n_});
        for (std::size_t i = 0; i < n_; ++i) {
            put_position(x, n_, 0, i,
                         {positions[i].x - o.x, positions[i].y - o.y, positions[i].z - o.z});
        }
        queue_.WriteBuffer(state_, 0, x.data(), x.size() * sizeof(Vec4)); // x's h and l
        const std::uint32_t open = 0;
        for (std::size_t p = 0; p < constraints_.sewing.size(); ++p) {
            const Vec3f& a = positions[constraints_.sewing[p].a];
            const Vec3f& b = positions[constraints_.sewing[p].b];
            if (std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) >
                static_cast<float>(parted_distance_m)) {
                queue_.WriteBuffer(flags_, (globals_.work[2] + p) * 4, &open, 4);
            }
        }
        sides_known_ = false;
    }

    [[nodiscard]] std::vector<std::uint8_t> saveState() const override {
        detail::StateWriter out;
        out.put(read_words(state_, state_words()));
        out.put(read_words(flags_, flag_words()));
        out.put(cloth_.facing);
        out.put_one<std::uint8_t>(sides_known_ ? 1 : 0);
        out.put_one<std::uint8_t>(any_astray_ ? 1 : 0);
        out.put_one<std::uint8_t>(faced_ ? 1 : 0);
        out.put_one(simulated_);
        return out.take();
    }

    void restoreState(std::span<const std::uint8_t> state) override {
        std::vector<std::uint32_t> words(state_words());
        std::vector<std::uint32_t> flags(flag_words());
        detail::StateReader in(state, (words.size() + flags.size()) * 4 + cloth_.facing.size() + 3 +
                                          sizeof(double));
        in.get(words);
        in.get(flags);
        in.get(cloth_.facing);
        std::array<std::uint8_t, 3> known{};
        in.get_one(known);
        in.get_one(simulated_);
        sides_known_ = known[0] != 0;
        any_astray_ = known[1] != 0;
        faced_ = known[2] != 0;
        queue_.WriteBuffer(state_, 0, words.data(), words.size() * 4);
        queue_.WriteBuffer(flags_, 0, flags.data(), flags.size() * 4);
        write_facing();
        // The body stands where it was set, whatever way it had been going.
        body_.now = body_.target;
        upload_colliders();
    }

    [[nodiscard]] std::size_t state_words() const { return state_arrays * std::size_t{n_} * 4; }
    [[nodiscard]] std::size_t flag_words() const {
        return flag_counters + std::size_t{changes_capacity} + pairs_ + n_;
    }

    [[nodiscard]] std::vector<std::uint32_t> read_words(const wgpu::Buffer& from,
                                                        std::size_t count) const {
        std::vector<std::uint32_t> words(count);
        if (count > 0) {
            const std::size_t bytes = count * 4;
            const wgpu::Buffer copy =
                make_buffer(bytes, wgpu::BufferUsage::MapRead, "fuail state readback");
            const wgpu::CommandEncoder encoder = device_.CreateCommandEncoder();
            encoder.CopyBufferToBuffer(from, 0, copy, 0, bytes);
            const wgpu::CommandBuffer commands = encoder.Finish();
            queue_.Submit(1, &commands);
            map_read(copy, bytes, words.data());
        }
        return words;
    }

    // Garment-local positions, m.
    [[nodiscard]] std::vector<detail::Vd> local_x() const {
        const std::vector<Vec4> x = read_x();
        std::vector<detail::Vd> local(n_);
        for (std::size_t i = 0; i < n_; ++i) {
            const Vec4& h = x[i];
            const Vec4& l = x[n_ + i];
            local[i] = {static_cast<double>(h[0]) + l[0], static_cast<double>(h[1]) + l[1],
                        static_cast<double>(h[2]) + l[2]};
        }
        return local;
    }

    [[nodiscard]] SolverStats stats() const override {
        SolverStats s;
        s.vertices = n_;
        s.colours = colours_;
        s.threads = 0;
        s.last_step_ms = last_step_ms_;
        s.max_speed_m_s = static_cast<float>(max_speed_);
        s.simulated_s = simulated_;
        s.vertex_triangle_pairs = counters_[f_pairs];
        s.edge_edge_pairs = counters_[f_pairs + 1];
        s.vertex_body_pairs = counters_[f_pairs + 2];
        s.body_vertex_pairs = counters_[f_pairs + 3];
        s.detections = counters_[f_detections];
        s.pair_overflow = counters_[f_overflow];
        s.substeps = substeps_;
        return s;
    }

private:
    wgpu::Buffer make_buffer(std::size_t bytes, wgpu::BufferUsage usage, const char* label,
                             const void* data = nullptr) const {
        wgpu::BufferDescriptor descriptor;
        descriptor.label = label;
        descriptor.size = (std::max<std::size_t>(bytes, 16) + 3) / 4 * 4;
        descriptor.usage = usage | wgpu::BufferUsage::CopyDst;
        wgpu::Buffer buffer = device_.CreateBuffer(&descriptor);
        if (data != nullptr && bytes > 0) {
            queue_.WriteBuffer(buffer, 0, data, bytes); // every caller's data is whole words
        }
        return buffer;
    }

    void wait(const wgpu::Future& future) const {
        if (instance_.WaitAny(future, std::numeric_limits<std::uint64_t>::max()) !=
            wgpu::WaitStatus::Success) {
            throw std::runtime_error("sim: waiting for the GPU failed");
        }
    }

    // Ends the innermost error scope: the first error in it, or empty.
    [[nodiscard]] std::string scope_error() const {
        std::string error;
        wait(device_.PopErrorScope(wgpu::CallbackMode::WaitAnyOnly,
                                   [&error](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type,
                                            wgpu::StringView message) {
                                       if (status != wgpu::PopErrorScopeStatus::Success) {
                                           error = "the device was lost";
                                       } else if (type != wgpu::ErrorType::NoError) {
                                           error = to_string(message);
                                       }
                                   }));
        return error;
    }

    // Maps `buffer` (submitted copies done) and copies its first `bytes` to `out`.
    void map_read(const wgpu::Buffer& buffer, std::size_t bytes, void* out) const {
        wgpu::MapAsyncStatus status = wgpu::MapAsyncStatus::Error;
        const wgpu::Future future = buffer.MapAsync(
            wgpu::MapMode::Read, 0, bytes, wgpu::CallbackMode::WaitAnyOnly,
            [&status](wgpu::MapAsyncStatus result, wgpu::StringView) { status = result; });
        wait(future);
        if (status != wgpu::MapAsyncStatus::Success) {
            throw std::runtime_error("sim: could not read back from the GPU");
        }
        std::memcpy(out, buffer.GetConstMappedRange(0, bytes), bytes);
        buffer.Unmap();
    }

    void check_size(std::size_t size) const {
        if (size != n_) {
            throw std::invalid_argument("sim: position count does not match the mesh");
        }
    }

    // One proximity detection (ADR 0008), which runs only when plan, at loop slot `slot`, says so.
    void detect(wgpu::ComputePassEncoder& pass, std::uint32_t slot, bool self) {
        const std::size_t items = std::size_t{packed_.tb4[2]} + packed_.tb4[3] + body_tris();
        const std::uint32_t blocks = std::min(globals_.tables[3], max_groups);
        dispatch(pass, pipelines_.plan, 1, 0, slot);
        dispatch(pass, pipelines_.prep, strided(std::max<std::size_t>(n_, items)), 0, slot);
        dispatch(pass, pipelines_.count, strided(items), 0, slot);
        dispatch(pass, pipelines_.scan_blocks, blocks, 0, slot);
        dispatch(pass, pipelines_.scan_sums, 1, 0, slot);
        dispatch(pass, pipelines_.scan_offsets, blocks, 0, slot);
        dispatch(pass, pipelines_.fill, strided(items), 0, slot);
        if (self) {
            dispatch(pass, pipelines_.hooks, strided(packed_.tb4[2]), 0, slot);
            dispatch(pass, pipelines_.draws, record_groups, 0, slot);
        }
        dispatch(pass, pipelines_.near, strided(std::size_t{n_} + body_vertices()), 0, slot);
        if (self) {
            dispatch(pass, pipelines_.edges, strided(packed_.tb4[2]), 0, slot);
            dispatch(pass, pipelines_.sides, record_groups, 0, slot);
        }
        for (std::uint32_t k = 0; k < spread_passes; ++k) {
            dispatch(pass, pipelines_.spread, record_groups, spread_slot(k), slot);
        }
        dispatch(pass, pipelines_.reference, strided(n_), 0, slot);
        dispatch(pass, pipelines_.bound, record_groups, 0, slot);
        dispatch(pass, pipelines_.keep, record_groups, 0, slot);
        dispatch(pass, pipelines_.finalize, strided(n_), 0, slot);
    }

    // Each colour's passes (vbd.wgsl, colour_solve), a workgroup per node: 0 to its largest node's
    // vertex count, and a loop slot for each.
    void plan_colour_passes() {
        colour_slot_.assign(colours_, 0);
        colour_passes_.assign(colours_, 0);
        colour_slots_ = 0;
        for (std::uint32_t c = 0; c < colours_; ++c) {
            const std::uint32_t begin = topo_cpu_.colour_offset[c];
            const std::uint32_t end = topo_cpu_.colour_offset[c + 1];
            if (end - begin > limits_.maxComputeWorkgroupsPerDimension) {
                throw std::invalid_argument("sim: the mesh is too large for the GPU solver");
            }
            std::uint32_t largest = 1;
            for (std::uint32_t k = begin; k < end; ++k) {
                const std::uint32_t node = topo_cpu_.colour_nodes[k];
                largest = std::max(largest,
                                   topo_cpu_.node_offset[node + 1] - topo_cpu_.node_offset[node]);
            }
            colour_slot_[c] = colour_slots_;
            colour_passes_[c] = largest;
            colour_slots_ += largest + 1;
        }
    }

    [[nodiscard]] std::uint32_t body_vertices() const { return u32(body_.obstacle.end.size()); }
    [[nodiscard]] std::uint32_t body_tris() const { return u32(body_.obstacle.triangles.size()); }

    // The body in the garment-local frame (cpu_vbd.cpp, set_colliders_local): a body with the
    // triangles it had starts where the last one ended and moves to this one over the next step.
    void set_body() {
        if (!colliders_.body) {
            body_ = BodyState{};
            return;
        }
        const BodyMesh& mesh = *colliders_.body;
        const Vec3d& o = mesh_.origin;
        std::vector<detail::Vd> local(mesh.positions.size());
        for (std::size_t k = 0; k < local.size(); ++k) {
            const Vec3f& p = mesh.positions[k];
            local[k] = {p.x - o.x, p.y - o.y, p.z - o.z};
            if (!std::isfinite(local[k].x) || !std::isfinite(local[k].y) ||
                !std::isfinite(local[k].z)) {
                throw std::invalid_argument("sim: the body mesh is malformed");
            }
        }
        for (const auto& tri : mesh.triangles) {
            for (const std::uint32_t v : tri) {
                if (v >= local.size()) {
                    throw std::invalid_argument("sim: the body mesh is malformed");
                }
            }
        }
        const bool same =
            body_.obstacle.triangles == mesh.triangles && body_.target.size() == local.size();
        if (!same) {
            body_.obstacle.set_triangles(mesh.triangles, local.size());
            body_.now = local;
        } else {
            body_.now = body_.target;
        }
        body_.target = std::move(local);
        double sum = 0.0;
        for (const auto& t : mesh.triangles) {
            const detail::Vd& a = body_.target[t[0]];
            const detail::Vd& b = body_.target[t[1]];
            sum += std::hypot(b.x - a.x, b.y - a.y, b.z - a.z);
        }
        body_.mean_edge =
            mesh.triangles.empty() ? 0.0 : sum / static_cast<double>(mesh.triangles.size());
    }

    // Places the body at fractions a and b of the way through the step, at the start and the end
    // of a substep, with its pseudo-normals at the end (cpu_vbd.cpp, move_obstacle).
    void place_body(double a, double b) {
        detail::Obstacle& o = body_.obstacle;
        o.start.resize(body_.target.size());
        o.end.resize(body_.target.size());
        for (std::size_t k = 0; k < body_.target.size(); ++k) {
            const detail::Vd& now = body_.now[k];
            const detail::Vd& to = body_.target[k];
            const detail::Vd from{now.x, now.y, now.z};
            const detail::Vd d{to.x - now.x, to.y - now.y, to.z - now.z};
            o.start[k] = from + a * d;
            o.end[k] = from + b * d;
        }
        o.update_normals();
    }

    // The tacks to the body where it now is (cpu_vbd.cpp, carry_pins).
    void carry_pins() {
        for (std::size_t k = 0; k < constraints_.pins.size(); ++k) {
            const BodyHold& carried = constraints_.pins[k].carried;
            if (carried.triangle < body_.obstacle.triangles.size()) {
                topo_cpu_.springs[k].target = detail::carried_to(carried, body_.obstacle);
            }
        }
    }
    [[nodiscard]] bool carries_pins() const {
        return std::any_of(constraints_.pins.begin(), constraints_.pins.end(),
                           [](const Pin& pin) { return pin.carried.triangle != no_index; });
    }
    // The pins are the first springs (topology.cpp).
    [[nodiscard]] std::uint64_t pin_bytes() const {
        return std::uint64_t{constraints_.pins.size()} * spring_words * 4;
    }

    // The body region put_body writes.
    [[nodiscard]] std::uint64_t body_region_bytes() const {
        return std::uint64_t{4} * (body_.target.size() + body_.obstacle.triangles.size()) *
               sizeof(Vec4);
    }
    // How many substeps' body regions are staged at once. A fast move takes hundreds, and those of
    // them all would pass the largest buffer a device allows.
    [[nodiscard]] int staged_substeps() const {
        constexpr std::uint64_t most = 16;
        return static_cast<int>(
            std::clamp<std::uint64_t>(limits_.maxBufferSize / body_region_bytes(), 1, most));
    }

    // The body regions of substeps first to end - 1 of a step of `substeps`, staged for step() to
    // copy each in before its substep.
    void upload_moving_body(int first_substep, int end_substep, int substeps) {
        std::vector<Vec4> regions;
        std::vector<std::uint32_t> pins;
        for (int sub = first_substep; sub < end_substep; ++sub) {
            place_body(static_cast<double>(sub) / substeps,
                       static_cast<double>(sub + 1) / substeps);
            put_body(regions, body_.obstacle);
            carry_pins();
            const std::size_t first = pins.size();
            pins.resize(first + constraints_.pins.size() * spring_words);
            for (std::size_t k = 0; k < constraints_.pins.size(); ++k) {
                put_spring(&pins[first + k * spring_words], topo_cpu_.springs[k]);
            }
        }
        if (carries_pins()) {
            if (!pin_stage_ || pin_stage_.GetSize() < pins.size() * 4) {
                pin_stage_ =
                    make_buffer(pins.size() * 4, wgpu::BufferUsage::CopySrc, "fuail pin stage");
            }
            queue_.WriteBuffer(pin_stage_, 0, pins.data(), pins.size() * 4);
        }
        if (!body_stage_ || body_stage_.GetSize() < regions.size() * sizeof(Vec4)) {
            body_stage_ = make_buffer(regions.size() * sizeof(Vec4), wgpu::BufferUsage::CopySrc,
                                      "fuail body stage");
        }
        queue_.WriteBuffer(body_stage_, 0, regions.data(), regions.size() * sizeof(Vec4));
        body_region_moving_ = true;
    }

    // Planes and spheres in the garment-local frame (in double, then float), and the body at
    // rest at its target; then the contact buffers sized for the cloth and the body.
    void upload_colliders() {
        const Vec3d& o = mesh_.origin;
        std::vector<Vec4> c;
        for (const Plane& p : colliders_.planes) {
            const double offset =
                p.offset - (p.normal.x * o.x + p.normal.y * o.y + p.normal.z * o.z);
            c.push_back({p.normal.x, p.normal.y, p.normal.z, static_cast<float>(offset)});
        }
        for (const Sphere& s : colliders_.spheres) {
            c.push_back({static_cast<float>(s.centre.x - o.x), static_cast<float>(s.centre.y - o.y),
                         static_cast<float>(s.centre.z - o.z), static_cast<float>(s.radius)});
        }
        if (!body_.empty()) {
            place_body(1.0, 1.0);
            put_body(c, body_.obstacle);
            if (topo_ && carries_pins()) {
                carry_pins();
                const std::uint32_t first = packed_.tb1[0];
                for (std::size_t k = 0; k < constraints_.pins.size(); ++k) {
                    put_spring(&packed_.words[first + k * spring_words], topo_cpu_.springs[k]);
                }
                queue_.WriteBuffer(topo_, std::uint64_t{first} * 4, &packed_.words[first],
                                   pin_bytes());
            }
        }
        body_region_moving_ = false;
        if (c.size() * sizeof(Vec4) > limits_.maxStorageBufferBindingSize) {
            throw std::invalid_argument("sim: the body mesh is too large for the GPU solver");
        }
        colliders_buffer_ = make_buffer(std::max<std::size_t>(c.size(), 1) * sizeof(Vec4),
                                        wgpu::BufferUsage::Storage, "fuail colliders", c.data());
        globals_.colliders[0] = u32(colliders_.planes.size());
        globals_.colliders[1] = u32(colliders_.spheres.size());
        make_contact_buffers();
        bind_group_ = nullptr;
    }

    // Contact atomics (A), work (K) and records (R), laid out as vbd.wgsl reads them.
    void make_contact_buffers() {
        const std::size_t n = n_;
        const std::size_t triangles = mesh_.triangles.size();
        const std::size_t edges = cloth_.edges.size();
        const std::size_t body_v = body_vertices();
        const std::size_t body_t = body_tris();
        const std::size_t items = triangles + edges + body_t;
        globals_.cb[0] = u32(body_v);
        globals_.cb[1] = u32(body_t);
        globals_.tables = {table_size(triangles), table_size(edges), table_size(body_t), 0};
        const std::size_t buckets =
            std::size_t{globals_.tables[0]} + globals_.tables[1] + globals_.tables[2];
        globals_.tables[3] = u32((buckets + scan_block - 1) / scan_block);
        // A: bounds, spread flags, list lengths, bucket counts.
        globals_.ka = {0, u32(n), u32(2 * n), u32(3 * n)};
        const std::size_t a_words = 3 * n + buckets;
        // K: bucket offsets, block sums, entries, item cells; wrong-side flags, list lengths,
        // lists, the body's triangles, the vertex flags' copy.
        std::size_t at = 0;
        const auto take = [&at](std::size_t words) {
            const std::size_t first = at;
            at += words;
            return u32(first);
        };
        globals_.kk0[0] = take(buckets + 1);
        globals_.kk0[1] = take(globals_.tables[3]);
        globals_.kk0[2] = take(entry_words * items);
        globals_.kk0[3] = take(3 * items);
        globals_.kk1[0] = take(n);
        globals_.kk1[1] = take(n);
        globals_.kk1[2] = take(list_entries * n);
        globals_.kk1[3] = take(3 * body_t);
        const std::uint32_t flag_copy = take(n);
        const std::size_t k_words = at;
        // R: records, kept pairs, their lagged friction; as many records as fit one binding.
        const std::size_t limit = limits_.maxStorageBufferBindingSize / 4;
        const std::size_t kept = std::max<std::size_t>(kept_per_vertex * n, 64);
        if (5 * kept + std::size_t{6} * 256 > limit || std::max(a_words, k_words) > limit) {
            throw std::invalid_argument("sim: the mesh is too large for the GPU solver");
        }
        const std::size_t records =
            std::min(std::max<std::size_t>(records_per_vertex * n + body_v, 256),
                     (limit - 5 * kept) / record_words);
        globals_.cb[2] = u32(records);
        globals_.cb[3] = u32(kept);
        globals_.kr = {0, u32(record_words * records), u32(record_words * records + kept),
                       flag_copy};
        const std::size_t r_words = record_words * records + 5 * kept;
        contact_atomics_ = make_buffer(a_words * 4, wgpu::BufferUsage::Storage, "fuail contact");
        contact_work_ = make_buffer(k_words * 4, wgpu::BufferUsage::Storage, "fuail contact work");
        records_ = make_buffer(r_words * 4, wgpu::BufferUsage::Storage, "fuail contact records");
        if (body_t > 0) {
            queue_.WriteBuffer(contact_work_, std::uint64_t{globals_.kk1[3]} * 4,
                               body_.obstacle.triangles.data(), body_t * 3 * 4);
        }
    }

    void write_globals() {
        globals_.sew = {constraints_.sewing_stiffness, constraints_.closed_stiffness,
                        constraints_.sewing_force, 0.0F};
        globals_.counts = {n_, pairs_, u32(topo_cpu_.bodies.size()), packed_.chunks};
        globals_.tb0 = packed_.tb0;
        globals_.tb1 = packed_.tb1;
        globals_.tb2 = packed_.tb2;
        globals_.tb3 = packed_.tb3;
        globals_.tb4 = packed_.tb4;
        globals_.tb5 = packed_.tb5;
        globals_.work[0] = packed_.chunks * partials_per_chunk;
        globals_.work[1] = flag_counters;
        globals_.work[2] = flag_counters + changes_capacity;
        queue_.WriteBuffer(globals_buffer_, 0, &globals_, sizeof(Globals));
    }

    // Loop slots: one per colour pass, then one per iteration, then record_slot(), plain_slot(),
    // start_slot() and one per spread pass.
    [[nodiscard]] std::uint32_t plain_slot() const { return u32(loop_iterations_) + 1; }
    [[nodiscard]] std::uint32_t record_slot() const { return u32(loop_iterations_); }
    [[nodiscard]] std::uint32_t start_slot() const { return u32(loop_iterations_) + 2; }
    // Spread pass k's slot, counted from the first slot (a colour slot).
    [[nodiscard]] std::uint32_t spread_slot(std::uint32_t k) const {
        return colour_slots_ + u32(loop_iterations_) + 3 + k;
    }

    void write_loop(int iterations, float rho) {
        if (iterations == loop_iterations_ && rho == loop_rho_ && loop_) {
            return;
        }
        const std::size_t end = std::size_t{colour_slots_} + static_cast<std::size_t>(iterations);
        const std::size_t slots = end + 3 + spread_passes;
        std::vector<std::uint8_t> bytes(slots * slot_bytes, 0);
        const auto put = [&bytes](std::size_t slot, std::array<std::uint32_t, 4> v) {
            std::memcpy(bytes.data() + slot * slot_bytes, v.data(), sizeof v);
        };
        for (std::uint32_t c = 0; c < colours_; ++c) {
            for (std::uint32_t p = 0; p <= colour_passes_[c]; ++p) {
                put(colour_slot_[c] + p,
                    {topo_cpu_.colour_offset[c],
                     topo_cpu_.colour_offset[c + 1] - topo_cpu_.colour_offset[c], p, 0});
            }
        }
        // Omega in double, as the CPU solver computes it.
        double omega = 1.0;
        for (int it = 0; it < iterations; ++it) {
            omega = chebyshev_omega(it + 1, rho, omega);
            put(colour_slots_ + static_cast<std::size_t>(it),
                {static_cast<std::uint32_t>(it), bits(static_cast<float>(omega)),
                 rho > 0.0F ? 1U : 0U, 0});
        }
        // finish's two slots: the last iteration's Chebyshev step, and whether this is the frame's
        // last substep (record the fastest speed) or not (predict the next substep).
        std::array<std::uint32_t, 4> last{0, 0, 0, 0};
        if (iterations > 0) {
            std::memcpy(last.data(), bytes.data() + (end - 1) * slot_bytes, sizeof last);
        }
        last[3] = 1;
        put(end, last);
        last[3] = 0;
        put(end + 1, last);
        // The substep start's detection (iteration NONE), and each spread pass's number.
        put(end + 2, {0xffffffffU, 0, 0, 0});
        for (std::uint32_t k = 0; k < spread_passes; ++k) {
            put(end + 3 + k, {k + 1, 0, 0, 0});
        }
        const std::uint64_t size = bytes.size();
        if (!loop_ || loop_.GetSize() < size) {
            loop_ = make_buffer(bytes.size(), wgpu::BufferUsage::Uniform, "fuail loop");
            bind_group_ = nullptr;
        }
        queue_.WriteBuffer(loop_, 0, bytes.data(), bytes.size());
        loop_iterations_ = iterations;
        loop_rho_ = rho;
    }

    void make_bind_group() {
        const std::array<std::pair<const wgpu::Buffer*, std::uint64_t>, bindings> buffers{{
            {&globals_buffer_, sizeof(Globals)},
            {&loop_, 16},
            {&loop_, 16},
            {&state_, state_.GetSize()},
            {&topo_, topo_.GetSize()},
            {&colliders_buffer_, colliders_buffer_.GetSize()},
            {&contact_atomics_, contact_atomics_.GetSize()},
            {&work_, work_.GetSize()},
            {&flags_, flags_.GetSize()},
            {&contact_work_, contact_work_.GetSize()},
            {&records_, records_.GetSize()},
        }};
        std::array<wgpu::BindGroupEntry, bindings> entries{};
        for (std::uint32_t b = 0; b < entries.size(); ++b) {
            entries[b].binding = b;
            entries[b].buffer = *buffers[b].first;
            entries[b].size = buffers[b].second;
        }
        wgpu::BindGroupDescriptor descriptor;
        descriptor.layout = pipelines_.layout;
        descriptor.entryCount = entries.size();
        descriptor.entries = entries.data();
        bind_group_ = device_.CreateBindGroup(&descriptor);
    }

    // Hands over the work encoded so far, and goes on in a new encoder. Drawing gets its turn on
    // the graphics card between pieces of work, not inside one.
    void submit(wgpu::CommandEncoder& encoder, wgpu::ComputePassEncoder& pass) {
        pass.End();
        const wgpu::CommandBuffer so_far = encoder.Finish();
        queue_.Submit(1, &so_far);
        encoder = device_.CreateCommandEncoder();
        if (times_ != nullptr) {
            timing_encoder_ = encoder;
        }
        pass = encoder.BeginComputePass();
    }

    void dispatch(wgpu::ComputePassEncoder& pass, const wgpu::ComputePipeline& pipeline,
                  std::uint32_t workgroups, std::uint32_t colour_slot,
                  std::uint32_t iteration_slot) {
        if (workgroups == 0) {
            return;
        }
        if (!bind_group_) {
            make_bind_group();
        }
        const std::array<std::uint32_t, 2> offsets{
            static_cast<std::uint32_t>(colour_slot * slot_bytes),
            static_cast<std::uint32_t>((colour_slots_ + iteration_slot) * slot_bytes)};
        if (!timing_encoder_) {
            pass.SetPipeline(pipeline);
            pass.SetBindGroup(0, bind_group_, offsets.size(), offsets.data());
            pass.DispatchWorkgroups(workgroups);
            return;
        }
        // Timed: the dispatch in a pass of its own, between two timestamps.
        const std::size_t k = timed_.size();
        if (k / timed_per_set >= query_sets_.size()) {
            wgpu::QuerySetDescriptor descriptor;
            descriptor.type = wgpu::QueryType::Timestamp;
            descriptor.count = 2 * timed_per_set;
            query_sets_.push_back(device_.CreateQuerySet(&descriptor));
        }
        const auto it = std::find_if(pipelines_.entry_names.begin(), pipelines_.entry_names.end(),
                                     [&](const auto& e) { return e.first == pipeline.Get(); });
        timed_.push_back(static_cast<std::uint32_t>(it - pipelines_.entry_names.begin()));
        wgpu::PassTimestampWrites writes;
        writes.querySet = query_sets_[k / timed_per_set];
        writes.beginningOfPassWriteIndex = u32(2 * (k % timed_per_set));
        writes.endOfPassWriteIndex = writes.beginningOfPassWriteIndex + 1;
        wgpu::ComputePassDescriptor descriptor;
        descriptor.timestampWrites = &writes;
        pass.End();
        pass = timing_encoder_.BeginComputePass(&descriptor);
        pass.SetPipeline(pipeline);
        pass.SetBindGroup(0, bind_group_, offsets.size(), offsets.data());
        pass.DispatchWorkgroups(workgroups);
        pass.End();
        pass = timing_encoder_.BeginComputePass();
    }

    // Copies this step's timestamps to the readback buffer, once the step's passes are encoded.
    void resolve_times(const wgpu::CommandEncoder& encoder) {
        const std::uint64_t set_bytes = std::uint64_t{2} * timed_per_set * sizeof(std::uint64_t);
        const std::uint64_t bytes = query_sets_.size() * set_bytes;
        if (!times_resolve_ || times_resolve_.GetSize() < bytes) {
            times_resolve_ = make_buffer(
                bytes, wgpu::BufferUsage::QueryResolve | wgpu::BufferUsage::CopySrc, "fuail times");
            times_readback_ =
                make_buffer(bytes, wgpu::BufferUsage::MapRead, "fuail times readback");
        }
        for (std::size_t s = 0; s * timed_per_set < timed_.size(); ++s) {
            const std::size_t in_set =
                std::min<std::size_t>(timed_.size() - s * timed_per_set, timed_per_set);
            encoder.ResolveQuerySet(query_sets_[s], 0, u32(2 * in_set), times_resolve_,
                                    s * set_bytes);
        }
        encoder.CopyBufferToBuffer(times_resolve_, 0, times_readback_, 0, bytes);
        timing_encoder_ = nullptr;
    }

    // Adds this step's dispatch times to times_, by entry point.
    void add_times() {
        std::vector<std::uint64_t> ticks(std::size_t{2} * timed_per_set * query_sets_.size());
        map_read(times_readback_, ticks.size() * sizeof(std::uint64_t), ticks.data());
        for (std::size_t k = 0; k < timed_.size(); ++k) {
            const std::string& entry = pipelines_.entry_names[timed_[k]].second;
            auto row = std::find_if(times_->rows.begin(), times_->rows.end(),
                                    [&](const PassTimes::Row& r) { return r.entry == entry; });
            if (row == times_->rows.end()) {
                times_->rows.push_back({entry, 0, 0.0});
                row = times_->rows.end() - 1;
            }
            const std::size_t at =
                2 * (k / timed_per_set) * timed_per_set + 2 * (k % timed_per_set);
            const std::uint64_t begin = ticks[at];
            const std::uint64_t end = ticks[at + 1];
            ++row->dispatches;
            row->ms += end > begin ? static_cast<double>(end - begin) * 1e-6 : 0.0;
        }
        ++times_->steps;
    }

    wgpu::Device device_;
    wgpu::Queue queue_;
    wgpu::Instance instance_;
    wgpu::Limits limits_{};
    Pipelines pipelines_;
    wgpu::Buffer globals_buffer_, loop_, state_, topo_, colliders_buffer_, contact_atomics_, work_,
        flags_, contact_work_, records_;
    wgpu::Buffer positions_readback_, counters_readback_, body_stage_, pin_stage_;
    wgpu::BindGroup bind_group_;
    // Timing (make_timed_gpu_solver): each pipeline's entry point, and while a step is encoded
    // its encoder and each timed dispatch's entry, by index into pipelines_.entry_names.
    PassTimes* times_ = nullptr;
    wgpu::CommandEncoder timing_encoder_;
    std::vector<std::uint32_t> timed_;
    std::vector<wgpu::QuerySet> query_sets_;
    wgpu::Buffer times_resolve_, times_readback_;

    SimMesh mesh_;
    ElementParams params_;
    ConstraintSet constraints_;
    ColliderSet colliders_;
    detail::ClothTopology cloth_;
    bool faced_ = false;       // cloth_.facing set from the body since the last build
    bool sides_known_ = false; // F holds the starting sides of these positions
    bool any_astray_ = false;  // some vertex starts on the wrong side of another layer
    BodyState body_;
    bool body_region_moving_ = false; // the colliders hold a moving step's last substep
    detail::Topology topo_cpu_;
    Packed packed_;
    Globals globals_{};
    std::array<std::uint32_t, flag_counters> counters_{}; // Flags' first words, the last step
    std::uint32_t n_ = 0;
    std::uint32_t pairs_ = 0;
    std::uint32_t colours_ = 0;
    std::uint32_t colour_slots_ = 0;             // loop slots of the colours' passes
    std::vector<std::uint32_t> colour_slot_{};   // colour c's pass p is slot colour_slot_[c] + p
    std::vector<std::uint32_t> colour_passes_{}; // its passes are 0 (or 1) to colour_passes_[c]
    int substeps_ = 0;                           // of the last step
    int loop_iterations_ = -1;
    float loop_rho_ = 0.0F;
    double mean_edge_ = 0.0; // of the cloth at rest, m
    double simulated_ = 0.0;
    double last_step_ms_ = 0.0;
    double max_speed_ = 0.0;
};

} // namespace

std::shared_ptr<GpuShaders> compile_gpu_shaders(const wgpu::Device& device) {
    return std::make_shared<Shaders>(device);
}

std::unique_ptr<ISolver> make_gpu_solver(const wgpu::Device& device, GpuShaders* shaders) {
    if (shaders != nullptr) {
        return std::make_unique<GpuSolver>(device, dynamic_cast<Shaders&>(*shaders), nullptr);
    }
    Shaders own(device);
    return std::make_unique<GpuSolver>(device, own, nullptr);
}

std::unique_ptr<ISolver> make_timed_gpu_solver(const wgpu::Device& device, PassTimes& times) {
    Shaders own(device);
    return std::make_unique<GpuSolver>(device, own, &times);
}

SolverSelection select_solver(pattern::SolverChoice choice, const wgpu::Device& device,
                              const Model& model, const CpuSolverOptions& cpu,
                              GpuShaders* shaders) {
    SolverSelection out;
    if (choice == pattern::SolverChoice::automatic) {
        if (!device) {
            out.notice = {"sim.solver.no_gpu", {}};
        } else if (shaders != nullptr && !shaders->ready()) {
            out.notice = {"sim.solver.gpu_preparing", {}};
        } else {
            try {
                std::unique_ptr<ISolver> gpu = make_gpu_solver(device, shaders);
                gpu->build(model.mesh, model.params, model.constraints);
                out.solver = std::move(gpu);
                out.gpu = true;
                return out;
            } catch (const std::exception& e) {
                out.notice = {"sim.solver.gpu_failed", {{"reason", e.what()}}};
            }
        }
    }
    out.solver = make_cpu_solver(cpu);
    out.solver->build(model.mesh, model.params, model.constraints);
    return out;
}

} // namespace fuail::sim
