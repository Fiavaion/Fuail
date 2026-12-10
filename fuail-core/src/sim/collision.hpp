// Contact between the cloth and triangle meshes (ADR 0008): proximity pairs of a cloth vertex and
// a cloth triangle (VF), two cloth edges (EE), a cloth vertex and an obstacle triangle (VB), and
// an obstacle vertex and a cloth triangle (BF), found on uniform hash grids, with each cloth
// vertex's conservative displacement bound. The obstacle is the body the cloth drapes on: a
// kinematic triangle mesh whose positions may change every frame. Written so the GPU solver
// (WGSL, float32) can repeat the same arithmetic.
#pragma once

#include "elements.hpp"

#include <fuail/core/sim.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace fuail::sim::detail {

using Vd = V3<double>;

struct Box {
    Vd lo{};
    Vd hi{};
};

// Where on a triangle its closest point to another point lies. Edge k runs from corner k to
// corner (k + 1) % 3.
enum class Feature : std::uint8_t { face, edge0, edge1, edge2, vertex0, vertex1, vertex2 };

struct TrianglePoint {
    std::array<double, 3> w{1.0, 0.0, 0.0}; // barycentric weights of the closest point
    Feature feature = Feature::face;
};

// The point of triangle (a, b, c) closest to p (Ericson, Real-Time Collision Detection, 5.1.5).
// A degenerate triangle gives the closest point of its three edges.
[[nodiscard]] TrianglePoint closest_on_triangle(Vd p, Vd a, Vd b, Vd c);

// Parameters s, t in [0, 1] of the closest points p0 + s (p1 - p0) and q0 + t (q1 - q0) of two
// segments (Ericson 5.1.9); parallel segments take the middle of their overlap.
struct SegmentPoints {
    double s = 0.0;
    double t = 0.0;
};
[[nodiscard]] SegmentPoints closest_on_segments(Vd p0, Vd p1, Vd q0, Vd q1);

// A uniform hash grid over boxes. Build and query order depend only on the boxes, so the
// candidates a query reports, and their order, do too.
class HashGrid {
public:
    void build(std::span<const Box> boxes, double cell);
    [[nodiscard]] std::size_t items() const { return items_count_; }

    // Calls f(item) once for each item whose box may overlap `box`. `seen` (one entry per item,
    // zero at first) and `stamp` are the caller's scratch, one per thread.
    template <typename F>
    void query(const Box& box, std::vector<std::uint32_t>& seen, std::uint32_t& stamp,
               F&& f) const {
        if (offset_.empty()) {
            return;
        }
        if (seen.size() != items_count_) {
            seen.assign(items_count_, 0);
            stamp = 0;
        }
        if (++stamp == 0) {
            std::fill(seen.begin(), seen.end(), 0);
            stamp = 1;
        }
        const std::array<std::int64_t, 3> lo = cell_of(box.lo);
        const std::array<std::int64_t, 3> hi = cell_of(box.hi);
        for (std::int64_t z = lo[2]; z <= hi[2]; ++z) {
            for (std::int64_t y = lo[1]; y <= hi[1]; ++y) {
                for (std::int64_t x = lo[0]; x <= hi[0]; ++x) {
                    const std::uint32_t bucket = hash(x, y, z) & mask_;
                    for (std::uint32_t k = offset_[bucket]; k < offset_[bucket + 1]; ++k) {
                        const std::uint32_t item = entries_[k];
                        if (seen[item] != stamp) {
                            seen[item] = stamp;
                            f(item);
                        }
                    }
                }
            }
        }
    }

private:
    [[nodiscard]] std::array<std::int64_t, 3> cell_of(Vd p) const;
    [[nodiscard]] static std::uint32_t hash(std::int64_t x, std::int64_t y, std::int64_t z) {
        return static_cast<std::uint32_t>(x) * 73856093U ^
               static_cast<std::uint32_t>(y) * 19349663U ^
               static_cast<std::uint32_t>(z) * 83492791U;
    }

    double inverse_cell_ = 1.0;
    std::uint32_t mask_ = 0;
    std::size_t items_count_ = 0;
    std::vector<std::uint32_t> offset_;
    std::vector<std::uint32_t> entries_;
};

