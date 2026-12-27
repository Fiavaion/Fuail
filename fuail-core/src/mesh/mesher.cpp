#include <fuail/core/geometry.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/sewing.hpp>

#include <CDT.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <exception>
#include <limits>
#include <map>
#include <new>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace fuail::mesh {

namespace {

using pattern::Vec2;

// Fractions of the particle distance h.
constexpr double lattice_clearance = 0.5; // lattice points keep this far from constraints
constexpr double boundary_snap = 0.3;     // internal samples this close to the outline lie on it
constexpr double anchor_merge = 0.2;      // points on an edge closer than this merge
constexpr double interior_merge = 0.1;    // interior samples closer than this merge
constexpr double min_thin_spacing = 0.1;  // thin parts are divided no finer than this
// Seam vertices and run ends this close along a track are one place, mm.
constexpr double same_place_mm = 1e-6;
constexpr int smoothing_passes = 4;

// An outline or hole node where the direction turns by more than this is a corner, and stays a
// mesh vertex; gentler nodes are points along a curve. 30 degrees: polyline curves from DXF
// exports and traced photos turn a few degrees per node (a 136-node circle: 2.6), while a cut
// corner turns far more (a right angle: 90). A dropped node of turn under 30 degrees halfway
// between two boundary samples moves the boundary by at most (h / 2) sin 15 degrees, about
// 0.13 h: the same order as the chord error a curve already has at that spacing.
constexpr double feature_turn_degrees = 30.0;

// A whole project may not need more mesh vertices than this: a bound for huge or malformed input.
constexpr std::size_t max_vertices = 2'000'000;

// CDT keeps its three super-triangle vertices first until the triangulation is finalised.
constexpr std::uint32_t super_vertices = 3;

double norm(Vec2 v) {
    return std::hypot(v.x, v.y);
}

double distance_to_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    const double t = len2 > 0.0 ? std::clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
    return norm(p - (a + t * ab));
}

double signed_area(Vec2 a, Vec2 b, Vec2 c) {
    return 0.5 * cross(b - a, c - a);
}

// Smallest interior angle of a triangle, radians; 0 for a degenerate one.
double min_angle(Vec2 a, Vec2 b, Vec2 c) {
    const auto angle = [](Vec2 at, Vec2 p, Vec2 q) {
        return std::atan2(std::abs(cross(p - at, q - at)), dot(p - at, q - at));
    };
    return std::min({angle(a, b, c), angle(b, c, a), angle(c, a, b)});
}

// Even-odd point-in-polygon over a set of closed polylines (outline and holes together).
bool inside(Vec2 p, std::span<const std::vector<Vec2>> loops) {
    bool in = false;
    for (const auto& loop : loops) {
        for (std::size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) {
            const Vec2 a = loop[j];
            const Vec2 b = loop[i];
            if ((a.y > p.y) != (b.y > p.y) && p.x < a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y)) {
                in = !in;
            }
        }
    }
    return in;
}

Message piece_message(std::string key, const pattern::Piece& piece) {
    return {std::move(key), {{"piece", piece.name.empty() ? piece.id.to_string() : piece.name}}};
}

// Constraint segments bucketed on a square grid, for "is this point clear of every constraint".
class SegmentGrid {
public:
    SegmentGrid(Vec2 min, Vec2 max, double cell) : min_(min), cell_(cell) {
        nx_ = static_cast<std::size_t>(std::floor((max.x - min.x) / cell)) + 1;
        ny_ = static_cast<std::size_t>(std::floor((max.y - min.y) / cell)) + 1;
        cells_.resize(nx_ * ny_);
    }

    void add(Vec2 a, Vec2 b, double reach) {
        const std::size_t id = segments_.size();
        segments_.emplace_back(a, b);
        const auto [x0, y0] = cell_of({std::min(a.x, b.x) - reach, std::min(a.y, b.y) - reach});
        const auto [x1, y1] = cell_of({std::max(a.x, b.x) + reach, std::max(a.y, b.y) + reach});
        for (std::size_t y = y0; y <= y1; ++y) {
            for (std::size_t x = x0; x <= x1; ++x) {
                cells_[y * nx_ + x].push_back(static_cast<std::uint32_t>(id));
            }
        }
    }

    // True when no segment added with reach >= clearance comes within clearance of p.
    [[nodiscard]] bool clear(Vec2 p, double clearance) const {
        const auto [x, y] = cell_of(p);
        for (const std::uint32_t id : cells_[y * nx_ + x]) {
            const auto& [a, b] = segments_[id];
            if (distance_to_segment(p, a, b) < clearance) {
                return false;
            }
        }
        return true;
    }

private:
    [[nodiscard]] std::pair<std::size_t, std::size_t> cell_of(Vec2 p) const {
        const auto clamp_index = [](double v, std::size_t n) {
            return static_cast<std::size_t>(std::clamp(v, 0.0, static_cast<double>(n - 1)));
        };
        return {clamp_index(std::floor((p.x - min_.x) / cell_), nx_),
                clamp_index(std::floor((p.y - min_.y) / cell_), ny_)};
    }

    Vec2 min_;
    double cell_;
    std::size_t nx_ = 0;
    std::size_t ny_ = 0;
    std::vector<std::vector<std::uint32_t>> cells_;
    std::vector<std::pair<Vec2, Vec2>> segments_;
};

// The point at an arc-length fraction of a segment. Straight segments interpolate directly, so
// samples on an axis-aligned edge stay exactly on it.
Vec2 point_at_fraction(const pattern::Cubic& c, pattern::SegmentKind kind, double fraction) {
    if (fraction == 0.0) {
        return c.p0;
    }
    if (fraction == 1.0) {
        return c.p3;
    }
    return kind == pattern::SegmentKind::line
               ? c.p0 + fraction * (c.p3 - c.p0)
               : pattern::point_at(c, pattern::parameter_at_fraction(c, fraction));
}

// Splits `total` segments over stretches in proportion to their lengths (largest remainder, at
// least one each). `total` is at least the number of stretches.
std::vector<std::uint32_t> share_out(std::span<const double> lengths, std::uint32_t total) {
    const std::size_t count = lengths.size();
    double sum = 0.0;
    for (const double l : lengths) {
        sum += l;
    }
    const auto ideal = [&](std::size_t s) {
        return sum > 0.0 ? total * lengths[s] / sum
                         : static_cast<double>(total) / static_cast<double>(count);
    };
    std::vector<std::uint32_t> share(count);
    std::uint32_t assigned = 0;
    for (std::size_t s = 0; s < count; ++s) {
        share[s] = std::max(1U, static_cast<std::uint32_t>(std::floor(ideal(s))));
        assigned += share[s];
    }
    while (assigned != total) {
        std::size_t pick = 0;
        double best = 0.0;
        for (std::size_t s = 0; s < count; ++s) {
            // Growing: the stretch most under its ideal; shrinking: the most over it.
            const double score = assigned < total ? ideal(s) / share[s] : share[s] / ideal(s);
            if ((assigned > total && share[s] == 1) || score <= best) {
                continue;
            }
            best = score;
            pick = s;
        }
        if (assigned < total) {
            ++share[pick];
            ++assigned;
        } else {
            --share[pick];
            --assigned;
        }
    }
    return share;
}

// Which seam vertex a fixed place is: vertex `index` of stretch `stretch` of side `side` of seam
// `seam` (project seams first, then darts). The primary tag of a vertex is the one its pair names.
struct Tag {
    std::uint32_t seam = 0;
    std::uint32_t side = 0;
    std::uint32_t stretch = 0;
    std::uint32_t index = 0;
    bool primary = false;
};

// A place on an outline, hole or internal path where a seam or dart puts a vertex: its arc
// position along the track, the segment and fraction it lies on, and the seam vertices it is.
struct Fixed {
    double arc = 0.0;
    std::uint32_t segment = 0;
    double fraction = 0.0;
    std::vector<Tag> tags;
};

// True when p and q are neighbouring vertices of one stretch of one seam side, so nothing may be
// sampled between them.
bool consecutive(const Fixed* p, const Fixed* q) {
    if (p == nullptr || q == nullptr) {
        return false;
    }
    for (const Tag& t : p->tags) {
        for (const Tag& u : q->tags) {
            if (t.seam == u.seam && t.side == u.side && t.stretch == u.stretch &&
                (t.index + 1 == u.index || u.index + 1 == t.index)) {
                return true;
            }
        }
    }
    return false;
}

// An outline, hole or internal path as the seam planner sees it: where each segment starts along
// it and how long it is. Loops are measured from their first feature node.
struct TrackGeometry {
    const std::vector<pattern::Node>* nodes = nullptr;
    bool closed = true;
    std::vector<double> offset;
    std::vector<double> length;
    double total = 0.0;
};

// A run of consecutive outline or hole edges from one feature node up to the next. A run is
// sampled as one curve at equal arc length, so the nodes inside it (dense polyline vertices from
// a DXF export or a traced photo) do not force vertices of their own.
struct Run {
    std::uint32_t first_edge = 0; // its feature node starts edge first_edge
    std::uint32_t edges = 0;      // number of edges in the run
    double length = 0.0;
    double spacing = 0.0;        // for its free vertices: h, or less where the piece is thin
    std::vector<double> anchors; // arc positions in (0, length) where internal lines meet it
    // Its vertices that internal lines may join: the start, fixed places, anchors, and the end.
    std::vector<double> stop_arcs;
    std::vector<std::uint32_t> stop_vertices;
};

// How one closed loop (the outline or a hole) is divided into runs.
struct LoopPlan {
    std::vector<double> edge_length;   // per edge
    std::vector<std::uint32_t> run_of; // per edge: the run holding it
    std::vector<double> offset;        // per edge: arc position of its start within its run
    std::vector<Run> runs;             // in loop order, starting at the first feature node
    std::vector<double> run_start;     // per run: arc position of its start along the loop
    double perimeter = 0.0;
};

