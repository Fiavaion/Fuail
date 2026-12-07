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
#include <numbers>
#include <span>
#include <string>
#include <utility>

namespace fuail::mesh {

namespace {

using pattern::Vec2;

// Fractions of the particle distance h.
constexpr double lattice_clearance = 0.5;  // lattice points keep this far from constraints
constexpr double snap_distance = 0.3;      // internal samples this close to a vertex join it
constexpr double min_forced_spacing = 0.1; // forced counts may not crowd an edge more than this
constexpr int smoothing_passes = 4;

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

// Points at equal arc length along a segment: the start node, then segments - 1 interior points.
// Straight segments interpolate directly, so samples on an axis-aligned edge stay exactly on it.
void resample_segment(const pattern::Cubic& c, pattern::SegmentKind kind, std::uint32_t segments,
                      std::vector<Vec2>& out, std::vector<double>* fractions) {
    out.push_back(c.p0);
    if (fractions != nullptr) {
        fractions->push_back(0.0);
    }
    for (std::uint32_t k = 1; k < segments; ++k) {
        const double fraction = static_cast<double>(k) / segments;
        out.push_back(kind == pattern::SegmentKind::line
                          ? c.p0 + fraction * (c.p3 - c.p0)
                          : pattern::point_at(c, pattern::parameter_at_fraction(c, fraction)));
        if (fractions != nullptr) {
            fractions->push_back(fraction);
        }
    }
}

class PieceMesher {
public:
    PieceMesher(const pattern::Piece& piece, const MeshSettings& settings,
                const std::map<Uuid, std::uint32_t>& forced)
        : piece_(piece), h_(settings.particle_distance_mm), flatness_(settings.flatness_mm),
          forced_(forced) {}

    std::optional<PieceMesh> run(Message& error) {
        mesh_.piece = piece_.id;
        add_loop(piece_.outline);
        for (const auto& hole : piece_.holes) {
            add_loop(hole.nodes);
        }
        boundary_count_ = static_cast<std::uint32_t>(positions_.size());
        // Chords that cross are caught by the triangulation; a hole that crosses nothing must
        // still lie inside the outline and outside every other hole.
        for (std::size_t i = 1; i < loops_.size(); ++i) {
            const Vec2 p = loops_[i].front();
            const bool in_outline = inside(p, {&loops_[0], 1});
            const bool in_other = std::any_of(loops_.begin() + 1, loops_.end(), [&](const auto& l) {
                return &l != &loops_[i] && inside(p, {&l, 1});
            });
            if (!in_outline || in_other) {
                error = piece_message("mesh.error.hole_outside", piece_);
                error.args.emplace_back("id", piece_.holes[i - 1].id.to_string());
                return std::nullopt;
            }
        }
        if (!add_internals(error)) {
            return std::nullopt;
        }
        // Boundary and internal vertices are fixed; the lattice added next is free to move.
        fixed_.assign(positions_.size(), true);
        add_lattice();
        fixed_.resize(positions_.size(), false);
        try {
            if (!triangulate(error)) {
                return std::nullopt;
            }
            smooth();
            if (!triangulate(error)) {
                return std::nullopt;
            }
        } catch (const std::exception& e) {
            error = piece_message("mesh.error.failed", piece_);
            error.args.emplace_back("detail", e.what());
            return std::nullopt;
        }
        mesh_.positions = std::move(positions_);
        return std::move(mesh_);
    }

private:
    // Resamples one closed loop (outline or hole) into boundary vertices and boundary edges.
    void add_loop(const std::vector<pattern::Node>& nodes) {
        const auto begin = static_cast<std::uint32_t>(positions_.size());
        std::vector<Vec2> loop;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const pattern::Cubic c = pattern::loop_segment(nodes, i);
            const auto it = forced_.find(nodes[i].id);
            const std::uint32_t segments =
                it != forced_.end() ? it->second : default_segments(pattern::length(c), h_);
            std::vector<double> fractions;
            const std::size_t first = loop.size();
            resample_segment(c, nodes[i].segment, segments, loop, &fractions);
            for (std::size_t k = 0; k < fractions.size(); ++k) {
                mesh_.boundary.push_back(
                    {static_cast<std::uint32_t>(begin + first + k), nodes[i].id, fractions[k]});
            }
        }
        const auto count = static_cast<std::uint32_t>(loop.size());
        for (std::uint32_t k = 0; k < count; ++k) {
            edges_.emplace_back(begin + k, begin + (k + 1) % count);
        }
        positions_.insert(positions_.end(), loop.begin(), loop.end());
        loops_.push_back(std::move(loop));
        loop_begins_.push_back(begin);
        true_loops_.push_back(pattern::flatten_loop(nodes, flatness_));
    }

