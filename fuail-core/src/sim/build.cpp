// From the project and its mesh to solver input (ADR 0004, ADR 0005): placement, SI conversion
// (D10), the property sampler (D6) and the constraints (FR-SEW-05, FR-SEW-09, FR-SIM-06).
#include <fuail/core/fabric.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/sim.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <variant>

namespace fuail::sim {
namespace {

using pattern::Vec2;

constexpr double mm = 1e-3;                      // m per mm
constexpr double un_m = 1e-6;                    // N·m per µN·m
constexpr double g_m2 = 1e-3;                    // kg/m² per g/m²
constexpr double rayleigh_time_s = 0.01;         // Rayleigh coefficient at damping 1
constexpr double limit_stiffness_factor = 100.0; // strain limit, times the stiffer yarn
constexpr double beta_floor = 1.0 / 20.0;        // of the smaller of Bw and Bf
constexpr double point_tolerance_mm = 0.01;      // how far outside a piece a pin may sit

Message error_message(std::string key, const Uuid& piece) {
    return Message{std::move(key), {{"piece", piece.to_string()}}};
}

struct Frame {
    Vec2 warp{1.0, 0.0};
    Vec2 weft{0.0, 1.0};
};

Frame grain_frame(const std::optional<pattern::Grainline>& grainline) {
    Frame f;
    if (grainline) {
        const Vec2 d = grainline->end - grainline->start;
        const double n = std::sqrt(dot(d, d));
        if (n > 0.0) {
            f.warp = (1.0 / n) * d;
            f.weft = {-f.warp.y, f.warp.x};
        }
    }
    return f;
}

// Pattern point (mm) to world (m) through the placement (ADR 0005), about the piece's centre.
Vec3d place(const pattern::Placement& placement, Vec2 centre, Vec2 q) {
    const pattern::Point3 p = pattern::place_point(placement, centre, q);
    return {p.x * mm, p.y * mm, p.z * mm};
}

// beta(psi) of the header comment, in N·m, for an edge (du, dv) in the grain frame.
double hinge_beta(const fabric::Parameters& f, double du, double dv) {
    const double bw = f.bending_warp_un_m;
    const double bf = f.bending_weft_un_m;
    const double bb = f.bending_bias_un_m.value_or(0.5 * (bw + bf));
    const double len2 = du * du + dv * dv;
    const double cos2a = (du * du - dv * dv) / len2; // the edge's own angle a from the warp
    const double cos2psi = -cos2a;                   // psi = a + 90 degrees
    const double cos4psi = 2.0 * cos2a * cos2a - 1.0;
    const double b4 = 0.25 * (bw + bf - 2.0 * bb);
    const double beta = (3.0 * bw + bf) / 12.0 + ((bw - bf) / 6.0 + b4) * cos2psi +
                        ((bf - bw) / 12.0 + b4) * cos4psi;
    return std::max(beta, beta_floor * std::min(bw, bf)) * un_m;
}

struct PieceData {
    const mesh::PieceMesh* mesh = nullptr;
    const fabric::Parameters* fabric = nullptr;
    bool frozen = false; // FR-SIM-06
    Frame frame{};
    std::uint32_t vertex_offset = 0;
    std::uint32_t triangle_offset = 0;
};

// Rest-frame coordinates (m) of a piece vertex: along the warp, along the weft.
std::array<double, 2> grain_coords(const PieceData& p, std::uint32_t v) {
    const Vec2 q = p.mesh->positions[v];
    return {dot(q, p.frame.warp) * mm, dot(q, p.frame.weft) * mm};
}

double triangle_area(const PieceData& p, const std::array<std::uint32_t, 3>& t) {
    const auto a = grain_coords(p, t[0]);
    const auto b = grain_coords(p, t[1]);
    const auto c = grain_coords(p, t[2]);
    return 0.5 * std::abs((b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]));
}

TriangleParams sample_triangle(const PieceData& p, const std::array<std::uint32_t, 3>& t) {
    const auto x0 = grain_coords(p, t[0]);
    const auto x1 = grain_coords(p, t[1]);
    const auto x2 = grain_coords(p, t[2]);
    const double d00 = x1[0] - x0[0];
    const double d10 = x1[1] - x0[1];
    const double d01 = x2[0] - x0[0];
    const double d11 = x2[1] - x0[1];
    const double det = d00 * d11 - d01 * d10;
    const fabric::Parameters& f = *p.fabric;
    TriangleParams out;
    out.rest = {static_cast<float>(d11 / det), static_cast<float>(-d01 / det),
                static_cast<float>(-d10 / det), static_cast<float>(d00 / det)};
    out.area = static_cast<float>(0.5 * std::abs(det));
    out.stretch_warp = static_cast<float>(f.stretch_warp_n_m);
    out.stretch_weft = static_cast<float>(f.stretch_weft_n_m);
    out.shear = static_cast<float>(f.shear_n_m);
    out.compression = static_cast<float>(f.compression_ratio);
    out.strain_limit = static_cast<float>(1.0 + f.strain_limit_percent / 100.0);
    out.limit_stiffness = static_cast<float>(limit_stiffness_factor *
                                             std::max(f.stretch_warp_n_m, f.stretch_weft_n_m));
    out.damping = static_cast<float>(f.damping * rayleigh_time_s);
    out.drag = static_cast<float>(f.air_drag);
    return out;
}

// The triangles on each side of every edge of one piece, keyed by its vertex pair (local).
struct EdgeSide {
    std::uint32_t triangle = 0; // local
    std::uint32_t opposite = 0; // local vertex
};
using EdgeMap = std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<EdgeSide>>;

EdgeMap edge_map(const mesh::PieceMesh& m) {
    EdgeMap edges;
    for (std::uint32_t t = 0; t < m.triangles.size(); ++t) {
        for (std::size_t e = 0; e < 3; ++e) {
            const std::uint32_t a = m.triangles[t][e];
            const std::uint32_t b = m.triangles[t][(e + 1) % 3];
            edges[std::minmax(a, b)].push_back({t, m.triangles[t][(e + 2) % 3]});
        }
    }
    return edges;
}

HingeParams hinge_params(const fabric::Parameters& f, double stiffness) {
    HingeParams h;
    h.stiffness = static_cast<float>(stiffness);
    h.stiffening = static_cast<float>(f.bend_stiffening);
    h.damping = static_cast<float>(f.damping * rayleigh_time_s);
    return h;
}

// The triangle of a piece holding a pattern point, with barycentric weights.
std::optional<BaryPoint> bind(const PieceData& p, Vec2 point) {
    const mesh::PieceMesh& m = *p.mesh;
    double best = -std::numeric_limits<double>::infinity();
    std::uint32_t best_t = 0;
    std::array<double, 3> best_w{};
    for (std::uint32_t t = 0; t < m.triangles.size(); ++t) {
        const Vec2 a = m.positions[m.triangles[t][0]];
        const Vec2 b = m.positions[m.triangles[t][1]];
        const Vec2 c = m.positions[m.triangles[t][2]];
        const double det = cross(b - a, c - a);
        if (det == 0.0) {
            continue;
        }
        const double w1 = cross(point - a, c - a) / det;
        const double w2 = cross(b - a, point - a) / det;
        const std::array<double, 3> w{1.0 - w1 - w2, w1, w2};
        const double least = std::min({w[0], w[1], w[2]});
        if (least > best) {
            best = least;
            best_t = t;
            best_w = w;
        }
    }
    if (best == -std::numeric_limits<double>::infinity()) {
        return std::nullopt;
    }
    if (best < 0.0) { // outside: accept only rounding-sized misses, clamped onto the triangle
        const auto& tri = m.triangles[best_t];
        double nearest = std::numeric_limits<double>::infinity();
        for (std::size_t e = 0; e < 3; ++e) {
            const Vec2 a = m.positions[tri[e]];
            const Vec2 d = m.positions[tri[(e + 1) % 3]] - a;
            const double s = std::clamp(dot(point - a, d) / dot(d, d), 0.0, 1.0);
            const Vec2 r = point - (a + s * d);
            nearest = std::min(nearest, std::sqrt(dot(r, r)));
        }
        if (nearest > point_tolerance_mm) {
            return std::nullopt;
        }
        double sum = 0.0;
        for (double& w : best_w) {
            w = std::max(w, 0.0);
            sum += w;
        }
        for (double& w : best_w) {
            w /= sum;
        }
    }
    BaryPoint out;
    out.triangle = p.triangle_offset + best_t;
    out.weights = {static_cast<float>(best_w[0]), static_cast<float>(best_w[1]),
                   static_cast<float>(best_w[2])};
    return out;
}

} // namespace