// A point an internal line or point passes through: on an outline or hole run (at an arc
// position, 0 meaning the run's feature node), or in the interior.
struct Sample {
    Vec2 position;
    bool on_boundary = false;
    std::uint32_t loop = 0;
    std::uint32_t run = 0;
    double arc = 0.0;
};

// A vertex of an internal path: where it is on the path, what it lies on, and the seam vertices
// it is.
struct PathSample {
    Sample sample;
    std::uint32_t segment = 0;
    double fraction = 0.0;
    double arc = 0.0;
    std::vector<Tag> tags;
};

// The first non-zero of b - a, c - a, d - a: a segment's direction at a.
Vec2 leaving_direction(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    for (const Vec2 v : {b - a, c - a, d - a}) {
        if (v.x != 0.0 || v.y != 0.0) {
            return v;
        }
    }
    return {};
}

// Meshes one piece in two steps, with the seams placed in between: plan() divides the outline
// and holes into runs and samples the internal lines; the seam planner then adds the places
// where seams and darts put vertices (add_fixed); finish() samples, triangulates and smooths.
class PieceMesher {
public:
    PieceMesher(const pattern::Piece& piece, const MeshSettings& settings,
                const std::vector<pattern::Seam>& seams)
        : piece_(piece), h_(settings.particle_distance_mm), flatness_(settings.flatness_mm),
          seams_(seams) {}

    // CDT and allocation failures become string-table keys; their own text, which is English
    // and may name build paths, never reaches the user.
    bool plan(Message& error) {
        return guarded(error, [&] { return plan_unchecked(error); });
    }
    std::optional<PieceMesh> finish(Message& error) {
        if (!guarded(error, [&] { return finish_unchecked(error); })) {
            return std::nullopt;
        }
        return std::move(mesh_);
    }

    [[nodiscard]] const pattern::Piece& piece() const { return piece_; }

    // The track with this UUID (the piece's own for its outline), as an index: loops first.
    [[nodiscard]] std::optional<std::uint32_t> track_of(const Uuid& id) const {
        if (id == piece_.id) {
            return 0;
        }
        for (std::size_t i = 0; i < piece_.holes.size(); ++i) {
            if (piece_.holes[i].id == id) {
                return static_cast<std::uint32_t>(1 + i);
            }
        }
        for (std::size_t i = 0; i < piece_.internals.size(); ++i) {
            if (piece_.internals[i].id == id) {
                return static_cast<std::uint32_t>(loop_nodes_.size() + i);
            }
        }
        return std::nullopt;
    }
    [[nodiscard]] const TrackGeometry& track(std::uint32_t t) const { return tracks_[t]; }

    // Arc positions where a seam along track t must put a vertex of its own: on a loop the
    // feature nodes and where internal lines meet it, on an internal path its nodes.
    [[nodiscard]] std::vector<double> breaks(std::uint32_t t) const {
        std::vector<double> out;
        if (t < loop_plans_.size()) {
            const LoopPlan& plan = loop_plans_[t];
            for (std::size_t r = 0; r < plan.runs.size(); ++r) {
                out.push_back(plan.run_start[r]);
                for (const double a : plan.runs[r].anchors) {
                    out.push_back(plan.run_start[r] + a);
                }
            }
        } else {
            out = tracks_[t].offset;
        }
        return out;
    }

    // The finest spacing wanted along track t between arc positions `arc` and `arc + length`.
    [[nodiscard]] double spacing(std::uint32_t t, double arc, double length) const {
        if (t >= loop_plans_.size()) {
            return h_;
        }
        const LoopPlan& plan = loop_plans_[t];
        double finest = h_;
        for (std::size_t r = 0; r < plan.runs.size(); ++r) {
            const double start = plan.run_start[r];
            const double end = start + plan.runs[r].length;
            for (const double shift : {-plan.perimeter, 0.0, plan.perimeter}) {
                if (std::min(end, arc + length + shift) > std::max(start, arc + shift)) {
                    finest = std::min(finest, plan.runs[r].spacing);
                }
            }
        }
        return finest;
    }

    // The segment and fraction at an arc position of track t.
    [[nodiscard]] Fixed fixed_at(std::uint32_t t, double arc) const {
        const TrackGeometry& g = tracks_[t];
        if (g.closed) {
            arc = std::fmod(std::fmod(arc, g.total) + g.total, g.total);
        }
        for (std::size_t k = 0; k < g.length.size(); ++k) {
            if (g.length[k] > 0.0 && arc >= g.offset[k] && arc < g.offset[k] + g.length[k]) {
                return {arc, static_cast<std::uint32_t>(k), (arc - g.offset[k]) / g.length[k], {}};
            }
        }
        // The end of an open path (or a rounding step past the last segment).
        const auto last = static_cast<std::uint32_t>(g.length.size() - 1);
        return {g.offset[last] + g.length[last], last, 1.0, {}};
    }

    // Adds a place where a seam or dart puts a vertex on track t. Fractions of 1 move to the
    // start of the next segment, except at the end of an open path.
    void add_fixed(std::uint32_t t, Fixed f) {
        const TrackGeometry& g = tracks_[t];
        const std::size_t segments = g.length.size();
        if (f.fraction >= 1.0 && (g.closed || f.segment + 1 < segments)) {
            f.segment = static_cast<std::uint32_t>((f.segment + 1) % segments);
            f.fraction = 0.0;
            f.arc = g.offset[f.segment];
        }
        if (g.closed) {
            f.arc = std::fmod(std::fmod(f.arc, g.total) + g.total, g.total);
            if (f.arc >= g.total - same_place_mm) {
                f.arc = 0.0;
            }
        }
        fixed_points_[t].push_back(std::move(f));
    }

    // The seam vertices placed, with the mesh vertex each became.
    [[nodiscard]] const std::vector<std::pair<Tag, std::uint32_t>>& placed() const {
        return placed_;
    }

private:
    template <typename F>
    bool guarded(Message& error, F step) {
        try {
            return step();
        } catch (const CDT::DuplicateVertexError&) {
            error = piece_message("mesh.error.crossing", piece_);
        } catch (const CDT::IntersectingConstraintsError&) {
            error = piece_message("mesh.error.crossing", piece_);
        } catch (const std::bad_alloc&) {
            error = {"mesh.error.too_large", {{"max", std::to_string(max_vertices)}}};
        } catch (const std::exception&) {
            error = piece_message("mesh.error.failed", piece_);
        }
        return false;
    }

    bool plan_unchecked(Message& error) {
        mesh_.piece = piece_.id;
        loop_nodes_.push_back(&piece_.outline);
        for (const auto& hole : piece_.holes) {
            loop_nodes_.push_back(&hole.nodes);
        }
        for (std::size_t l = 0; l < loop_nodes_.size(); ++l) {
            true_loops_.push_back(pattern::flatten_loop(*loop_nodes_[l], flatness_));
            plan_runs(l);
        }
        refine_thin_runs();
        // Chords that cross are caught by the triangulation; a hole that crosses nothing must
        // still lie inside the outline and outside every other hole.
        for (std::size_t i = 1; i < loop_nodes_.size(); ++i) {
            const Vec2 p = loop_nodes_[i]->front().position;
            const bool in_outline = inside(p, {&true_loops_[0], 1});
            bool in_other = false;
            for (std::size_t k = 1; k < true_loops_.size(); ++k) {
                in_other = in_other || (k != i && inside(p, {&true_loops_[k], 1}));
            }
            if (!in_outline || in_other) {
                error = piece_message("mesh.error.hole_outside", piece_);
                error.args.emplace_back("id", piece_.holes[i - 1].id.to_string());
                return false;
            }
        }
        for (std::size_t l = 0; l < loop_nodes_.size(); ++l) {
            const LoopPlan& plan = loop_plans_[l];
            TrackGeometry& g = tracks_.emplace_back();
            g.nodes = loop_nodes_[l];
            g.length = plan.edge_length;
            for (std::size_t e = 0; e < plan.edge_length.size(); ++e) {
                g.offset.push_back(plan.run_start[plan.run_of[e]] + plan.offset[e]);
            }
            g.total = plan.perimeter;
        }
        for (const auto& path : piece_.internals) {
            TrackGeometry& g = tracks_.emplace_back();
            g.nodes = &path.nodes;
            g.closed = path.closed;
            const std::size_t count = path.closed ? path.nodes.size() : path.nodes.size() - 1;
            for (std::size_t i = 0; i < count; ++i) {
                g.offset.push_back(g.total);
                g.length.push_back(pattern::length(pattern::loop_segment(path.nodes, i)));
                g.total += g.length.back();
            }
        }
        fixed_points_.resize(tracks_.size());
        if (!sample_internals(error)) {
            return false;
        }
        // Anchors closer than the merge distance join.
        for (LoopPlan& plan : loop_plans_) {
            for (Run& run : plan.runs) {
                std::sort(run.anchors.begin(), run.anchors.end());
                std::vector<double> kept;
                for (const double a : run.anchors) {
                    if (kept.empty() || a - kept.back() >= anchor_merge * h_) {
                        kept.push_back(a);
                    }
                }
                run.anchors = std::move(kept);
            }
        }
        return true;
    }

    bool finish_unchecked(Message& error) {
        for (auto& list : fixed_points_) {
            std::sort(list.begin(), list.end(),
                      [](const Fixed& a, const Fixed& b) { return a.arc < b.arc; });
            std::vector<Fixed> merged;
            for (Fixed& f : list) {
                if (!merged.empty() && f.arc - merged.back().arc <= same_place_mm) {
                    merged.back().tags.insert(merged.back().tags.end(), f.tags.begin(),
                                              f.tags.end());
                } else {
                    merged.push_back(std::move(f));
                }
            }
            list = std::move(merged);
        }
        for (std::size_t l = 0; l < loop_nodes_.size(); ++l) {
            if (!add_loop(l, error)) {
                return false;
            }
        }
        boundary_count_ = static_cast<std::uint32_t>(positions_.size());
        if (!add_path_seams(error) || !add_internals(error)) {
            return false;
        }
        // Boundary and internal vertices are fixed; the lattice added next is free to move.
        fixed_.assign(positions_.size(), true);
        add_lattice();
        fixed_.resize(positions_.size(), false);
        if (!triangulate(error)) {
            return false;
        }
        smooth();
        if (!triangulate(error)) {
            return false;
        }
        mesh_.positions = std::move(positions_);
        return true;
    }

