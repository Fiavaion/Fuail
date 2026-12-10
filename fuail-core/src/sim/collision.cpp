// Proximity detection for cloth contact (ADR 0008). See collision.hpp.
#include "collision.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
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

std::array<std::int64_t, 3> HashGrid::cell_of(Vd p) const {
    return {static_cast<std::int64_t>(std::floor(p.x * inverse_cell_)),
            static_cast<std::int64_t>(std::floor(p.y * inverse_cell_)),
            static_cast<std::int64_t>(std::floor(p.z * inverse_cell_))};
}

void HashGrid::build(std::span<const Box> boxes, double cell) {
    inverse_cell_ = 1.0 / cell;
    items_count_ = boxes.size();
    std::size_t total = 0;
    for (const Box& b : boxes) {
        const auto lo = cell_of(b.lo);
        const auto hi = cell_of(b.hi);
        total += static_cast<std::size_t>((hi[0] - lo[0] + 1) * (hi[1] - lo[1] + 1) *
                                          (hi[2] - lo[2] + 1));
    }
    std::size_t size = 16;
    while (size < 2 * total) {
        size *= 2;
    }
    mask_ = static_cast<std::uint32_t>(size - 1);
    offset_.assign(size + 1, 0);
    const auto each = [&](const auto& f) {
        for (std::uint32_t i = 0; i < boxes.size(); ++i) {
            const auto lo = cell_of(boxes[i].lo);
            const auto hi = cell_of(boxes[i].hi);
            for (std::int64_t z = lo[2]; z <= hi[2]; ++z) {
                for (std::int64_t y = lo[1]; y <= hi[1]; ++y) {
                    for (std::int64_t x = lo[0]; x <= hi[0]; ++x) {
                        f(hash(x, y, z) & mask_, i);
                    }
                }
            }
        }
    };
    each([&](std::uint32_t bucket, std::uint32_t) { ++offset_[bucket + 1]; });
    for (std::size_t k = 0; k < size; ++k) {
        offset_[k + 1] += offset_[k];
    }
    entries_.assign(total, 0);
    std::vector<std::uint32_t> fill(offset_.begin(), offset_.end() - 1);
    each([&](std::uint32_t bucket, std::uint32_t item) { entries_[fill[bucket]++] = item; });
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
    topo.vertex_owner.assign(mesh.positions.size(), no_index);
    topo.triangle_edges.assign(mesh.triangles.size(), {});
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> index;
    for (std::uint32_t t = 0; t < mesh.triangles.size(); ++t) {
        for (std::uint32_t k = 0; k < 3; ++k) {
            const std::uint32_t a = mesh.triangles[t][k];
            const std::uint32_t b = mesh.triangles[t][(k + 1) % 3];
            if (topo.vertex_owner[a] == no_index) {
                topo.vertex_owner[a] = t;
            }
            const auto key = std::minmax(a, b);
            const auto [it, added] =
                index.emplace(key, static_cast<std::uint32_t>(topo.edges.size()));
            if (added) {
                topo.edges.push_back({key.first, key.second});
                topo.edge_owner.push_back(t);
            }
            topo.triangle_edges[t][k] = it->second;
        }
    }
    return topo;
}

std::vector<std::uint32_t> seam_ids(std::size_t vertices, std::span<const SewingPair> sewing,
                                    const ClothTopology& topo) {
    std::vector<std::uint32_t> parent(vertices);
    std::iota(parent.begin(), parent.end(), 0U);
    const auto root = [&](std::uint32_t v) {
        while (parent[v] != v) {
            parent[v] = parent[parent[v]];
            v = parent[v];
        }
        return v;
    };
    const auto join = [&](std::uint32_t a, std::uint32_t b) {
        const std::uint32_t ra = root(a);
        const std::uint32_t rb = root(b);
        parent[std::max(ra, rb)] = std::min(ra, rb);
    };
    std::vector<std::uint8_t> sewn(vertices, 0);
    for (const SewingPair& p : sewing) {
        sewn[p.a] = 1;
        sewn[p.b] = 1;
        join(p.a, p.b);
    }
    for (const auto& e : topo.edges) {
        if (sewn[e[0]] != 0 && sewn[e[1]] != 0) {
            join(e[0], e[1]);
        }
    }
    std::vector<std::uint32_t> seam(vertices, no_index);
    for (std::uint32_t v = 0; v < vertices; ++v) {
        if (sewn[v] != 0) {
            seam[v] = root(v);
        }
    }
    return seam;
}