enum class PairKind : std::uint8_t { vf, ee, vb, bf };

// One proximity pair. Its distance vector is Delta = sum_j c_j x_j - o, with x_j the cloth
// vertices v[j] and o a point of the obstacle (zero for cloth-cloth pairs); its distance d is
// |Delta|, signed for one-sided pairs. vf: v = {vertex, a, b, c}, c = {1, -w_a, -w_b, -w_c}.
// ee: v = {a, b, c, d}, c = {1 - s, s, -(1 - t), -t}. vb: v = {vertex}, o the closest point of
// obstacle triangle `obstacle`. bf: v = {a, b, c}, c = {w_a, w_b, w_c}, o obstacle vertex
// `obstacle`.
struct ContactPair {
    PairKind kind = PairKind::vf;
    // vf between layers: +1 when the vertex belongs on the side the triangle's normal points to,
    // -1 behind it; 0 unsigned.
    std::int8_t side = 0;
    std::array<std::uint32_t, 4> v{no_index, no_index, no_index, no_index};
    std::uint32_t obstacle = no_index;
    double radius = 0.0; // contact distance r, m
    double depth = 0.0;  // one-sided pairs act while -depth < d < r, m
    double mu = 0.0;     // Coulomb friction coefficient
};

// The obstacle in the solver's frame: positions at the start and the end of the substep, and the
// angle-weighted pseudo-normals (Baerentzen and Aanaes 2005) of its faces, edges and vertices at
// the end, which sign the distance to it.
struct Obstacle {
    std::vector<std::array<std::uint32_t, 3>> triangles;
    std::vector<Vd> start;
    std::vector<Vd> end;
    std::vector<Vd> face_normal;                // per triangle
    std::vector<std::array<Vd, 3>> edge_normal; // per triangle, edge k
    std::vector<Vd> vertex_normal;              // per vertex
    // Per triangle edge k: the other triangle sharing it, or no_index.
    std::vector<std::array<std::uint32_t, 3>> neighbour;

    // Sets the triangles; neighbours are found once.
    void set_triangles(std::vector<std::array<std::uint32_t, 3>> tris, std::size_t vertices);
    // Recomputes the pseudo-normals from `end`.
    void update_normals();
    [[nodiscard]] bool empty() const { return triangles.empty(); }
};

// A pair's geometry at the current positions.
struct PairGeometry {
    bool active = false;
    double distance = 0.0; // signed for one-sided pairs
    Vd normal{};           // unit, the direction that increases the distance
    std::array<double, 4> c{};
    Vd obstacle_motion{}; // the obstacle point's displacement over the substep
};

// The pseudo-normal of the obstacle at a feature of triangle `tri`.
[[nodiscard]] inline Vd pseudo_normal(const Obstacle& o, std::uint32_t tri, Feature f) {
    switch (f) {
    case Feature::face:
        return o.face_normal[tri];
    case Feature::edge0:
    case Feature::edge1:
    case Feature::edge2:
        return o.edge_normal[tri][static_cast<std::size_t>(f) - 1];
    default:
        return o.vertex_normal[o.triangles[tri][static_cast<std::size_t>(f) - 4]];
    }
}