    // Marks the feature nodes of loop l and splits it into runs between them. Feature nodes:
    // a turn sharper than feature_turn, and on the outline the dart nodes, the ends of the fold
    // edge, and nodes where the seam allowance changes. A loop with none (a circle) is one run
    // from node 0.
    void plan_runs(std::size_t l) {
        const auto& nodes = *loop_nodes_[l];
        const std::size_t n = nodes.size();
        LoopPlan& plan = loop_plans_.emplace_back();
        std::vector<bool> feature(n, false);
        const auto mark = [&](const Uuid& id) {
            for (std::size_t i = 0; i < n; ++i) {
                feature[i] = feature[i] || nodes[i].id == id;
            }
        };
        const double threshold = std::cos(feature_turn_degrees * std::numbers::pi / 180.0);
        for (std::size_t i = 0; i < n; ++i) {
            const pattern::Cubic c = pattern::loop_segment(nodes, i);
            plan.edge_length.push_back(pattern::length(c));
            const pattern::Cubic before = pattern::loop_segment(nodes, (i + n - 1) % n);
            const Vec2 in = -1.0 * leaving_direction(before.p3, before.p2, before.p1, before.p0);
            const Vec2 out = leaving_direction(c.p0, c.p1, c.p2, c.p3);
            const double lengths = norm(in) * norm(out);
            if (lengths > 0.0 && dot(in, out) < threshold * lengths) {
                feature[i] = true;
            }
        }
        if (l == 0) {
            for (const auto& dart : piece_.darts) {
                mark(dart.leg_a);
                mark(dart.apex);
                mark(dart.leg_b);
            }
            if (piece_.fold_edge) {
                for (std::size_t i = 0; i < n; ++i) {
                    if (nodes[i].id == *piece_.fold_edge) {
                        feature[i] = true;
                        feature[(i + 1) % n] = true;
                    }
                }
            }
            for (std::size_t i = 0; i < n; ++i) {
                if (nodes[i].seam_allowance != nodes[(i + n - 1) % n].seam_allowance) {
                    feature[i] = true;
                }
            }
        }
        const auto first = static_cast<std::size_t>(
            std::find(feature.begin(), feature.end(), true) - feature.begin());
        const std::size_t start = first == n ? 0 : first;
        feature[start] = true;
        plan.run_of.assign(n, 0);
        plan.offset.assign(n, 0.0);
        for (std::size_t k = 0; k < n; ++k) {
            const std::size_t e = (start + k) % n;
            if (feature[e]) {
                Run run;
                run.first_edge = static_cast<std::uint32_t>(e);
                plan.run_start.push_back(plan.perimeter);
                plan.runs.push_back(run);
            }
            Run& run = plan.runs.back();
            plan.run_of[e] = static_cast<std::uint32_t>(plan.runs.size() - 1);
            plan.offset[e] = run.length;
            run.length += plan.edge_length[e];
            plan.perimeter += plan.edge_length[e];
            ++run.edges;
        }
        for (Run& run : plan.runs) {
            run.spacing = h_;
        }
    }

    // The point at arc position s along a run, and the edge and arc-length fraction it lies on.
    struct RunPoint {
        Vec2 position;
        std::uint32_t edge = 0;
        double fraction = 0.0;
    };
    [[nodiscard]] RunPoint point_on_run(std::size_t l, const Run& run, double s) const {
        const auto& nodes = *loop_nodes_[l];
        const LoopPlan& plan = loop_plans_[l];
        const std::size_t n = nodes.size();
        // The last edge of the run starting at or before s; zero-length edges are passed over.
        std::uint32_t edge = run.first_edge;
        for (std::uint32_t k = 1; k < run.edges; ++k) {
            const auto e = static_cast<std::uint32_t>((run.first_edge + k) % n);
            if (plan.offset[e] <= s && plan.edge_length[e] > 0.0) {
                edge = e;
            }
        }
        const double length = plan.edge_length[edge];
        const double fraction =
            length > 0.0 ? std::clamp((s - plan.offset[edge]) / length, 0.0, 1.0) : 0.0;
        const pattern::Cubic c = pattern::loop_segment(nodes, edge);
        return {point_at_fraction(c, nodes[edge].segment, fraction), edge, fraction};
    }

    // Where the piece is narrower than h (a strip, a hole near the edge), triangles spanning the
    // gap would be slivers. So a run that comes within w < h of another part of the boundary
    // along at least half its length is divided at spacing w instead (not below 0.1 h), and so
    // are the seams along it. "Another part" is anything more than 2 h away along the loop, so a
    // run's own curve and its neighbours round a corner do not count.
    void refine_thin_runs() {
        struct Chord {
            Vec2 a, b;
            std::size_t loop;
            double arc; // arc position of its midpoint along the loop
        };
        struct Probe {
            Vec2 position;
            double arc;
        };
        std::vector<Chord> chords;
        std::vector<std::vector<std::vector<Probe>>> probes(loop_nodes_.size());
        for (std::size_t l = 0; l < loop_nodes_.size(); ++l) {
            const LoopPlan& plan = loop_plans_[l];
            for (std::size_t r = 0; r < plan.runs.size(); ++r) {
                const Run& run = plan.runs[r];
                // The default samples, with the midpoints between them.
                auto& points = probes[l].emplace_back();
                const std::uint32_t n = 2 * default_segments(run.length, h_);
                for (std::uint32_t k = 0; k <= n; ++k) {
                    const double s = run.length * static_cast<double>(k) / n;
                    points.push_back({point_on_run(l, run, s).position, plan.run_start[r] + s});
                }
                for (std::size_t k = 0; k + 1 < points.size(); ++k) {
                    chords.push_back({points[k].position, points[k + 1].position, l,
                                      0.5 * (points[k].arc + points[k + 1].arc)});
                }
            }
        }
        const double reach = 2.0 * h_;
        for (std::size_t l = 0; l < loop_nodes_.size(); ++l) {
            LoopPlan& plan = loop_plans_[l];
            for (std::size_t r = 0; r < plan.runs.size(); ++r) {
                Run& run = plan.runs[r];
                std::size_t thin = 0;
                double width = 0.0;
                for (const Probe& p : probes[l][r]) {
                    double gap = h_;
                    for (const Chord& chord : chords) {
                        if (std::min(chord.a.x, chord.b.x) > p.position.x + gap ||
                            std::max(chord.a.x, chord.b.x) < p.position.x - gap ||
                            std::min(chord.a.y, chord.b.y) > p.position.y + gap ||
                            std::max(chord.a.y, chord.b.y) < p.position.y - gap) {
                            continue;
                        }
                        if (chord.loop == l) {
                            const double apart = std::abs(chord.arc - p.arc);
                            if (std::min(apart, plan.perimeter - apart) <= reach) {
                                continue;
                            }
                        }
                        gap = std::min(gap, distance_to_segment(p.position, chord.a, chord.b));
                    }
                    if (gap < h_) {
                        ++thin;
                        width = std::max(width, gap);
                    }
                }
                if (2 * thin >= probes[l][r].size()) {
                    run.spacing = std::max(width, min_thin_spacing * h_);
                }
            }
        }
    }

    // Where p lies: on the outline or a hole when within the snap distance of the true curve,
    // else inside the piece; nullopt when outside it or in a hole.
    [[nodiscard]] std::optional<Sample> classify(Vec2 p) const {
        const double tolerance = boundary_snap * h_;
        Sample best{p, false, 0, 0, 0.0};
        double best_distance = std::numeric_limits<double>::infinity();
        for (std::uint32_t l = 0; l < loop_nodes_.size(); ++l) {
            const auto& nodes = *loop_nodes_[l];
            const LoopPlan& plan = loop_plans_[l];
            for (std::uint32_t e = 0; e < nodes.size(); ++e) {
                const pattern::Cubic c = pattern::loop_segment(nodes, e);
                const double x0 = std::min({c.p0.x, c.p1.x, c.p2.x, c.p3.x}) - tolerance;
                const double x1 = std::max({c.p0.x, c.p1.x, c.p2.x, c.p3.x}) + tolerance;
                const double y0 = std::min({c.p0.y, c.p1.y, c.p2.y, c.p3.y}) - tolerance;
                const double y1 = std::max({c.p0.y, c.p1.y, c.p2.y, c.p3.y}) + tolerance;
                if (p.x < x0 || p.x > x1 || p.y < y0 || p.y > y1) {
                    continue;
                }
                const pattern::Nearest q = pattern::nearest_point(c, nodes[e].segment, p);
                if (q.distance < best_distance) {
                    best_distance = q.distance;
                    const double length = plan.edge_length[e];
                    const double along = nodes[e].segment == pattern::SegmentKind::line
                                             ? q.t * length
                                             : pattern::length_to(c, q.t);
                    best = {p, true, l, plan.run_of[e], plan.offset[e] + along};
                }
            }
        }
        if (best_distance <= tolerance) {
            // Points this close to a run's feature node join the node.
            const LoopPlan& plan = loop_plans_[best.loop];
            const double merge = anchor_merge * h_;
            if (best.arc < merge) {
                best.arc = 0.0;
            } else if (plan.runs[best.run].length - best.arc < merge) {
                best.run = (best.run + 1) % static_cast<std::uint32_t>(plan.runs.size());
                best.arc = 0.0;
            }
            return best;
        }
        if (!inside(p, true_loops_)) {
            return std::nullopt;
        }
        return Sample{p, false, 0, 0, 0.0};
    }

