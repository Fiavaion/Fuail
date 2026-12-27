// Contact between the cloth and triangle meshes (ADR 0008): proximity pairs of a cloth vertex and
// a cloth triangle (VF), two cloth edges (EE), a cloth vertex and an obstacle triangle (VB), and
// an obstacle vertex and a cloth triangle (BF), found on uniform hash grids, with each cloth
// vertex's conservative displacement bound. The obstacle is the body the cloth drapes on: a
// kinematic triangle mesh whose positions may change every frame. Written so the GPU solver
// (WGSL, float32) can repeat the same arithmetic.
#pragma once

#include "elements.hpp"

#include <fuail/core/sim.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <utility>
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

// A uniform hash grid over boxes. Items are found through nested grids of cells 1, 2, 4... cells
// wide, each item in the level where it covers at most 2 cells a side, so a few boxes spanning
// thousands of cells do not flood it. A query reports the items with a cell in the query box's
// cells and no other: items that only share a bucket with a query cell (a collision of the hash)
// are left out, so what it finds depends only on the boxes and the query.
class HashGrid {
public:
    using Cell = std::array<std::int64_t, 3>;
    // One per thread.
    struct Scratch {
        std::vector<std::uint32_t> seen;
        std::uint32_t stamp = 0;
        std::vector<std::uint64_t> found;
    };

    // Every worker w of `count` calls it together; `sync` waits for all of them.
    void build(std::span<const Box> boxes, double cell, unsigned w, unsigned count,
               const std::function<void()>& sync);
    [[nodiscard]] std::size_t items() const { return ranges_.size(); }

    // The items from `first` on with a cell in `box`'s cells, each once as (key << 32) | item,
    // key the scan index (z, y then x) of its first cell in the query, in no particular order.
    // Valid until the next query with `s`.
    std::span<const std::uint64_t> query(const Box& box, Scratch& s, std::uint32_t first = 0) const;

    // How far p is from item's box at least, m.
    [[nodiscard]] double gap(Vd p, std::uint32_t item) const { return gap(p, ranges_[item]); }

private:
    struct Range {
        Cell lo{};
        Cell hi{};
    };

    [[nodiscard]] Cell cell_of(Vd p) const;
    [[nodiscard]] static std::uint32_t hash(std::int64_t x, std::int64_t y, std::int64_t z) {
        return static_cast<std::uint32_t>(x) * 73856093U ^
               static_cast<std::uint32_t>(y) * 19349663U ^
               static_cast<std::uint32_t>(z) * 83492791U;
    }
    [[nodiscard]] std::uint32_t nested_bucket(int level, const Cell& c) const;
    // The distance from p to the cells of r, less a margin far above rounding, m.
    [[nodiscard]] double gap(Vd p, const Range& r) const {
        const double cell = 1.0 / inverse_cell_;
        const std::array<double, 3> at{p.x, p.y, p.z};
        double sum = 0.0;
        for (std::size_t a = 0; a < 3; ++a) {
            const double lo = static_cast<double>(r.lo[a]) * cell;
            const double hi = static_cast<double>(r.hi[a] + 1) * cell;
            const double out = std::max({lo - at[a], at[a] - hi, 0.0});
            sum += out * out;
        }
        return std::sqrt(sum) - 1e-6 * cell;
    }

    bool built_ = false;
    double inverse_cell_ = 1.0;
    // What each worker found of its items while building: nested-grid entries and levels.
    struct Part {
        std::size_t entries = 0;
        std::uint64_t levels = 0;
    };
    std::vector<Part> parts_;
    std::vector<std::uint8_t> level_;
    std::vector<std::uint32_t> fill_;
    std::vector<Range> ranges_;
    // The nested grids: items by (level, cell of the level), in one hashed table.
    std::uint64_t levels_ = 0; // bit l: some item is in level l
    std::uint32_t nested_mask_ = 0;
    std::vector<std::uint32_t> nested_offset_;
    std::vector<std::uint32_t> nested_items_;
};