    // The vertex an internal sample becomes: an existing vertex when it lies within the snap
    // distance of one (or of the outline), else a new fixed vertex. nullopt if outside the piece.
    std::optional<std::uint32_t> place(Vec2 p) {
        double best = std::numeric_limits<double>::infinity();
        std::uint32_t nearest = 0;
        double to_boundary = std::numeric_limits<double>::infinity();
        for (std::uint32_t e = 0; e < boundary_count_; ++e) {
            const auto [a, b] = edges_[e];
            to_boundary =
                std::min(to_boundary, distance_to_segment(p, positions_[a], positions_[b]));
            const double d = norm(p - positions_[a]);
            if (d < best) {
                best = d;
                nearest = a;
            }
        }
        if (to_boundary <= snap_distance * h_) {
            return nearest;
        }
        if (!inside(p, true_loops_)) {
            return std::nullopt;
        }
        if (!inside(p, loops_)) {
            // Between the true curve and its chords: on the outline at this particle distance.
            return nearest;
        }
        for (auto v = boundary_count_; v < positions_.size(); ++v) {
            if (norm(p - positions_[v]) <= snap_distance * h_) {
                return v;
            }
        }
        positions_.push_back(p);
        return static_cast<std::uint32_t>(positions_.size() - 1);
    }

    bool add_internals(Message& error) {
        const auto outside = [&](const Uuid& id) {
            error = piece_message("mesh.error.outside_piece", piece_);
            error.args.emplace_back("id", id.to_string());
            return false;
        };
        for (const auto& path : piece_.internals) {
            std::vector<Vec2> samples;
            const std::size_t count = path.closed ? path.nodes.size() : path.nodes.size() - 1;
            for (std::size_t i = 0; i < count; ++i) {
                const pattern::Cubic c =
                    path.closed ? pattern::loop_segment(path.nodes, i)
                                : pattern::segment_curve(path.nodes[i], path.nodes[i + 1]);
                resample_segment(c, path.nodes[i].segment, default_segments(pattern::length(c), h_),
                                 samples, nullptr);
            }
            if (!path.closed) {
                samples.push_back(path.nodes.back().position);
            }
            std::vector<std::uint32_t> chain;
            for (const Vec2 p : samples) {
                const auto v = place(p);
                if (!v) {
                    return outside(path.id);
                }
                if (chain.empty() || chain.back() != *v) {
                    chain.push_back(*v);
                }
            }
            if (path.closed && chain.size() > 1 && chain.front() == chain.back()) {
                chain.pop_back();
            }
            const std::size_t links =
                path.closed && chain.size() > 2 ? chain.size() : chain.size() - 1;
            for (std::size_t k = 0; k < links; ++k) {
                const std::uint32_t a = chain[k];
                const std::uint32_t b = chain[(k + 1) % chain.size()];
                if (a < boundary_count_ && b < boundary_count_) {
                    if (is_boundary_edge(a, b)) {
                        continue; // already constrained
                    }
                    if (!inside(0.5 * (positions_[a] + positions_[b]), loops_)) {
                        return outside(path.id);
                    }
                }
                edges_.emplace_back(a, b);
            }
        }
        for (const auto& point : piece_.points) {
            if (!place(point.position)) {
                return outside(point.id);
            }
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