    // Samples every internal line and classifies each sample; samples on the outline become
    // anchors of the run they lie on. Each segment is sampled at the particle distance, except
    // stretches a seam sews, which get vertices only at their ends here and the seam's own
    // vertices later (add_path_seams).
    bool sample_internals(Message& error) {
        const auto outside = [&](const Uuid& id) {
            error = piece_message("mesh.error.outside_piece", piece_);
            error.args.emplace_back("id", id.to_string());
            return false;
        };
        const std::vector<std::vector<std::pair<double, double>>> sewn = sewn_path_stretches();
        for (std::size_t i = 0; i < piece_.internals.size(); ++i) {
            const auto& path = piece_.internals[i];
            const TrackGeometry& g = tracks_[loop_nodes_.size() + i];
            auto& samples = path_samples_.emplace_back();
            const auto add = [&](std::size_t k, double fraction) {
                const pattern::Cubic c = pattern::loop_segment(path.nodes, k);
                PathSample s;
                s.sample.position = point_at_fraction(c, path.nodes[k].segment, fraction);
                s.segment = static_cast<std::uint32_t>(k);
                s.fraction = fraction;
                s.arc = g.offset[k] + fraction * g.length[k];
                samples.push_back(std::move(s));
            };
            for (std::size_t k = 0; k < g.length.size(); ++k) {
                const double len = g.length[k];
                std::vector<double> cuts{0.0, 1.0};
                for (const auto& [a0, a1] : sewn[i]) {
                    for (const double a : {a0, a1}) {
                        const double f = len > 0.0 ? (a - g.offset[k]) / len : 0.0;
                        if (f > 0.0 && f < 1.0) {
                            cuts.push_back(f);
                        }
                    }
                }
                std::sort(cuts.begin(), cuts.end());
                cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
                for (std::size_t c = 0; c + 1 < cuts.size(); ++c) {
                    const double mid = g.offset[k] + 0.5 * (cuts[c] + cuts[c + 1]) * len;
                    const bool is_sewn =
                        std::any_of(sewn[i].begin(), sewn[i].end(), [mid](const auto& x) {
                            return x.first < mid && mid < x.second;
                        });
                    const std::uint32_t m =
                        is_sewn ? 1U : default_segments((cuts[c + 1] - cuts[c]) * len, h_);
                    for (std::uint32_t j = 0; j < m; ++j) {
                        add(k, cuts[c] + (cuts[c + 1] - cuts[c]) * static_cast<double>(j) / m);
                    }
                }
            }
            if (!path.closed) {
                add(g.length.size() - 1, 1.0);
            }
            for (PathSample& s : samples) {
                const auto at = classify(s.sample.position);
                if (!at) {
                    return outside(path.id);
                }
                s.sample = *at;
            }
        }
        for (const auto& point : piece_.points) {
            const auto s = classify(point.position);
            if (!s) {
                return outside(point.id);
            }
            point_samples_.push_back(*s);
        }
        for (const auto& samples : path_samples_) {
            for (const auto& s : samples) {
                add_anchor(s.sample);
            }
        }
        for (const auto& s : point_samples_) {
            add_anchor(s);
        }
        return true;
    }

    // Per internal path, the arc intervals seams sew on it.
    [[nodiscard]] std::vector<std::vector<std::pair<double, double>>> sewn_path_stretches() const {
        std::vector<std::vector<std::pair<double, double>>> out(piece_.internals.size());
        for (const pattern::Seam& seam : seams_) {
            for (const auto* side : {&seam.a, &seam.b}) {
                for (const pattern::SeamRun& run : *side) {
                    if (run.piece != piece_.id) {
                        continue;
                    }
                    const auto start = pattern::find_segment(piece_, run.from.edge);
                    const auto t = start ? track_of(start->track.id) : std::nullopt;
                    const auto spans = pattern::covered_spans(piece_, run);
                    if (!t || *t < loop_nodes_.size() || !spans) {
                        continue;
                    }
                    const TrackGeometry& g = tracks_[*t];
                    for (const pattern::SegmentSpan& span : *spans) {
                        out[*t - loop_nodes_.size()].emplace_back(
                            g.offset[span.segment] + span.from * g.length[span.segment],
                            g.offset[span.segment] + span.to * g.length[span.segment]);
                    }
                }
            }
        }
        return out;
    }

    void add_anchor(const Sample& s) {
        if (s.on_boundary && s.arc > 0.0) {
            loop_plans_[s.loop].runs[s.run].anchors.push_back(s.arc);
        }
    }

    // The fixed place at loop arc position a, if any.
    [[nodiscard]] const Fixed* fixed_at_arc(std::size_t l, double a) const {
        const double perimeter = loop_plans_[l].perimeter;
        for (const Fixed& f : fixed_points_[l]) {
            const double d = std::abs(f.arc - a);
            if (d <= same_place_mm || d >= perimeter - same_place_mm) {
                return &f;
            }
        }
        return nullptr;
    }

    // Resamples one closed loop into boundary vertices and boundary edges, run by run. A run is
    // cut at its fixed places and anchors. A stretch between two neighbouring vertices of one
    // seam stretch stays one segment; the other stretches share the run's free segments in
    // proportion to their length (largest remainder, at least one each). Every loop gets at least
    // three vertices, so none collapses to a slit. Each vertex records the edge it lies on and
    // its arc-length fraction there (D8).
    bool add_loop(std::size_t l, Message& error) {
        const auto& nodes = *loop_nodes_[l];
        LoopPlan& plan = loop_plans_[l];
        struct Stop {
            double arc = 0.0; // within the run
            const Fixed* fixed = nullptr;
        };
        struct Layout {
            std::vector<Stop> stops; // the run's start, its inner stops, its end
            std::vector<bool> controlled;
            std::uint32_t free = 0;
            std::uint32_t free_segments = 0;
        };
        std::vector<Layout> layouts(plan.runs.size());
        std::uint32_t total = 0;
        for (std::size_t r = 0; r < plan.runs.size(); ++r) {
            const Run& run = plan.runs[r];
            const double start = plan.run_start[r];
            Layout& out = layouts[r];
            out.stops.push_back({0.0, fixed_at_arc(l, start)});
            std::vector<Stop> inner;
            for (const Fixed& f : fixed_points_[l]) {
                if (f.arc > start + same_place_mm && f.arc < start + run.length - same_place_mm) {
                    inner.push_back({f.arc - start, &f});
                }
            }
            for (const double a : run.anchors) {
                if (std::none_of(inner.begin(), inner.end(), [&](const Stop& s) {
                        return s.fixed != nullptr && std::abs(s.arc - a) < anchor_merge * h_;
                    })) {
                    inner.push_back({a, nullptr});
                }
            }
            std::sort(inner.begin(), inner.end(),
                      [](const Stop& a, const Stop& b) { return a.arc < b.arc; });
            out.stops.insert(out.stops.end(), inner.begin(), inner.end());
            out.stops.push_back({run.length, fixed_at_arc(l, start + run.length)});
            double free_length = 0.0;
            for (std::size_t s = 0; s + 1 < out.stops.size(); ++s) {
                const bool c = consecutive(out.stops[s].fixed, out.stops[s + 1].fixed);
                out.controlled.push_back(c);
                if (c) {
                    ++total;
                } else {
                    ++out.free;
                    free_length += out.stops[s + 1].arc - out.stops[s].arc;
                }
            }
            if (out.free > 0) {
                out.free_segments = std::max(out.free, default_segments(free_length, run.spacing));
                total += out.free_segments;
            }
        }
        while (total < 3) {
            std::size_t longest = layouts.size();
            for (std::size_t r = 0; r < layouts.size(); ++r) {
                if (layouts[r].free > 0 && (longest == layouts.size() ||
                                            plan.runs[r].length > plan.runs[longest].length)) {
                    longest = r;
                }
            }
            if (longest == layouts.size()) {
                error = piece_message("mesh.error.too_few_vertices", piece_);
                error.args.emplace_back("edge", nodes[plan.runs.front().first_edge].id.to_string());
                return false;
            }
            ++layouts[longest].free_segments;
            ++total;
        }

        const auto begin = static_cast<std::uint32_t>(positions_.size());
        std::vector<Vec2> loop;
        const auto place = [&](Vec2 p, const Uuid& edge, double fraction) {
            const auto v = static_cast<std::uint32_t>(begin + loop.size());
            mesh_.boundary.push_back({v, edge, fraction});
            loop.push_back(p);
            return v;
        };
        for (std::size_t r = 0; r < plan.runs.size(); ++r) {
            Run& run = plan.runs[r];
            const Layout& out = layouts[r];
            std::vector<double> free_lengths;
            for (std::size_t s = 0; s + 1 < out.stops.size(); ++s) {
                if (!out.controlled[s]) {
                    free_lengths.push_back(out.stops[s + 1].arc - out.stops[s].arc);
                }
            }
            const std::vector<std::uint32_t> shares = share_out(free_lengths, out.free_segments);
            std::size_t next_free = 0;
            run.stop_arcs.clear();
            run.stop_vertices.clear();
            for (std::size_t s = 0; s + 1 < out.stops.size(); ++s) {
                const Stop& stop = out.stops[s];
                std::uint32_t v = 0;
                if (stop.fixed != nullptr && s > 0) {
                    const Fixed& f = *stop.fixed;
                    const pattern::Cubic c = pattern::loop_segment(nodes, f.segment);
                    v = place(point_at_fraction(c, nodes[f.segment].segment, f.fraction),
                              nodes[f.segment].id, f.fraction);
                } else {
                    const RunPoint p = point_on_run(l, run, stop.arc);
                    v = place(p.position, nodes[p.edge].id, p.fraction);
                }
                if (stop.fixed != nullptr) {
                    for (const Tag& t : stop.fixed->tags) {
                        placed_.emplace_back(t, v);
                    }
                }
                run.stop_arcs.push_back(stop.arc);
                run.stop_vertices.push_back(v);
                const std::uint32_t m = out.controlled[s] ? 1U : shares[next_free++];
                const double to = out.stops[s + 1].arc;
                for (std::uint32_t k = 1; k < m; ++k) {
                    const RunPoint p = point_on_run(
                        l, run, stop.arc + (to - stop.arc) * static_cast<double>(k) / m);
                    place(p.position, nodes[p.edge].id, p.fraction);
                }
            }
        }
        // Each run ends where the next begins.
        for (std::size_t r = 0; r < plan.runs.size(); ++r) {
            Run& run = plan.runs[r];
            run.stop_arcs.push_back(run.length);
            run.stop_vertices.push_back(
                plan.runs[(r + 1) % plan.runs.size()].stop_vertices.front());
        }
        const auto count = static_cast<std::uint32_t>(loop.size());
        for (std::uint32_t k = 0; k < count; ++k) {
            edges_.emplace_back(begin + k, begin + (k + 1) % count);
        }
        positions_.insert(positions_.end(), loop.begin(), loop.end());
        loops_.push_back(std::move(loop));
        loop_begins_.push_back(begin);
        return true;
    }

