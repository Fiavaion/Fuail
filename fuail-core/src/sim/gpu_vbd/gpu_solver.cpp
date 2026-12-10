// The GPU cloth solver (D3, D5, ADR 0004): uploads the model in the layouts vbd.wgsl reads and
// records each frame as one compute pass. The topology (colouring, nodes, bodies) is the CPU
// solver's (topology.hpp), so both sweep the vertices in the same order.
//
// Buffers, all bound to every entry point (9 bindings, 6 of them storage: within WebGPU's default
// of 8 per stage on D3D12, Metal and Vulkan):
//   Globals (uniform): step settings, counts and the base of each table in Topo;
//   Loop (uniform, two dynamic offsets): one 256-byte slot per colour (its node range) and per
//     iteration (its index and Chebyshev omega);
//   State: seven vec4 per vertex (x, x_prev, v, y, x(k-1), x(k-2), friction);
//   Topo: every table as u32 words, f32 values as bits;
//   Colliders (planes, spheres), Grid (the body's distances), Work (per-chunk partial sums and
//   per-body rigid state), Flags (atomics: frame speed, Chebyshev guard, closed sewing pairs).
#include "body.hpp"
#include "embedded_shader.hpp"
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
// Record sizes in Topo, words (vbd.wgsl).
constexpr std::uint32_t triangle_words = 16;
constexpr std::uint32_t hinge_words = 10;
constexpr std::uint32_t vertex_words = 8;
constexpr std::uint32_t body_words = 8;
constexpr std::uint32_t chunk_words = 4;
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
    std::array<float, 4> grid_o{};
    std::array<std::uint32_t, 4> grid_n{};
    std::array<std::uint32_t, 4> work{};
};
static_assert(sizeof(Globals) == 192 && std::is_trivially_copyable_v<Globals>);

using Vec4 = std::array<float, 4>;

// vbd.wgsl, S: x, x at the substep start and the two Chebyshev positions are each two arrays
// (h on a 2^-20 m grid, and the rest l), then v, y and the lagged friction.
constexpr std::size_t state_arrays = 11;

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
}