void Detector::prepare(std::span<const Vd> x, const std::vector<std::array<std::uint32_t, 3>>& tris,
                       const ClothTopology& topo, const ClothVertexData& data,
                       const Obstacle& obstacle, bool obstacle_moved,
                       const ProximitySettings& settings, unsigned count) {
    scratch_.resize(count);
    wrong_.resize(x.size());
    for (Scratch& s : scratch_) {
        for (auto& r : s.records) {
            r.clear();
        }
    }
    // Cell size: the mean cloth edge or the mean triangle query radius, whichever is larger, so
    // a triangle and its query box span a few cells.
    double edge_sum = 0.0;
    for (const auto& e : topo.edges) {
        edge_sum += length(x[e[1]] - x[e[0]]);
    }
    triangle_query_.resize(tris.size());
    boxes_.resize(tris.size());
    double query_sum = 0.0;
    for (std::size_t f = 0; f < tris.size(); ++f) {
        const auto& t = tris[f];
        triangle_query_[f] = std::max({data.query[t[0]], data.query[t[1]], data.query[t[2]]});
        boxes_[f] = box_of({x[t[0]], x[t[1]], x[t[2]]}, triangle_query_[f]);
        query_sum += triangle_query_[f];
    }
    const double cell =
        std::max({topo.edges.empty() ? 0.01 : edge_sum / static_cast<double>(topo.edges.size()),
                  tris.empty() ? 0.0 : query_sum / static_cast<double>(tris.size()), 1e-3});
    triangles_.build(boxes_, cell);
    edge_query_.resize(topo.edges.size());
    boxes_.resize(topo.edges.size());
    for (std::size_t e = 0; e < topo.edges.size(); ++e) {
        const auto& ed = topo.edges[e];
        edge_query_[e] = std::max(data.query[ed[0]], data.query[ed[1]]);
        boxes_[e] = box_of({x[ed[0]], x[ed[1]]}, edge_query_[e]);
    }
    if (settings.self) {
        edges_.build(boxes_, cell);
    }
    if (!obstacle.empty() && (obstacle_moved || !obstacle_built_)) {
        boxes_.resize(obstacle.triangles.size());
        double obstacle_edges = 0.0;
        for (std::size_t f = 0; f < obstacle.triangles.size(); ++f) {
            const auto& t = obstacle.triangles[f];
            boxes_[f] = box_of({obstacle.end[t[0]], obstacle.end[t[1]], obstacle.end[t[2]]}, 0.0);
            obstacle_edges += length(obstacle.end[t[1]] - obstacle.end[t[0]]);
        }
        obstacle_.build(boxes_, std::max(obstacle_edges / obstacle.triangles.size(), 1e-3));
        obstacle_built_ = true;
    }
    if (obstacle.empty()) {
        obstacle_built_ = false;
    }
}