    // Puts the seams' vertices on internal paths: onto the sample already there, or as a new
    // sample in path order.
    bool add_path_seams(Message& error) {
        for (std::size_t i = 0; i < path_samples_.size(); ++i) {
            const auto& path = piece_.internals[i];
            const TrackGeometry& g = tracks_[loop_nodes_.size() + i];
            auto& samples = path_samples_[i];
            for (const Fixed& f : fixed_points_[loop_nodes_.size() + i]) {
                const auto same = std::find_if(samples.begin(), samples.end(), [&](const auto& s) {
                    const double d = std::abs(s.arc - f.arc);
                    return d <= same_place_mm || (g.closed && d >= g.total - same_place_mm);
                });
                if (same != samples.end()) {
                    same->tags.insert(same->tags.end(), f.tags.begin(), f.tags.end());
                    continue;
                }
                PathSample s;
                const pattern::Cubic c = pattern::loop_segment(path.nodes, f.segment);
                const auto at =
                    classify(point_at_fraction(c, path.nodes[f.segment].segment, f.fraction));
                if (!at) {
                    error = piece_message("mesh.error.outside_piece", piece_);
                    error.args.emplace_back("id", path.id.to_string());
                    return false;
                }
                s.sample = *at;
                s.segment = f.segment;
                s.fraction = f.fraction;
                s.arc = f.arc;
                s.tags = f.tags;
                const auto after =
                    std::upper_bound(samples.begin(), samples.end(), s.arc,
                                     [](double arc, const PathSample& x) { return arc < x.arc; });
                samples.insert(after, std::move(s));
            }
        }
        return true;
    }

    // The vertex a sample becomes: the nearest boundary vertex of its run where internal lines
    // may join, or an interior vertex (shared with any other interior sample within the merge
    // distance).
    std::uint32_t vertex_of(const Sample& s) {
        if (s.on_boundary) {
            const Run& run = loop_plans_[s.loop].runs[s.run];
            std::size_t best = 0;
            for (std::size_t k = 1; k < run.stop_arcs.size(); ++k) {
                if (std::abs(run.stop_arcs[k] - s.arc) < std::abs(run.stop_arcs[best] - s.arc)) {
                    best = k;
                }
            }
            return run.stop_vertices[best];
        }
        for (auto v = boundary_count_; v < positions_.size(); ++v) {
            if (norm(s.position - positions_[v]) <= interior_merge * h_) {
                return v;
            }
        }
        positions_.push_back(s.position);
        return static_cast<std::uint32_t>(positions_.size() - 1);
    }

    // Internal lines become chains of constraint edges. A link between two samples on the
    // outline whose midpoint is on the outline too runs along it, and is left to the boundary;
    // a line that runs along the outline all the way is reported in a warning.
    bool add_internals(Message& error) {
        for (std::size_t i = 0; i < path_samples_.size(); ++i) {
            const auto& path = piece_.internals[i];
            const auto& samples = path_samples_[i];
            std::vector<std::uint32_t> vertices;
            vertices.reserve(samples.size());
            for (const auto& s : samples) {
                const std::uint32_t v = vertex_of(s.sample);
                vertices.push_back(v);
                mesh_.lines.push_back({v, path.nodes[s.segment].id, s.fraction});
                for (const Tag& t : s.tags) {
                    placed_.emplace_back(t, v);
                }
            }
            const std::size_t links = path.closed ? samples.size() : samples.size() - 1;
            std::size_t added = 0;
            for (std::size_t k = 0; k < links; ++k) {
                const std::size_t n = (k + 1) % samples.size();
                const std::uint32_t a = vertices[k];
                const std::uint32_t b = vertices[n];
                if (a == b || is_boundary_edge(a, b)) {
                    continue;
                }
                if (samples[k].sample.on_boundary && samples[n].sample.on_boundary) {
                    const Vec2 mid =
                        0.5 * (samples[k].sample.position + samples[n].sample.position);
                    const auto m = classify(mid);
                    if (!m) {
                        error = piece_message("mesh.error.outside_piece", piece_);
                        error.args.emplace_back("id", path.id.to_string());
                        return false;
                    }
                    if (m->on_boundary) {
                        continue;
                    }
                }
                edges_.emplace_back(a, b);
                ++added;
            }
            if (added == 0) {
                Message warning = piece_message("mesh.warning.line_on_outline", piece_);
                warning.args.emplace_back("id", path.id.to_string());
                mesh_.warnings.push_back(std::move(warning));
            }
        }
        for (const auto& s : point_samples_) {
            vertex_of(s);
        }
        return true;
    }

    [[nodiscard]] bool is_boundary_edge(std::uint32_t a, std::uint32_t b) const {
        const std::uint32_t lo = std::min(a, b);
        const std::uint32_t hi = std::max(a, b);
        if (hi >= boundary_count_) {
            return false;
        }
        // The loop holding lo: loop_begins_ is ascending.
        const auto it = std::upper_bound(loop_begins_.begin(), loop_begins_.end(), lo) - 1;
        const std::uint32_t begin = *it;
        const std::uint32_t end = it + 1 == loop_begins_.end() ? boundary_count_ : *(it + 1);
        return hi < end && (hi == lo + 1 || (lo == begin && hi == end - 1 && end - begin > 2));
    }

