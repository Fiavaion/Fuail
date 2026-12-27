// Proximity detection for cloth contact (ADR 0008). See collision.hpp.
#include "collision.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <unordered_set>
#include <utility>

namespace fuail::sim::detail {
namespace {

constexpr double infinity = std::numeric_limits<double>::infinity();

Box box_of(std::initializer_list<Vd> points, double inflate) {
    Box b{{infinity, infinity, infinity}, {-infinity, -infinity, -infinity}};
    for (const Vd& p : points) {
        b.lo = {std::min(b.lo.x, p.x), std::min(b.lo.y, p.y), std::min(b.lo.z, p.z)};
        b.hi = {std::max(b.hi.x, p.x), std::max(b.hi.y, p.y), std::max(b.hi.z, p.z)};
    }
    b.lo = {b.lo.x - inflate, b.lo.y - inflate, b.lo.z - inflate};
    b.hi = {b.hi.x + inflate, b.hi.y + inflate, b.hi.z + inflate};
    return b;
}

// The closest point of segment ab to p, as a parameter in [0, 1].
double segment_parameter(Vd p, Vd a, Vd b) {
    const Vd ab = b - a;
    const double len2 = dot(ab, ab);
    return len2 > 0.0 ? std::clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
}

// The closest point of a degenerate triangle: the nearest of its three edges.
TrianglePoint closest_on_edges(Vd p, Vd a, Vd b, Vd c) {
    const std::array<Vd, 3> corner{a, b, c};
    TrianglePoint best;
    double best_d2 = infinity;
    for (std::size_t k = 0; k < 3; ++k) {
        const Vd u = corner[k];
        const Vd w = corner[(k + 1) % 3];
        const double s = segment_parameter(p, u, w);
        const Vd q = u + s * (w - u);
        const double d2 = dot(p - q, p - q);
        if (d2 < best_d2) {
            best_d2 = d2;
            best.w = {0.0, 0.0, 0.0};
            best.w[k] = 1.0 - s;
            best.w[(k + 1) % 3] = s;
            best.feature = s <= 0.0   ? static_cast<Feature>(4 + k)
                           : s >= 1.0 ? static_cast<Feature>(4 + (k + 1) % 3)
                                      : static_cast<Feature>(1 + k);
        }
    }
    return best;
}

// The cell of the grid with cells 2^l as wide that holds cell `c`.
std::int64_t at_level(std::int64_t c, int l) {
    return c >> l; // NOLINT(bugprone-signed-bitwise): C++20 rounds down, below zero too
}

} // namespace

TrianglePoint closest_on_triangle(Vd p, Vd a, Vd b, Vd c) {
    const Vd ab = b - a;
    const Vd ac = c - a;
    const Vd ap = p - a;
    const double d1 = dot(ab, ap);
    const double d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) {
        return {{1.0, 0.0, 0.0}, Feature::vertex0};
    }
    const Vd bp = p - b;
    const double d3 = dot(ab, bp);
    const double d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) {
        return {{0.0, 1.0, 0.0}, Feature::vertex1};
    }
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        const double den = d1 - d3;
        if (!(den > 0.0)) {
            return closest_on_edges(p, a, b, c);
        }
        const double v = d1 / den;
        return {{1.0 - v, v, 0.0}, Feature::edge0};
    }
    const Vd cp = p - c;
    const double d5 = dot(ab, cp);
    const double d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) {
        return {{0.0, 0.0, 1.0}, Feature::vertex2};
    }
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        const double den = d2 - d6;
        if (!(den > 0.0)) {
            return closest_on_edges(p, a, b, c);
        }
        const double w = d2 / den;
        return {{1.0 - w, 0.0, w}, Feature::edge2};
    }
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        const double den = (d4 - d3) + (d5 - d6);
        if (!(den > 0.0)) {
            return closest_on_edges(p, a, b, c);
        }
        const double w = (d4 - d3) / den;
        return {{0.0, 1.0 - w, w}, Feature::edge1};
    }
    const double sum = va + vb + vc;
    if (!(sum > 0.0) || !std::isfinite(sum)) {
        return closest_on_edges(p, a, b, c);
    }
    const double v = vb / sum;
    const double w = vc / sum;
    return {{1.0 - v - w, v, w}, Feature::face};
}

SegmentPoints closest_on_segments(Vd p0, Vd p1, Vd q0, Vd q1) {
    const Vd d1 = p1 - p0;
    const Vd d2 = q1 - q0;
    const Vd r = p0 - q0;
    const double a = dot(d1, d1);
    const double e = dot(d2, d2);
    const double f = dot(d2, r);
    constexpr double tiny = 1e-30;
    if (a <= tiny && e <= tiny) {
        return {0.0, 0.0};
    }
    if (a <= tiny) {
        return {0.0, std::clamp(f / e, 0.0, 1.0)};
    }
    const double c = dot(d1, r);
    if (e <= tiny) {
        return {std::clamp(-c / a, 0.0, 1.0), 0.0};
    }
    const double b = dot(d1, d2);
    const double denom = a * e - b * b;
    double s = 0.0;
    if (denom > 1e-12 * a * e) {
        s = std::clamp((b * f - c * e) / denom, 0.0, 1.0);
    } else {
        // Parallel: the middle of the overlap of p's segment with q's projected onto it.
        const double t0 = std::clamp(-c / a, 0.0, 1.0);
        const double t1 = std::clamp((b - c) / a, 0.0, 1.0);
        s = 0.5 * (t0 + t1);
    }
    double t = (b * s + f) / e;
    if (t < 0.0) {
        t = 0.0;
        s = std::clamp(-c / a, 0.0, 1.0);
    } else if (t > 1.0) {
        t = 1.0;
        s = std::clamp((b - c) / a, 0.0, 1.0);
    }
    return {s, t};
}

HashGrid::Cell HashGrid::cell_of(Vd p) const {
    return {static_cast<std::int64_t>(std::floor(p.x * inverse_cell_)),
            static_cast<std::int64_t>(std::floor(p.y * inverse_cell_)),
            static_cast<std::int64_t>(std::floor(p.z * inverse_cell_))};
}

std::uint32_t HashGrid::nested_bucket(int level, const Cell& c) const {
    return (hash(c[0], c[1], c[2]) + static_cast<std::uint32_t>(level) * 0x9E3779B9U) &
           nested_mask_;
}

void HashGrid::build(std::span<const Box> boxes, double cell, unsigned w, unsigned count,
                     const std::function<void()>& sync) {
    const std::size_t n = boxes.size();
    if (w == 0) {
        built_ = true;
        inverse_cell_ = 1.0 / cell;
        ranges_.resize(n);
        level_.resize(n);
        parts_.resize(count);
    }
    sync();
    // Each worker's items: their cells and levels (each item in the level whose cells are at
    // least its extent, so it covers at most 2 a side).
    Part& part = parts_[w];
    part = Part{};
    for (std::size_t i = n * w / count; i < n * (w + 1) / count; ++i) {
        Range& r = ranges_[i];
        r = {cell_of(boxes[i].lo), cell_of(boxes[i].hi)};
        const std::int64_t extent =
            std::max({r.hi[0] - r.lo[0], r.hi[1] - r.lo[1], r.hi[2] - r.lo[2]}) + 1;
        int l = 0;
        while (at_level(extent - 1, l) > 0) {
            ++l;
        }
        level_[i] = static_cast<std::uint8_t>(l);
        part.levels |= std::uint64_t{1} << static_cast<unsigned int>(l);
        part.entries += static_cast<std::size_t>((at_level(r.hi[0], l) - at_level(r.lo[0], l) + 1) *
                                                 (at_level(r.hi[1], l) - at_level(r.lo[1], l) + 1) *
                                                 (at_level(r.hi[2], l) - at_level(r.lo[2], l) + 1));
    }
    sync();
    if (w == 0) {
        std::size_t entries = 0;
        levels_ = 0;
        for (const Part& p : parts_) {
            entries += p.entries;
            levels_ |= p.levels;
        }
        std::size_t nested = 16;
        while (nested < 2 * entries) {
            nested *= 2;
        }
        nested_mask_ = static_cast<std::uint32_t>(nested - 1);
        nested_items_.resize(entries);
        // The nested grids, item by item.
        const auto each = [&](const auto& f) {
            for (std::uint32_t i = 0; i < n; ++i) {
                const int l = level_[i];
                const Range& r = ranges_[i];
                for (std::int64_t z = at_level(r.lo[2], l); z <= at_level(r.hi[2], l); ++z) {
                    for (std::int64_t y = at_level(r.lo[1], l); y <= at_level(r.hi[1], l); ++y) {
                        for (std::int64_t x = at_level(r.lo[0], l); x <= at_level(r.hi[0], l);
                             ++x) {
                            f(nested_bucket(l, {x, y, z}), i);
                        }
                    }
                }
            }
        };
        nested_offset_.assign(std::size_t{nested_mask_} + 2, 0);
        each([&](std::uint32_t b, std::uint32_t) { ++nested_offset_[b + 1]; });
        for (std::size_t k = 0; k + 1 < nested_offset_.size(); ++k) {
            nested_offset_[k + 1] += nested_offset_[k];
        }
        fill_.assign(nested_offset_.begin(), nested_offset_.end() - 1);
        each([&](std::uint32_t b, std::uint32_t item) { nested_items_[fill_[b]++] = item; });
    }
    sync();
}