// The pair's distance, normal and coefficients at the positions `x(vertex)` and the obstacle's
// end positions. Active while it is closer than its contact distance (and, one-sided, not deeper
// than its depth). An edge-edge pair whose closest points reach an end of either edge is not
// active: the vertex-triangle pairs cover that contact.
template <typename X>
[[nodiscard]] PairGeometry evaluate(const ContactPair& p, X&& x, const Obstacle& o) {
    PairGeometry g;
    Vd delta{};
    Vd fallback{0.0, 1.0, 0.0};
    double sign = 1.0;
    bool one_sided = false;
    switch (p.kind) {
    case PairKind::vf: {
        const Vd xv = x(p.v[0]);
        const Vd a = x(p.v[1]);
        const Vd b = x(p.v[2]);
        const Vd c = x(p.v[3]);
        const TrianglePoint t = closest_on_triangle(xv, a, b, c);
        delta = xv - (t.w[0] * a + t.w[1] * b + t.w[2] * c);
        g.c = {1.0, -t.w[0], -t.w[1], -t.w[2]};
        const Vd n = cross(b - a, c - a);
        const double len = length(n);
        if (len > 0.0) {
            fallback = (1.0 / len) * n;
        }
        if (p.side != 0) {
            one_sided = true;
            fallback = static_cast<double>(p.side) * fallback;
            sign = dot(delta, fallback) >= 0.0 ? 1.0 : -1.0;
        }
        break;
    }
    case PairKind::ee: {
        const Vd a = x(p.v[0]);
        const Vd b = x(p.v[1]);
        const Vd c = x(p.v[2]);
        const Vd d = x(p.v[3]);
        const SegmentPoints s = closest_on_segments(a, b, c, d);
        if (!(s.s > 0.0 && s.s < 1.0 && s.t > 0.0 && s.t < 1.0)) {
            return g;
        }
        delta = (a + s.s * (b - a)) - (c + s.t * (d - c));
        g.c = {1.0 - s.s, s.s, -(1.0 - s.t), -s.t};
        const Vd n = cross(b - a, d - c);
        const double len = length(n);
        if (len > 0.0) {
            fallback = (1.0 / len) * n;
        }
        break;
    }
    case PairKind::vb: {
        const Vd xv = x(p.v[0]);
        const auto& tri = o.triangles[p.obstacle];
        const TrianglePoint t =
            closest_on_triangle(xv, o.end[tri[0]], o.end[tri[1]], o.end[tri[2]]);
        const Vd end = t.w[0] * o.end[tri[0]] + t.w[1] * o.end[tri[1]] + t.w[2] * o.end[tri[2]];
        const Vd start =
            t.w[0] * o.start[tri[0]] + t.w[1] * o.start[tri[1]] + t.w[2] * o.start[tri[2]];
        g.obstacle_motion = end - start;
        delta = xv - end;
        g.c = {1.0, 0.0, 0.0, 0.0};
        fallback = pseudo_normal(o, p.obstacle, t.feature);
        sign = dot(delta, fallback) >= 0.0 ? 1.0 : -1.0;
        one_sided = true;
        break;
    }
    case PairKind::bf: {
        const Vd q = o.end[p.obstacle];
        const Vd a = x(p.v[0]);
        const Vd b = x(p.v[1]);
        const Vd c = x(p.v[2]);
        const TrianglePoint t = closest_on_triangle(q, a, b, c);
        if (t.feature != Feature::face) {
            return g;
        }
        delta = (t.w[0] * a + t.w[1] * b + t.w[2] * c) - q;
        g.c = {t.w[0], t.w[1], t.w[2], 0.0};
        g.obstacle_motion = q - o.start[p.obstacle];
        fallback = o.vertex_normal[p.obstacle];
        sign = dot(delta, fallback) >= 0.0 ? 1.0 : -1.0;
        one_sided = true;
        break;
    }
    }
    const double len = length(delta);
    g.distance = sign * len;
    g.normal = len > 1e-12 ? (sign / len) * delta : fallback;
    g.active = g.distance < p.radius && (!one_sided || g.distance > -p.depth);
    return g;
}

// The pair's energy 0.5 k (r - d)² while active.
[[nodiscard]] inline double pair_energy(const ContactPair& p, const PairGeometry& g, double k) {
    if (!g.active) {
        return 0.0;
    }
    const double depth = p.radius - g.distance;
    return 0.5 * k * depth * depth;
}

// The cloth's view of itself that detection needs, built once per mesh.
struct ClothTopology {
    std::vector<std::array<std::uint32_t, 2>> edges; // each undirected edge once
    // The lowest-numbered triangle holding each vertex and each edge: a vertex-triangle pair whose
    // closest point is on an edge or a corner counts only for that edge's or corner's owner, so
    // a contact on a shared edge is not counted twice.
    std::vector<std::uint32_t> vertex_owner;
    std::vector<std::uint32_t> edge_owner;
    std::vector<std::array<std::uint32_t, 3>> triangle_edges; // edge k of triangle as an index
};
[[nodiscard]] ClothTopology build_cloth_topology(const SimMesh& mesh);