    // Interior vertices on an equilateral lattice of spacing h aligned with the grainline, kept
    // only where they are clear of every boundary and internal constraint.
    void add_lattice() {
        Vec2 grain{1.0, 0.0};
        Vec2 origin = piece_.outline.front().position;
        if (piece_.grainline) {
            const Vec2 d = piece_.grainline->end - piece_.grainline->start;
            if (norm(d) > 0.0) {
                grain = (1.0 / norm(d)) * d;
                origin = piece_.grainline->start;
            }
        }
        const Vec2 across{-grain.y, grain.x};
        const auto to_frame = [&](Vec2 p) {
            return Vec2{dot(p - origin, grain), dot(p - origin, across)};
        };

        Vec2 lo{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
        Vec2 hi = -1.0 * lo;
        double across_lo = lo.y; // extent across the grain, in the lattice frame
        double across_hi = hi.y;
        std::vector<std::vector<Vec2>> frame_loops;
        for (const auto& loop : loops_) {
            auto& framed = frame_loops.emplace_back();
            for (const Vec2 p : loop) {
                lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
                hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
                const Vec2 q = to_frame(p);
                across_lo = std::min(across_lo, q.y);
                across_hi = std::max(across_hi, q.y);
                framed.push_back(q);
            }
        }

        const double clearance = lattice_clearance * h_;
        SegmentGrid grid(lo, hi, h_);
        for (const auto& [a, b] : edges_) {
            grid.add(positions_[a], positions_[b], clearance);
        }
        for (auto v = boundary_count_; v < positions_.size(); ++v) {
            grid.add(positions_[v], positions_[v], clearance);
        }

        const double row = h_ * std::numbers::sqrt3 / 2.0;
        const auto j0 = static_cast<long long>(std::floor(across_lo / row));
        const auto j1 = static_cast<long long>(std::ceil(across_hi / row));
        std::vector<double> crossings;
        for (long long j = j0; j <= j1; ++j) {
            const double v = static_cast<double>(j) * row;
            crossings.clear();
            for (const auto& loop : frame_loops) {
                for (std::size_t i = 0, k = loop.size() - 1; i < loop.size(); k = i++) {
                    const Vec2 a = loop[k];
                    const Vec2 b = loop[i];
                    if ((a.y > v) != (b.y > v)) {
                        crossings.push_back(a.x + (v - a.y) * (b.x - a.x) / (b.y - a.y));
                    }
                }
            }
            std::sort(crossings.begin(), crossings.end());
            const double offset = (j % 2 == 0) ? 0.0 : 0.5 * h_;
            for (std::size_t c = 0; c + 1 < crossings.size(); c += 2) {
                const auto i0 = static_cast<long long>(std::ceil((crossings[c] - offset) / h_));
                const auto i1 =
                    static_cast<long long>(std::floor((crossings[c + 1] - offset) / h_));
                for (long long i = i0; i <= i1; ++i) {
                    const double u = offset + static_cast<double>(i) * h_;
                    const Vec2 p = origin + u * grain + v * across;
                    if (grid.clear(p, clearance)) {
                        positions_.push_back(p);
                    }
                }
            }
        }
    }

    // Constrained Delaunay triangulation of the current vertices and constraint edges. Keeps
    // the triangles inside the outline and outside the holes. Vertices CDT adds where internal
    // lines cross each other join the fixed set.
    bool triangulate(Message& error) {
        CDT::Triangulation<double> cdt(CDT::VertexInsertionOrder::Auto,
                                       CDT::IntersectingConstraintEdges::TryResolve, 0.0);
        std::vector<CDT::V2d<double>> vertices;
        vertices.reserve(positions_.size());
        for (const Vec2 p : positions_) {
            vertices.emplace_back(p.x, p.y);
        }
        std::vector<CDT::Edge> edges;
        edges.reserve(edges_.size());
        for (const auto& [a, b] : edges_) {
            edges.emplace_back(a, b); // CDT adds the super-triangle offset itself
        }
        cdt.insertVertices(vertices);
        cdt.insertEdges(edges);

        // Every boundary chord must survive whole: if CDT split one, something crossed it.
        for (std::uint32_t e = 0; e < boundary_count_; ++e) {
            const auto [a, b] = edges_[e];
            if (cdt.fixedEdges.count(CDT::Edge(a + super_vertices, b + super_vertices)) == 0) {
                error = piece_message("mesh.error.crossing", piece_);
                return false;
            }
        }
        for (auto v = positions_.size() + super_vertices; v < cdt.vertices.size(); ++v) {
            positions_.push_back({cdt.vertices[v].x, cdt.vertices[v].y});
            fixed_.push_back(true);
        }
        // Keep the split constraint pieces, in a fixed order, for the next pass.
        std::vector<CDT::Edge> fixed_edges(cdt.fixedEdges.begin(), cdt.fixedEdges.end());
        std::sort(fixed_edges.begin(), fixed_edges.end());
        edges_.resize(boundary_count_);
        for (const auto& e : fixed_edges) {
            const auto a = static_cast<std::uint32_t>(e.v1() - super_vertices);
            const auto b = static_cast<std::uint32_t>(e.v2() - super_vertices);
            if (!is_boundary_edge(a, b)) {
                edges_.emplace_back(a, b);
            }
        }

        // Inside means an odd number of outline and hole chords between the triangle and the
        // super-triangle. Counted by flooding across edges, so no geometric test can misjudge a
        // sliver; internal lines are not walls.
        const auto crosses_boundary = [&](CDT::VertInd a, CDT::VertInd b) {
            return a >= super_vertices && b >= super_vertices &&
                   is_boundary_edge(static_cast<std::uint32_t>(a - super_vertices),
                                    static_cast<std::uint32_t>(b - super_vertices));
        };
        constexpr int unvisited = -1;
        std::vector<int> depth(cdt.triangles.size(), unvisited);
        std::vector<CDT::TriInd> layer;
        for (CDT::TriInd t = 0; t < cdt.triangles.size(); ++t) {
            const auto& tv = cdt.triangles[t].vertices;
            if (tv[0] < super_vertices || tv[1] < super_vertices || tv[2] < super_vertices) {
                depth[t] = 0;
                layer.push_back(t);
            }
        }
        for (int d = 0; !layer.empty(); ++d) {
            std::vector<CDT::TriInd> next;
            for (std::size_t k = 0; k < layer.size(); ++k) {
                const auto& tri = cdt.triangles[layer[k]];
                for (int i = 0; i < 3; ++i) {
                    const CDT::TriInd n = tri.neighbors[i];
                    if (n == CDT::noNeighbor || depth[n] != unvisited) {
                        continue;
                    }
                    if (crosses_boundary(tri.vertices[i], tri.vertices[(i + 1) % 3])) {
                        next.push_back(n);
                    } else {
                        depth[n] = d;
                        layer.push_back(n);
                    }
                }
            }
            for (const CDT::TriInd n : next) {
                if (depth[n] == unvisited) {
                    depth[n] = d + 1;
                }
            }
            std::erase_if(next, [&](CDT::TriInd n) { return depth[n] != d + 1; });
            layer = std::move(next);
        }

        mesh_.triangles.clear();
        for (CDT::TriInd t = 0; t < cdt.triangles.size(); ++t) {
            if (depth[t] % 2 == 1) {
                const auto& tv = cdt.triangles[t].vertices;
                mesh_.triangles.push_back({static_cast<std::uint32_t>(tv[0] - super_vertices),
                                           static_cast<std::uint32_t>(tv[1] - super_vertices),
                                           static_cast<std::uint32_t>(tv[2] - super_vertices)});
            }
        }
        return true;
    }

    // Moves each free vertex towards the area-weighted centroid of its triangles, keeping a move
    // only if no triangle round it flips and its worst angle does not get worse.
    void smooth() {
        const std::size_t n = positions_.size();
        std::vector<std::uint32_t> start(n + 1, 0);
        for (const auto& t : mesh_.triangles) {
            for (const std::uint32_t v : t) {
                ++start[v + 1];
            }
        }
        for (std::size_t v = 0; v < n; ++v) {
            start[v + 1] += start[v];
        }
        std::vector<std::uint32_t> ring(start[n]);
        std::vector<std::uint32_t> fill(start.begin(), start.end() - 1);
        for (std::uint32_t t = 0; t < mesh_.triangles.size(); ++t) {
            for (const std::uint32_t v : mesh_.triangles[t]) {
                ring[fill[v]++] = t;
            }
        }
        const auto worst = [&](std::uint32_t v) {
            double angle = std::numeric_limits<double>::infinity();
            double area = std::numeric_limits<double>::infinity();
            for (auto k = start[v]; k < start[v + 1]; ++k) {
                const auto& t = mesh_.triangles[ring[k]];
                const Vec2 a = positions_[t[0]];
                const Vec2 b = positions_[t[1]];
                const Vec2 c = positions_[t[2]];
                angle = std::min(angle, min_angle(a, b, c));
                area = std::min(area, signed_area(a, b, c));
            }
            return std::pair{angle, area};
        };
        const double min_area = 1e-6 * h_ * h_;
        for (int pass = 0; pass < smoothing_passes; ++pass) {
            for (std::uint32_t v = 0; v < n; ++v) {
                if (fixed_[v] || start[v] == start[v + 1]) {
                    continue;
                }
                Vec2 sum;
                double total = 0.0;
                for (auto k = start[v]; k < start[v + 1]; ++k) {
                    const auto& t = mesh_.triangles[ring[k]];
                    const Vec2 a = positions_[t[0]];
                    const Vec2 b = positions_[t[1]];
                    const Vec2 c = positions_[t[2]];
                    const double area = signed_area(a, b, c);
                    sum = sum + (area / 3.0) * (a + b + c);
                    total += area;
                }
                if (total <= 0.0) {
                    continue;
                }
                const Vec2 old = positions_[v];
                const double before = worst(v).first;
                positions_[v] = (1.0 / total) * sum;
                const auto [after, area] = worst(v);
                if (area <= min_area || after < before) {
                    positions_[v] = old;
                }
            }
        }
    }

    const pattern::Piece& piece_;
    double h_;
    double flatness_;
    const std::vector<pattern::Seam>& seams_;

    PieceMesh mesh_;
    std::vector<Vec2> positions_;
    std::vector<bool> fixed_;          // vertices smoothing may not move
    std::uint32_t boundary_count_ = 0; // boundary vertices come first, and so do their edges
    std::vector<std::pair<std::uint32_t, std::uint32_t>> edges_;
    std::vector<std::vector<Vec2>> loops_;      // resampled outline and holes
    std::vector<std::uint32_t> loop_begins_;    // first boundary vertex of each loop
    std::vector<std::vector<Vec2>> true_loops_; // the same, flattened to the flatness tolerance
    std::vector<const std::vector<pattern::Node>*> loop_nodes_; // outline, then each hole
    std::vector<LoopPlan> loop_plans_;                          // per loop
    std::vector<TrackGeometry> tracks_;                         // loops, then internal paths
    std::vector<std::vector<Fixed>> fixed_points_;              // per track
    std::vector<std::vector<PathSample>> path_samples_;         // per internal line
    std::vector<Sample> point_samples_;                         // per internal point
    std::vector<std::pair<Tag, std::uint32_t>> placed_; // seam vertices and their mesh vertex
};

// Shortest text that reads back as the same double ("2.9", not "2.900000").
std::string number(double value) {
    std::array<char, 32> buffer{};
    const auto end = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value).ptr;
    return {buffer.data(), end};
}

bool settings_valid(const MeshSettings& settings, Message& error) {
    const double h = settings.particle_distance_mm;
    if (!std::isfinite(h) || h < min_particle_distance_mm || h > max_particle_distance_mm) {
        error = {"mesh.error.particle_distance",
                 {{"value", number(h)},
                  {"min", number(min_particle_distance_mm)},
                  {"max", number(max_particle_distance_mm)}}};
        return false;
    }
    const double f = settings.flatness_mm;
    if (!std::isfinite(f) || f <= 0.0 || f > h) {
        error = {"mesh.error.flatness", {{"value", number(f)}}};
        return false;
    }
    return true;
}

// --- seams -------------------------------------------------------------------------------------

// A stretch of one track sewn as part of a seam side: from arc position `arc` for `length` along
// the track's direction, sewn backward when `backward`. Dart legs split a run into stretches.
struct Stretch {
    std::size_t piece = 0; // index of its mesher
    std::uint32_t track = 0;
    double arc = 0.0;
    double length = 0.0;
    bool backward = false;
    Fixed first; // its ends in the track's direction, exactly as the run names them
    Fixed last;
    double spacing = 0.0;
    std::vector<double> breaks; // inner breakpoints, as distances from its start in sewing order
    // Where an earlier seam sews the same cloth, as distances from its start: that seam's vertices
    // are among the breakpoints, and serve this one too.
    std::vector<std::array<double, 2>> held;
};

struct Side {
    std::vector<Stretch> stretches;
    double length = 0.0;
};

// Tolerance for "at the same distance along a seam side", mm.
double along_tolerance(double length) {
    return 1e-9 * (1.0 + length);
}