std::span<const std::uint64_t> HashGrid::query(const Box& box, Scratch& s,
                                               std::uint32_t first) const {
    s.found.clear();
    if (!built_) {
        return {};
    }
    if (s.seen.size() != ranges_.size()) {
        s.seen.assign(ranges_.size(), 0);
        s.stamp = 0;
    }
    if (++s.stamp == 0) {
        std::fill(s.seen.begin(), s.seen.end(), 0);
        s.stamp = 1;
    }
    const Cell lo = cell_of(box.lo);
    const Cell hi = cell_of(box.hi);
    if (hi[0] < lo[0] || hi[1] < lo[1] || hi[2] < lo[2]) {
        return {};
    }
    const std::int64_t nx = hi[0] - lo[0] + 1;
    const std::int64_t ny = hi[1] - lo[1] + 1;
    // Items with a cell in the query, keyed by the first such cell in scan order. A bucket also
    // holds items of other cells that hash to it: their cells miss the query's and they are
    // skipped.
    for (int l = 0; l < 64; ++l) {
        if (((levels_ >> static_cast<unsigned int>(l)) & 1U) == 0) {
            continue;
        }
        for (std::int64_t z = at_level(lo[2], l); z <= at_level(hi[2], l); ++z) {
            for (std::int64_t y = at_level(lo[1], l); y <= at_level(hi[1], l); ++y) {
                for (std::int64_t x = at_level(lo[0], l); x <= at_level(hi[0], l); ++x) {
                    const std::uint32_t b = nested_bucket(l, {x, y, z});
                    for (std::uint32_t k = nested_offset_[b]; k < nested_offset_[b + 1]; ++k) {
                        const std::uint32_t item = nested_items_[k];
                        if (item < first || s.seen[item] == s.stamp) {
                            continue;
                        }
                        const Range& r = ranges_[item];
                        if (r.lo[0] > hi[0] || r.hi[0] < lo[0] || r.lo[1] > hi[1] ||
                            r.hi[1] < lo[1] || r.lo[2] > hi[2] || r.hi[2] < lo[2]) {
                            continue;
                        }
                        s.seen[item] = s.stamp;
                        const std::int64_t cx = std::max(r.lo[0], lo[0]) - lo[0];
                        const std::int64_t cy = std::max(r.lo[1], lo[1]) - lo[1];
                        const std::int64_t cz = std::max(r.lo[2], lo[2]) - lo[2];
                        s.found.push_back(
                            static_cast<std::uint64_t>((cz * ny + cy) * nx + cx) << 32U | item);
                    }
                }
            }
        }
    }
    return s.found;
}

void Obstacle::set_triangles(std::vector<std::array<std::uint32_t, 3>> tris, std::size_t vertices) {
    triangles = std::move(tris);
    neighbour.assign(triangles.size(), {no_index, no_index, no_index});
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::pair<std::uint32_t, std::uint32_t>> open;
    for (std::uint32_t t = 0; t < triangles.size(); ++t) {
        for (std::uint32_t k = 0; k < 3; ++k) {
            const std::uint32_t a = triangles[t][k];
            const std::uint32_t b = triangles[t][(k + 1) % 3];
            const auto key = std::minmax(a, b);
            const auto it = open.find(key);
            if (it == open.end()) {
                open.emplace(key, std::pair{t, k});
            } else {
                neighbour[t][k] = it->second.first;
                neighbour[it->second.first][it->second.second] = t;
                open.erase(it);
            }
        }
    }
    face_normal.assign(triangles.size(), Vd{});
    edge_normal.assign(triangles.size(), {});
    vertex_normal.assign(vertices, Vd{});
}

void Obstacle::update_normals() {
    const auto unit = [](Vd v) {
        const double len = length(v);
        return len > 0.0 ? (1.0 / len) * v : Vd{0.0, 1.0, 0.0};
    };
    std::fill(vertex_normal.begin(), vertex_normal.end(), Vd{});
    for (std::size_t t = 0; t < triangles.size(); ++t) {
        const auto& tri = triangles[t];
        const std::array<Vd, 3> p{end[tri[0]], end[tri[1]], end[tri[2]]};
        const Vd n = unit(cross(p[1] - p[0], p[2] - p[0]));
        face_normal[t] = n;
        for (std::size_t k = 0; k < 3; ++k) {
            const Vd u = p[(k + 1) % 3] - p[k];
            const Vd w = p[(k + 2) % 3] - p[k];
            const double lu = length(u);
            const double lw = length(w);
            const double angle = lu > 0.0 && lw > 0.0
                                     ? std::acos(std::clamp(dot(u, w) / (lu * lw), -1.0, 1.0))
                                     : 0.0;
            vertex_normal[tri[k]] = vertex_normal[tri[k]] + angle * n;
        }
    }
    for (Vd& n : vertex_normal) {
        n = unit(n);
    }
    for (std::size_t t = 0; t < triangles.size(); ++t) {
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t other = neighbour[t][k];
            edge_normal[t][k] =
                other == no_index ? face_normal[t] : unit(face_normal[t] + face_normal[other]);
        }
    }
}

ClothTopology build_cloth_topology(const SimMesh& mesh) {
    ClothTopology topo;
    std::vector<std::array<std::uint32_t, 3>> triangle_edges(mesh.triangles.size());
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> index;
    std::vector<std::uint32_t> first; // the lowest-numbered triangle holding each edge
    for (std::uint32_t t = 0; t < mesh.triangles.size(); ++t) {
        for (std::uint32_t k = 0; k < 3; ++k) {
            const std::uint32_t a = mesh.triangles[t][k];
            const std::uint32_t b = mesh.triangles[t][(k + 1) % 3];
            const auto key = std::minmax(a, b);
            const auto [it, added] =
                index.emplace(key, static_cast<std::uint32_t>(topo.edges.size()));
            if (added) {
                topo.edges.push_back({key.first, key.second});
                first.push_back(t);
            }
            triangle_edges[t][k] = it->second;
        }
    }
    // The triangles on either side of each edge: the first, and the other one that holds it.
    topo.neighbour.assign(mesh.triangles.size(), {no_index, no_index, no_index});
    for (std::uint32_t t = 0; t < mesh.triangles.size(); ++t) {
        for (std::uint32_t k = 0; k < 3; ++k) {
            const std::uint32_t other = first[triangle_edges[t][k]];
            if (other == t) {
                continue;
            }
            topo.neighbour[t][k] = other;
            for (std::uint32_t j = 0; j < 3; ++j) {
                if (triangle_edges[other][j] == triangle_edges[t][k]) {
                    topo.neighbour[other][j] = t;
                }
            }
        }
    }
    topo.ring_offset.assign(mesh.positions.size() + 1, 0);
    for (const auto& t : mesh.triangles) {
        for (const std::uint32_t v : t) {
            ++topo.ring_offset[v + 1];
        }
    }
    for (std::size_t v = 0; v < mesh.positions.size(); ++v) {
        topo.ring_offset[v + 1] += topo.ring_offset[v];
    }
    topo.facing.assign(mesh.triangles.size(), 1);
    topo.border.assign(mesh.positions.size(), 0);
    for (std::uint32_t t = 0; t < mesh.triangles.size(); ++t) {
        for (std::uint32_t k = 0; k < 3; ++k) {
            if (topo.neighbour[t][k] == no_index) {
                topo.border[mesh.triangles[t][k]] = 1;
                topo.border[mesh.triangles[t][(k + 1) % 3]] = 1;
            }
        }
    }
    topo.ring.resize(topo.ring_offset.back());
    std::vector<std::uint32_t> fill(topo.ring_offset.begin(), topo.ring_offset.end() - 1);
    for (std::uint32_t t = 0; t < mesh.triangles.size(); ++t) {
        for (std::uint32_t k = 0; k < 3; ++k) {
            topo.ring[fill[mesh.triangles[t][k]]++] = t << 2U | k;
        }
    }
    return topo;
}