// Each sewn vertex's seam, else no_index: the connected sets of sewn vertices, joined by sewing and
// by mesh edges with both ends sewn, so a seam line and the line sewn to it are one seam. Vertices
// of one seam meet along it and do not collide (ADR 0008).
[[nodiscard]] std::vector<std::uint32_t>
seam_ids(std::size_t vertices, std::span<const SewingPair> sewing, const ClothTopology& topo);

struct ProximitySettings {
    double min_contact = 5e-4;    // r_min, m
    double gamma = 0.4;           // the bound's share of the nearest distance
    double depth_obstacle = 0.02; // how deep a vertex inside the obstacle is still pushed out, m
    double depth_obstacle_face = 0.005; // likewise for an obstacle vertex through a cloth triangle
    double depth_layer = 0.01; // how deep a vertex on the wrong side of a lower layer is pushed, m
    bool self = true;          // cloth-cloth pairs
};

// Per cloth vertex, what detection needs.
struct ClothVertexData {
    std::span<const std::uint32_t> node;    // sewn vertices share a node and never collide
    std::span<const std::uint32_t> seam;    // each sewn vertex's seam, else no_index
    std::span<const std::uint8_t> layer;    // per vertex
    std::span<const double> thickness;      // m
    std::span<const double> friction_cloth; // mu against cloth
    std::span<const double> friction_body;  // mu against the obstacle
    std::span<const double> query;          // per-vertex query radius, m
    // Per vertex, its predicted move until the next detection; empty for none. Bounds then limit
    // the move's departure from the prediction, so cloth falling as one is not held back
    // (ADR 0008). Each prediction departs from `common` by at most a third of the vertex's query
    // radius; a vertex whose prediction would close a gap moves with `common` instead.
    std::span<const Vd> predicted;
    Vd common{};
};

// The pairs of one detection and each vertex's bound.
struct Proximity {
    std::vector<ContactPair> pairs;
    // Vertex i's pairs are incidence[offset[i], offset[i + 1]): (pair index, slot in pair.v).
    std::vector<std::uint32_t> offset;
    std::vector<std::array<std::uint32_t, 2>> incidence;
    // Per vertex: until the next detection it stays within bound (m) of where detection saw it
    // plus its reference move, the predicted move or zero where predictions would close a gap.
    std::vector<double> bound;
    std::vector<Vd> reference;
    std::uint32_t vf = 0, ee = 0, vb = 0, bf = 0;
};

// Runs one detection over the cloth at `x` (free of intersections) and the obstacle at its end
// positions. Every worker w of `count` calls detect() together; `sync` waits for all of them.
// The result does not depend on the worker count.
class Detector {
public:
    void detect(std::span<const Vd> x, const std::vector<std::array<std::uint32_t, 3>>& triangles,
                const ClothTopology& topo, const ClothVertexData& data, const Obstacle& obstacle,
                bool obstacle_moved, const ProximitySettings& settings, unsigned w, unsigned count,
                const std::function<void()>& sync, Proximity& out);

private:
    struct Record {
        ContactPair pair;
        double distance = 0.0; // unsigned, for the bounds; infinite for obstacle pairs
        bool keep = false;     // a pair, not only a bound
    };
    struct Scratch {
        std::vector<std::uint32_t> seen;
        std::uint32_t stamp = 0;
        std::vector<std::uint32_t> obstacle_seen;
        std::uint32_t obstacle_stamp = 0;
        std::array<std::vector<Record>, 3> records; // vertices, edges, obstacle vertices
    };

    void prepare(std::span<const Vd> x, const std::vector<std::array<std::uint32_t, 3>>& triangles,
                 const ClothTopology& topo, const ClothVertexData& data, const Obstacle& obstacle,
                 bool obstacle_moved, const ProximitySettings& settings, unsigned count);
    void finish(std::size_t n, const ClothVertexData& data, const ProximitySettings& settings,
                Proximity& out);

    HashGrid triangles_;
    HashGrid edges_;
    HashGrid obstacle_;
    std::vector<Box> boxes_;
    std::vector<double> triangle_query_;
    std::vector<double> edge_query_;
    std::vector<Scratch> scratch_;
    std::vector<std::uint8_t> wrong_; // per cloth vertex: on the wrong side of another layer
    bool obstacle_built_ = false;
};

} // namespace fuail::sim::detail