// Finishes a stretch: its spacing and its inner breakpoints in sewing order.
void complete(Stretch& st, const PieceMesher& m) {
    const TrackGeometry& g = m.track(st.track);
    st.spacing = m.spacing(st.track, st.arc, st.length);
    const double tol = along_tolerance(st.length);
    std::vector<double> inner;
    for (const double b : m.breaks(st.track)) {
        const double d =
            g.closed ? std::fmod(std::fmod(b - st.arc, g.total) + g.total, g.total) : b - st.arc;
        if (d > tol && d < st.length - tol) {
            inner.push_back(d);
        }
    }
    if (g.closed && st.length >= g.total - tol) {
        // A whole loop gets at least three vertices.
        inner.push_back(st.length / 3.0);
        inner.push_back(2.0 * st.length / 3.0);
    }
    for (double& d : inner) {
        d = st.backward ? st.length - d : d;
    }
    std::sort(inner.begin(), inner.end());
    st.breaks = std::move(inner);
}

// A seam side's stretches in sewing order; nullopt only for a run that validate() refuses.
std::optional<Side> side_of(const pattern::Project& project,
                            const std::vector<PieceMesher>& meshers,
                            const std::vector<pattern::SeamRun>& runs) {
    Side side;
    for (const pattern::SeamRun& run : runs) {
        std::size_t index = 0;
        while (project.pieces[index].id != run.piece) {
            ++index;
        }
        const PieceMesher& m = meshers[index];
        const pattern::Piece& piece = m.piece();
        const std::optional<pattern::TrackSegment> at = pattern::find_segment(piece, run.from.edge);
        const std::optional<std::uint32_t> track = at ? m.track_of(at->track.id) : std::nullopt;
        const std::optional<std::vector<pattern::SegmentSpan>> covered =
            pattern::covered_spans(piece, run);
        if (!track || !covered) {
            return std::nullopt;
        }
        const std::uint32_t t = *track;
        const TrackGeometry& g = m.track(t);
        const std::size_t segments = g.length.size();
        const std::vector<pattern::SegmentSpan>& spans = *covered;
        std::vector<Stretch> own;
        for (std::size_t k = 0; k < spans.size(); ++k) {
            const pattern::SegmentSpan& s = spans[k];
            const bool joins = k > 0 && spans[k - 1].to == 1.0 && s.from == 0.0 &&
                               (spans[k - 1].segment + 1) % segments == s.segment;
            if (!joins) {
                Stretch& st = own.emplace_back();
                st.piece = index;
                st.track = t;
                st.arc = g.offset[s.segment] + s.from * g.length[s.segment];
                st.first = {st.arc, static_cast<std::uint32_t>(s.segment), s.from, {}};
            }
            Stretch& st = own.back();
            st.length += (s.to - s.from) * g.length[s.segment];
            st.last = {st.arc + st.length, static_cast<std::uint32_t>(s.segment), s.to, {}};
        }
        if (run.reversed) {
            std::reverse(own.begin(), own.end());
        }
        for (Stretch& st : own) {
            st.backward = run.reversed;
            complete(st, m);
            side.length += st.length;
            side.stretches.push_back(std::move(st));
        }
    }
    return side;
}

// The distances along a side where it must have a vertex: the ends of its stretches and their
// inner breakpoints, ascending.
std::vector<double> marks_of(const Side& side) {
    std::vector<double> marks{0.0};
    double at = 0.0;
    for (const Stretch& st : side.stretches) {
        for (const double b : st.breaks) {
            marks.push_back(at + b);
        }
        at += st.length;
        marks.push_back(at);
    }
    const double tol = along_tolerance(side.length);
    std::vector<double> out;
    for (const double m : marks) {
        if (out.empty() || m - out.back() > tol) {
            out.push_back(m);
        }
    }
    out.back() = side.length;
    return out;
}

// The held parts of a side, as distances along it.
std::vector<std::array<double, 2>> held_of(const Side& side) {
    std::vector<std::array<double, 2>> out;
    double at = 0.0;
    for (const Stretch& st : side.stretches) {
        for (const std::array<double, 2>& r : st.held) {
            out.push_back({at + r[0], at + r[1]});
        }
        at += st.length;
    }
    return out;
}

// The distances along each side of its N + 1 vertices (see mesh_project).
std::array<std::vector<double>, 2> plan_vertices(const std::array<Side, 2>& sides, double h) {
    struct Cluster {
        std::array<std::optional<double>, 2> own; // each side's own breakpoint, as a distance
        double u_sum = 0.0;
        int members = 0;
        double first_u = 0.0;
    };
    struct Entry {
        double u = 0.0;
        std::size_t side = 0;
        double s = 0.0;
    };
    const double la = sides[0].length;
    const double lb = sides[1].length;
    std::vector<Entry> inner;
    for (std::size_t x = 0; x < 2; ++x) {
        const std::vector<double> marks = marks_of(sides[x]);
        for (std::size_t k = 1; k + 1 < marks.size(); ++k) {
            inner.push_back({marks[k] / sides[x].length, x, marks[k]});
        }
    }
    std::stable_sort(inner.begin(), inner.end(),
                     [](const Entry& a, const Entry& b) { return a.u < b.u; });
    // Breakpoints of the two sides closer than 0.2 h join; each side keeps its own.
    const double tol_u = anchor_merge * h / std::max(la, lb);
    std::vector<Cluster> clusters{{{0.0, 0.0}, 0.0, 2, 0.0}};
    for (const Entry& e : inner) {
        Cluster& c = clusters.back();
        if (clusters.size() == 1 || e.u - c.first_u > tol_u || c.own[e.side]) {
            clusters.push_back({{std::nullopt, std::nullopt}, 0.0, 0, e.u});
        }
        Cluster& joined = clusters.back();
        joined.own[e.side] = e.s;
        joined.u_sum += e.u;
        ++joined.members;
    }
    clusters.push_back({{la, lb}, 2.0, 2, 1.0});
    const auto rep = [](const Cluster& c) { return c.u_sum / c.members; };
    // Between breakpoints that an earlier seam holds there is one segment; the rest share N.
    const std::array<std::vector<std::array<double, 2>>, 2> held{held_of(sides[0]),
                                                                 held_of(sides[1])};
    std::vector<double> du;
    std::vector<bool> is_held;
    double free = 0.0;
    std::uint32_t held_count = 0;
    for (std::size_t k = 0; k + 1 < clusters.size(); ++k) {
        const double u = rep(clusters[k + 1]) - rep(clusters[k]);
        bool h_k = false;
        for (std::size_t x = 0; x < 2; ++x) {
            const double middle = (rep(clusters[k]) + 0.5 * u) * sides[x].length;
            h_k = h_k || std::ranges::any_of(held[x], [middle](const std::array<double, 2>& r) {
                      return r[0] < middle && middle < r[1];
                  });
        }
        is_held.push_back(h_k);
        if (h_k) {
            ++held_count;
        } else {
            du.push_back(u);
            free += u;
        }
    }
    double spacing_a = h;
    double spacing_b = h;
    for (const Stretch& st : sides[0].stretches) {
        spacing_a = std::min(spacing_a, st.spacing);
    }
    for (const Stretch& st : sides[1].stretches) {
        spacing_b = std::min(spacing_b, st.spacing);
    }
    // A side along a thin part of the piece needs its finer spacing (refine_thin_runs).
    const auto thin = [h](double length, double spacing) {
        return spacing < h ? default_segments(length, spacing) : 0U;
    };
    std::uint32_t n = std::max({match_counts(la, lb, h), thin(la, spacing_a), thin(lb, spacing_b)});
    if (held_count > 0) {
        n = static_cast<std::uint32_t>(std::lround(n * free));
    }
    n = std::max(n, static_cast<std::uint32_t>(du.size()));
    const std::vector<std::uint32_t> free_shares = share_out(du, n);
    std::vector<std::uint32_t> shares;
    for (std::size_t k = 0, next = 0; k < is_held.size(); ++k) {
        shares.push_back(is_held[k] ? 1U : free_shares[next++]);
    }
    std::array<std::vector<double>, 2> out;
    for (std::size_t x = 0; x < 2; ++x) {
        // Where a cluster has no breakpoint of this side, the side's vertex goes between its own
        // neighbouring breakpoints, in proportion to the clusters' mean positions. The means rise
        // strictly, so the side's positions do too (the first and last clusters are both sides').
        std::vector<double> at(clusters.size());
        std::size_t before = 0;
        for (std::size_t k = 0; k < clusters.size(); ++k) {
            if (const std::optional<double> own = clusters[k].own[x]) {
                at[k] = *own;
                before = k;
                continue;
            }
            std::size_t after = k + 1;
            std::optional<double> next = clusters[after].own[x];
            while (!next) {
                next = clusters[++after].own[x];
            }
            const double t = (rep(clusters[k]) - rep(clusters[before])) /
                             (rep(clusters[after]) - rep(clusters[before]));
            at[k] = at[before] + t * (*next - at[before]);
        }
        const double length = sides[x].length;
        for (std::size_t k = 0; k + 1 < clusters.size(); ++k) {
            const double from = at[k];
            const double to = at[k + 1];
            for (std::uint32_t j = 0; j < shares[k]; ++j) {
                out[x].push_back(from + (to - from) * static_cast<double>(j) / shares[k]);
            }
        }
        out[x].push_back(length);
    }
    return out;
}