Packed pack(const SimMesh& mesh, const ElementParams& params, const ConstraintSet& constraints,
            const std::vector<std::uint8_t>& frozen, const detail::Topology& topo) {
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
    p.tb0[2] = at();
    for (std::size_t i = 0; i < n; ++i) {
        std::uint32_t* r = grow(vertex_words);
        put_vertex_params(r, params.vertices[i]);
        r[3] = frozen[i] != 0 ? 1U : 0U;
        r[4] = topo.body_of[i];
        r[5] = topo.node_of[i];
    }
    p.tb0[3] = at();
    for (const SewingPair& s : constraints.sewing) {
        w.insert(w.end(), {s.a, s.b, s.welded ? 1U : 0U});
    }
    p.tb1[0] = at();
    for (const detail::PointSpring& s : topo.springs) {
        w.insert(w.end(),
                 {s.first, s.count, bits(static_cast<float>(s.stiffness)),
                  bits(static_cast<float>(s.target.x)), bits(static_cast<float>(s.target.y)),
                  bits(static_cast<float>(s.target.z))});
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
    if (w.empty()) {
        w.push_back(0);
    }
    return p;
}

class GpuSolver final : public ISolver {
public:
    explicit GpuSolver(const wgpu::Device& device)
        : device_(device), queue_(device.GetQueue()), instance_(device.GetAdapter().GetInstance()) {
        if (device_.GetLimits(&limits_) != wgpu::Status::Success) {
            throw std::runtime_error("could not read the device's limits");
        }
        device_.PushErrorScope(wgpu::ErrorFilter::Validation);
        create_pipelines();
        std::string error;
        const wgpu::Future future =
            device_.PopErrorScope(wgpu::CallbackMode::WaitAnyOnly,
                                  [&error](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type,
                                           wgpu::StringView message) {
                                      if (status != wgpu::PopErrorScopeStatus::Success) {
                                          error = "the device was lost";
                                      } else if (type != wgpu::ErrorType::NoError) {
                                          error = to_string(message);
                                      }
                                  });
        wait(future);
        if (!error.empty()) {
            throw std::runtime_error(error);
        }
        globals_buffer_ = make_buffer(sizeof(Globals), wgpu::BufferUsage::Uniform, "fuail globals");
        speed_readback_ = make_buffer(4, wgpu::BufferUsage::MapRead, "fuail speed readback");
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
            for (const std::size_t first : {0U, 2U, 6U, 8U}) { // x, x_prev, x(k-1), x(k-2)
                put_position(state, n, first, i, x);
            }
            state[5 * n + i] = {p.x, p.y, p.z, 0.0F}; // y
        }
        state_ = make_buffer(std::max<std::size_t>(state.size(), 1) * sizeof(Vec4),
                             wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc, "fuail state",
                             state.data());
        positions_readback_ = make_buffer(std::max<std::size_t>(2 * n, 1) * sizeof(Vec4),
                                          wgpu::BufferUsage::MapRead, "fuail position readback");
        simulated_ = 0.0;
        max_speed_ = 0.0;
        upload_colliders();
        flags_ = nullptr; // a new mesh's seams all start open
        updateConstraints(constraints);
    }

    void updateParams(std::span<const ElementParamPatch> patches) override {
        for (const ElementParamPatch& patch : patches) {
            std::visit(
                [this](const auto& p) {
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
                        count = 3;
                        put_vertex_params(&packed_.words[first], p.params);
                    }
                    queue_.WriteBuffer(topo_, std::uint64_t{first} * 4, &packed_.words[first],
                                       std::size_t{count} * 4);
                },
                patch);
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
        packed_ = pack(mesh_, params_, constraints_, frozen, topo_cpu_);
        if (packed_.words.size() * 4 > limits_.maxStorageBufferBindingSize ||
            packed_.chunks > limits_.maxComputeWorkgroupsPerDimension) {
            throw std::invalid_argument("sim: the mesh is too large for the GPU solver");
        }
        topo_ = make_buffer(packed_.words.size() * 4, wgpu::BufferUsage::Storage, "fuail topology",
                            packed_.words.data());
        colours_ = u32(topo_cpu_.colour_offset.size() - 1);
        const std::size_t work = std::size_t{packed_.chunks} * partials_per_chunk +
                                 topo_cpu_.bodies.size() * body_state_floats;
        work_ = make_buffer(std::max<std::size_t>(work, 1) * 4, wgpu::BufferUsage::Storage,
                            "fuail work");
        // New seams start open, as in the CPU solver; latch() closes those already shut.
        pairs_ = u32(constraints_.sewing.size());
        if (!same_seams) {
            flags_ =
                make_buffer((1 + std::size_t{changes_capacity} + pairs_) * 4,
                            wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc, "fuail flags");
        }
        loop_iterations_ = -1; // the loop slots are rewritten on the next step
        write_loop(0, 0.0F);
        bind_group_ = nullptr;
        write_globals();
        const wgpu::CommandEncoder encoder = device_.CreateCommandEncoder();
        const wgpu::ComputePassEncoder pass = encoder.BeginComputePass();
        dispatch(pass, latch_, groups(pairs_), 0, plain_slot());
        pass.End();
        const wgpu::CommandBuffer commands = encoder.Finish();
        queue_.Submit(1, &commands);
    }

    void setColliders(const ColliderSet& colliders) override {
        // Until the GPU solver has the proximity contact of ADR 0008 (M3 round 2), it collides
        // with the body's distance grid, built here from the body mesh.
        if (!colliders.body) {
            grid_cpu_ = nullptr;
        } else if (colliders.body != grid_mesh_) {
            Message error;
            auto grid = build_distance_grid(*colliders.body, error);
            if (!grid) {
                throw std::invalid_argument("sim: the body mesh is malformed");
            }
            if (grid->distance.size() * 4 > limits_.maxStorageBufferBindingSize) {
                throw std::invalid_argument(
                    "sim: the body's distance grid is too large for the GPU");
            }
            grid_cpu_ = std::make_shared<const DistanceGrid>(std::move(*grid));
        }
        grid_mesh_ = colliders.body;
        colliders_ = colliders;
        upload_colliders();
        bind_group_ = nullptr;
    }

    void step(float dt, const StepSettings& settings) override {
        const auto start = std::chrono::steady_clock::now();
        const int substeps = std::max(1, settings.substeps);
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
        globals_.colliders[3] = static_cast<std::uint32_t>(iterations);
        write_globals();
        write_loop(iterations, settings.chebyshev_rho);
        const std::uint32_t zero = 0;
        queue_.WriteBuffer(flags_, 0, &zero, sizeof zero);

        const std::uint32_t vgroups = groups(n_);
        const wgpu::CommandEncoder encoder = device_.CreateCommandEncoder();
        const wgpu::ComputePassEncoder pass = encoder.BeginComputePass();
        const auto bodies = u32(topo_cpu_.bodies.size());
        // Every later substep's predict runs in the finish of the one before.
        dispatch(pass, predict_, vgroups, 0, plain_slot());
        for (int sub = 0; sub < substeps; ++sub) {
            dispatch(pass, start_energy_, packed_.chunks, 0, plain_slot());
            dispatch(pass, start_choose_, bodies, 0, plain_slot());
            for (int it = 0; it < iterations; ++it) {
                const auto slot = static_cast<std::uint32_t>(it);
                // Lags friction for every vertex and gathers the rigid step's system.
                dispatch(pass, rigid_gather_, packed_.chunks, 0, slot);
                if (packed_.any_movable) {
                    dispatch(pass, rigid_solve_, bodies, 0, slot);
                    dispatch(pass, rigid_energy_, packed_.chunks, 0, slot);
                    dispatch(pass, rigid_apply_, bodies, 0, slot);
                    dispatch(pass, rigid_move_, groups(packed_.tb3[3]), 0, slot);
                }
                for (std::uint32_t c = 0; c < colours_; ++c) {
                    dispatch(pass, colour_,
                             groups(topo_cpu_.colour_offset[c + 1] - topo_cpu_.colour_offset[c]), c,
                             slot);
                }
                // The last iteration's Chebyshev step runs in finish.
                if (settings.chebyshev_rho > 0.0F && it + 1 < iterations) {
                    dispatch(pass, chebyshev_, vgroups, 0, slot);
                }
            }
            dispatch(pass, finish_, vgroups, 0, sub + 1 == substeps ? record_slot() : plain_slot());
            dispatch(pass, latch_, groups(pairs_), 0, plain_slot());
        }
        pass.End();
        encoder.CopyBufferToBuffer(flags_, 0, speed_readback_, 0, 4);
        const wgpu::CommandBuffer commands = encoder.Finish();
        queue_.Submit(1, &commands);
        std::uint32_t speed_bits = 0;
        map_read(speed_readback_, 4, &speed_bits);
        max_speed_ = std::bit_cast<float>(speed_bits);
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
        const std::size_t bytes = 2 * std::size_t{n_} * sizeof(Vec4); // x's h and l
        const wgpu::CommandEncoder encoder = device_.CreateCommandEncoder();
        encoder.CopyBufferToBuffer(state_, 0, positions_readback_, 0, bytes);
        const wgpu::CommandBuffer commands = encoder.Finish();
        queue_.Submit(1, &commands);
        std::vector<Vec4> x(2 * std::size_t{n_});
        map_read(positions_readback_, bytes, x.data());
        const Vec3d& o = mesh_.origin;
        for (std::size_t i = 0; i < n_; ++i) {
            const Vec4& h = x[i];
            const Vec4& l = x[n_ + i];
            out[i] = {static_cast<float>(o.x + h[0] + l[0]), static_cast<float>(o.y + h[1] + l[1]),
                      static_cast<float>(o.z + h[2] + l[2])};
        }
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
    }

    [[nodiscard]] SolverStats stats() const override {
        SolverStats s;
        s.vertices = n_;
        s.colours = colours_;
        s.threads = 0;
        s.last_step_ms = last_step_ms_;
        s.max_speed_m_s = static_cast<float>(max_speed_);
        s.simulated_s = simulated_;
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

    void create_pipelines() {
        std::array<wgpu::BindGroupLayoutEntry, 9> entries{};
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
        for (const std::uint32_t b : {3U, 7U, 8U}) {
            entries[b].buffer.type = wgpu::BufferBindingType::Storage;
        }
        for (const std::uint32_t b : {4U, 5U, 6U}) {
            entries[b].buffer.type = wgpu::BufferBindingType::ReadOnlyStorage;
        }
        wgpu::BindGroupLayoutDescriptor layout_descriptor;
        layout_descriptor.entryCount = entries.size();
        layout_descriptor.entries = entries.data();
        layout_ = device_.CreateBindGroupLayout(&layout_descriptor);
        wgpu::PipelineLayoutDescriptor pipeline_layout_descriptor;
        pipeline_layout_descriptor.bindGroupLayoutCount = 1;
        pipeline_layout_descriptor.bindGroupLayouts = &layout_;
        const wgpu::PipelineLayout pipeline_layout =
            device_.CreatePipelineLayout(&pipeline_layout_descriptor);

        const std::string_view code = detail::vbd_wgsl();
        wgpu::ShaderSourceWGSL source;
        source.code = {code.data(), code.size()};
        wgpu::ShaderModuleDescriptor module_descriptor;
        module_descriptor.nextInChain = &source;
        module_descriptor.label = "fuail vbd.wgsl";
        const wgpu::ShaderModule module = device_.CreateShaderModule(&module_descriptor);
        const auto pipeline = [&](const char* entry) {
            wgpu::ComputePipelineDescriptor descriptor;
            descriptor.label = entry;
            descriptor.layout = pipeline_layout;
            descriptor.compute.module = module;
            descriptor.compute.entryPoint = entry;
            return device_.CreateComputePipeline(&descriptor);
        };
        predict_ = pipeline("predict");
        start_energy_ = pipeline("start_energy");
        start_choose_ = pipeline("start_choose");
        rigid_gather_ = pipeline("rigid_gather");
        rigid_solve_ = pipeline("rigid_solve");
        rigid_energy_ = pipeline("rigid_energy");
        rigid_apply_ = pipeline("rigid_apply");
        rigid_move_ = pipeline("rigid_move");
        colour_ = pipeline("colour_solve");
        chebyshev_ = pipeline("chebyshev");
        finish_ = pipeline("finish");
        latch_ = pipeline("latch");
    }

    // Planes and spheres in the garment-local frame (in double, then float), and the grid.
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
        colliders_buffer_ = make_buffer(std::max<std::size_t>(c.size(), 1) * sizeof(Vec4),
                                        wgpu::BufferUsage::Storage, "fuail colliders", c.data());
        globals_.colliders[0] = u32(colliders_.planes.size());
        globals_.colliders[1] = u32(colliders_.spheres.size());
        globals_.colliders[2] = grid_cpu_ ? 1U : 0U;
        if (grid_cpu_) {
            const DistanceGrid& g = *grid_cpu_;
            globals_.grid_o = {static_cast<float>(g.origin.x - o.x),
                               static_cast<float>(g.origin.y - o.y),
                               static_cast<float>(g.origin.z - o.z), static_cast<float>(g.spacing)};
            globals_.grid_n = {g.size[0], g.size[1], g.size[2], 0};
            grid_ = make_buffer(g.distance.size() * 4, wgpu::BufferUsage::Storage, "fuail grid",
                                g.distance.data());
        } else {
            grid_ = make_buffer(4, wgpu::BufferUsage::Storage, "fuail grid");
        }
    }

    void write_globals() {
        globals_.sew = {constraints_.sewing_stiffness, constraints_.closed_stiffness, 0.0F, 0.0F};
        globals_.counts = {n_, pairs_, u32(topo_cpu_.bodies.size()), packed_.chunks};
        globals_.tb0 = packed_.tb0;
        globals_.tb1 = packed_.tb1;
        globals_.tb2 = packed_.tb2;
        globals_.tb3 = packed_.tb3;
        globals_.work = {packed_.chunks * partials_per_chunk, 1, 1 + changes_capacity, 0};
        queue_.WriteBuffer(globals_buffer_, 0, &globals_, sizeof(Globals));
    }

    // Loop slots: one per colour, then one per iteration, then plain_slot() and record_slot().
    [[nodiscard]] std::uint32_t plain_slot() const { return u32(loop_iterations_) + 1; }
    [[nodiscard]] std::uint32_t record_slot() const { return u32(loop_iterations_); }

    void write_loop(int iterations, float rho) {
        if (iterations == loop_iterations_ && rho == loop_rho_ && loop_) {
            return;
        }
        const std::size_t slots = std::size_t{colours_} + static_cast<std::size_t>(iterations) + 2;
        std::vector<std::uint8_t> bytes(slots * slot_bytes, 0);
        const auto put = [&bytes](std::size_t slot, std::array<std::uint32_t, 4> v) {
            std::memcpy(bytes.data() + slot * slot_bytes, v.data(), sizeof v);
        };
        for (std::uint32_t c = 0; c < colours_; ++c) {
            put(c, {topo_cpu_.colour_offset[c],
                    topo_cpu_.colour_offset[c + 1] - topo_cpu_.colour_offset[c], 0, 0});
        }
        // Omega in double, as the CPU solver computes it.
        double omega = 1.0;
        for (int it = 0; it < iterations; ++it) {
            omega = chebyshev_omega(it + 1, rho, omega);
            put(colours_ + static_cast<std::size_t>(it),
                {static_cast<std::uint32_t>(it), bits(static_cast<float>(omega)),
                 rho > 0.0F ? 1U : 0U, 0});
        }
        // finish's two slots: the last iteration's Chebyshev step, and whether this is the frame's
        // last substep (record the fastest speed) or not (predict the next substep).
        std::array<std::uint32_t, 4> last{0, 0, 0, 0};
        if (iterations > 0) {
            std::memcpy(last.data(),
                        bytes.data() +
                            (colours_ + static_cast<std::size_t>(iterations) - 1) * slot_bytes,
                        sizeof last);
        }
        last[3] = 1;
        put(colours_ + static_cast<std::size_t>(iterations), last);
        last[3] = 0;
        put(colours_ + static_cast<std::size_t>(iterations) + 1, last);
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
        const std::array<std::pair<const wgpu::Buffer*, std::uint64_t>, 9> buffers{{
            {&globals_buffer_, sizeof(Globals)},
            {&loop_, 16},
            {&loop_, 16},
            {&state_, state_.GetSize()},
            {&topo_, topo_.GetSize()},
            {&colliders_buffer_, colliders_buffer_.GetSize()},
            {&grid_, grid_.GetSize()},
            {&work_, work_.GetSize()},
            {&flags_, flags_.GetSize()},
        }};
        std::array<wgpu::BindGroupEntry, 9> entries{};
        for (std::uint32_t b = 0; b < entries.size(); ++b) {
            entries[b].binding = b;
            entries[b].buffer = *buffers[b].first;
            entries[b].size = buffers[b].second;
        }
        wgpu::BindGroupDescriptor descriptor;
        descriptor.layout = layout_;
        descriptor.entryCount = entries.size();
        descriptor.entries = entries.data();
        bind_group_ = device_.CreateBindGroup(&descriptor);
    }

    void dispatch(const wgpu::ComputePassEncoder& pass, const wgpu::ComputePipeline& pipeline,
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
            static_cast<std::uint32_t>((colours_ + iteration_slot) * slot_bytes)};
        pass.SetPipeline(pipeline);
        pass.SetBindGroup(0, bind_group_, offsets.size(), offsets.data());
        pass.DispatchWorkgroups(workgroups);
    }

    wgpu::Device device_;
    wgpu::Queue queue_;
    wgpu::Instance instance_;
    wgpu::Limits limits_{};
    wgpu::BindGroupLayout layout_;
    wgpu::ComputePipeline predict_, start_energy_, start_choose_, rigid_gather_, rigid_solve_,
        rigid_energy_, rigid_apply_, rigid_move_, colour_, chebyshev_, finish_, latch_;
    wgpu::Buffer globals_buffer_, loop_, state_, topo_, colliders_buffer_, grid_, work_, flags_;
    wgpu::Buffer positions_readback_, speed_readback_;
    wgpu::BindGroup bind_group_;

    SimMesh mesh_;
    ElementParams params_;
    ConstraintSet constraints_;
    ColliderSet colliders_;
    std::shared_ptr<const BodyMesh> grid_mesh_; // the body grid_cpu_ was built from
    std::shared_ptr<const DistanceGrid> grid_cpu_;
    detail::Topology topo_cpu_;
    Packed packed_;
    Globals globals_{};
    std::uint32_t n_ = 0;
    std::uint32_t pairs_ = 0;
    std::uint32_t colours_ = 0;
    int loop_iterations_ = -1;
    float loop_rho_ = 0.0F;
    double simulated_ = 0.0;
    double last_step_ms_ = 0.0;
    double max_speed_ = 0.0;
};

} // namespace

std::unique_ptr<ISolver> make_gpu_solver(const wgpu::Device& device) {
    return std::make_unique<GpuSolver>(device);
}

SolverSelection select_solver(pattern::SolverChoice choice, const wgpu::Device& device,
                              const Model& model, const CpuSolverOptions& cpu) {
    SolverSelection out;
    if (choice == pattern::SolverChoice::automatic) {
        if (!device) {
            out.notice = {"sim.solver.no_gpu", {}};
        } else {
            try {
                std::unique_ptr<ISolver> gpu = make_gpu_solver(device);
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