void Detector::detect(std::span<const Vd> x, const std::vector<std::array<std::uint32_t, 3>>& tris,
                      const ClothTopology& topo, const ClothVertexData& data,
                      const Obstacle& obstacle, bool obstacle_moved,
                      const ProximitySettings& settings, unsigned w, unsigned count,
                      const std::function<void()>& sync, Proximity& out) {
    const std::size_t n = x.size();
    if (w == 0) {
        prepare(x, tris, topo, data, obstacle, obstacle_moved, settings, count);
    }
    sync();
    const auto mean = [&](std::span<const double> values, const std::array<std::uint32_t, 3>& t) {
        return (values[t[0]] + values[t[1]] + values[t[2]]) / 3.0;
    };
    // Vertices of one seam meet along it: no pair between them, whichever is sewn to which.
    const auto same_node = [&](std::uint32_t a, std::uint32_t b) {
        return data.node[a] == data.node[b] ||
               (data.seam[a] != no_index && data.seam[a] == data.seam[b]);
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
                const std::size_t first = s.records[0].size();
                double nearest_other = infinity; // the nearest triangle of another layer
                double nearest_side = 1.0;
                triangles_.query(box_of({p}, q), s.seen, s.stamp, [&](std::uint32_t f) {
                    const auto& t = tris[f];
                    if (same_node(i, t[0]) || same_node(i, t[1]) || same_node(i, t[2])) {
                        return;
                    }
                    const TrianglePoint c = closest_on_triangle(p, x[t[0]], x[t[1]], x[t[2]]);
                    const Vd on = c.w[0] * x[t[0]] + c.w[1] * x[t[1]] + c.w[2] * x[t[2]];
                    const double d = length(p - on);
                    if (!(d < q + triangle_query_[f])) {
                        return;
                    }
                    Record r;
                    r.distance = d;
                    r.pair.kind = PairKind::vf;
                    r.pair.v = {i, t[0], t[1], t[2]};
                    const auto feature = static_cast<std::size_t>(c.feature);
                    r.keep = feature == 0 ||
                             (feature <= 3 &&
                              topo.edge_owner[topo.triangle_edges[f][feature - 1]] == f) ||
                             (feature >= 4 && topo.vertex_owner[t[feature - 4]] == f);
                    r.pair.radius = std::max(0.5 * (data.thickness[i] + mean(data.thickness, t)),
                                             settings.min_contact);
                    r.pair.mu = 0.5 * (data.friction_cloth[i] + mean(data.friction_cloth, t));
                    if (data.layer[i] != data.layer[t[0]]) {
                        // One-sided between layers (ADR 0008).
                        r.pair.side = data.layer[i] > data.layer[t[0]] ? 1 : -1;
                        r.pair.depth = settings.depth_layer;
                        if (d < nearest_other) {
                            nearest_other = d;
                            nearest_side = r.pair.side *
                                           dot(p - on, cross(x[t[1]] - x[t[0]], x[t[2]] - x[t[0]]));
                        }
                    }
                    s.records[0].push_back(r);
                });
                // A vertex on the wrong side of the nearest other layer must be free to cross
                // back: its pairs with other layers do not limit its bound, and edges through it
                // make no pairs with other layers.
                if (nearest_side < 0.0) {
                    wrong_[i] = 1;
                    for (std::size_t k = first; k < s.records[0].size(); ++k) {
                        if (s.records[0][k].pair.side != 0) {
                            s.records[0][k].distance = infinity;
                        }
                    }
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
                obstacle_.query(
                    box_of({p}, reach), s.obstacle_seen, s.obstacle_stamp, [&](std::uint32_t f) {
                        const auto& t = obstacle.triangles[f];
                        const TrianglePoint c = closest_on_triangle(
                            p, obstacle.end[t[0]], obstacle.end[t[1]], obstacle.end[t[2]]);
                        const Vd on = c.w[0] * obstacle.end[t[0]] + c.w[1] * obstacle.end[t[1]] +
                                      c.w[2] * obstacle.end[t[2]];
                        const double d = length(p - on);
                        if (d < best || (d == best && f < best_f)) {
                            best = d;
                            best_f = f;
                        }
                    });
                if (best_f != no_index && best < reach) {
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
            for (std::size_t e1 = m * w / count; e1 < m * (w + 1) / count; ++e1) {
                const auto& a = topo.edges[e1];
                edges_.query(
                    box_of({x[a[0]], x[a[1]]}, edge_query_[e1]), s.seen, s.stamp,
                    [&](std::uint32_t e2) {
                        if (e2 <= e1) {
                            return;
                        }
                        const auto& b = topo.edges[e2];
                        if (same_node(a[0], b[0]) || same_node(a[0], b[1]) ||
                            same_node(a[1], b[0]) || same_node(a[1], b[1])) {
                            return;
                        }
                        if (data.layer[a[0]] != data.layer[b[0]] &&
                            (wrong_[a[0]] != 0 || wrong_[a[1]] != 0 || wrong_[b[0]] != 0 ||
                             wrong_[b[1]] != 0)) {
                            return;
                        }
                        const SegmentPoints sp =
                            closest_on_segments(x[a[0]], x[a[1]], x[b[0]], x[b[1]]);
                        const Vd pa = x[a[0]] + sp.s * (x[a[1]] - x[a[0]]);
                        const Vd pb = x[b[0]] + sp.t * (x[b[1]] - x[b[0]]);
                        const double d = length(pa - pb);
                        if (!(d < edge_query_[e1] + edge_query_[e2])) {
                            return;
                        }
                        Record r;
                        r.distance = d;
                        r.pair.kind = PairKind::ee;
                        r.pair.v = {a[0], a[1], b[0], b[1]};
                        r.keep = sp.s > 0.0 && sp.s < 1.0 && sp.t > 0.0 && sp.t < 1.0;
                        const double ta = 0.5 * (data.thickness[a[0]] + data.thickness[a[1]]);
                        const double tb = 0.5 * (data.thickness[b[0]] + data.thickness[b[1]]);
                        r.pair.radius = std::max(0.5 * (ta + tb), settings.min_contact);
                        r.pair.mu = 0.25 * (data.friction_cloth[a[0]] + data.friction_cloth[a[1]] +
                                            data.friction_cloth[b[0]] + data.friction_cloth[b[1]]);
                        s.records[1].push_back(r);
                    });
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
                double best = infinity;
                std::uint32_t best_f = no_index;
                double best_signed = 0.0;
                triangles_.query(box_of({q}, settings.depth_obstacle_face), s.seen, s.stamp,
                                 [&](std::uint32_t f) {
                                     const auto& t = tris[f];
                                     const TrianglePoint c =
                                         closest_on_triangle(q, x[t[0]], x[t[1]], x[t[2]]);
                                     const Vd on =
                                         c.w[0] * x[t[0]] + c.w[1] * x[t[1]] + c.w[2] * x[t[2]];
                                     const double d = length(on - q);
                                     if (d < best || (d == best && f < best_f)) {
                                         best = d;
                                         best_f = f;
                                         best_signed = dot(on - q, normal) >= 0.0 ? d : -d;
                                     }
                                 });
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
    sync();
    if (w == 0) {
        finish(n, data, settings, out);
    }
    sync();
}

// Bounds and pairs, phase by phase and worker by worker: the order of the vertices, edges and
// obstacle vertices, whatever the worker count.
void Detector::finish(std::size_t n, const ClothVertexData& data, const ProximitySettings& settings,
                      Proximity& out) {
    std::vector<Record> records;
    for (std::size_t phase = 0; phase < 3; ++phase) {
        for (Scratch& s : scratch_) {
            records.insert(records.end(), s.records[phase].begin(), s.records[phase].end());
            s.records[phase].clear();
        }
    }
    out.pairs.clear();
    out.vf = out.ee = out.vb = out.bf = 0;
    // The largest difference between the reference moves of the pair's two sides: how much the
    // references alone could close its gap.
    const auto spread = [&out](const ContactPair& p) {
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
    // Predictions that would close a gap by half or more are replaced by the common move for
    // every vertex of the pair, until none would. Only predictions are replaced, so this ends.
    out.reference.assign(n, Vd{});
    if (!data.predicted.empty()) {
        std::copy(data.predicted.begin(), data.predicted.end(), out.reference.begin());
        std::vector<std::uint8_t> common(n, 0);
        bool replaced = true;
        while (replaced) {
            replaced = false;
            for (const Record& r : records) {
                if (!(r.distance < infinity) || !(spread(r.pair) > 0.5 * r.distance)) {
                    continue;
                }
                for (const std::uint32_t v : r.pair.v) {
                    if (v != no_index && common[v] == 0) {
                        out.reference[v] = data.common;
                        common[v] = 1;
                        replaced = true;
                    }
                }
            }
        }
    }
    // Each vertex of a pair moves at most gamma (distance - spread) from its reference, gamma
    // under one half, so the gap stays open. An undetected pair is at least the two query radii
    // apart, and each of its vertices departs at most 0.4 of its own radius from its reference,
    // which departs from the common move by at most a third of it.
    out.bound.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        out.bound[i] = data.query[i];
    }
    for (const Record& r : records) {
        if (r.distance < infinity) {
            const double slack = r.distance - spread(r.pair);
            for (const std::uint32_t v : r.pair.v) {
                if (v != no_index) {
                    out.bound[v] = std::min(out.bound[v], slack);
                }
            }
        }
    }
    for (double& b : out.bound) {
        b *= settings.gamma;
    }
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
    for (const Record& r : records) {
        if (r.keep && reachable(r)) {
            out.pairs.push_back(r.pair);
            switch (r.pair.kind) {
            case PairKind::vf:
                ++out.vf;
                break;
            case PairKind::ee:
                ++out.ee;
                break;
            case PairKind::vb:
                ++out.vb;
                break;
            case PairKind::bf:
                ++out.bf;
                break;
            }
        }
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

} // namespace fuail::sim::detail