// The cloth's view of itself that detection and the pairs need, built once per mesh.
struct ClothTopology {
    std::vector<std::array<std::uint32_t, 2>> edges; // each undirected edge once
    // Per triangle edge k: the other triangle sharing it, or no_index on the cloth's border.
    std::vector<std::array<std::uint32_t, 3>> neighbour;
    // Per vertex, the triangles round it as triangle << 2 | corner, in triangle order: vertex v's
    // from ring[ring_offset[v]] to ring[ring_offset[v + 1]].
    std::vector<std::uint32_t> ring_offset;
    std::vector<std::uint32_t> ring;
    // Per triangle, +1 where its piece's right side (the anticlockwise winding of its pattern,
    // ADR 0005) faces away from the body and -1 where the piece is placed wrong side out, as a
    // pleat's under layer or a facing is: the pseudo-normal below takes each triangle's normal
    // times this, so a lower layer's outside is the side away from the body however its piece
    // was turned (ADR 0008). +1 everywhere from build_cloth_topology; see face_pieces.
    std::vector<std::int8_t> facing;
    // Per vertex, 1 on the cloth's open border: an edge of it is held by one triangle only (a
    // piece's outline, sewn or not, since each piece is meshed apart).
    std::vector<std::uint8_t> border;
};
[[nodiscard]] ClothTopology build_cloth_topology(const SimMesh& mesh);

// Whether feature f of triangle `tri` lies on the cloth's open border: a border edge, or a
// vertex on the border. A point whose closest point there is beside the cloth, not over it or
// under it, so which side of the cloth it is on means nothing (ADR 0008).
[[nodiscard]] inline bool on_border(const ClothTopology& topo,
                                    const std::vector<std::array<std::uint32_t, 3>>& tris,
                                    std::uint32_t tri, Feature f) {
    if (f == Feature::face) {
        return false;
    }
    if (f <= Feature::edge2) {
        return topo.neighbour[tri][static_cast<std::size_t>(f) - 1] == no_index;
    }
    return topo.border[tris[tri][static_cast<std::size_t>(f) - 4]] != 0;
}

// Whether the garment's pieces are on two or more layers (FR-SEW-10).
[[nodiscard]] inline bool layered(const SimMesh& mesh) {
    return std::adjacent_find(mesh.layers.begin(), mesh.layers.end(), std::not_equal_to<>()) !=
           mesh.layers.end();
}

// Sets topo.facing from the body at the cloth positions x (garment-local, m; the garment's origin
// is mesh.origin): each piece's sign is that of the sum, over its triangles, of the triangle's
// area vector dotted with the body's outward direction at its centre (from its closest point on
// the body, reversed inside it). Only a layered garment needs it; on others the facing stays +1.
void face_pieces(ClothTopology& topo, const SimMesh& mesh, std::span<const Vd> x,
                 const BodyDistance& body);

// Per vertex, 1 where it starts on the wrong side of the other layers, judged by the closest point
// of all their cloth, however far, as detection judges it. A vertex beside them, its closest point
// on their border, goes with most of its piece; and a piece that passes through no cloth of a layer
// lies on one side of it, the side most of its vertices nearest to it read. Only these may pass
// through another layer, to get back.
[[nodiscard]] std::vector<std::uint8_t> started_wrong(const ClothTopology& topo,
                                                      const SimMesh& mesh, std::span<const Vd> x);

using Triangles = std::vector<std::array<std::uint32_t, 3>>;

