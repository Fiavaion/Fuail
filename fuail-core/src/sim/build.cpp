// From the project and its mesh to solver input (ADR 0004, ADR 0005): placement, SI conversion
// (D10), the property sampler (D6) and the constraints (FR-SEW-05, FR-SEW-09, FR-SIM-06).
#include "body.hpp"
#include "elements.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/measure.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/sewing.hpp>
#include <fuail/core/sim.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <numbers>
#include <set>
#include <span>
#include <string>
#include <tuple>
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
// With an arrangement point's frame (FR-AVA-06, ADR 0007) the placed point is an offset in that
// frame: origin + [x y z] * offset.
Vec3d place(const pattern::Placement& placement, const avatar::ArrangementFrame* frame, Vec2 centre,
            Vec2 q) {
    const pattern::Point3 p = pattern::place_point(placement, centre, q);
    const Vec3d local{p.x * mm, p.y * mm, p.z * mm};
    if (frame == nullptr) {
        return local;
    }
    const auto axis = [](const avatar::Vec3& v, double s) {
        return Vec3d{s * v.x, s * v.y, s * v.z};
    };
    const Vec3d o = axis(frame->origin, 1.0);
    const Vec3d x = axis(frame->x, local.x);
    const Vec3d y = axis(frame->y, local.y);
    const Vec3d z = axis(frame->z, local.z);
    return {o.x + x.x + y.x + z.x, o.y + x.y + y.y + z.y, o.z + x.z + y.z + z.z};
}