void face_pieces(ClothTopology& topo, const SimMesh& mesh, std::span<const Vd> x,
                 const BodyDistance& body) {
    topo.facing.assign(mesh.triangles.size(), 1);
    if (!layered(mesh)) {
        return; // no pair is one-sided
    }
    const Vd origin{mesh.origin.x, mesh.origin.y, mesh.origin.z};
    for (std::size_t p = 0; p + 1 < mesh.piece_triangle_offset.size(); ++p) {
        double sum = 0.0;
        for (std::uint32_t f = mesh.piece_triangle_offset[p]; f < mesh.piece_triangle_offset[p + 1];
             ++f) {
            const auto& t = mesh.triangles[f];
            const Vd area = cross(x[t[1]] - x[t[0]], x[t[2]] - x[t[0]]);
            const Vd c = (1.0 / 3.0) * (x[t[0]] + x[t[1]] + x[t[2]]) + origin;
            const Vec3d world{c.x, c.y, c.z};
            const Vec3d on = body.closest_point(world);
            const Vd away = c - Vd{on.x, on.y, on.z};
            const double d = length(away);
            if (d > 0.0) {
                const double out = body.signed_distance(world) < 0.0 ? -1.0 : 1.0;
                sum += (out / d) * dot(area, away);
            }
        }
        if (sum < 0.0) {
            std::fill(topo.facing.begin() + mesh.piece_triangle_offset[p],
                      topo.facing.begin() + mesh.piece_triangle_offset[p + 1], std::int8_t{-1});
        }
    }
}

static Vd unit(Vd v) {
    const double l = length(v);
    return l > 0.0 ? (1.0 / l) * v : Vd{};
}

// Whether the segment from p to q passes through triangle a, b, c (Moeller-Trumbore).
static bool pierces(Vd p, Vd q, Vd a, Vd b, Vd c) {
    const Vd dir = q - p;
    const Vd e1 = b - a;
    const Vd e2 = c - a;
    const Vd h = cross(dir, e2);
    const double det = dot(e1, h);
    if (std::abs(det) <= flat_crossing * length(dir) * length(e1) * length(e2)) {
        return false;
    }
    const Vd s = p - a;
    const double u = dot(s, h) / det;
    const Vd r = cross(s, e1);
    const double v = dot(dir, r) / det;
    const double t = dot(e2, r) / det;
    return u >= 0.0 && v >= 0.0 && u + v <= 1.0 && t >= 0.0 && t <= 1.0;
}

// Each piece with each other layer whose cloth it passes through.
static std::set<std::pair<std::size_t, std::uint8_t>>
crossed_layers(const ClothTopology& topo, const SimMesh& mesh, std::span<const Vd> x) {
    const auto piece_of = [](std::span<const std::uint32_t> offset, std::uint32_t item) {
        return static_cast<std::size_t>(std::upper_bound(offset.begin(), offset.end(), item) -
                                        offset.begin() - 1);
    };
    std::vector<Box> boxes;
    double edges = 0.0;
    for (const auto& t : mesh.triangles) {
        boxes.push_back(box_of({x[t[0]], x[t[1]], x[t[2]]}, 0.0));
        edges += length(x[t[1]] - x[t[0]]);
    }
    HashGrid grid;
    HashGrid::Scratch scratch;
    grid.build(boxes, std::max(edges / static_cast<double>(boxes.size()), 1e-3), 0, 1, [] {});
    std::set<std::pair<std::size_t, std::uint8_t>> out;
    for (const auto& [a, b] : topo.edges) {
        const std::size_t p = piece_of(mesh.piece_vertex_offset, a);
        for (const std::uint64_t key : grid.query(box_of({x[a], x[b]}, 0.0), scratch)) {
            const auto f = static_cast<std::uint32_t>(key);
            const std::size_t o = piece_of(mesh.piece_triangle_offset, f);
            const auto& t = mesh.triangles[f];
            if (mesh.layers[p] != mesh.layers[o] &&
                pierces(x[a], x[b], x[t[0]], x[t[1]], x[t[2]])) {
                out.emplace(p, mesh.layers[o]);
                out.emplace(o, mesh.layers[p]);
            }
        }
    }
    return out;
}

std::vector<std::uint8_t> started_wrong(const ClothTopology& topo, const SimMesh& mesh,
                                        std::span<const Vd> x) {
    std::vector<std::uint8_t> out(x.size(), 0);
    if (!layered(mesh)) {
        return out;
    }
    const auto pieces = mesh.layers.size();
    const auto position = [&x](std::uint32_t k) { return x[k]; };
    const auto crossed = crossed_layers(topo, mesh, x);
    for (const std::uint8_t layer :
         std::set<std::uint8_t>(mesh.layers.begin(), mesh.layers.end())) {
        BodyMesh others; // the cloth of every other layer
        std::vector<std::uint32_t> triangle;
        std::vector<Box> boxes;
        double edges = 0.0;
        for (const Vd& p : x) {
            others.positions.push_back(
                {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)});
        }
        for (std::size_t p = 0; p < pieces; ++p) {
            for (std::uint32_t f = mesh.piece_triangle_offset[p];
                 mesh.layers[p] != layer && f < mesh.piece_triangle_offset[p + 1]; ++f) {
                const auto& t = mesh.triangles[f];
                others.triangles.push_back(t);
                triangle.push_back(f);
                boxes.push_back(box_of({x[t[0]], x[t[1]], x[t[2]]}, 0.0));
                edges += length(x[t[1]] - x[t[0]]);
            }
        }
        if (triangle.empty()) {
            continue;
        }
        const BodyDistance distance(others);
        HashGrid grid;
        HashGrid::Scratch scratch;
        grid.build(boxes, std::max(edges / static_cast<double>(boxes.size()), 1e-3), 0, 1, [] {});
        for (std::size_t p = 0; p < pieces; ++p) {
            std::vector<std::uint32_t> unknown; // beside the other layers
            std::ptrdiff_t balance = 0; // vertices on the wrong side less those on the right
            // The same, and the vertices, for each other layer they are nearest to.
            std::map<std::uint8_t, std::pair<std::ptrdiff_t, std::vector<std::uint32_t>>> beside;
            for (std::uint32_t i = mesh.piece_vertex_offset[p];
                 mesh.layers[p] == layer && i < mesh.piece_vertex_offset[p + 1]; ++i) {
                const Vec3d q = distance.closest_point({x[i].x, x[i].y, x[i].z});
                // The triangles at the closest point; 10 um covers the float positions' rounding.
                double nearest = infinity;
                std::uint32_t f = no_index;
                TrianglePoint at;
                for (const std::uint64_t key :
                     grid.query(box_of({Vd{q.x, q.y, q.z}}, 1e-5), scratch)) {
                    const std::uint32_t k = triangle[static_cast<std::uint32_t>(key)];
                    const auto& t = mesh.triangles[k];
                    const TrianglePoint c = closest_on_triangle(x[i], x[t[0]], x[t[1]], x[t[2]]);
                    const double d =
                        length(x[i] - (c.w[0] * x[t[0]] + c.w[1] * x[t[1]] + c.w[2] * x[t[2]]));
                    if (d < nearest || (d == nearest && k < f)) {
                        nearest = d;
                        f = k;
                        at = c;
                    }
                }
                if (f == no_index || on_border(topo, mesh.triangles, f, at.feature)) {
                    unknown.push_back(i);
                    continue;
                }
                const auto& t = mesh.triangles[f];
                const Vd on = at.w[0] * x[t[0]] + at.w[1] * x[t[1]] + at.w[2] * x[t[2]];
                const double outside = dot(
                    x[i] - on, cloth_pseudo_normal(topo, mesh.triangles, f, at.feature, position));
                const std::size_t other =
                    static_cast<std::size_t>(std::upper_bound(mesh.piece_triangle_offset.begin(),
                                                              mesh.piece_triangle_offset.end(), f) -
                                             mesh.piece_triangle_offset.begin() - 1);
                out[i] = (layer > mesh.layers[other] ? outside : -outside) < 0.0 ? 1 : 0;
                auto& [side, vertices] = beside[mesh.layers[other]];
                side += out[i] != 0 ? 1 : -1;
                vertices.push_back(i);
            }
            // A piece that passes through no cloth of another layer lies on one side of it. A few
            // vertices near the end of one of its folds may read the other side: most of the
            // vertices nearest to that layer speak for all of them.
            for (const auto& [other, judged] : beside) {
                if (!crossed.contains({p, other})) {
                    for (const std::uint32_t i : judged.second) {
                        out[i] = judged.first > 0 ? 1 : 0;
                    }
                }
            }
            for (const auto& [other, judged] : beside) {
                for (const std::uint32_t i : judged.second) {
                    balance += out[i] != 0 ? 1 : -1;
                }
            }
            for (const std::uint32_t i : unknown) {
                out[i] = balance > 0 ? 1 : 0;
            }
        }
    }
    return out;
}