std::optional<Model> build_simulation(const pattern::Project& project,
                                      const mesh::ProjectMesh& mesh, Message& error) {
    // The mesh must be this project's: one piece mesh per piece, in project order.
    for (std::size_t i = 0; i < std::max(project.pieces.size(), mesh.pieces.size()); ++i) {
        if (i >= project.pieces.size() || i >= mesh.pieces.size() ||
            mesh.pieces[i].piece != project.pieces[i].id) {
            const Uuid& piece =
                i < mesh.pieces.size() ? mesh.pieces[i].piece : project.pieces[i].id;
            error = error_message("sim.error.unknown_piece", piece);
            return std::nullopt;
        }
    }
    const pattern::Scene& scene = project.scene;
    std::map<Uuid, const pattern::Placement*> placements;
    for (const pattern::Placement& placement : scene.placements) {
        placements[placement.piece] = &placement;
        if (placement.wrap_radius_mm && !(*placement.wrap_radius_mm > 0.0)) {
            error = error_message("sim.error.wrap_radius", placement.piece);
            return std::nullopt;
        }
    }
    const std::set<Uuid> frozen(scene.frozen.begin(), scene.frozen.end());
    const pattern::Placement unplaced{}; // flat at the origin (ADR 0005)

    Model sim;
    SimMesh& out = sim.mesh;
    std::vector<PieceData> pieces;
    std::map<Uuid, std::size_t> piece_index;
    std::vector<Vec3d> world;
    for (std::size_t i = 0; i < mesh.pieces.size(); ++i) {
        const mesh::PieceMesh& m = mesh.pieces[i];
        const pattern::Piece& piece = project.pieces[i];
        PieceData p;
        p.mesh = &m;
        p.fabric = &fabric::default_fabric().parameters;
        if (const auto assigned = project.assignments.find(piece.id);
            assigned != project.assignments.end()) {
            const auto f = std::find_if(project.fabrics.begin(), project.fabrics.end(),
                                        [&](const pattern::ProjectFabric& candidate) {
                                            return candidate.id == assigned->second;
                                        });
            if (f == project.fabrics.end()) {
                error = error_message("sim.error.unknown_fabric", piece.id);
                return std::nullopt;
            }
            p.fabric = &f->fabric.parameters;
        }
        p.frozen = frozen.contains(piece.id);
        p.frame = grain_frame(piece.grainline);
        p.vertex_offset = static_cast<std::uint32_t>(world.size());
        p.triangle_offset = static_cast<std::uint32_t>(out.triangles.size());
        piece_index[m.piece] = pieces.size();
        out.pieces.push_back(m.piece);
        out.piece_vertex_offset.push_back(p.vertex_offset);
        out.piece_triangle_offset.push_back(p.triangle_offset);
        const auto placed = placements.find(piece.id);
        const pattern::Placement& placement =
            placed == placements.end() ? unplaced : *placed->second;
        const Vec2 centre = pattern::outline_centre(piece);
        for (const Vec2 q : m.positions) {
            world.push_back(place(placement, centre, q));
            out.pattern_mm.push_back(q);
        }
        for (const auto& t : m.triangles) {
            out.triangles.push_back(
                {p.vertex_offset + t[0], p.vertex_offset + t[1], p.vertex_offset + t[2]});
        }
        pieces.push_back(p);
    }
    out.piece_vertex_offset.push_back(static_cast<std::uint32_t>(world.size()));
    out.piece_triangle_offset.push_back(static_cast<std::uint32_t>(out.triangles.size()));

    // The garment-local frame: origin at the centre of the starting bounding box (ADR 0004).
    if (!world.empty()) {
        Vec3d lo = world.front();
        Vec3d hi = world.front();
        for (const Vec3d& w : world) {
            lo = {std::min(lo.x, w.x), std::min(lo.y, w.y), std::min(lo.z, w.z)};
            hi = {std::max(hi.x, w.x), std::max(hi.y, w.y), std::max(hi.z, w.z)};
        }
        out.origin = {0.5 * (lo.x + hi.x), 0.5 * (lo.y + hi.y), 0.5 * (lo.z + hi.z)};
    }
    for (const Vec3d& w : world) {
        out.positions.push_back({static_cast<float>(w.x - out.origin.x),
                                 static_cast<float>(w.y - out.origin.y),
                                 static_cast<float>(w.z - out.origin.z)});
    }

    // Triangles, lumped masses, thickness and friction.
    ElementParams& params = sim.params;
    params.vertices.assign(world.size(), VertexParams{});
    ConstraintSet& constraints = sim.constraints;
    constraints.frozen.assign(world.size(), 0);
    for (const PieceData& p : pieces) {
        const fabric::Parameters& f = *p.fabric;
        for (const auto& t : p.mesh->triangles) {
            const TriangleParams tp = sample_triangle(p, t);
            params.triangles.push_back(tp);
            for (const std::uint32_t v : t) {
                params.vertices[p.vertex_offset + v].mass +=
                    static_cast<float>(f.density_g_m2 * g_m2 * tp.area / 3.0);
            }
        }
        for (std::uint32_t v = 0; v < p.mesh->positions.size(); ++v) {
            params.vertices[p.vertex_offset + v].thickness =
                static_cast<float>(f.thickness_mm * mm);
            params.vertices[p.vertex_offset + v].friction = static_cast<float>(f.friction_body);
            params.vertices[p.vertex_offset + v].friction_cloth =
                static_cast<float>(f.friction_cloth);
            constraints.frozen[p.vertex_offset + v] = p.frozen ? 1 : 0;
        }
    }

    // Hinges inside each piece.
    std::vector<EdgeMap> edges;
    for (const PieceData& p : pieces) {
        edges.push_back(edge_map(*p.mesh));
        for (const auto& [key, sides] : edges.back()) {
            if (sides.size() != 2) {
                continue;
            }
            const auto x0 = grain_coords(p, key.first);
            const auto x1 = grain_coords(p, key.second);
            const double du = x1[0] - x0[0];
            const double dv = x1[1] - x0[1];
            const double area = triangle_area(p, p.mesh->triangles[sides[0].triangle]) +
                                triangle_area(p, p.mesh->triangles[sides[1].triangle]);
            const double k = 3.0 * (du * du + dv * dv) / area * hinge_beta(*p.fabric, du, dv);
            Hinge h;
            h.v = {p.vertex_offset + sides[0].opposite, p.vertex_offset + sides[1].opposite,
                   p.vertex_offset + key.first, p.vertex_offset + key.second};
            out.hinges.push_back(h);
            params.hinges.push_back(hinge_params(*p.fabric, k));
        }
    }

    // Seams and darts: one sewing pair per mesher vertex pair, and hinges across the welded ones.
    const auto global = [&](const mesh::VertexRef& r) {
        return pieces[piece_index.at(r.piece)].vertex_offset + r.vertex;
    };
    const auto add_sewn = [&](const mesh::SewnPairs& sewn, bool welded) {
        std::vector<std::uint32_t> pair_index; // per mesher pair: its sewing pair, or none
        for (const mesh::VertexPair& vp : sewn.pairs) {
            const std::uint32_t a = global(vp.a);
            const std::uint32_t b = global(vp.b);
            if (a == b) { // a dart's apex, sewn to itself
                pair_index.push_back(no_index);
                continue;
            }
            pair_index.push_back(static_cast<std::uint32_t>(constraints.sewing.size()));
            constraints.sewing.push_back({a, b, welded});
        }
        if (!welded) {
            return;
        }
        for (std::size_t i = 0; i + 1 < sewn.pairs.size(); ++i) {
            const mesh::VertexPair& p0 = sewn.pairs[i];
            const mesh::VertexPair& p1 = sewn.pairs[i + 1];
            if (p0.a.piece != p1.a.piece || p0.b.piece != p1.b.piece) {
                continue;
            }
            const std::size_t ia = piece_index.at(p0.a.piece);
            const std::size_t ib = piece_index.at(p0.b.piece);
            const auto side_a = edges[ia].find(std::minmax(p0.a.vertex, p1.a.vertex));
            const auto side_b = edges[ib].find(std::minmax(p0.b.vertex, p1.b.vertex));
            if (side_a == edges[ia].end() || side_b == edges[ib].end() ||
                side_a->second.size() != 1 || side_b->second.size() != 1) {
                continue;
            }
            const PieceData& pa = pieces[ia];
            const PieceData& pb = pieces[ib];
            const auto ea0 = grain_coords(pa, p0.a.vertex);
            const auto ea1 = grain_coords(pa, p1.a.vertex);
            const auto eb0 = grain_coords(pb, p0.b.vertex);
            const auto eb1 = grain_coords(pb, p1.b.vertex);
            const double dua = ea1[0] - ea0[0];
            const double dva = ea1[1] - ea0[1];
            const double area_a = triangle_area(pa, pa.mesh->triangles[side_a->second[0].triangle]);
            const double area_b = triangle_area(pb, pb.mesh->triangles[side_b->second[0].triangle]);
            const double beta_a = hinge_beta(*pa.fabric, dua, dva);
            const double beta_b = hinge_beta(*pb.fabric, eb1[0] - eb0[0], eb1[1] - eb0[1]);
            // A frozen side cannot bend, so only the free side's cloth counts.
            double beta = 0.5 * (beta_a + beta_b);
            double area = area_a + area_b;
            if (pa.frozen != pb.frozen) {
                beta = pa.frozen ? beta_b : beta_a;
                area = pa.frozen ? area_b : area_a;
            }
            Hinge h;
            h.v = {pa.vertex_offset + side_a->second[0].opposite,
                   pb.vertex_offset + side_b->second[0].opposite, pa.vertex_offset + p0.a.vertex,
                   pa.vertex_offset + p1.a.vertex};
            h.seam_pairs = {pair_index[i], pair_index[i + 1]};
            out.hinges.push_back(h);
            const fabric::Parameters& f = pa.frozen ? *pb.fabric : *pa.fabric;
            params.hinges.push_back(hinge_params(f, 3.0 * (dua * dua + dva * dva) / area * beta));
        }
    };
    std::set<Uuid> welded;
    for (const pattern::Seam& seam : project.seams) {
        if (seam.welded) {
            welded.insert(seam.id);
        }
    }
    for (const mesh::SewnPairs& seam : mesh.seams) {
        add_sewn(seam, welded.contains(seam.id));
    }
    for (const mesh::SewnPairs& dart : mesh.darts) {
        add_sewn(dart, true);
    }

    // Pins and tacks, bound to the triangles holding their points (D8).
    const auto bind_point = [&](const pattern::ClothPoint& c) -> std::optional<BaryPoint> {
        const auto found = piece_index.find(c.piece);
        if (found == piece_index.end()) {
            error = error_message("sim.error.unknown_piece", c.piece);
            return std::nullopt;
        }
        auto bound = bind(pieces[found->second], c.point_mm);
        if (!bound) {
            error = error_message("sim.error.point_outside_piece", c.piece);
        }
        return bound;
    };
    for (const pattern::Pin& pin : project.pins) {
        const auto at = bind_point(pin.at);
        if (!at) {
            return std::nullopt;
        }
        Vec3d target;
        if (pin.world_mm) {
            target = {pin.world_mm->x * mm, pin.world_mm->y * mm, pin.world_mm->z * mm};
        } else {
            const auto& t = out.triangles[at->triangle];
            for (std::size_t i = 0; i < 3; ++i) {
                const double w = at->weights[i];
                target = {target.x + w * world[t[i]].x, target.y + w * world[t[i]].y,
                          target.z + w * world[t[i]].z};
            }
        }
        constraints.pins.push_back({*at, target});
    }
    for (const pattern::Tack& tack : project.tacks) {
        const auto a = bind_point(tack.a);
        if (!a) {
            return std::nullopt;
        }
        // A body point is in the body's own frame, the world frame of the static rest-pose body.
        if (const auto* body = std::get_if<pattern::BodyPoint>(&tack.b)) {
            const pattern::Point3& p = body->body_mm;
            constraints.pins.push_back({*a, {p.x * mm, p.y * mm, p.z * mm}});
            continue;
        }
        const auto b = bind_point(std::get<pattern::ClothPoint>(tack.b));
        if (!b) {
            return std::nullopt;
        }
        constraints.tacks.push_back({*a, *b});
    }
    return sim;
}

} // namespace fuail::sim