// The cloth's pseudo-normal (Baerentzen and Aanaes 2005) at feature f of triangle `tri`, from the
// positions x(vertex): the face's unit normal on the face; on an edge, the sum of the unit normals
// of the two triangles sharing it (the face's alone on the border); at a corner, the unit normals
// of the triangles round it weighted by their angles there; each normal times its triangle's
// facing. Not unit. A point whose closest point
// is on the feature lies on the same side of it whichever of the feature's triangles is taken,
// and on the side the cloth there faces, which a face normal alone gets wrong beyond a sharp fold.
template <typename X>
[[nodiscard]] Vd cloth_pseudo_normal(const ClothTopology& topo, const Triangles& tris,
                                     std::uint32_t tri, Feature f, X&& x) {
    const auto unit = [](Vd n) {
        const double len = length(n);
        return len > 0.0 ? (1.0 / len) * n : Vd{};
    };
    const auto unit_normal = [&unit](Vd a, Vd b, Vd c) { return unit(cross(b - a, c - a)); };
    const auto facing = [&topo](std::uint32_t k) { return static_cast<double>(topo.facing[k]); };
    const auto& t = tris[tri];
    const Vd face = facing(tri) * unit_normal(x(t[0]), x(t[1]), x(t[2]));
    if (f == Feature::face) {
        return face;
    }
    if (f <= Feature::edge2) {
        const std::uint32_t other = topo.neighbour[tri][static_cast<std::size_t>(f) - 1];
        if (other == no_index) {
            return face;
        }
        const auto& o = tris[other];
        return face + facing(other) * unit_normal(x(o[0]), x(o[1]), x(o[2]));
    }
    const std::uint32_t v = t[static_cast<std::size_t>(f) - 4];
    const Vd pv = x(v);
    Vd n{};
    for (std::uint32_t k = topo.ring_offset[v]; k < topo.ring_offset[v + 1]; ++k) {
        const std::uint32_t r_tri = topo.ring[k] >> 2U;
        const auto& r = tris[r_tri];
        const std::uint32_t corner = topo.ring[k] & 3U;
        const Vd u = x(r[(corner + 1) % 3]) - pv;
        const Vd w = x(r[(corner + 2) % 3]) - pv;
        const double lu = length(u);
        const double lw = length(w);
        if (lu > 0.0 && lw > 0.0) {
            n = n + facing(r_tri) * std::acos(std::clamp(dot(u, w) / (lu * lw), -1.0, 1.0)) *
                        unit(cross(u, w));
        }
    }
    return n;
}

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
    bool layers = false; // vf, ee: between cloth of two layers
    std::array<std::uint32_t, 4> v{no_index, no_index, no_index, no_index};
    std::uint32_t obstacle = no_index;
    std::uint32_t triangle = no_index; // vf: the cloth triangle
    double radius = 0.0;               // contact distance r, m
    double depth = 0.0;                // one-sided pairs act while -depth < d < r, m
    double mu = 0.0;                   // Coulomb friction coefficient
    // vf of an edge that passes through the triangle, a its nearer end: not contact, but a force of
    // constant size that moves a against the triangle along `draw`, a unit vector (ADR 0008).
    bool drawn = false;
    Vd draw{};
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

// Where a triangle's first edge, the square to it in the plane, and the normal point: unit vectors.
struct SurfaceFrame {
    Vd along{};
    Vd across{};
    Vd normal{};
};
[[nodiscard]] inline SurfaceFrame surface_frame(Vd a, Vd b, Vd c) {
    const auto unit = [](Vd v) {
        const double len = length(v);
        return len > 0.0 ? (1.0 / len) * v : Vd{};
    };
    const Vd along = unit(b - a);
    const Vd normal = unit(cross(b - a, c - a));
    return {along, cross(normal, along), normal};
}

// Where the obstacle carries a point (hold_to_body) at the end of the substep.
[[nodiscard]] inline Vd carried_to(const BodyHold& p, const Obstacle& o) {
    const auto& t = o.triangles[p.triangle];
    const Vd a = o.end[t[0]];
    const Vd b = o.end[t[1]];
    const Vd c = o.end[t[2]];
    const SurfaceFrame f = surface_frame(a, b, c);
    return p.weights[0] * a + p.weights[1] * b + p.weights[2] * c + p.offset.x * f.along +
           p.offset.y * f.across + p.offset.z * f.normal;
}