SeamLines seam_lines(std::size_t vertices, const SimMesh& mesh,
                     std::span<const SewingPair> sewing) {
    std::vector<std::vector<SeamSide>> seams(vertices);
    const auto layer = [&mesh](std::uint32_t v) {
        const auto next =
            std::upper_bound(mesh.piece_vertex_offset.begin(), mesh.piece_vertex_offset.end(), v);
        return mesh.layers[static_cast<std::size_t>(next - mesh.piece_vertex_offset.begin()) - 1];
    };
    for (std::uint32_t k = 0; k < sewing.size(); ++k) {
        const SewingPair& p = sewing[k];
        if (layered(mesh) && layer(p.a) != layer(p.b)) {
            continue;
        }
        seams[p.a].push_back({2 * p.seam, p.b, k});
        seams[p.b].push_back({2 * p.seam + 1, p.a, k});
    }
    SeamLines out;
    out.offset.reserve(vertices + 1);
    out.offset.push_back(0);
    for (const auto& s : seams) {
        out.seams.insert(out.seams.end(), s.begin(), s.end());
        out.offset.push_back(static_cast<std::uint32_t>(out.seams.size()));
    }
    return out;
}

bool joined(std::span<const std::uint32_t> node, std::span<const std::uint32_t> seam_offset,
            std::span<const SeamSide> seams, std::span<const std::uint8_t> latched,
            std::span<const Vd> x, double closed, std::uint32_t a, std::uint32_t b) {
    if (node[a] == node[b]) {
        return true;
    }
    const auto open = [&](std::uint32_t v, const SeamSide& s) {
        return latched[s.pair] == 0 && length(x[v] - x[s.partner]) > closed;
    };
    for (std::uint32_t i = seam_offset[a]; i < seam_offset[a + 1]; ++i) {
        for (std::uint32_t j = seam_offset[b]; j < seam_offset[b + 1]; ++j) {
            if (seams[i].side == (seams[j].side ^ 1U) && (open(a, seams[i]) || open(b, seams[j]))) {
                return true;
            }
        }
    }
    return false;
}

void Detector::prepare(std::span<const Vd> x, const std::vector<std::array<std::uint32_t, 3>>& tris,
                       const ClothTopology& topo, const ClothVertexData& data,
                       const Obstacle& obstacle, bool obstacle_moved,
                       const ProximitySettings& settings, unsigned w, unsigned count,
                       const std::function<void()>& sync) {
    if (w == 0) {
        scratch_.resize(count);
        wrong_.resize(x.size());
        triangle_query_.resize(tris.size());
        triangle_boxes_.resize(tris.size());
        edge_query_.resize(topo.edges.size());
        edge_boxes_.resize(topo.edges.size());
        build_obstacle_ = !obstacle.empty() && (obstacle_moved || !obstacle_built_);
        if (build_obstacle_) {
            obstacle_boxes_.resize(obstacle.triangles.size());
        }
    }
    sync();
    for (auto& r : scratch_[w].records) {
        r.clear();
    }
    for (std::size_t f = tris.size() * w / count; f < tris.size() * (w + 1) / count; ++f) {
        const auto& t = tris[f];
        triangle_query_[f] = std::max({data.query[t[0]], data.query[t[1]], data.query[t[2]]});
        triangle_boxes_[f] = box_of({x[t[0]], x[t[1]], x[t[2]]}, triangle_query_[f]);
    }
    const std::size_t m = topo.edges.size();
    for (std::size_t e = m * w / count; e < m * (w + 1) / count; ++e) {
        const auto& ed = topo.edges[e];
        edge_query_[e] = std::max(data.query[ed[0]], data.query[ed[1]]);
        edge_boxes_[e] = box_of({x[ed[0]], x[ed[1]]}, edge_query_[e]);
    }
    if (build_obstacle_) {
        const std::size_t k = obstacle.triangles.size();
        for (std::size_t f = k * w / count; f < k * (w + 1) / count; ++f) {
            const auto& t = obstacle.triangles[f];
            obstacle_boxes_[f] =
                box_of({obstacle.end[t[0]], obstacle.end[t[1]], obstacle.end[t[2]]}, 0.0);
        }
    }
    sync();
    if (w == 0) {
        // Cell size: the mean cloth edge or the mean triangle query radius, whichever is larger,
        // so a triangle and its query box span a few cells. Summed in order.
        double edge_sum = 0.0;
        for (const auto& e : topo.edges) {
            edge_sum += length(x[e[1]] - x[e[0]]);
        }
        double query_sum = 0.0;
        for (const double q : triangle_query_) {
            query_sum += q;
        }
        cell_ = std::max({m == 0 ? 0.01 : edge_sum / static_cast<double>(m),
                          tris.empty() ? 0.0 : query_sum / static_cast<double>(tris.size()), 1e-3});
        if (build_obstacle_) {
            double obstacle_edges = 0.0;
            for (const auto& t : obstacle.triangles) {
                obstacle_edges += length(obstacle.end[t[1]] - obstacle.end[t[0]]);
            }
            obstacle_cell_ =
                std::max(obstacle_edges / static_cast<double>(obstacle.triangles.size()), 1e-3);
        }
    }
    sync();
    triangles_.build(triangle_boxes_, cell_, w, count, sync);
    if (settings.self) {
        edges_.build(edge_boxes_, cell_, w, count, sync);
    }
    if (build_obstacle_) {
        obstacle_.build(obstacle_boxes_, obstacle_cell_, w, count, sync);
    }
    if (w == 0) {
        obstacle_built_ = !obstacle.empty() && (obstacle_built_ || build_obstacle_);
    }
}

