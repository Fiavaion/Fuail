#include <fuail/core/geometry.hpp>
#include <fuail/core/mesh.hpp>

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
#include <span>
#include <string>
#include <utility>

namespace fuail::mesh {

namespace {

using pattern::Vec2;

// Fractions of the particle distance h.
constexpr double lattice_clearance = 0.5;  // lattice points keep this far from constraints
constexpr double boundary_snap = 0.3;      // internal samples this close to the outline lie on it
constexpr double anchor_merge = 0.2;       // points on an edge closer than this merge
constexpr double interior_merge = 0.1;     // interior samples closer than this merge
constexpr double min_forced_spacing = 0.1; // forced counts may not crowd an edge more than this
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
    return kind == pattern::SegmentKind::line
               ? c.p0 + fraction * (c.p3 - c.p0)
               : pattern::point_at(c, pattern::parameter_at_fraction(c, fraction));
}

// Points at equal arc length along a segment: the start node, then segments - 1 interior points.
void resample_segment(const pattern::Cubic& c, pattern::SegmentKind kind, std::uint32_t segments,
                      std::vector<Vec2>& out) {
    for (std::uint32_t k = 0; k < segments; ++k) {
        out.push_back(point_at_fraction(c, kind, static_cast<double>(k) / segments));
    }
}

// The nearest point of a segment to p: Bézier parameter and distance.
struct EdgePoint {
    double t = 0.0;
    double distance = 0.0;
};

EdgePoint nearest_on(const pattern::Cubic& c, pattern::SegmentKind kind, Vec2 p) {
    if (kind == pattern::SegmentKind::line) {
        const Vec2 ab = c.p3 - c.p0;
        const double len2 = dot(ab, ab);
        const double t = len2 > 0.0 ? std::clamp(dot(p - c.p0, ab) / len2, 0.0, 1.0) : 0.0;
        return {t, norm(p - (c.p0 + t * ab))};
    }
    // A coarse scan, then golden-section search in the best bracket.
    constexpr int coarse = 32;
    const auto distance = [&](double t) { return norm(pattern::point_at(c, t) - p); };
    double best_t = 0.0;
    double best = distance(0.0);
    for (int i = 1; i <= coarse; ++i) {
        const double t = static_cast<double>(i) / coarse;
        if (const double d = distance(t); d < best) {
            best = d;
            best_t = t;
        }
    }
    double lo = std::max(0.0, best_t - 1.0 / coarse);
    double hi = std::min(1.0, best_t + 1.0 / coarse);
    const double ratio = (std::sqrt(5.0) - 1.0) / 2.0;
    for (int i = 0; i < 48; ++i) {
        const double a = hi - ratio * (hi - lo);
        const double b = lo + ratio * (hi - lo);
        if (distance(a) < distance(b)) {
            hi = b;
        } else {
            lo = a;
        }
    }
    const double t = 0.5 * (lo + hi);
    const double d = distance(t);
    return d < best ? EdgePoint{t, d} : EdgePoint{best_t, best};
}

// A run of consecutive outline or hole edges from one feature node up to the next. A run is
// sampled as one curve at equal arc length, so the nodes inside it (dense polyline vertices from
// a DXF export or a traced photo) do not force vertices of their own.
struct Run {
    std::uint32_t first_edge = 0; // its feature node starts edge first_edge
    std::uint32_t edges = 0;      // number of edges in the run
    double length = 0.0;
    std::uint32_t segments = 1;
    bool forced = false;
    std::vector<double> anchors; // arc positions in (0, length) where internal lines meet it
    std::uint32_t first_vertex = 0;
    std::vector<std::uint32_t> anchor_vertices;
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

// The first non-zero of b - a, c - a, d - a: a segment's direction at a.
Vec2 leaving_direction(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    for (const Vec2 v : {b - a, c - a, d - a}) {
        if (v.x != 0.0 || v.y != 0.0) {
            return v;
        }
    }
    return {};
}

class PieceMesher {
public:
    PieceMesher(const pattern::Piece& piece, const MeshSettings& settings,
                const std::map<Uuid, std::uint32_t>& forced)
        : piece_(piece), h_(settings.particle_distance_mm), flatness_(settings.flatness_mm),
          forced_(forced) {}