// How many substeps a step needs for contact to keep hold of a body that moves (ADR 0008): as many
// as asked for, or more, until no part of the body that is near the cloth moves further in one than
// `move_per_substep`, or than `move_per_iteration` for each iteration. A body that moves further
// than contact reaches into it passes the cloth by; one that outruns the iterations goes through
// folds, where the motion bounds let the cloth give way only by a part of the gap ahead of it in
// each. `finer` divides both moves.
inline constexpr double move_per_substep = 0.01;     // m, half ProximitySettings::depth_obstacle
inline constexpr double move_per_iteration = 1.5e-4; // m
[[nodiscard]] int contact_substeps(int asked, int iterations, int finer, std::span<const Vd> now,
                                   std::span<const Vd> to, std::span<const Vd> cloth);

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
// active: the vertex-triangle pairs cover that contact. A one-sided vf pair is signed by the
// cloth's pseudo-normal at the closest feature.
template <typename X>
[[nodiscard]] PairGeometry evaluate(const ContactPair& p, X&& x, const Obstacle& o,
                                    const ClothTopology& cloth, const Triangles& tris) {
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
        if (p.drawn) {
            g.normal = p.draw;
            g.distance = dot(p.draw, delta);
            g.active = true;
            return g;
        }
        const double len = length(n);
        if (len > 0.0) {
            fallback = (1.0 / len) * n;
        }
        if (p.side != 0) {
            one_sided = true;
            const Vd pseudo = cloth_pseudo_normal(cloth, tris, p.triangle, t.feature, x);
            const double lp = length(pseudo);
            if (lp > 0.0) {
                fallback = (1.0 / lp) * pseudo;
            }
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

// A pair's energy, the force that opens it and the force's slope (all positive), at its distance.
struct PairLaw {
    double energy = 0.0;
    double force = 0.0;
    double stiffness = 0.0;
};

// Cloth against cloth of another layer is this much stiffer than other contact: layers the body
// presses together keep a gap in which each may still move before the next detection (ADR 0008).
inline constexpr double layer_stiffness = 3.0;

// 0.5 k (r - d)² while active. Between cloth and cloth, from half the contact distance inwards, the
// force grows as 1/d instead (Offset Geometric Contact, Chen et al. 2025), and on in a straight
// line below a hundredth of r: cloth pressed harder than k r would otherwise close to no gap at
// all, where its motion bound lets it move no more (ADR 0008).
[[nodiscard]] inline PairLaw pair_law(const ContactPair& p, const PairGeometry& g, double k) {
    if (!g.active) {
        return {};
    }
    const double depth = p.radius - g.distance;
    const double half = 0.5 * p.radius;
    if (p.drawn) {
        return {k * p.radius * depth, k * p.radius, 0.0};
    }
    if (p.kind == PairKind::vb || p.kind == PairKind::bf) {
        return {0.5 * k * depth * depth, k * depth, k};
    }
    if (p.layers) {
        k *= layer_stiffness;
    }
    if (g.distance < 0.0 || g.distance >= half) {
        return {0.5 * k * depth * depth, k * depth, k};
    }
    const double d = std::max(g.distance, 0.01 * p.radius);
    const double wall = k * half * half;
    const double force = wall / d;
    return {0.5 * wall + wall * std::log(half / d) + force * (d - g.distance), force, force / d};
}

// Per vertex, the sides of seams and darts it is sewn by, 2 SewingPair::seam for side a and one
// more for side b, each with the vertex it is sewn to and the pair's index: vertex i's are
// seams[offset[i], offset[i + 1]); a vertex sewn to nothing has none. Nor does a seam between
// layers count: a lining's edge already lies along its shell's, and nothing slides.
struct SeamSide {
    std::uint32_t side = 0;
    std::uint32_t partner = 0;
    std::uint32_t pair = 0;
};
struct SeamLines {
    std::vector<std::uint32_t> offset;
    std::vector<SeamSide> seams;
};
[[nodiscard]] SeamLines seam_lines(std::size_t vertices, const SimMesh& mesh,
                                   std::span<const SewingPair> sewing);

// Whether a and b make no pair: they are one point of the cloth (a node), or lie on opposite sides
// of one seam that is open at either: not latched closed (`latched`, per sewing pair) and still
// farther than `closed` (m) from the vertex it is sewn to. Both sides of a seam lie along its line,
// and an eased or gathered side slides along the other's on the way to its partner (ADR 0008).
// Cloth along one side collides with itself, and with the cloth along another seam.
[[nodiscard]] bool joined(std::span<const std::uint32_t> node,
                          std::span<const std::uint32_t> seam_offset,
                          std::span<const SeamSide> seams, std::span<const std::uint8_t> latched,
                          std::span<const Vd> x, double closed, std::uint32_t a, std::uint32_t b);

// An edge within this of lying in a triangle's plane (the determinant of the crossing test over the
// lengths it is made of) does not pass through it: on flat cloth the test would read rounding.
inline constexpr double flat_crossing = 1e-4;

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
    std::span<const std::uint32_t> node;        // sewn vertices share a node and never collide
    std::span<const std::uint32_t> seam_offset; // SeamLines::offset
    std::span<const SeamSide> seams;            // SeamLines::seams
    std::span<const std::uint8_t> latched;      // per sewing pair, 1 once latched closed
    std::span<const std::uint8_t> layer;        // per vertex
    std::span<const double> thickness;          // m
    std::span<const double> friction_cloth;     // mu against cloth
    std::span<const double> friction_body;      // mu against the obstacle
    std::span<const double> query;              // per-vertex query radius, m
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

    // Takes which vertices start on the wrong side of another layer (started_wrong): for new
    // positions or facings.
    void start_sides(std::vector<std::uint8_t> astray) {
        astray_ = std::move(astray);
        any_astray_ =
            std::any_of(astray_.begin(), astray_.end(), [](std::uint8_t a) { return a != 0; });
    }
    [[nodiscard]] const std::vector<std::uint8_t>& astray() const { return astray_; }

private:
    struct Record {
        ContactPair pair;
        double distance = 0.0; // unsigned, for the bounds; infinite for obstacle pairs
        bool keep = false;     // a pair, not only a bound
    };
    // A record found by a query, with the query's order key.
    struct Hit {
        std::uint64_t key = 0;
        double side = 0.0;   // vf between layers: which side of the triangle the vertex is on
        bool border = false; // vf between layers: its closest point is on the cloth's border
        Record record;
    };
    struct Scratch {
        HashGrid::Scratch cloth;
        HashGrid::Scratch obstacle;
        std::vector<Hit> hits;
        std::vector<std::pair<double, std::uint32_t>> nearest; // box gap, item
        std::array<std::vector<Record>, 3> records;            // vertices, edges, obstacle vertices
        std::vector<std::uint32_t> hooked; // vertices of edges through another layer's triangles
        // Edges through cloth of their own layer or across a seam they lie on, each with the
        // triangle it passes through.
        std::vector<std::array<std::uint32_t, 2>> tangled;
    };

    void prepare(std::span<const Vd> x, const std::vector<std::array<std::uint32_t, 3>>& triangles,
                 const ClothTopology& topo, const ClothVertexData& data, const Obstacle& obstacle,
                 bool obstacle_moved, const ProximitySettings& settings, unsigned w, unsigned count,
                 const std::function<void()>& sync);
    void finish(std::size_t n, const ClothVertexData& data, const ProximitySettings& settings,
                unsigned w, unsigned count, const std::function<void()>& sync, Proximity& out);
    void find_hooked(std::span<const Vd> x,
                     const std::vector<std::array<std::uint32_t, 3>>& triangles,
                     const ClothTopology& topo, const ClothVertexData& data, double min_contact,
                     unsigned w, unsigned count, const std::function<void()>& sync);

    HashGrid triangles_;
    HashGrid edges_;
    HashGrid obstacle_;
    std::vector<Box> triangle_boxes_;
    std::vector<Box> edge_boxes_;
    std::vector<Box> obstacle_boxes_;
    double cell_ = 0.0;          // of the cloth grids
    double obstacle_cell_ = 0.0; // of the obstacle grid
    bool build_obstacle_ = false;
    std::vector<double> triangle_query_;
    std::vector<double> edge_query_;
    std::vector<Scratch> scratch_;
    std::vector<std::uint8_t> wrong_; // per cloth vertex: on the wrong side of another layer
    // Per cloth vertex: started on the wrong side of another layer.
    std::vector<std::uint8_t> astray_;
    bool any_astray_ = false;
    // Per cloth vertex: astray, and on an edge or triangle that crosses another layer now.
    std::vector<std::uint8_t> hooked_;
    // Per cloth vertex, 1 on an edge or a triangle of those: these make no contact with each other.
    std::vector<std::uint8_t> tangled_;
    // finish(): the records in order, as segments; per worker, the least slack per vertex, kept
    // pairs and pair kinds; per record, a verdict; per vertex, when its prediction was replaced.
    std::vector<const std::vector<Record>*> segments_;
    std::vector<std::size_t> segment_start_;
    std::vector<double> least_;
    std::vector<std::uint8_t> chosen_;
    std::vector<std::size_t> kept_;
    std::vector<std::array<std::uint32_t, 4>> kinds_;
    std::vector<std::uint64_t> replaced_at_;
    bool obstacle_built_ = false;
};

} // namespace fuail::sim::detail