// Calls consider(item) for the items found, nearest box first, until the next box is farther than
// within(): those beyond cannot be nearer than what was found.
template <typename W, typename F>
void nearest_first(const HashGrid& grid, std::span<const std::uint64_t> found, Vd p,
                   std::vector<std::pair<double, std::uint32_t>>& nearest, W&& within,
                   F&& consider) {
    nearest.clear();
    for (const std::uint64_t key : found) {
        const auto item = static_cast<std::uint32_t>(key);
        nearest.emplace_back(grid.gap(p, item), item);
    }
    std::sort(nearest.begin(), nearest.end());
    for (const auto& [gap, item] : nearest) {
        if (gap > within()) {
            break;
        }
        consider(item);
    }
}

// Sets hooked_ from the edges that pass through a triangle of another layer, and tangled_ from
// those that pass through one of their own layer or across a seam they lie on.
void Detector::find_hooked(std::span<const Vd> x,
                           const std::vector<std::array<std::uint32_t, 3>>& tris,
                           const ClothTopology& topo, const ClothVertexData& data,
                           double min_contact, unsigned w, unsigned count,
                           const std::function<void()>& sync) {
    if (w == 0) {
        hooked_.assign(x.size(), 0);
        tangled_.assign(x.size(), 0);
    }
    // Whether edge ab has a vertex on one side of a seam and triangle t one on the other.
    const auto across = [&data](std::uint32_t a, std::uint32_t b,
                                const std::array<std::uint32_t, 3>& t) {
        for (const std::uint32_t u : {a, b}) {
            for (std::uint32_t i = data.seam_offset[u]; i < data.seam_offset[u + 1]; ++i) {
                for (const std::uint32_t v : t) {
                    for (std::uint32_t j = data.seam_offset[v]; j < data.seam_offset[v + 1]; ++j) {
                        if (data.seams[i].side == (data.seams[j].side ^ 1U)) {
                            return true;
                        }
                    }
                }
            }
        }
        return false;
    };
    // One vertex, or sewn to each other and closed: the edge meets the triangle there and passes
    // through nothing.
    const auto touch = [&](std::uint32_t a, std::uint32_t b) {
        return a == b || (data.node[a] == data.node[b] && length(x[a] - x[b]) <= min_contact);
    };
    Scratch& s = scratch_[w];
    s.hooked.clear();
    s.tangled.clear();
    const std::size_t m = topo.edges.size();
    for (std::size_t e = m * w / count; e < m * (w + 1) / count; ++e) {
        const std::uint32_t a = topo.edges[e][0];
        const std::uint32_t b = topo.edges[e][1];
        for (const std::uint64_t key : triangles_.query(box_of({x[a], x[b]}, 0.0), s.cloth)) {
            const auto f = static_cast<std::uint32_t>(key);
            const auto& t = tris[f];
            const bool layers = data.layer[a] != data.layer[t[0]];
            if (!pierces(x[a], x[b], x[t[0]], x[t[1]], x[t[2]])) {
                continue;
            }
            if (layers && any_astray_) {
                s.hooked.insert(s.hooked.end(), {a, b, t[0], t[1], t[2]});
            }
            if ((!layers || across(a, b, t)) && std::none_of(t.begin(), t.end(), [&](auto v) {
                    return touch(a, v) || touch(b, v);
                })) {
                s.tangled.push_back({static_cast<std::uint32_t>(e), f});
            }
        }
    }
    std::sort(s.tangled.begin(), s.tangled.end());
    sync();
    if (w == 0) {
        for (const Scratch& each : scratch_) {
            for (const std::uint32_t v : each.hooked) {
                hooked_[v] = astray_[v];
            }
            for (const auto& [e, f] : each.tangled) {
                for (const std::uint32_t v : topo.edges[e]) {
                    tangled_[v] = 1;
                }
                for (const std::uint32_t v : tris[f]) {
                    tangled_[v] = 1;
                }
            }
        }
    }
}

