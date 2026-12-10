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
#include <compare>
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

// A uniform hash grid over boxes, which reports what a plain per-cell table would. That table
// holds each item in the bucket of every cell its box covers, and a query scans the query box's
// cells, z, y then x, each bucket in item order, an item counting at its first sighting. It also
// sights items whose cells only share a bucket with a query cell (a collision of the hash). Its
// entries flood when a few boxes span thousands of cells, so this grid holds none per cell:
// items are found through nested grids of cells 1, 2, 4... cells wide, each item in the level
// where it covers at most 2 cells a side, and each bucket records which occupied cells hash to
// it. A query reports the items with a cell in the query box, each keyed by the scan index of the
// first such cell; the collisions (query cells whose bucket another occupied cell shares) add
// the rest, through colliding() and order(). Results depend only on the boxes and the query.
class HashGrid {
public:
    using Cell = std::array<std::int64_t, 3>;
    // A query cell, by its scan index, that shares its bucket with occupied cell `cell`.
    struct Collision {
        std::int64_t index = 0;
        Cell cell{};
    };
    // One per thread.
    struct Scratch {
        std::vector<std::uint32_t> seen;
        std::uint32_t stamp = 0;
        std::vector<std::uint64_t> found;
        std::vector<Collision> near;
        Cell lo{}; // the last query's cells
        Cell hi{};
        bool empty = true;
    };

    // Every worker w of `count` calls it together; `sync` waits for all of them.
    void build(std::span<const Box> boxes, double cell, unsigned w, unsigned count,
               const std::function<void()>& sync);
    [[nodiscard]] std::size_t items() const { return ranges_.size(); }

    // The items from `first` on with a cell in `box`'s cells, each once as (key << 32) | item,
    // key the scan index of its first cell in the query, in no particular order. Valid until the
    // next query with `s`.
    std::span<const std::uint64_t> query(const Box& box, Scratch& s, std::uint32_t first = 0) const;

    // Sets s to the cells of `box`, for colliding(), without finding items.
    void region(const Box& box, Scratch& s) const;

    // How far p is from item's box at least, m.
    [[nodiscard]] double gap(Vd p, std::uint32_t item) const { return gap(p, ranges_[item]); }

    // Calls f(item), perhaps more than once, for each item sighted through the last query's
    // collisions whose cells come within within() of p; within() is read before each item. The
    // cells hold an item's box, so an item left out is farther than within() from p.
    template <typename W, typename F>
    void colliding(const Scratch& s, Vd p, W&& within, F&& f) const {
        scan(s, std::numeric_limits<std::int64_t>::max(), [&](const Collision& c) {
            Range around{c.cell, c.cell};
            for (std::size_t a = 0; a < 3; ++a) {
                around.lo[a] -= extent_;
                around.hi[a] += extent_;
            }
            if (gap(p, around) > within()) {
                return;
            }
            containing(c.cell, [&](std::uint32_t item) {
                if (!(gap(p, ranges_[item]) > within())) {
                    f(item);
                }
            });
        });
    }

    // How near p an item with no cell among the last query's may come at least, m: such an
    // item is sighted only through a collision.
    [[nodiscard]] double outside(Vd p, const Scratch& s) const {
        if (s.empty) {
            return 0.0;
        }
        const double cell = 1.0 / inverse_cell_;
        const std::array<double, 3> at{p.x, p.y, p.z};
        double least = std::numeric_limits<double>::infinity();
        for (std::size_t a = 0; a < 3; ++a) {
            least = std::min({least, at[a] - static_cast<double>(s.lo[a]) * cell,
                              static_cast<double>(s.hi[a] + 1) * cell - at[a]});
        }
        return least - 1e-6 * cell;
    }

    // Lowers each key(t) for t in `found` (as query() made them) to the scan index at which the
    // per-cell table first sights the item: an earlier collision whose occupied cell is the
    // item's. Sorting by the keys then gives that table's order.
    // Only collisions before an item's first cell in the query and inside its cells count.
    template <typename T, typename Key>
    void order(Scratch& s, std::span<T> found, Key&& key) const {
        if (found.empty()) {
            return;
        }
        Range around = ranges_[static_cast<std::uint32_t>(key(found[0]))];
        std::int64_t until = 0;
        for (T& t : found) {
            const Range& r = ranges_[static_cast<std::uint32_t>(key(t))];
            for (std::size_t a = 0; a < 3; ++a) {
                around.lo[a] = std::min(around.lo[a], r.lo[a]);
                around.hi[a] = std::max(around.hi[a], r.hi[a]);
            }
            until = std::max(until, static_cast<std::int64_t>(key(t) >> 32));
        }
        s.near.clear();
        scan(s, until, [&](const Collision& c) {
            if (contains(around, c.cell)) {
                s.near.push_back(c);
            }
        });
        for (T& t : found) {
            std::uint64_t& k = key(t);
            const auto item = static_cast<std::uint32_t>(k);
            const auto first = static_cast<std::int64_t>(k >> 32);
            for (const Collision& c : s.near) {
                if (c.index >= first) {
                    break;
                }
                if (contains(ranges_[item], c.cell)) {
                    k = static_cast<std::uint64_t>(c.index) << 32 | item;
                    break;
                }
            }
        }
    }

private:
    struct Range {
        Cell lo{};
        Cell hi{};
    };
    struct Shared {
        std::uint32_t bucket = 0;
        Cell cell{};
        auto operator<=>(const Shared&) const = default;
    };