// Hands each vertex of a side to the mesher of its piece, tagged as vertex k of seam `seam`.
void emit(std::uint32_t seam, std::uint32_t side_index, const Side& side,
          const std::vector<double>& at, std::vector<PieceMesher>& meshers) {
    const double tol = along_tolerance(side.length);
    for (std::size_t k = 0; k < at.size(); ++k) {
        bool primary = true;
        double start = 0.0;
        for (std::size_t j = 0; j < side.stretches.size(); ++j) {
            const Stretch& st = side.stretches[j];
            if (at[k] >= start - tol && at[k] <= start + st.length + tol) {
                PieceMesher& m = meshers[st.piece];
                const double d = std::clamp(at[k] - start, 0.0, st.length);
                const double along = st.backward ? st.length - d : d;
                Fixed f = along <= tol               ? st.first
                          : along >= st.length - tol ? st.last
                                                     : m.fixed_at(st.track, st.arc + along);
                f.tags = {Tag{seam, side_index, static_cast<std::uint32_t>(j),
                              static_cast<std::uint32_t>(k), primary}};
                primary = false;
                m.add_fixed(st.track, std::move(f));
            }
            start += st.length;
        }
    }
}

// The stretches of one track that two seams both sew (layers: a pleat and the band over it) must
// share their vertices. Calls `f` with each part of `x` that lies on `y`: its ends as distances
// from the start of `x` along the track, and what to add to a distance along `y` to get one.
template <typename F>
void for_shared(const Stretch& x, const Stretch& y, const std::vector<PieceMesher>& meshers, F f) {
    if (x.piece != y.piece || x.track != y.track) {
        return;
    }
    const TrackGeometry& g = meshers[x.piece].track(x.track);
    for (const double turn : {-g.total, 0.0, g.total}) {
        if (turn != 0.0 && !g.closed) {
            continue;
        }
        const double shift = y.arc + turn - x.arc;
        const double from = std::max(0.0, shift);
        const double to = std::min(x.length, shift + y.length);
        if (to - from > same_place_mm) {
            f(from, to, shift);
        }
    }
}

// Adds breakpoints to a stretch, given along the track, unless it has one there.
void add_breaks(Stretch& st, const std::vector<double>& along) {
    for (const double a : along) {
        const double d = st.backward ? st.length - a : a;
        const auto same = [d](double b) { return std::abs(b - d) <= same_place_mm; };
        if (d > same_place_mm && d < st.length - same_place_mm &&
            std::ranges::none_of(st.breaks, same)) {
            st.breaks.push_back(d);
        }
    }
    std::ranges::sort(st.breaks);
}

// Where the two sides of any two seams overlap, each gets the ends of the other's stretches as
// breakpoints, so that neither has a vertex there that the other lacks.
void join_ends(std::vector<std::array<Side, 2>>& sewn, const std::vector<PieceMesher>& meshers) {
    std::vector<Stretch*> all;
    for (std::array<Side, 2>& seam : sewn) {
        for (Side& side : seam) {
            for (Stretch& st : side.stretches) {
                all.push_back(&st);
            }
        }
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        for (std::size_t j = 0; j < all.size(); ++j) {
            if (i != j) {
                for_shared(*all[i], *all[j], meshers, [&](double from, double to, double) {
                    add_breaks(*all[i], {from, to});
                });
            }
        }
    }
}

// Takes over the vertices that the seams before number `q` have where they sew the same cloth.
// `placed` holds, for each of their sides, the distances along it of its vertices.
void hold_shared(std::vector<std::array<Side, 2>>& sewn, std::size_t q,
                 const std::vector<std::array<std::vector<double>, 2>>& placed,
                 const std::vector<PieceMesher>& meshers) {
    for (Side& side : sewn[q]) {
        for (Stretch& st : side.stretches) {
            for (std::size_t r = 0; r < q; ++r) {
                for (std::size_t x = 0; x < 2; ++x) {
                    double start = 0.0;
                    for (const Stretch& o : sewn[r][x].stretches) {
                        for_shared(st, o, meshers, [&](double from, double to, double shift) {
                            std::vector<double> along{from, to};
                            for (const double at : placed[r][x]) {
                                const double d = at - start;
                                const double a = shift + (o.backward ? o.length - d : d);
                                if (d >= 0.0 && d <= o.length && a > from && a < to) {
                                    along.push_back(a);
                                }
                            }
                            add_breaks(st, along);
                            st.held.push_back(st.backward
                                                  ? std::array{st.length - to, st.length - from}
                                                  : std::array{from, to});
                        });
                        start += o.length;
                    }
                }
            }
        }
    }
}

// A dart's legs as two sides: leg_a -> apex, and leg_b -> apex (the second leg sewn backward).
std::array<Side, 2> dart_sides(const pattern::Piece& piece, const pattern::Dart& dart,
                               std::size_t index, const PieceMesher& m) {
    const TrackGeometry& g = m.track(0);
    const auto leg = [&](const Uuid& start, bool backward) {
        std::uint32_t e = 0;
        while (piece.outline[e].id != start) {
            ++e;
        }
        Stretch st;
        st.piece = index;
        st.arc = g.offset[e];
        st.length = g.length[e];
        st.backward = backward;
        st.first = {st.arc, e, 0.0, {}};
        st.last = {st.arc + st.length, e, 1.0, {}};
        complete(st, m);
        const double length = st.length;
        return Side{{std::move(st)}, length};
    };
    return {leg(dart.leg_a, false), leg(dart.apex, true)};
}

} // namespace

std::uint32_t default_segments(double length_mm, double particle_distance_mm) {
    const double n = std::round(length_mm / particle_distance_mm);
    return n < 1.0 ? 1U : static_cast<std::uint32_t>(n);
}

std::uint32_t match_counts(double length_a_mm, double length_b_mm, double particle_distance_mm) {
    return default_segments(0.5 * (length_a_mm + length_b_mm), particle_distance_mm);
}

std::optional<ProjectMesh> mesh_project(const pattern::Project& project,
                                        const MeshSettings& settings, Message& error) {
    if (!settings_valid(settings, error)) {
        return std::nullopt;
    }
    if (auto problem = pattern::validate(project)) {
        error = std::move(*problem);
        return std::nullopt;
    }
    // Refuse before allocating: lattice vertices by area, boundary and line vertices by length.
    const double h = settings.particle_distance_mm;
    double estimate = 0.0;
    for (const auto& piece : project.pieces) {
        estimate +=
            std::abs(pattern::signed_area(piece.outline)) / (h * h * std::numbers::sqrt3 / 2) +
            pattern::loop_length(piece.outline) / h;
        for (const auto& hole : piece.holes) {
            estimate += pattern::loop_length(hole.nodes) / h;
        }
        for (const auto& path : piece.internals) {
            for (std::size_t i = 0; i + (path.closed ? 0 : 1) < path.nodes.size(); ++i) {
                estimate += pattern::length(pattern::loop_segment(path.nodes, i)) / h + 1.0;
            }
        }
        estimate += static_cast<double>(piece.points.size());
    }
    if (!(estimate <= static_cast<double>(max_vertices))) {
        error = {"mesh.error.too_large", {{"max", std::to_string(max_vertices)}}};
        return std::nullopt;
    }
    std::vector<PieceMesher> meshers;
    meshers.reserve(project.pieces.size());
    for (const auto& piece : project.pieces) {
        meshers.emplace_back(piece, settings, project.seams);
        if (!meshers.back().plan(error)) {
            return std::nullopt;
        }
    }

    // Seams, then darts, each as two sides.
    std::vector<std::array<Side, 2>> sewn;
    std::vector<Uuid> ids;
    for (const pattern::Seam& seam : project.seams) {
        std::optional<Side> a = side_of(project, meshers, seam.a);
        std::optional<Side> b = side_of(project, meshers, seam.b);
        if (!a || !b) {
            error = {"mesh.error.failed", {{"piece", seam.id.to_string()}}};
            return std::nullopt;
        }
        sewn.push_back({std::move(*a), std::move(*b)});
        ids.push_back(seam.id);
    }
    const std::size_t seam_count = sewn.size();
    for (std::size_t p = 0; p < project.pieces.size(); ++p) {
        for (const pattern::Dart& dart : project.pieces[p].darts) {
            sewn.push_back(dart_sides(project.pieces[p], dart, p, meshers[p]));
            ids.push_back(dart.id);
        }
    }
    join_ends(sewn, meshers);
    std::vector<std::size_t> counts;
    std::vector<std::array<std::vector<double>, 2>> placed;
    for (std::size_t q = 0; q < sewn.size(); ++q) {
        hold_shared(sewn, q, placed, meshers);
        const std::array<std::vector<double>, 2>& at =
            placed.emplace_back(plan_vertices(sewn[q], h));
        counts.push_back(at[0].size());
        for (std::uint32_t x = 0; x < 2; ++x) {
            emit(static_cast<std::uint32_t>(q), x, sewn[q][x], at[x], meshers);
        }
    }

    ProjectMesh out;
    out.pieces.reserve(meshers.size());
    std::vector<std::array<std::vector<std::optional<VertexRef>>, 2>> slots(sewn.size());
    for (std::size_t q = 0; q < sewn.size(); ++q) {
        slots[q][0].resize(counts[q]);
        slots[q][1].resize(counts[q]);
    }
    for (PieceMesher& m : meshers) {
        auto mesh = m.finish(error);
        if (!mesh) {
            return std::nullopt;
        }
        for (const auto& [tag, vertex] : m.placed()) {
            if (tag.primary) {
                slots[tag.seam][tag.side][tag.index] = VertexRef{mesh->piece, vertex};
            }
        }
        out.pieces.push_back(std::move(*mesh));
    }
    for (std::size_t q = 0; q < sewn.size(); ++q) {
        SewnPairs pairs{ids[q], {}};
        for (std::size_t k = 0; k < counts[q]; ++k) {
            // Every seam vertex lands on a mesh vertex; a gap would be a mesher fault.
            const std::optional<VertexRef>& a = slots[q][0][k];
            const std::optional<VertexRef>& b = slots[q][1][k];
            if (!a || !b) {
                error = {"mesh.error.failed", {{"piece", ids[q].to_string()}}};
                return std::nullopt;
            }
            pairs.pairs.push_back({*a, *b});
        }
        (q < seam_count ? out.seams : out.darts).push_back(std::move(pairs));
    }
    return out;
}

} // namespace fuail::mesh