void Detector::detect(std::span<const Vd> x, const std::vector<std::array<std::uint32_t, 3>>& tris,
                      const ClothTopology& topo, const ClothVertexData& data,
                      const Obstacle& obstacle, bool obstacle_moved,
                      const ProximitySettings& settings, unsigned w, unsigned count,
                      const std::function<void()>& sync, Proximity& out) {
    const std::size_t n = x.size();
    prepare(x, tris, topo, data, obstacle, obstacle_moved, settings, w, count, sync);
    sync();
    find_hooked(x, tris, topo, data, settings.min_contact, w, count, sync);
    sync();
    const auto mean = [&](std::span<const double> values, const std::array<std::uint32_t, 3>& t) {
        return (values[t[0]] + values[t[1]] + values[t[2]]) / 3.0;
    };
    const auto joined = [&](std::uint32_t a, std::uint32_t b) {
        return detail::joined(data.node, data.seam_offset, data.seams, data.latched, x,
                              settings.min_contact, a, b);
    };

    // Whether both are where cloth passes through cloth.
    const auto released = [&](std::uint32_t a, std::uint32_t b) {
        return tangled_[a] != 0 && tangled_[b] != 0;
    };
    const auto apart = [&](std::uint32_t i, std::uint32_t f) {
        return std::none_of(tris[f].begin(), tris[f].end(),
                            [&](std::uint32_t v) { return joined(i, v) || released(i, v); });
    };
    // A contact on an edge or a corner is every triangle's there, and counts once: for the
    // lowest-numbered one vertex i makes pairs with. Its own triangles are none of those, and one
    // of them may well be the lowest: a vertex pressed flat into its own triangle meets the
    // neighbour across that triangle's far edge.
    const auto counts = [&](std::uint32_t i, std::uint32_t f, Feature feature) {
        if (feature == Feature::face) {
            return true;
        }
        if (feature <= Feature::edge2) {
            const std::uint32_t other = topo.neighbour[f][static_cast<std::size_t>(feature) - 1];
            return other > f || !apart(i, other); // no_index is above every triangle
        }
        const std::uint32_t v = tris[f][static_cast<std::size_t>(feature) - 4];
        for (std::uint32_t k = topo.ring_offset[v]; k < topo.ring_offset[v + 1]; ++k) {
            const std::uint32_t other = topo.ring[k] >> 2U;
            if (other >= f) {
                break; // the ring is in triangle order
            }
            if (apart(i, other)) {
                return false;
            }
        }
        return true;
    };

    // Vertex-triangle and vertex-obstacle pairs, vertex by vertex.
    {
        Scratch& s = scratch_[w];
        const std::size_t v0 = n * w / count;
        const std::size_t v1 = n * (w + 1) / count;
        for (std::size_t vi = v0; vi < v1; ++vi) {
            const auto i = static_cast<std::uint32_t>(vi);
            const Vd p = x[i];
            const double q = data.query[i];
            wrong_[i] = 0;
            if (settings.self) {
                s.hits.clear();
                // How near the cloth of another layer joined to the vertex by a seam comes.
                double nearest_joined = infinity;
                for (const std::uint64_t key : triangles_.query(box_of({p}, q), s.cloth)) {
                    const auto f = static_cast<std::uint32_t>(key);
                    const auto& t = tris[f];
                    if (!apart(i, f)) {
                        if (data.layer[i] != data.layer[t[0]]) {
                            const TrianglePoint c =
                                closest_on_triangle(p, x[t[0]], x[t[1]], x[t[2]]);
                            nearest_joined = std::min(
                                nearest_joined, length(p - (c.w[0] * x[t[0]] + c.w[1] * x[t[1]] +
                                                            c.w[2] * x[t[2]])));
                        }
                        continue;
                    }
                    const TrianglePoint c = closest_on_triangle(p, x[t[0]], x[t[1]], x[t[2]]);
                    const Vd on = c.w[0] * x[t[0]] + c.w[1] * x[t[1]] + c.w[2] * x[t[2]];
                    const double d = length(p - on);
                    if (!(d < q + triangle_query_[f])) {
                        continue;
                    }
                    Hit& hit = s.hits.emplace_back();
                    hit.key = key;
                    Record& r = hit.record;
                    r.distance = d;
                    r.pair.kind = PairKind::vf;
                    r.pair.v = {i, t[0], t[1], t[2]};
                    r.pair.triangle = f;
                    r.keep = counts(i, f, c.feature);
                    r.pair.radius = std::max(0.5 * (data.thickness[i] + mean(data.thickness, t)),
                                             settings.min_contact);
                    r.pair.mu = 0.5 * (data.friction_cloth[i] + mean(data.friction_cloth, t));
                    if (data.layer[i] != data.layer[t[0]]) {
                        r.pair.layers = true;
                        // One-sided for the nearest of them only (below).
                        r.pair.side = data.layer[i] > data.layer[t[0]] ? 1 : -1;
                        r.pair.depth = settings.depth_layer;
                        hit.border = on_border(topo, tris, f, c.feature);
                        hit.side = r.pair.side *
                                   dot(p - on,
                                       cloth_pseudo_normal(topo, tris, f, c.feature,
                                                           [&x](std::uint32_t k) { return x[k]; }));
                    }
                }
                // In the scan order of the triangles' first cells in the query.
                std::sort(s.hits.begin(), s.hits.end(),
                          [](const Hit& a, const Hit& b) { return a.key < b.key; });
                // The nearest triangle of another layer, the lowest-numbered of equally near ones.
                const Hit* nearest = nullptr;
                for (const Hit& hit : s.hits) {
                    if (hit.record.pair.side != 0 &&
                        (nearest == nullptr || hit.record.distance < nearest->record.distance ||
                         (hit.record.distance == nearest->record.distance &&
                          hit.key < nearest->key))) {
                        nearest = &hit;
                    }
                }
                // Only the closest point of the other layers says which side of them the vertex
                // is on (by its pseudo-normal); another triangle's normal says nothing for a
                // vertex beside that triangle, and a feature on the border has the vertex beside
                // the cloth. So the nearest pair alone is one-sided, unless it is on the border
                // or a seam joins the vertex to cloth of another layer nearer still (a seam
                // between layers, as a pleat's folds are: there the vertex is beside the other
                // layer, and the triangles at the seam make no pairs with it); the vertex's other
                // pairs with other layers are plain contact. A vertex on the wrong side must be
                // free to cross back: its nearest pair does not limit its bound, its other pairs
                // with other layers are dropped, and edges through it make no pairs with other
                // layers. That is only for cloth that started there: contact lets nothing through,
                // so any other vertex came to the wrong side round an edge of the cloth, and it
                // goes back the same way, in plain contact. Cloth that started there is free too
                // while it still crosses the other layer: halfway back, the two can hook through
                // each other with every vertex on the right side of the triangle nearest to it,
                // and plain contact would hold the hook for good.
                const bool judged = nearest != nullptr && !nearest->border &&
                                    nearest->record.distance < nearest_joined;
                const bool sided = judged && (nearest->side >= 0.0 || astray_[i] != 0);
                const bool wrong = hooked_[i] != 0 || (sided && nearest->side < 0.0);
                wrong_[i] = wrong ? 1 : 0;
                for (const Hit& hit : s.hits) {
                    Record r = hit.record;
                    if (r.pair.side != 0) {
                        if (sided && &hit == nearest) {
                            if (wrong) {
                                r.distance = infinity;
                            }
                        } else if (wrong) {
                            continue;
                        } else {
                            r.pair.side = 0;
                        }
                    }
                    s.records[0].push_back(r);
                }
            }
            if (!obstacle.empty()) {
                // The query radius covers a move relative to the rest of the cloth; the body
                // stands apart from that, so its reach adds the vertex's own predicted move.
                const double reach =
                    q + settings.depth_obstacle +
                    (data.predicted.empty() ? 0.0 : 3.0 * length(data.predicted[i]));
                double best = infinity;
                std::uint32_t best_f = no_index;
                // The nearest triangle within the reach, the lowest-numbered of equally near ones,
                // in any order: what a query finds beyond the reach never wins.
                const auto consider = [&](std::uint32_t f) {
                    const auto& t = obstacle.triangles[f];
                    const TrianglePoint c = closest_on_triangle(
                        p, obstacle.end[t[0]], obstacle.end[t[1]], obstacle.end[t[2]]);
                    const Vd on = c.w[0] * obstacle.end[t[0]] + c.w[1] * obstacle.end[t[1]] +
                                  c.w[2] * obstacle.end[t[2]];
                    const double d = length(p - on);
                    if (d < reach && (d < best || (d == best && f < best_f))) {
                        best = d;
                        best_f = f;
                    }
                };
                // Near triangles first: one with no cell within `near` of p is farther than that,
                // so the whole reach is searched only when none nearer turns up. Every triangle
                // within the reach has a cell in its query.
                const double near = std::min(reach, 2.0 * obstacle_cell_);
                nearest_first(
                    obstacle_, obstacle_.query(box_of({p}, near), s.obstacle), p, s.nearest,
                    [&] { return best; }, consider);
                if (!(best < near - 1e-6 * obstacle_cell_)) {
                    nearest_first(
                        obstacle_, obstacle_.query(box_of({p}, reach), s.obstacle), p, s.nearest,
                        [&] { return best; }, consider);
                }
                if (best_f != no_index) {
                    Record r;
                    r.pair.kind = PairKind::vb;
                    r.pair.v = {i, no_index, no_index, no_index};
                    r.pair.obstacle = best_f;
                    r.pair.radius = std::max(data.thickness[i], settings.min_contact);
                    r.pair.depth = settings.depth_obstacle;
                    r.pair.mu = data.friction_body[i];
                    r.distance = infinity;
                    r.keep = true;
                    s.records[0].push_back(r);
                }
            }
        }
    }
    // Edge-edge pairs, each once, from its lower-numbered edge, once every vertex's side is known.
    sync();
    if (settings.self) {
        const std::size_t m = topo.edges.size();
        {
            Scratch& s = scratch_[w];
            auto tangle = s.tangled.begin(); // the same edges, in the same order
            for (std::size_t e1 = m * w / count; e1 < m * (w + 1) / count; ++e1) {
                const auto& a = topo.edges[e1];
                // Where an edge passes through a triangle, it is moved along it the way that
                // shortens the line in which the two sheets cross (Volino and Magnenat-Thalmann
                // 2006). Inside a sheet the triangles on either side of the edge pull against each
                // other; where the line ends, on a border, nothing does, and it is drawn in from
                // there.
                for (; tangle != s.tangled.end() && (*tangle)[0] == e1; ++tangle) {
                    const auto& t = tris[(*tangle)[1]];
                    const Vd normal = unit(cross(x[t[1]] - x[t[0]], x[t[2]] - x[t[0]]));
                    const Vd along = unit(x[a[1]] - x[a[0]]);
                    const double rise = dot(along, normal);
                    Vd pull{};
                    for (std::uint32_t k = topo.ring_offset[a[0]]; k < topo.ring_offset[a[0] + 1];
                         ++k) {
                        const auto& g = tris[topo.ring[k] >> 2U];
                        if (std::find(g.begin(), g.end(), a[1]) == g.end()) {
                            continue;
                        }
                        const std::uint32_t third = g[0] ^ g[1] ^ g[2] ^ a[0] ^ a[1];
                        const Vd in = x[third] - x[a[0]];
                        // Into triangle g from the edge, along the line it shares with t.
                        Vd line = unit(cross(normal, cross(along, in)));
                        if (dot(line, in - dot(in, along) * along) < 0.0) {
                            line = -1.0 * line;
                        }
                        pull = pull + line;
                        if (rise != 0.0) {
                            pull = pull - (2.0 * dot(along, line) / rise) * normal;
                        }
                    }
                    const double size = length(pull);
                    if (!(size > 0.1)) {
                        continue;
                    }
                    const double from = dot(x[a[0]] - x[t[0]], normal);
                    const double to = dot(x[a[1]] - x[t[0]], normal);
                    Record r;
                    r.distance = infinity;
                    r.keep = true;
                    r.pair.kind = PairKind::vf;
                    r.pair.v = {std::abs(from) <= std::abs(to) ? a[0] : a[1], t[0], t[1], t[2]};
                    r.pair.triangle = (*tangle)[1];
                    r.pair.radius = settings.min_contact;
                    r.pair.drawn = true;
                    r.pair.draw = (1.0 / size) * pull;
                    s.records[1].push_back(r);
                }
                s.hits.clear();
                for (const std::uint64_t key :
                     edges_.query(box_of({x[a[0]], x[a[1]]}, edge_query_[e1]), s.cloth,
                                  static_cast<std::uint32_t>(e1 + 1))) {
                    const auto e2 = static_cast<std::uint32_t>(key);
                    {
                        const auto& b = topo.edges[e2];
                        const auto meet = [&](std::uint32_t i, std::uint32_t j) {
                            return joined(i, j) || released(i, j);
                        };
                        if (meet(a[0], b[0]) || meet(a[0], b[1]) || meet(a[1], b[0]) ||
                            meet(a[1], b[1])) {
                            continue;
                        }
                        if (data.layer[a[0]] != data.layer[b[0]] &&
                            (wrong_[a[0]] != 0 || wrong_[a[1]] != 0 || wrong_[b[0]] != 0 ||
                             wrong_[b[1]] != 0)) {
                            continue;
                        }
                        const SegmentPoints sp =
                            closest_on_segments(x[a[0]], x[a[1]], x[b[0]], x[b[1]]);
                        const Vd pa = x[a[0]] + sp.s * (x[a[1]] - x[a[0]]);
                        const Vd pb = x[b[0]] + sp.t * (x[b[1]] - x[b[0]]);
                        const double d = length(pa - pb);
                        if (!(d < edge_query_[e1] + edge_query_[e2])) {
                            continue;
                        }
                        Hit& hit = s.hits.emplace_back();
                        hit.key = key;
                        Record& r = hit.record;
                        r.distance = d;
                        r.pair.kind = PairKind::ee;
                        r.pair.layers = data.layer[a[0]] != data.layer[b[0]];
                        r.pair.v = {a[0], a[1], b[0], b[1]};
                        r.keep = sp.s > 0.0 && sp.s < 1.0 && sp.t > 0.0 && sp.t < 1.0;
                        const double ta = 0.5 * (data.thickness[a[0]] + data.thickness[a[1]]);
                        const double tb = 0.5 * (data.thickness[b[0]] + data.thickness[b[1]]);
                        r.pair.radius = std::max(0.5 * (ta + tb), settings.min_contact);
                        r.pair.mu = 0.25 * (data.friction_cloth[a[0]] + data.friction_cloth[a[1]] +
                                            data.friction_cloth[b[0]] + data.friction_cloth[b[1]]);
                    }
                }
                // In the scan order of the edges' first cells in the query.
                std::sort(s.hits.begin(), s.hits.end(),
                          [](const Hit& x, const Hit& y) { return x.key < y.key; });
                for (const Hit& hit : s.hits) {
                    s.records[1].push_back(hit.record);
                }
            }
        }
    }
    // Obstacle vertices through cloth triangles, vertex by vertex.
    if (!obstacle.empty()) {
        const std::size_t m = obstacle.end.size();
        {
            Scratch& s = scratch_[w];
            for (std::size_t qi = m * w / count; qi < m * (w + 1) / count; ++qi) {
                const Vd q = obstacle.end[qi];
                const Vd normal = obstacle.vertex_normal[qi];
                const std::span<const std::uint64_t> found =
                    triangles_.query(box_of({q}, settings.depth_obstacle_face), s.cloth);
                // One pair for each layer of cloth on it, lowest layer first.
                constexpr int none = std::numeric_limits<std::uint8_t>::max() + 1;
                for (int layer = -1;;) {
                    int next = none;
                    for (const std::uint64_t key : found) {
                        const int of = data.layer[tris[static_cast<std::uint32_t>(key)][0]];
                        if (of > layer && of < next) {
                            next = of;
                        }
                    }
                    if (next == none) {
                        break;
                    }
                    layer = next;
                    double best = infinity;
                    std::uint32_t best_f = no_index;
                    double best_signed = 0.0;
                    // The layer's nearest triangle within the query (its depth plus the triangle's
                    // query radius, as the grid's boxes are), the lowest-numbered of equally near
                    // ones, in any order: what a query finds beyond that never wins.
                    const auto consider = [&](std::uint32_t f) {
                        const auto& t = tris[f];
                        if (data.layer[t[0]] != layer) {
                            return;
                        }
                        const TrianglePoint c = closest_on_triangle(q, x[t[0]], x[t[1]], x[t[2]]);
                        const Vd on = c.w[0] * x[t[0]] + c.w[1] * x[t[1]] + c.w[2] * x[t[2]];
                        const double d = length(on - q);
                        if (d < settings.depth_obstacle_face + triangle_query_[f] &&
                            (d < best || (d == best && f < best_f))) {
                            best = d;
                            best_f = f;
                            best_signed = dot(on - q, normal) >= 0.0 ? d : -d;
                        }
                    };
                    nearest_first(triangles_, found, q, s.nearest, [&] { return best; }, consider);
                    if (best_f == no_index || !(best_signed > -settings.depth_obstacle_face) ||
                        !(best_signed < triangle_query_[best_f])) {
                        continue;
                    }
                    const auto& t = tris[best_f];
                    Record r;
                    r.pair.kind = PairKind::bf;
                    r.pair.v = {t[0], t[1], t[2], no_index};
                    r.pair.obstacle = static_cast<std::uint32_t>(qi);
                    r.pair.radius = std::max(mean(data.thickness, t), settings.min_contact);
                    r.pair.depth = settings.depth_obstacle_face;
                    r.pair.mu = mean(data.friction_body, t);
                    r.distance = infinity;
                    r.keep = true;
                    s.records[2].push_back(r);
                }
            }
        }
    }
    sync();
    finish(n, data, settings, w, count, sync, out);
}