    [[nodiscard]] Cell cell_of(Vd p) const;
    [[nodiscard]] static std::uint32_t hash(std::int64_t x, std::int64_t y, std::int64_t z) {
        return static_cast<std::uint32_t>(x) * 73856093U ^
               static_cast<std::uint32_t>(y) * 19349663U ^
               static_cast<std::uint32_t>(z) * 83492791U;
    }
    [[nodiscard]] std::uint32_t nested_bucket(int level, const Cell& c) const;
    [[nodiscard]] bool packs(const Cell& c) const;
    [[nodiscard]] std::uint32_t pack(const Cell& c) const;
    [[nodiscard]] Cell unpack(std::uint32_t key) const;
    struct Part;
    void occupy(std::uint32_t bucket, const Cell& c, Part& part);
    // Calls f(collision) for the last query's collisions at scan indices below `until`, in scan
    // order.
    template <typename F>
    void scan(const Scratch& s, std::int64_t until, F&& f) const {
        if (s.empty) {
            return;
        }
        std::int64_t index = 0;
        for (std::int64_t z = s.lo[2]; z <= s.hi[2]; ++z) {
            for (std::int64_t y = s.lo[1]; y <= s.hi[1]; ++y) {
                for (std::int64_t x = s.lo[0]; x <= s.hi[0]; ++x, ++index) {
                    if (index >= until) {
                        return;
                    }
                    const std::uint32_t b = hash(x, y, z) & mask_;
                    if ((occupied_[b >> 6] >> (b & 63U) & 1U) == 0) {
                        continue;
                    }
                    const std::uint32_t o = occupancy_[b];
                    const Cell c{x, y, z};
                    if ((o & shared_run) == 0) {
                        if (!packs(c) || pack(c) != o) {
                            f(Collision{index, unpack(o)});
                        }
                        continue;
                    }
                    for (std::size_t k = o & ~shared_run;
                         k < shared_.size() && shared_[k].bucket == b; ++k) {
                        if (shared_[k].cell != c) {
                            f(Collision{index, shared_[k].cell});
                        }
                    }
                }
            }
        }
    }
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
    [[nodiscard]] static bool contains(const Range& r, const Cell& c) {
        return r.lo[0] <= c[0] && c[0] <= r.hi[0] && r.lo[1] <= c[1] && c[1] <= r.hi[1] &&
               r.lo[2] <= c[2] && c[2] <= r.hi[2];
    }
    // Calls f(item) for every item whose cells include c.
    template <typename F>
    void containing(const Cell& c, F&& f) const {
        for (int l = 0; l < 64; ++l) {
            if ((levels_ >> l & 1U) == 0) {
                continue;
            }
            const std::uint32_t b = nested_bucket(l, {c[0] >> l, c[1] >> l, c[2] >> l});
            for (std::uint32_t k = nested_offset_[b]; k < nested_offset_[b + 1]; ++k) {
                if (contains(ranges_[nested_items_[k]], c)) {
                    f(nested_items_[k]);
                }
            }
        }
    }

    // Occupancy of a bucket: no occupied cell hashes to it, one (packed), or several, listed in
    // shared_ from the index under shared_run (shared_cell while building).
    static constexpr std::uint32_t no_cell = 0;
    static constexpr std::uint32_t shared_cell = 1;
    static constexpr std::uint32_t shared_run = 0x80000000U;

    bool built_ = false;
    double inverse_cell_ = 1.0;
    std::uint32_t mask_ = 0; // of the per-cell table the order follows
    // What each worker found of its items while building.
    struct Part {
        std::vector<Shared> shared;
        std::vector<Shared> recent; // the cells last listed, by hash
        std::size_t total = 0;      // cells
        std::size_t entries = 0;    // in the nested grids
        Cell origin{std::numeric_limits<std::int64_t>::max(),
                    std::numeric_limits<std::int64_t>::max(),
                    std::numeric_limits<std::int64_t>::max()};
        Cell top{std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::min(),
                 std::numeric_limits<std::int64_t>::min()};
        std::int64_t extent = 0;
        std::uint64_t levels = 0;
    };
    std::vector<Part> parts_;
    std::vector<std::uint8_t> level_;
    std::vector<std::uint32_t> fill_;
    std::vector<Range> ranges_;
    std::int64_t extent_ = 0; // the most cells an item spans along an axis, less one
    // Per bucket of that table: no occupied cell, one (packed relative to origin_, plus 2), or
    // several (shared_run and where shared_ lists them).
    std::vector<std::uint32_t> occupancy_;
    std::vector<std::uint64_t> occupied_; // a bit per bucket: is any cell there

    std::vector<Shared> shared_;
    Cell origin_{};
    bool packed_ = false; // every occupied cell packs
    // The nested grids: items by (level, cell of the level), in one hashed table.
    std::uint64_t levels_ = 0; // bit l: some item is in level l
    std::uint32_t nested_mask_ = 0;
    std::vector<std::uint32_t> nested_offset_;
    std::vector<std::uint32_t> nested_items_;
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
    // A record found by a query, with the query's order key.
    struct Hit {
        std::uint64_t key = 0;
        double side = 0.0; // vf between layers: which side of the triangle the vertex is on
        Record record;
    };
    struct Scratch {
        HashGrid::Scratch cloth;
        HashGrid::Scratch obstacle;
        std::vector<Hit> hits;
        std::vector<std::pair<double, std::uint32_t>> nearest; // box gap, item
        std::array<std::vector<Record>, 3> records;            // vertices, edges, obstacle vertices
    };

    void prepare(std::span<const Vd> x, const std::vector<std::array<std::uint32_t, 3>>& triangles,
                 const ClothTopology& topo, const ClothVertexData& data, const Obstacle& obstacle,
                 bool obstacle_moved, const ProximitySettings& settings, unsigned w, unsigned count,
                 const std::function<void()>& sync);
    void finish(std::size_t n, const ClothVertexData& data, const ProximitySettings& settings,
                unsigned w, unsigned count, const std::function<void()>& sync, Proximity& out);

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