// The arrangement point frames of the placements that name one (FR-AVA-06), on the scene's
// built-in body as shaped and posed (validate() allows arrangement points on no other body).
// Nullopt, with "sim.error.body_builtin", if the body cannot be read, shaped or posed there.
std::optional<std::map<Uuid, avatar::ArrangementFrame>>
arrangement_frames(const pattern::Scene& scene, Message& error) {
    std::map<Uuid, avatar::ArrangementFrame> frames;
    std::optional<avatar::BodyModel> model;
    std::optional<avatar::Shape> shape;
    std::optional<std::vector<avatar::Mat3>> pose;
    for (const pattern::Placement& placement : scene.placements) {
        if (!placement.arrangement) {
            continue;
        }
        if (!model) {
            std::string reason;
            model = avatar::BodyModel::builtin(reason);
            if (model) {
                shape = model->shape(detail::builtin_values(*model, scene.body));
                pose = detail::pose_rotations(*model, scene.body.pose);
            }
        }
        const std::optional<avatar::ArrangementFrame> frame =
            model && shape && pose
                ? avatar::arrangement_frame(*model, *shape, *placement.arrangement, *pose)
                : std::nullopt;
        if (!frame) {
            error = Message{"sim.error.body_builtin", {}};
            return std::nullopt;
        }
        frames[placement.piece] = *frame;
    }
    return frames;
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

// The fabric of each triangle of a piece: its base values, times its painted maps, times its
// interfacing, plus what the interfacing adds (FR-PNT-01, FR-PNT-05, ADR 0009). A piece with
// neither keeps its base values bit for bit.
class PieceCloth {
public:
    PieceCloth(const pattern::Project& project, const pattern::Piece& piece, const PieceData& data)
        : base_(*data.fabric) {
        const mesh::PieceMesh& m = *data.mesh;
        const fabric::PieceSampler cloth(project, piece);
        const auto at_vertex = [&](pattern::Channel channel, std::uint32_t v) {
            return cloth.painted(channel, m.positions[v]);
        };
        for (std::uint32_t v = 0; v < m.positions.size(); ++v) {
            thickness_mm_.push_back(base_.thickness_mm * at_vertex(pattern::Channel::thickness, v));
            friction_.push_back(at_vertex(pattern::Channel::friction, v));
            pin_weight_.push_back(at_vertex(pattern::Channel::pin_weight, v));
        }
        if (cloth.plain()) {
            return;
        }
        std::vector<double> added_mm(m.positions.size(), 0.0);
        for (const auto& t : m.triangles) {
            const Vec2 a = m.positions[t[0]];
            const Vec2 b = m.positions[t[1]];
            const Vec2 c = m.positions[t[2]];
            const Vec2 centroid = (1.0 / 3.0) * (a + b + c);
            // The geometric mean over the centroid and the edge midpoints.
            const auto painted = [&](pattern::Channel channel) {
                const fabric::MapSampler* map = cloth.map(channel);
                if (map == nullptr) {
                    return 1.0;
                }
                return fabric::multiplier_of(
                    0.25 * (map->exponent(centroid) + map->exponent(0.5 * (a + b)) +
                            map->exponent(0.5 * (b + c)) + map->exponent(0.5 * (c + a))));
            };
            fabric::Parameters f = base_;
            f.stretch_warp_n_m *= painted(pattern::Channel::stretch_warp);
            f.stretch_weft_n_m *= painted(pattern::Channel::stretch_weft);
            f.shear_n_m *= painted(pattern::Channel::shear);
            f.density_g_m2 *= painted(pattern::Channel::density);
            f.damping *= painted(pattern::Channel::damping);
            double warp = painted(pattern::Channel::bending_warp);
            double weft = painted(pattern::Channel::bending_weft);
            double added = 0.0;
            for (const fabric::PieceSampler::Layer& layer : cloth.layers()) {
                if (!layer.covers(centroid)) {
                    continue;
                }
                const pattern::InterfacingValues& i = *layer.values;
                f.stretch_warp_n_m *= i.stretch_warp;
                f.stretch_weft_n_m *= i.stretch_weft;
                f.shear_n_m *= i.shear;
                f.density_g_m2 += i.added_g_m2;
                warp *= i.bending_warp;
                weft *= i.bending_weft;
                added += i.added_mm;
            }
            f.bending_warp_un_m *= warp;
            f.bending_weft_un_m *= weft;
            if (f.bending_bias_un_m) {
                f.bending_bias_un_m = *f.bending_bias_un_m * std::sqrt(warp * weft);
            }
            for (const std::uint32_t v : t) {
                added_mm[v] = std::max(added_mm[v], added);
            }
            triangles_.push_back(f);
            shrink_.push_back(painted(pattern::Channel::shrink));
        }
        for (std::size_t v = 0; v < added_mm.size(); ++v) {
            thickness_mm_[v] += added_mm[v];
        }
    }

    [[nodiscard]] const fabric::Parameters& triangle(std::uint32_t t) const {
        return triangles_.empty() ? base_ : triangles_[t];
    }
    [[nodiscard]] double shrink(std::uint32_t t) const {
        return shrink_.empty() ? 1.0 : shrink_[t];
    }
    [[nodiscard]] double thickness_mm(std::uint32_t v) const { return thickness_mm_[v]; }
    [[nodiscard]] double friction(std::uint32_t v) const { return friction_[v]; } // a multiplier
    [[nodiscard]] double pin_weight(std::uint32_t v) const { return pin_weight_[v]; }

private:
    const fabric::Parameters& base_;
    std::vector<fabric::Parameters> triangles_; // empty: base_ throughout
    std::vector<double> shrink_;                // likewise 1
    std::vector<double> thickness_mm_;          // per vertex, as are the rest
    std::vector<double> friction_;
    std::vector<double> pin_weight_;
};

// What bends at the edge between two triangles of one piece: the mean of their bending and damping.
fabric::Parameters between(const fabric::Parameters& a, const fabric::Parameters& b) {
    fabric::Parameters f = a;
    f.bending_warp_un_m = 0.5 * (a.bending_warp_un_m + b.bending_warp_un_m);
    f.bending_weft_un_m = 0.5 * (a.bending_weft_un_m + b.bending_weft_un_m);
    if (a.bending_bias_un_m && b.bending_bias_un_m) {
        f.bending_bias_un_m = 0.5 * (*a.bending_bias_un_m + *b.bending_bias_un_m);
    }
    f.damping = 0.5 * (a.damping + b.damping);
    return f;
}

// Painted pin weight m above 1 holds the cloth with (m - 1) times this, N/m per m² of cloth.
constexpr double pin_weight_stiffness = 500.0;

TriangleParams sample_triangle(const PieceData& p, const fabric::Parameters& f,
                               const std::array<std::uint32_t, 3>& t) {
    const auto x0 = grain_coords(p, t[0]);
    const auto x1 = grain_coords(p, t[1]);
    const auto x2 = grain_coords(p, t[2]);
    const double d00 = x1[0] - x0[0];
    const double d10 = x1[1] - x0[1];
    const double d01 = x2[0] - x0[0];
    const double d11 = x2[1] - x0[1];
    const double det = d00 * d11 - d01 * d10;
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

// One edge of a piece's mesh: its vertex pair (local, the lower first), the triangle on each side,
// and the hinge along it.
struct Edge {
    struct Side {
        std::uint32_t triangle = 0; // local
        std::uint32_t opposite = 0; // local vertex
    };
    std::pair<std::uint32_t, std::uint32_t> key;
    std::array<Side, 2> sides{};
    std::uint32_t count = 0; // of triangles; the first two are in `sides`
    std::uint32_t hinge = no_index;
};

// Every edge of one piece, sorted by its key. A flat table: a brush stroke rebuilds it for the
// whole garment, within a frame (NFR-PERF-05).
class EdgeTable {
public:
    explicit EdgeTable(const mesh::PieceMesh& m) {
        std::vector<std::pair<std::pair<std::uint32_t, std::uint32_t>, Edge::Side>> found;
        found.reserve(3 * m.triangles.size());
        for (std::uint32_t t = 0; t < m.triangles.size(); ++t) {
            for (std::size_t e = 0; e < 3; ++e) {
                const std::uint32_t a = m.triangles[t][e];
                const std::uint32_t b = m.triangles[t][(e + 1) % 3];
                found.push_back({std::minmax(a, b), {t, m.triangles[t][(e + 2) % 3]}});
            }
        }
        std::sort(found.begin(), found.end(), [](const auto& x, const auto& y) {
            return std::tie(x.first, x.second.triangle) < std::tie(y.first, y.second.triangle);
        });
        edges_.reserve(found.size() / 2 + 1);
        for (const auto& [key, side] : found) {
            if (edges_.empty() || edges_.back().key != key) {
                edges_.push_back({.key = key});
            }
            Edge& edge = edges_.back();
            if (edge.count < edge.sides.size()) {
                edge.sides[edge.count] = side;
            }
            ++edge.count;
        }
    }

    [[nodiscard]] std::vector<Edge>& all() { return edges_; }
    // The edge between two vertices; nullptr where there is none.
    [[nodiscard]] const Edge* find(std::uint32_t a, std::uint32_t b) const {
        const std::pair<std::uint32_t, std::uint32_t> key = std::minmax(a, b);
        const auto it =
            std::lower_bound(edges_.begin(), edges_.end(), key,
                             [](const Edge& edge, const auto& k) { return edge.key < k; });
        return it == edges_.end() || it->key != key ? nullptr : &*it;
    }

private:
    std::vector<Edge> edges_;
};

HingeParams hinge_params(const fabric::Parameters& f, double stiffness) {
    HingeParams h;
    h.stiffness = static_cast<float>(stiffness);
    h.stiffening = static_cast<float>(f.bend_stiffening);
    h.damping = static_cast<float>(f.damping * rayleigh_time_s);
    return h;
}

// The sign of a hinge's angle (elements.hpp) when the cloth folds towards its wrong side: the
// pattern's -z side, the right side facing +z as the pattern is drawn (ADR 0005). Wing p0 stays in
// the pattern plane and wing p1 turns about the edge p2 -> p3; pattern space, mm. A fold angle
// above 0 turns the cloth towards its wrong side, as a pressed hem or a collar's fall does
// (FR-SEW-07).
double wrong_side_sign(Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3) {
    using P = detail::V3<double>;
    const Vec2 e = p3 - p2;
    const Vec2 foot = p2 + (dot(p1 - p2, e) / dot(e, e)) * e;
    const Vec2 d = p1 - foot;
    const double r = std::sqrt(dot(d, d));
    constexpr double tilt = 0.1; // radians
    const P turned{foot.x + std::cos(tilt) * d.x, foot.y + std::cos(tilt) * d.y,
                   -std::sin(tilt) * r};
    const double angle = detail::hinge_angle<double>(
        {P{p0.x, p0.y, 0.0}, turned, P{p2.x, p2.y, 0.0}, P{p3.x, p3.y, 0.0}}, nullptr);
    return angle > 0.0 ? 1.0 : -1.0;
}

// p mirrored in the line through a and b.
Vec2 mirror(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 e = b - a;
    const Vec2 foot = a + (dot(p - a, e) / dot(e, e)) * e;
    return 2.0 * foot - p;
}

// Sets a hinge's rest angle and strengthens it for a fold (FR-SEW-06, FR-SEW-07).
void apply_fold(HingeParams& h, double sign, const std::optional<double>& angle_deg,
                const std::optional<double>& strength) {
    if (angle_deg) {
        h.rest_angle = static_cast<float>(sign * *angle_deg * std::numbers::pi / 180.0);
    }
    if (strength) {
        h.stiffness = static_cast<float>(h.stiffness * *strength);
    }
}

// Of two multipliers, the one that changes the stiffness more (by factor, up or down).
double stronger(double a, double b) {
    return std::abs(std::log(b)) > std::abs(std::log(a)) ? b : a;
}

// The vertices of a piece's mesh along a run, in the track's order (FR-SEW-08): the outline,
// hole or path vertices whose place lies within the stretches the run covers. Empty when the run
// is not on the piece (validate() refuses such a run).
std::vector<std::uint32_t> run_vertices(const pattern::Piece& piece, const mesh::PieceMesh& m,
                                        const pattern::SeamRun& run) {
    std::vector<std::uint32_t> out;
    const std::optional<pattern::TrackSegment> at = pattern::find_segment(piece, run.from.edge);
    const auto spans = pattern::covered_spans(piece, run);
    if (!at || !spans) {
        return out;
    }
    const std::span<const pattern::Node> nodes = at->track.nodes;
    std::map<Uuid, std::size_t> segment_of;
    for (std::size_t k = 0; k < nodes.size(); ++k) {
        segment_of[nodes[k].id] = k;
    }
    constexpr double eps = 1e-9; // of a segment's fraction
    const auto covers = [&](const pattern::SegmentSpan& s, std::size_t k, double fraction) {
        return (k == s.segment && fraction >= s.from - eps && fraction <= s.to + eps) ||
               (s.to >= 1.0 - eps && fraction <= eps && k == (s.segment + 1) % nodes.size());
    };
    for (const pattern::SegmentSpan& s : *spans) {
        std::vector<std::pair<double, std::uint32_t>> found; // (place along the span, vertex)
        // Node UUIDs are unique within a piece, so the edge names the track: outline, hole or
        // internal path.
        for (const auto* list : {&m.boundary, &m.lines}) {
            for (const mesh::TrackVertex& tv : *list) {
                const auto k = segment_of.find(tv.edge);
                if (k == segment_of.end() || !covers(s, k->second, tv.fraction)) {
                    continue;
                }
                found.emplace_back(k->second == s.segment ? tv.fraction : 1.0 + tv.fraction,
                                   tv.vertex);
            }
        }
        std::sort(found.begin(), found.end());
        for (const auto& [place, v] : found) {
            if (out.empty() || out.back() != v) {
                out.push_back(v);
            }
        }
    }
    return out;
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
    const auto frames = arrangement_frames(scene, error);
    if (!frames) {
        return std::nullopt;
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
        pattern::Placement placement = placed == placements.end() ? unplaced : *placed->second;
        out.layers.push_back(static_cast<std::uint8_t>(placement.layer)); // 0 to max_layer
        const auto arranged = frames->find(piece.id);
        const avatar::ArrangementFrame* frame =
            arranged == frames->end() ? nullptr : &arranged->second;
        if (frame != nullptr && !placement.wrap_radius_mm) {
            placement.wrap_radius_mm = frame->wrap_radius / mm; // the point's own wrap radius
        }
        const Vec2 centre = pattern::outline_centre(piece);
        for (const Vec2 q : m.positions) {
            world.push_back(place(placement, frame, centre, q));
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
    std::vector<PieceCloth> cloth;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const PieceData& p = pieces[i];
        const fabric::Parameters& f = *p.fabric;
        const PieceCloth& c = cloth.emplace_back(project, project.pieces[i], p);
        std::vector<double> held(p.mesh->positions.size(), 0.0); // m² of cloth at each vertex
        for (std::uint32_t k = 0; k < p.mesh->triangles.size(); ++k) {
            const auto& t = p.mesh->triangles[k];
            TriangleParams tp = sample_triangle(p, c.triangle(k), t);
            for (const std::uint32_t v : t) {
                params.vertices[p.vertex_offset + v].mass +=
                    static_cast<float>(c.triangle(k).density_g_m2 * g_m2 * tp.area / 3.0);
                held[v] += tp.area / 3.0;
            }
            if (const double shrink = c.shrink(k); shrink != 1.0) {
                for (float& r : tp.rest) {
                    r = static_cast<float>(r / shrink);
                }
                tp.area = static_cast<float>(tp.area * shrink * shrink);
            }
            params.triangles.push_back(tp);
        }
        for (std::uint32_t v = 0; v < p.mesh->positions.size(); ++v) {
            params.vertices[p.vertex_offset + v].thickness =
                static_cast<float>(c.thickness_mm(v) * mm);
            params.vertices[p.vertex_offset + v].friction =
                static_cast<float>(f.friction_body * c.friction(v));
            params.vertices[p.vertex_offset + v].friction_cloth =
                static_cast<float>(f.friction_cloth * c.friction(v));
            if (const double m = c.pin_weight(v); m > 1.0) {
                constraints.anchors.push_back(
                    {p.vertex_offset + v,
                     static_cast<float>((m - 1.0) * pin_weight_stiffness * held[v]),
                     world[p.vertex_offset + v]});
            }
            constraints.frozen[p.vertex_offset + v] = p.frozen ? 1 : 0;
        }
    }

    // Hinges inside each piece.
    std::vector<EdgeTable> edges;
    for (const PieceData& p : pieces) {
        for (Edge& edge : edges.emplace_back(*p.mesh).all()) {
            if (edge.count != 2) {
                continue;
            }
            const auto& key = edge.key;
            const auto& sides = edge.sides;
            const auto x0 = grain_coords(p, key.first);
            const auto x1 = grain_coords(p, key.second);
            const double du = x1[0] - x0[0];
            const double dv = x1[1] - x0[1];
            const double area = triangle_area(p, p.mesh->triangles[sides[0].triangle]) +
                                triangle_area(p, p.mesh->triangles[sides[1].triangle]);
            const PieceCloth& c = cloth[edges.size() - 1];
            const fabric::Parameters f =
                between(c.triangle(sides[0].triangle), c.triangle(sides[1].triangle));
            const double k = 3.0 * (du * du + dv * dv) / area * hinge_beta(f, du, dv);
            Hinge h;
            h.v = {p.vertex_offset + sides[0].opposite, p.vertex_offset + sides[1].opposite,
                   p.vertex_offset + key.first, p.vertex_offset + key.second};
            edge.hinge = static_cast<std::uint32_t>(out.hinges.size());
            out.hinges.push_back(h);
            params.hinges.push_back(hinge_params(f, k));
        }
    }

    // Seams and darts: one sewing pair per mesher vertex pair, and hinges across the welded ones.
    const auto global = [&](const mesh::VertexRef& r) {
        return pieces[piece_index.at(r.piece)].vertex_offset + r.vertex;
    };
    // `seam` is null for a dart.
    std::uint32_t seam_number = 0;
    const auto add_sewn = [&](const mesh::SewnPairs& sewn, bool welded, const pattern::Seam* seam) {
        const std::uint32_t number = seam_number++;
        std::vector<std::uint32_t> pair_index; // per mesher pair: its sewing pair, or none
        for (const mesh::VertexPair& vp : sewn.pairs) {
            const std::uint32_t a = global(vp.a);
            const std::uint32_t b = global(vp.b);
            if (a == b) { // a dart's apex, sewn to itself
                pair_index.push_back(no_index);
                continue;
            }
            pair_index.push_back(static_cast<std::uint32_t>(constraints.sewing.size()));
            constraints.sewing.push_back({a, b, welded, number});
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
            const Edge* side_a = edges[ia].find(p0.a.vertex, p1.a.vertex);
            const Edge* side_b = edges[ib].find(p0.b.vertex, p1.b.vertex);
            if (side_a == nullptr || side_b == nullptr || side_a->count != 1 ||
                side_b->count != 1) {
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
            const double area_a = triangle_area(pa, pa.mesh->triangles[side_a->sides[0].triangle]);
            const double area_b = triangle_area(pb, pb.mesh->triangles[side_b->sides[0].triangle]);
            const fabric::Parameters& fa = cloth[ia].triangle(side_a->sides[0].triangle);
            const fabric::Parameters& fb = cloth[ib].triangle(side_b->sides[0].triangle);
            const double beta_a = hinge_beta(fa, dua, dva);
            const double beta_b = hinge_beta(fb, eb1[0] - eb0[0], eb1[1] - eb0[1]);
            // A frozen side cannot bend, so only the free side's cloth counts.
            double beta = 0.5 * (beta_a + beta_b);
            double area = area_a + area_b;
            if (pa.frozen != pb.frozen) {
                beta = pa.frozen ? beta_b : beta_a;
                area = pa.frozen ? area_b : area_a;
            }
            Hinge h;
            h.v = {pa.vertex_offset + side_a->sides[0].opposite,
                   pb.vertex_offset + side_b->sides[0].opposite, pa.vertex_offset + p0.a.vertex,
                   pa.vertex_offset + p1.a.vertex};
            h.seam_pairs = {pair_index[i], pair_index[i + 1]};
            out.hinges.push_back(h);
            const fabric::Parameters& f = pa.frozen ? fb : fa;
            params.hinges.push_back(hinge_params(f, 3.0 * (dua * dua + dva * dva) / area * beta));
            if (seam != nullptr) {
                // Across the seam, flat is piece b continuing piece a's plane.
                const std::vector<Vec2>& at = pa.mesh->positions;
                const Vec2 e0 = at[p0.a.vertex];
                const Vec2 e1 = at[p1.a.vertex];
                const Vec2 wing = at[side_a->sides[0].opposite];
                apply_fold(params.hinges.back(),
                           wrong_side_sign(wing, mirror(wing, e0, e1), e0, e1),
                           seam->fold_angle_deg, seam->fold_strength);
            }
        }
    };
    std::map<Uuid, const pattern::Seam*> seams;
    for (const pattern::Seam& seam : project.seams) {
        seams[seam.id] = &seam;
    }
    const pattern::Seam plain{}; // for a mesh seam the project lacks: loose, no properties
    const auto seam_of = [&](const Uuid& id) -> const pattern::Seam& {
        const auto found = seams.find(id);
        return found == seams.end() ? plain : *found->second;
    };
    for (const mesh::SewnPairs& sewn : mesh.seams) {
        const pattern::Seam& seam = seam_of(sewn.id);
        add_sewn(sewn, seam.welded, &seam);
    }
    for (const mesh::SewnPairs& dart : mesh.darts) {
        add_sewn(dart, true, nullptr);
    }

    // Seam stiffness (FR-SEW-06): each vertex on a seam line takes its seam's multiplier, and the
    // triangles and hinges that touch the line take the strongest of their vertices'.
    std::vector<double> multiplier(world.size(), 1.0);
    for (const mesh::SewnPairs& sewn : mesh.seams) {
        const double m = seam_of(sewn.id).stiffness;
        for (const mesh::VertexPair& vp : sewn.pairs) {
            for (const std::uint32_t v : {global(vp.a), global(vp.b)}) {
                multiplier[v] = stronger(multiplier[v], m);
            }
        }
    }
    for (std::size_t t = 0; t < out.triangles.size(); ++t) {
        double m = 1.0;
        for (const std::uint32_t v : out.triangles[t]) {
            m = stronger(m, multiplier[v]);
        }
        if (m != 1.0) {
            TriangleParams& tp = params.triangles[t];
            const auto scale = static_cast<float>(m);
            tp.stretch_warp *= scale;
            tp.stretch_weft *= scale;
            tp.shear *= scale;
            tp.limit_stiffness *= scale;
        }
    }
    for (std::size_t h = 0; h < out.hinges.size(); ++h) {
        double m = 1.0;
        for (const std::uint32_t v : out.hinges[h].v) {
            m = stronger(m, multiplier[v]);
        }
        params.hinges[h].stiffness = static_cast<float>(params.hinges[h].stiffness * m);
    }

    // Fold lines (FR-SEW-07): the hinges along each fold path, between its consecutive vertices.
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const PieceData& p = pieces[i];
        const std::vector<Vec2>& at = p.mesh->positions;
        for (const pattern::Path& path : project.pieces[i].internals) {
            if (path.kind != pattern::PathKind::fold ||
                (!path.fold_angle_deg && !path.fold_strength)) {
                continue;
            }
            std::set<Uuid> nodes;
            for (const pattern::Node& n : path.nodes) {
                nodes.insert(n.id);
            }
            std::vector<std::uint32_t> along;
            for (const mesh::TrackVertex& tv : p.mesh->lines) {
                if (nodes.contains(tv.edge) && (along.empty() || along.back() != tv.vertex)) {
                    along.push_back(tv.vertex);
                }
            }
            for (std::size_t k = 0; k + 1 < along.size(); ++k) {
                const Edge* found = edges[i].find(along[k], along[k + 1]);
                if (found == nullptr || found->hinge == no_index) {
                    continue; // on the outline: no cloth beyond it to fold
                }
                const Hinge& h = out.hinges[found->hinge];
                const auto local = [&](std::size_t j) { return at[h.v[j] - p.vertex_offset]; };
                apply_fold(params.hinges[found->hinge],
                           wrong_side_sign(local(0), local(1), local(2), local(3)),
                           path.fold_angle_deg, path.fold_strength);
            }
        }
    }

    // Elastic (FR-SEW-08): a link between each two consecutive vertices along its run, its rest
    // length that share of their pattern distance, and its stiffness such that the whole elastic
    // pulls with strength_n at 100% stretch.
    for (const pattern::Elastic& elastic : project.elastics) {
        const auto found = piece_index.find(elastic.run.piece);
        if (found == piece_index.end()) {
            error = error_message("sim.error.unknown_piece", elastic.run.piece);
            return std::nullopt;
        }
        const PieceData& p = pieces[found->second];
        const std::vector<std::uint32_t> along =
            run_vertices(project.pieces[found->second], *p.mesh, elastic.run);
        for (std::size_t k = 0; k + 1 < along.size(); ++k) {
            const Vec2 d = p.mesh->positions[along[k + 1]] - p.mesh->positions[along[k]];
            const double rest = elastic.ratio * std::sqrt(dot(d, d)) * mm;
            if (rest > 0.0) {
                constraints.elastics.push_back(
                    {p.vertex_offset + along[k], p.vertex_offset + along[k + 1],
                     static_cast<float>(rest), static_cast<float>(elastic.strength_n / rest)});
            }
        }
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