// Bounds and pairs over the records in their order: phase by phase and worker by worker, which
// is the order of the vertices, edges and obstacle vertices whatever the worker count. Every
// worker calls it; the work splits into ranges of that order, and what depends on the order (the
// replaced predictions, the pairs) is done in it.
void Detector::finish(std::size_t n, const ClothVertexData& data, const ProximitySettings& settings,
                      unsigned w, unsigned count, const std::function<void()>& sync,
                      Proximity& out) {
    if (w == 0) {
        segments_.clear();
        segment_start_.assign(1, 0);
        for (std::size_t phase = 0; phase < 3; ++phase) {
            for (Scratch& s : scratch_) {
                segments_.push_back(&s.records[phase]);
                segment_start_.push_back(segment_start_.back() + s.records[phase].size());
            }
        }
        out.reference.resize(n);
        out.bound.resize(n);
        least_.resize(count * n);
        chosen_.resize(segment_start_.back());
        kept_.resize(count);
        kinds_.resize(count);
    }
    sync();
    const std::size_t total = segment_start_.back();
    const std::size_t r0 = total * w / count;
    const std::size_t r1 = total * (w + 1) / count;
    // Calls f(index, record) for the records [first, last) of the order.
    const auto each = [this](std::size_t first, std::size_t last, const auto& f) {
        auto seg = static_cast<std::size_t>(
            std::upper_bound(segment_start_.begin(), segment_start_.end(), first) -
            segment_start_.begin() - 1);
        for (std::size_t r = first; r < last; ++seg) {
            const std::vector<Record>& records = *segments_[seg];
            const std::size_t end = std::min(last, segment_start_[seg + 1]);
            for (; r < end; ++r) {
                f(r, records[r - segment_start_[seg]]);
            }
        }
    };
    const bool predicted = !data.predicted.empty();
    // The largest difference between the reference moves of the pair's two sides: how much the
    // references alone could close its gap. Without predictions every reference is zero.
    const auto spread = [&out, predicted](const ContactPair& p) {
        if (!predicted) {
            return 0.0;
        }
        const std::size_t split = p.kind == PairKind::vf ? 1 : 2;
        double most = 0.0;
        for (std::size_t a = 0; a < split; ++a) {
            for (std::size_t b = split; b < 4; ++b) {
                if (p.v[b] != no_index) {
                    most = std::max(most, length(out.reference[p.v[a]] - out.reference[p.v[b]]));
                }
            }
        }
        return most;
    };
    const auto [v0, v1] = std::pair{n * w / count, n * (w + 1) / count};
    for (std::size_t i = v0; i < v1; ++i) {
        out.reference[i] = predicted ? data.predicted[i] : Vd{};
    }
    sync();
    // Predictions that would close a gap by half or more are replaced by the common move for
    // every vertex of the pair, sweeping the records in order until a sweep replaces none. Only
    // predictions are replaced, so this ends.
    if (predicted) {
        const auto closes = [&](const Record& r) {
            return r.distance < infinity && spread(r.pair) > 0.5 * r.distance;
        };
        // Each record's verdict against the predictions alone.
        each(r0, r1, [&](std::size_t r, const Record& rec) { chosen_[r] = closes(rec) ? 1 : 0; });
        sync();
        if (w == 0) {
            // A record's verdict changes only when one of its vertices has been replaced since
            // it was last judged (at sweep p, record r: time p * total + r; before the sweeps,
            // the verdict above). A record that closed then has every vertex replaced, so judged
            // again it would not; one that did not and whose vertices are unchanged would not
            // either. Judging only the others replaces exactly what full sweeps would.
            constexpr std::uint64_t never = std::numeric_limits<std::uint64_t>::max();
            replaced_at_.assign(n, never);
            bool replaced = true;
            for (std::uint64_t sweep = 0; replaced; ++sweep) {
                replaced = false;
                each(0, total, [&](std::size_t r, const Record& rec) {
                    if (!(rec.distance < infinity)) {
                        return;
                    }
                    const std::uint64_t now = sweep * total + r;
                    bool changed = false;
                    for (const std::uint32_t v : rec.pair.v) {
                        if (v != no_index && replaced_at_[v] != never &&
                            (sweep == 0 || replaced_at_[v] > now - total)) {
                            changed = true;
                        }
                    }
                    const bool close = changed ? closes(rec) : (sweep == 0 && chosen_[r] != 0);
                    if (!close) {
                        return;
                    }
                    for (const std::uint32_t v : rec.pair.v) {
                        if (v != no_index && replaced_at_[v] == never) {
                            out.reference[v] = data.common;
                            replaced_at_[v] = now;
                            replaced = true;
                        }
                    }
                });
            }
        }
        sync();
    }
    // Each vertex of a pair moves at most gamma (distance - spread) from its reference, gamma
    // under one half, so the gap stays open. An undetected pair is at least the two query radii
    // apart, and each of its vertices departs at most 0.4 of its own radius from its reference,
    // which departs from the common move by at most a third of it. Each worker takes the least
    // over its records; the least of those does not depend on how they were split.
    double* least = least_.data() + w * n;
    std::fill(least, least + n, infinity);
    each(r0, r1, [&](std::size_t, const Record& r) {
        if (r.distance < infinity) {
            const double slack = r.distance - spread(r.pair);
            for (const std::uint32_t v : r.pair.v) {
                if (v != no_index) {
                    least[v] = std::min(least[v], slack);
                }
            }
        }
    });
    sync();
    for (std::size_t i = v0; i < v1; ++i) {
        double b = data.query[i];
        for (unsigned k = 0; k < count; ++k) {
            b = std::min(b, least_[k * n + i]);
        }
        out.bound[i] = b * settings.gamma;
    }
    sync();
    // A cloth pair whose gap cannot close to its contact radius within the bounds limits them
    // but is not a contact pair.
    const auto reachable = [&](const Record& r) {
        if (!(r.distance < infinity)) {
            return true;
        }
        const std::size_t split = r.pair.kind == PairKind::vf ? 1 : 2;
        double side_a = 0.0;
        double side_b = 0.0;
        for (std::size_t k = 0; k < 4; ++k) {
            if (r.pair.v[k] != no_index) {
                double& side = k < split ? side_a : side_b;
                side = std::max(side, out.bound[r.pair.v[k]]);
            }
        }
        return r.distance - spread(r.pair) - side_a - side_b < r.pair.radius;
    };
    std::size_t kept = 0;
    each(r0, r1, [&](std::size_t r, const Record& rec) {
        chosen_[r] = rec.keep && reachable(rec) ? 1 : 0;
        kept += chosen_[r];
    });
    kept_[w] = kept;
    sync();
    if (w == 0) {
        std::size_t all = 0;
        for (unsigned k = 0; k < count; ++k) {
            all += std::exchange(kept_[k], all);
        }
        out.pairs.resize(all);
    }
    sync();
    std::array<std::uint32_t, 4> kinds{};
    std::size_t at = kept_[w];
    each(r0, r1, [&](std::size_t r, const Record& rec) {
        if (chosen_[r] != 0) {
            out.pairs[at++] = rec.pair;
            ++kinds[static_cast<std::size_t>(rec.pair.kind)];
        }
    });
    kinds_[w] = kinds;
    sync();
    if (w == 0) {
        out.vf = out.ee = out.vb = out.bf = 0;
        for (unsigned k = 0; k < count; ++k) {
            out.vf += kinds_[k][static_cast<std::size_t>(PairKind::vf)];
            out.ee += kinds_[k][static_cast<std::size_t>(PairKind::ee)];
            out.vb += kinds_[k][static_cast<std::size_t>(PairKind::vb)];
            out.bf += kinds_[k][static_cast<std::size_t>(PairKind::bf)];
        }
        out.offset.assign(n + 1, 0);
        for (const ContactPair& p : out.pairs) {
            for (const std::uint32_t v : p.v) {
                if (v != no_index) {
                    ++out.offset[v + 1];
                }
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            out.offset[i + 1] += out.offset[i];
        }
        out.incidence.assign(out.offset[n], {});
        std::vector<std::uint32_t> fill(out.offset.begin(), out.offset.end() - 1);
        for (std::uint32_t k = 0; k < out.pairs.size(); ++k) {
            for (std::uint32_t j = 0; j < 4; ++j) {
                const std::uint32_t v = out.pairs[k].v[j];
                if (v != no_index) {
                    out.incidence[fill[v]++] = {k, j};
                }
            }
        }
    }
    sync();
}

int contact_substeps(int asked, int iterations, int finer, std::span<const Vd> now,
                     std::span<const Vd> to, std::span<const Vd> cloth) {
    // Near is in the same coarse cell as some cloth, or in one next to it.
    constexpr double cell = 0.1; // m
    const auto key = [](Vd p, int dx, int dy, int dz) {
        const auto at = [](double v, int d) {
            return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(v / cell)) + d +
                                              std::int64_t{1048576}) & // 2^20
                   0x1FFFFFU;
        };
        return at(p.x, dx) << 42U | at(p.y, dy) << 21U | at(p.z, dz);
    };
    std::unordered_set<std::uint64_t> covered;
    for (const Vd& p : cloth) {
        covered.insert(key(p, 0, 0, 0));
    }
    std::unordered_set<std::uint64_t> near;
    for (const Vd& p : cloth) {
        if (covered.erase(key(p, 0, 0, 0)) == 0) {
            continue; // its cell is done
        }
        for (int k = 0; k < 27; ++k) {
            near.insert(key(p, k % 3 - 1, k / 3 % 3 - 1, k / 9 - 1));
        }
    }
    double most = 0.0;
    for (std::size_t j = 0; j < now.size(); ++j) {
        if (const double move = length(to[j] - now[j]);
            move > most &&
            (near.contains(key(now[j], 0, 0, 0)) || near.contains(key(to[j], 0, 0, 0)))) {
            most = move;
        }
    }
    const double step =
        std::min(move_per_substep, move_per_iteration * std::max(1, iterations)) / finer;
    return std::max(asked, static_cast<int>(std::ceil(most / step)));
}

} // namespace fuail::sim::detail