    // Meshes the piece. CDT and allocation failures become string-table keys; their own text,
    // which is English and may name build paths, never reaches the user.
    std::optional<PieceMesh> run(Message& error) {
        try {
            return run_unchecked(error);
        } catch (const CDT::DuplicateVertexError&) {
            error = piece_message("mesh.error.crossing", piece_);
        } catch (const CDT::IntersectingConstraintsError&) {
            error = piece_message("mesh.error.crossing", piece_);
        } catch (const std::bad_alloc&) {
            error = {"mesh.error.too_large", {{"max", std::to_string(max_vertices)}}};
        } catch (const std::exception&) {
            error = piece_message("mesh.error.failed", piece_);
        }
        return std::nullopt;
    }

private:
    std::optional<PieceMesh> run_unchecked(Message& error) {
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
                return std::nullopt;
            }
        }
        if (!sample_internals(error) || !settle_runs(error)) {
            return std::nullopt;
        }
        for (std::size_t l = 0; l < loop_nodes_.size(); ++l) {
            add_loop(l);
        }
        boundary_count_ = static_cast<std::uint32_t>(positions_.size());
        if (!add_internals(error)) {
            return std::nullopt;
        }
        // Boundary and internal vertices are fixed; the lattice added next is free to move.
        fixed_.assign(positions_.size(), true);
        add_lattice();
        fixed_.resize(positions_.size(), false);
        if (!triangulate(error)) {
            return std::nullopt;
        }
        smooth();
        if (!triangulate(error)) {
            return std::nullopt;
        }
        mesh_.positions = std::move(positions_);
        return std::move(mesh_);
    }

    // Marks the feature nodes of loop l and splits it into runs between them. Feature nodes:
    // a turn sharper than feature_turn, the ends of a forced edge, and on the outline the dart
    // nodes, the ends of the fold edge, and nodes where the seam allowance changes. A loop with
    // none (a circle) is one run from node 0.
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
            if (forced_.contains(nodes[i].id)) {
                feature[i] = true;
                feature[(i + 1) % n] = true;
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
            const auto it = forced_.find(nodes[run.first_edge].id);
            run.forced = it != forced_.end(); // a forced edge is a run on its own
            run.segments = run.forced ? it->second : default_segments(run.length, h_);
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
    // along at least half its length is divided at spacing w instead (not below the forced-count
    // minimum). "Another part" is anything more than 2 h away along the loop, so a run's own
    // curve and its neighbours round a corner do not count. Forced runs keep their count.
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
                const std::uint32_t n = 2 * run.segments;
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
                if (run.forced) {
                    continue;
                }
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
                    run.segments = std::max(
                        run.segments,
                        default_segments(run.length, std::max(width, min_forced_spacing * h_)));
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
                const EdgePoint q = nearest_on(c, nodes[e].segment, p);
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

    // Samples every internal line at the particle distance and classifies each sample; samples
    // on the outline become anchors of the run they lie on.
    bool sample_internals(Message& error) {
        const auto outside = [&](const Uuid& id) {
            error = piece_message("mesh.error.outside_piece", piece_);
            error.args.emplace_back("id", id.to_string());
            return false;
        };
        for (const auto& path : piece_.internals) {
            std::vector<Vec2> points;
            const std::size_t count = path.closed ? path.nodes.size() : path.nodes.size() - 1;
            for (std::size_t i = 0; i < count; ++i) {
                const pattern::Cubic c =
                    path.closed ? pattern::loop_segment(path.nodes, i)
                                : pattern::segment_curve(path.nodes[i], path.nodes[i + 1]);
                resample_segment(c, path.nodes[i].segment, default_segments(pattern::length(c), h_),
                                 points);
            }
            if (!path.closed) {
                points.push_back(path.nodes.back().position);
            }
            auto& samples = path_samples_.emplace_back();
            for (const Vec2 p : points) {
                const auto s = classify(p);
                if (!s) {
                    return outside(path.id);
                }
                samples.push_back(*s);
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
                add_anchor(s);
            }
        }
        for (const auto& s : point_samples_) {
            add_anchor(s);
        }
        return true;
    }

    void add_anchor(const Sample& s) {
        if (s.on_boundary && s.arc > 0.0) {
            loop_plans_[s.loop].runs[s.run].anchors.push_back(s.arc);
        }
    }

    // Settles each run's anchors and segment count. Anchors closer than the merge distance
    // join; each stretch between anchors gets at least one segment; a forced count that cannot
    // hold its anchors is refused. Every loop gets at least three vertices, so none collapses to
    // a slit.
    bool settle_runs(Message& error) {
        for (std::size_t l = 0; l < loop_plans_.size(); ++l) {
            auto& runs = loop_plans_[l].runs;
            const auto& nodes = *loop_nodes_[l];
            const auto refuse = [&](const Run& run) {
                error = piece_message("mesh.error.segment_count", piece_);
                error.args.emplace_back("edge", nodes[run.first_edge].id.to_string());
                error.args.emplace_back("count", std::to_string(run.segments));
                return false;
            };
            std::uint32_t total = 0;
            for (Run& run : runs) {
                std::sort(run.anchors.begin(), run.anchors.end());
                std::vector<double> kept;
                for (const double s : run.anchors) {
                    if (kept.empty() || s - kept.back() >= anchor_merge * h_) {
                        kept.push_back(s);
                    }
                }
                run.anchors = std::move(kept);
                const auto needed = static_cast<std::uint32_t>(run.anchors.size() + 1);
                if (run.segments < needed) {
                    if (run.forced) {
                        return refuse(run);
                    }
                    run.segments = needed;
                }
                total += run.segments;
            }
            while (total < 3) {
                Run* longest = nullptr;
                for (Run& run : runs) {
                    if (!run.forced && (longest == nullptr || run.length > longest->length)) {
                        longest = &run;
                    }
                }
                if (longest == nullptr) {
                    return refuse(runs.front());
                }
                ++longest->segments;
                ++total;
            }
        }
        return true;
    }

    // Resamples one closed loop into boundary vertices and boundary edges, run by run. Each
    // vertex records the edge it lies on and its arc-length fraction there (D8).
    void add_loop(std::size_t l) {
        const auto& nodes = *loop_nodes_[l];
        const auto begin = static_cast<std::uint32_t>(positions_.size());
        std::vector<Vec2> loop;
        for (Run& run : loop_plans_[l].runs) {
            run.first_vertex = static_cast<std::uint32_t>(begin + loop.size());
            // Stretches between anchors share the segments in proportion to their length
            // (largest remainder, at least one each).
            std::vector<double> stops{0.0};
            stops.insert(stops.end(), run.anchors.begin(), run.anchors.end());
            stops.push_back(run.length);
            const std::size_t stretches = stops.size() - 1;
            const auto ideal = [&](std::size_t s) {
                return run.length > 0.0 ? run.segments * (stops[s + 1] - stops[s]) / run.length
                                        : 1.0;
            };
            std::vector<std::uint32_t> share(stretches);
            std::uint32_t assigned = 0;
            for (std::size_t s = 0; s < stretches; ++s) {
                share[s] = std::max(1U, static_cast<std::uint32_t>(std::floor(ideal(s))));
                assigned += share[s];
            }
            while (assigned != run.segments) {
                std::size_t pick = 0;
                double best = 0.0;
                for (std::size_t s = 0; s < stretches; ++s) {
                    // Growing: the stretch most under its ideal; shrinking: the most over it.
                    const double score =
                        assigned < run.segments ? ideal(s) / share[s] : share[s] / ideal(s);
                    if ((assigned > run.segments && share[s] == 1) || score <= best) {
                        continue;
                    }
                    best = score;
                    pick = s;
                }
                if (assigned < run.segments) {
                    ++share[pick];
                    ++assigned;
                } else {
                    --share[pick];
                    --assigned;
                }
            }
            run.anchor_vertices.clear();
            for (std::size_t s = 0; s < stretches; ++s) {
                if (s > 0) {
                    run.anchor_vertices.push_back(static_cast<std::uint32_t>(begin + loop.size()));
                }
                for (std::uint32_t k = 0; k < share[s]; ++k) {
                    const double arc =
                        stops[s] + (stops[s + 1] - stops[s]) * static_cast<double>(k) / share[s];
                    const RunPoint p = point_on_run(l, run, arc);
                    mesh_.boundary.push_back({static_cast<std::uint32_t>(begin + loop.size()),
                                              nodes[p.edge].id, p.fraction});
                    loop.push_back(p.position);
                }
            }
        }
        const auto count = static_cast<std::uint32_t>(loop.size());
        for (std::uint32_t k = 0; k < count; ++k) {
            edges_.emplace_back(begin + k, begin + (k + 1) % count);
        }
        positions_.insert(positions_.end(), loop.begin(), loop.end());
        loops_.push_back(std::move(loop));
        loop_begins_.push_back(begin);
    }

    // The vertex a sample becomes: its boundary vertex, or an interior vertex (shared with any
    // other interior sample within the merge distance).
    std::uint32_t vertex_of(const Sample& s) {
        if (s.on_boundary) {
            const Run& run = loop_plans_[s.loop].runs[s.run];
            if (s.arc == 0.0) {
                return run.first_vertex;
            }
            std::size_t best = 0;
            for (std::size_t k = 1; k < run.anchors.size(); ++k) {
                if (std::abs(run.anchors[k] - s.arc) < std::abs(run.anchors[best] - s.arc)) {
                    best = k;
                }
            }
            return run.anchor_vertices[best];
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
                vertices.push_back(vertex_of(s));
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
                if (samples[k].on_boundary && samples[n].on_boundary) {
                    const Vec2 mid = 0.5 * (samples[k].position + samples[n].position);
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
    const std::map<Uuid, std::uint32_t>& forced_;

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
    std::vector<std::vector<Sample>> path_samples_;             // per internal line
    std::vector<Sample> point_samples_;                         // per internal point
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

// The forced counts of one piece, by edge UUID; nullopt (with `error`) if any is unusable.
std::optional<std::map<Uuid, std::uint32_t>> forced_for(const pattern::Piece& piece, double h,
                                                        std::span<const EdgeCount> counts,
                                                        Message& error) {
    std::map<Uuid, std::uint32_t> forced;
    for (const auto& count : counts) {
        if (count.piece != piece.id) {
            continue;
        }
        const auto bad = [&] {
            error = piece_message("mesh.error.segment_count", piece);
            error.args.emplace_back("edge", count.edge.to_string());
            error.args.emplace_back("count", std::to_string(count.segments));
            return std::nullopt;
        };
        std::optional<double> length;
        const auto find_in = [&](const std::vector<pattern::Node>& nodes) {
            for (std::size_t i = 0; i < nodes.size(); ++i) {
                if (nodes[i].id == count.edge) {
                    length = pattern::length(pattern::loop_segment(nodes, i));
                }
            }
        };
        find_in(piece.outline);
        for (const auto& hole : piece.holes) {
            find_in(hole.nodes);
        }
        if (!length) {
            error = piece_message("mesh.error.unknown_edge", piece);
            error.args.emplace_back("edge", count.edge.to_string());
            return std::nullopt;
        }
        if (count.segments == 0 || *length / count.segments < min_forced_spacing * h ||
            !forced.emplace(count.edge, count.segments).second) {
            return bad();
        }
    }
    return forced;
}

} // namespace

std::uint32_t default_segments(double length_mm, double particle_distance_mm) {
    const double n = std::round(length_mm / particle_distance_mm);
    return n < 1.0 ? 1U : static_cast<std::uint32_t>(n);
}

std::uint32_t match_counts(double length_a_mm, double length_b_mm, double particle_distance_mm) {
    return default_segments(0.5 * (length_a_mm + length_b_mm), particle_distance_mm);
}

std::optional<std::vector<PieceMesh>> mesh_project(const pattern::Project& project,
                                                   const MeshSettings& settings,
                                                   std::span<const EdgeCount> forced_counts,
                                                   Message& error) {
    if (!settings_valid(settings, error)) {
        return std::nullopt;
    }
    if (auto problem = pattern::validate(project)) {
        error = std::move(*problem);
        return std::nullopt;
    }
    for (const auto& count : forced_counts) {
        if (pattern::find_piece(project, count.piece) == nullptr) {
            error = {"mesh.error.unknown_edge",
                     {{"piece", count.piece.to_string()}, {"edge", count.edge.to_string()}}};
            return std::nullopt;
        }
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
    for (const auto& count : forced_counts) {
        estimate += count.segments;
    }
    if (!(estimate <= static_cast<double>(max_vertices))) {
        error = {"mesh.error.too_large", {{"max", std::to_string(max_vertices)}}};
        return std::nullopt;
    }
    std::vector<PieceMesh> meshes;
    meshes.reserve(project.pieces.size());
    for (const auto& piece : project.pieces) {
        auto forced = forced_for(piece, settings.particle_distance_mm, forced_counts, error);
        if (!forced) {
            return std::nullopt;
        }
        auto mesh = PieceMesher(piece, settings, *forced).run(error);
        if (!mesh) {
            return std::nullopt;
        }
        meshes.push_back(std::move(*mesh));
    }
    return meshes;
}

} // namespace fuail::mesh
