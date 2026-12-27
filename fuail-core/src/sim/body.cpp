// The body as a collider (FR-SIM-03, ADR 0004): a signed distance grid built from a triangle mesh
// that need not be closed, and the built-in body as such a mesh.
//
// Samples within 2.5 spacings of the mesh get the exact distance to the nearest triangle, found by
// visiting the samples round each triangle, and their sign from the generalised winding number w
// (Jacobson et al. 2013): the solid angle the mesh subtends, over 4 pi, which is 1 inside a closed
// outward-wound mesh and 0 outside and degrades gracefully where the mesh has holes (the built-in
// body's eye sockets and mouth). Clusters of triangles far from the sample count as one dipole
// (Barill et al. 2018). Samples farther out take a chamfer distance transform of the band, and
// the sign of the band sample it came from: only near the surface does contact need the exact
// value. The band is built by threads in fixed slabs of z and the transform is serial, so the grid
// does not depend on the thread count.
#include "body.hpp"

#include "collision.hpp"
#include "elements.hpp"

#include <fuail/core/avatar.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/mesh_import.hpp>
#include <fuail/core/obj.hpp>
#include <fuail/core/sim.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace fuail::sim {
namespace {

using V = detail::V3<double>;
using detail::cross;
using detail::dot;
using detail::length;

// Triangles per leaf, and how far a cluster must be, in multiples of its radius, to count as a
// dipole (Barill et al. 2018 use 2).
constexpr std::uint32_t leaf_size = 4;
constexpr double dipole_distance = 2.0;
// Samples within this many spacings of a triangle get its exact distance and their own winding
// number; the rest are reached by the chamfer transform.
constexpr double band_samples = 2.5;
// What a sample's sign comes from.
constexpr std::uint8_t far_sample = 0;   // the chamfer transform
constexpr std::uint8_t band_outside = 1; // its winding number, below 1/2
constexpr std::uint8_t band_inside = 2;  // its winding number, 1/2 or more

V to_v(Vec3f a) {
    return {a.x, a.y, a.z};
}

struct Triangle {
    std::array<V, 3> p{};
};

struct Node {
    V lo{};
    V hi{};
    V centre{};      // area-weighted centroid
    V area_normal{}; // sum of the triangles' vector areas, 0.5 (b - a) x (c - a)
    double radius = 0.0;
    std::uint32_t first = 0; // leaf: first triangle in order; inner: the left child (right is +1)
    std::uint32_t count = 0; // triangles in a leaf; 0 for an inner node
};

// The squared distance from p to the triangle, by Ericson's region test (Real-Time Collision
// Detection, 5.1.5); a degenerate triangle falls back to its edges.
double segment_distance2(V p, V a, V b) {
    const V ab = b - a;
    const double len2 = dot(ab, ab);
    const double t = len2 > 0.0 ? std::clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
    const V q = a + t * ab - p;
    return dot(q, q);
}

double triangle_distance2(V p, const Triangle& tri) {
    const V a = tri.p[0];
    const V b = tri.p[1];
    const V c = tri.p[2];
    const V ab = b - a;
    const V ac = c - a;
    const V ap = p - a;
    const double d1 = dot(ab, ap);
    const double d2 = dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) {
        return dot(ap, ap);
    }
    const V bp = p - b;
    const double d3 = dot(ab, bp);
    const double d4 = dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) {
        return dot(bp, bp);
    }
    const V cp = p - c;
    const double d5 = dot(ab, cp);
    const double d6 = dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) {
        return dot(cp, cp);
    }
    const double vc = d1 * d4 - d3 * d2;
    const double vb = d5 * d2 - d1 * d6;
    const double va = d3 * d6 - d5 * d4;
    const double denom = va + vb + vc;
    if (!(denom > 0.0)) {
        return std::min(
            {segment_distance2(p, a, b), segment_distance2(p, b, c), segment_distance2(p, c, a)});
    }
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        return segment_distance2(p, a, b);
    }
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        return segment_distance2(p, a, c);
    }
    if (va <= 0.0 && d4 - d3 >= 0.0 && d5 - d6 >= 0.0) {
        return segment_distance2(p, b, c);
    }
    const V q = a + (vb / denom) * ab + (vc / denom) * ac - p;
    return dot(q, q);
}

// The solid angle the triangle subtends at p (van Oosterom and Strackee 1983), signed by its
// winding.
double solid_angle(V p, const Triangle& tri) {
    const V a = tri.p[0] - p;
    const V b = tri.p[1] - p;
    const V c = tri.p[2] - p;
    const double la = length(a);
    const double lb = length(b);
    const double lc = length(c);
    const double num = dot(a, cross(b, c));
    const double den = la * lb * lc + dot(a, b) * lc + dot(b, c) * la + dot(c, a) * lb;
    return 2.0 * std::atan2(num, den);
}

class Hierarchy {
public:
    explicit Hierarchy(std::vector<Triangle> triangles) : triangles_(std::move(triangles)) {
        order_.resize(triangles_.size());
        for (std::uint32_t i = 0; i < order_.size(); ++i) {
            order_[i] = i;
        }
        nodes_.reserve(2 * triangles_.size() / leaf_size + 2);
        nodes_.emplace_back();
        // (node, first, count) still to split.
        std::vector<std::array<std::uint32_t, 3>> todo{
            {0, 0, static_cast<std::uint32_t>(order_.size())}};
        while (!todo.empty()) {
            const auto [index, first, count] = todo.back();
            todo.pop_back();
            fill(index, first, count);
            if (count <= leaf_size) {
                nodes_[index].first = first;
                nodes_[index].count = count;
                continue;
            }
            // Split at the median centroid along the box's longest axis; ties by index, so the
            // tree does not depend on the standard library's sort.
            const Node& n = nodes_[index];
            const V extent = n.hi - n.lo;
            const int axis = extent.x >= extent.y && extent.x >= extent.z ? 0
                             : extent.y >= extent.z                       ? 1
                                                                          : 2;
            const auto key = [&](std::uint32_t t) {
                const Triangle& tri = triangles_[t];
                const V c = tri.p[0] + tri.p[1] + tri.p[2];
                return axis == 0 ? c.x : axis == 1 ? c.y : c.z;
            };
            std::sort(order_.begin() + first, order_.begin() + first + count,
                      [&](std::uint32_t a, std::uint32_t b) {
                          const double ka = key(a);
                          const double kb = key(b);
                          return ka < kb || (ka == kb && a < b);
                      });
            const auto left = static_cast<std::uint32_t>(nodes_.size());
            nodes_[index].first = left;
            nodes_[index].count = 0;
            nodes_.emplace_back();
            nodes_.emplace_back();
            const std::uint32_t half = count / 2;
            todo.push_back({left, first, half});
            todo.push_back({left + 1, first + half, count - half});
        }
    }

    // The generalised winding number at p.
    [[nodiscard]] double winding(V p) const {
        double omega = 0.0;
        std::array<std::uint32_t, 64> stack{};
        std::size_t top = 0;
        stack[top++] = 0;
        while (top > 0) {
            const Node& n = nodes_[stack[--top]];
            const V d = n.centre - p;
            const double r = length(d);
            if (r > dipole_distance * n.radius) {
                omega += dot(d, n.area_normal) / (r * r * r);
            } else if (n.count > 0) {
                for (std::uint32_t k = n.first; k < n.first + n.count; ++k) {
                    omega += solid_angle(p, triangles_[order_[k]]);
                }
            } else {
                stack[top++] = n.first;
                stack[top++] = n.first + 1;
            }
        }
        return omega / (4.0 * std::numbers::pi);
    }

    // The point of the mesh closest to p.
    [[nodiscard]] V closest(V p) const {
        double best = std::numeric_limits<double>::infinity();
        V best_point = p;
        std::array<std::uint32_t, 128> stack{};
        std::size_t top = 0;
        stack[top++] = 0;
        while (top > 0) {
            const Node& n = nodes_[stack[--top]];
            const V outside{std::max({n.lo.x - p.x, 0.0, p.x - n.hi.x}),
                            std::max({n.lo.y - p.y, 0.0, p.y - n.hi.y}),
                            std::max({n.lo.z - p.z, 0.0, p.z - n.hi.z})};
            if (dot(outside, outside) >= best) {
                continue;
            }
            if (n.count > 0) {
                for (std::uint32_t k = n.first; k < n.first + n.count; ++k) {
                    const Triangle& tri = triangles_[order_[k]];
                    const detail::TrianglePoint c =
                        detail::closest_on_triangle(p, tri.p[0], tri.p[1], tri.p[2]);
                    const V q = c.w[0] * tri.p[0] + c.w[1] * tri.p[1] + c.w[2] * tri.p[2];
                    const double d2 = dot(q - p, q - p);
                    if (d2 < best) {
                        best = d2;
                        best_point = q;
                    }
                }
            } else {
                stack[top++] = n.first;
                stack[top++] = n.first + 1;
            }
        }
        return best_point;
    }

private:
    void fill(std::uint32_t index, std::uint32_t first, std::uint32_t count) {
        Node& n = nodes_[index];
        const double inf = std::numeric_limits<double>::infinity();
        n.lo = {inf, inf, inf};
        n.hi = {-inf, -inf, -inf};
        double area = 0.0;
        V weighted{};
        V mean{};
        for (std::uint32_t k = first; k < first + count; ++k) {
            const Triangle& tri = triangles_[order_[k]];
            for (const V& q : tri.p) {
                n.lo = {std::min(n.lo.x, q.x), std::min(n.lo.y, q.y), std::min(n.lo.z, q.z)};
                n.hi = {std::max(n.hi.x, q.x), std::max(n.hi.y, q.y), std::max(n.hi.z, q.z)};
            }
            const V vector_area = 0.5 * cross(tri.p[1] - tri.p[0], tri.p[2] - tri.p[0]);
            const double a = length(vector_area);
            const V c = (1.0 / 3.0) * (tri.p[0] + tri.p[1] + tri.p[2]);
            n.area_normal = n.area_normal + vector_area;
            weighted = weighted + a * c;
            mean = mean + c;
            area += a;
        }
        n.centre = area > 0.0 ? (1.0 / area) * weighted : (1.0 / count) * mean;
        n.radius = 0.0;
        for (std::uint32_t k = first; k < first + count; ++k) {
            for (const V& q : triangles_[order_[k]].p) {
                n.radius = std::max(n.radius, length(q - n.centre));
            }
        }
    }

    std::vector<Triangle> triangles_;
    std::vector<std::uint32_t> order_;
    std::vector<Node> nodes_;
};

} // namespace

std::optional<DistanceGrid> build_distance_grid(const BodyMesh& body, Message& error,
                                                double spacing_m) {
    if (body.triangles.empty()) {
        error = {"sim.error.body_empty", {}};
        return std::nullopt;
    }
    std::vector<Triangle> triangles;
    triangles.reserve(body.triangles.size());
    const double inf = std::numeric_limits<double>::infinity();
    V lo{inf, inf, inf};
    V hi{-inf, -inf, -inf};
    for (const auto& t : body.triangles) {
        Triangle tri;
        for (std::size_t j = 0; j < 3; ++j) {
            if (t[j] >= body.positions.size()) {
                error = {"sim.error.body_invalid", {}};
                return std::nullopt;
            }
            const V q = to_v(body.positions[t[j]]);
            if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z)) {
                error = {"sim.error.body_invalid", {}};
                return std::nullopt;
            }
            tri.p[j] = q;
            lo = {std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
            hi = {std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
        }
        triangles.push_back(tri);
    }

    // The grid: the bounding box and a margin of samples on every side.
    DistanceGrid grid;
    grid.spacing = spacing_m;
    const std::array<double, 3> extent{hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
    double samples = 1.0;
    for (std::size_t a = 0; a < 3; ++a) {
        const double n = std::ceil(extent[a] / spacing_m) + 1.0 + 2.0 * grid_margin_samples;
        samples *= n;
        if (!(spacing_m > 0.0) || !std::isfinite(n) ||
            !(samples <= static_cast<double>(max_grid_samples))) {
            error = {"sim.error.body_too_large", {}};
            return std::nullopt;
        }
        grid.size[a] = static_cast<std::uint32_t>(n);
    }
    const double margin = grid_margin_samples * spacing_m;
    grid.origin = {lo.x - margin, lo.y - margin, lo.z - margin};
    const std::size_t nx = grid.size[0];
    const std::size_t ny = grid.size[1];
    const std::size_t nz = grid.size[2];
    const std::size_t total = nx * ny * nz;
    const double band = band_samples * spacing_m;
    std::vector<float> unsigned_distance(total, std::numeric_limits<float>::infinity());
    std::vector<std::uint8_t> state(total, far_sample);
    std::vector<std::uint8_t> inside_far(total, 0); // beyond the band, 1 inside

    // Within the band: the exact distance, the least over the triangles whose box, widened by the
    // band, holds the sample, and the sign from the winding number. Threads take fixed slabs of z.
    const Hierarchy tree(triangles);
    const auto index = [&](double v, double o, std::size_t n, bool up) {
        const double f = (v - o) / spacing_m;
        const double r = up ? std::floor(f) : std::ceil(f);
        return static_cast<std::size_t>(std::clamp(r, 0.0, static_cast<double>(n - 1)));
    };
    const unsigned threads =
        std::clamp(std::thread::hardware_concurrency(), 1U, static_cast<unsigned>(nz));
    const auto run = [&](const auto& job) {
        std::vector<std::thread> workers;
        workers.reserve(threads);
        for (unsigned t = 0; t < threads; ++t) {
            workers.emplace_back([&, t] { job(nz * t / threads, nz * (t + 1) / threads); });
        }
        for (std::thread& w : workers) {
            w.join();
        }
    };
    run([&](std::size_t k0, std::size_t k1) {
        for (const Triangle& tri : triangles) {
            V a = tri.p[0];
            V b = tri.p[0];
            for (const V& q : tri.p) {
                a = {std::min(a.x, q.x), std::min(a.y, q.y), std::min(a.z, q.z)};
                b = {std::max(b.x, q.x), std::max(b.y, q.y), std::max(b.z, q.z)};
            }
            const std::size_t za = std::max(index(a.z - band, grid.origin.z, nz, false), k0);
            const std::size_t zb = std::min(index(b.z + band, grid.origin.z, nz, true) + 1, k1);
            const std::size_t ya = index(a.y - band, grid.origin.y, ny, false);
            const std::size_t yb = index(b.y + band, grid.origin.y, ny, true);
            const std::size_t xa = index(a.x - band, grid.origin.x, nx, false);
            const std::size_t xb = index(b.x + band, grid.origin.x, nx, true);
            for (std::size_t k = za; k < zb; ++k) {
                for (std::size_t j = ya; j <= yb; ++j) {
                    for (std::size_t i = xa; i <= xb; ++i) {
                        const V p{grid.origin.x + spacing_m * static_cast<double>(i),
                                  grid.origin.y + spacing_m * static_cast<double>(j),
                                  grid.origin.z + spacing_m * static_cast<double>(k)};
                        float& d = unsigned_distance[i + nx * (j + ny * k)];
                        d = std::min(d, static_cast<float>(std::sqrt(triangle_distance2(p, tri))));
                    }
                }
            }
        }
        for (std::size_t k = k0; k < k1; ++k) {
            for (std::size_t j = 0; j < ny; ++j) {
                for (std::size_t i = 0; i < nx; ++i) {
                    const std::size_t at = i + nx * (j + ny * k);
                    if (!(unsigned_distance[at] <= band)) {
                        unsigned_distance[at] = std::numeric_limits<float>::infinity();
                        continue;
                    }
                    const V p{grid.origin.x + spacing_m * static_cast<double>(i),
                              grid.origin.y + spacing_m * static_cast<double>(j),
                              grid.origin.z + spacing_m * static_cast<double>(k)};
                    state[at] = std::abs(tree.winding(p)) >= 0.5 ? band_inside : band_outside;
                }
            }
        }
    });

    // Beyond the band: the least of a neighbour's distance plus the step to it (a chamfer
    // transform over the 26 neighbours, a few percent above the true distance at most), with that
    // neighbour's sign, in a forward raster pass over the neighbours already visited and a
    // backward pass over the rest. A sample far from the surface so takes the side of the band
    // nearest it, which near a hole is what the winding number says there.
    struct Neighbour {
        int dx = 0;
        int dy = 0;
        int dz = 0;
        std::ptrdiff_t offset = 0; // in the sample array
        float step = 0.0F;
    };
    std::vector<Neighbour> before; // earlier in raster order
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const std::ptrdiff_t offset = dx + static_cast<std::ptrdiff_t>(nx) *
                                                       (dy + static_cast<std::ptrdiff_t>(ny) * dz);
                if (offset < 0) {
                    before.push_back(
                        {dx, dy, dz, offset,
                         static_cast<float>(spacing_m * std::sqrt(dx * dx + dy * dy + dz * dz))});
                }
            }
        }
    }
    const auto relax = [&](std::size_t i, std::size_t j, std::size_t k, int direction) {
        const std::size_t at = i + nx * (j + ny * k);
        if (state[at] != far_sample) {
            return;
        }
        // Only samples on the grid's faces need their neighbours checked against its edges.
        const bool face = i == 0 || j == 0 || k == 0 || i + 1 == nx || j + 1 == ny || k + 1 == nz;
        for (const Neighbour& n : before) {
            if (face) {
                const auto ni =
                    static_cast<std::ptrdiff_t>(i) + static_cast<std::ptrdiff_t>(direction) * n.dx;
                const auto nj =
                    static_cast<std::ptrdiff_t>(j) + static_cast<std::ptrdiff_t>(direction) * n.dy;
                const auto nk =
                    static_cast<std::ptrdiff_t>(k) + static_cast<std::ptrdiff_t>(direction) * n.dz;
                if (ni < 0 || nj < 0 || nk < 0 || ni >= static_cast<std::ptrdiff_t>(nx) ||
                    nj >= static_cast<std::ptrdiff_t>(ny) ||
                    nk >= static_cast<std::ptrdiff_t>(nz)) {
                    continue;
                }
            }
            const auto q =
                static_cast<std::size_t>(static_cast<std::ptrdiff_t>(at) + direction * n.offset);
            const float through = unsigned_distance[q] + n.step;
            if (through < unsigned_distance[at]) {
                unsigned_distance[at] = through;
                inside_far[at] =
                    static_cast<std::uint8_t>(state[q] == band_inside || inside_far[q] != 0);
            }
        }
    };
    for (std::size_t k = 0; k < nz; ++k) {
        for (std::size_t j = 0; j < ny; ++j) {
            for (std::size_t i = 0; i < nx; ++i) {
                relax(i, j, k, 1);
            }
        }
    }
    for (std::size_t k = nz; k-- > 0;) {
        for (std::size_t j = ny; j-- > 0;) {
            for (std::size_t i = nx; i-- > 0;) {
                relax(i, j, k, -1);
            }
        }
    }
    grid.distance.resize(total);
    for (std::size_t at = 0; at < total; ++at) {
        const bool inside = state[at] == band_inside || inside_far[at] != 0;
        grid.distance[at] = inside ? -unsigned_distance[at] : unsigned_distance[at];
    }
    return grid;
}

double signed_distance(const DistanceGrid& grid, Vec3d world) {
    if (!detail::valid(grid)) {
        return std::numeric_limits<double>::infinity();
    }
    return detail::sample(
               grid, {world.x - grid.origin.x, world.y - grid.origin.y, world.z - grid.origin.z})
        .phi;
}

std::optional<ColliderSet> body_colliders(const BodyMesh& body, Message& error) {
    if (body.triangles.empty()) {
        error = {"sim.error.body_empty", {}};
        return std::nullopt;
    }
    for (const auto& t : body.triangles) {
        for (const std::uint32_t v : t) {
            if (v >= body.positions.size()) {
                error = {"sim.error.body_invalid", {}};
                return std::nullopt;
            }
        }
    }
    for (const Vec3f& p : body.positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            error = {"sim.error.body_invalid", {}};
            return std::nullopt;
        }
    }
    ColliderSet colliders;
    colliders.body = std::make_shared<const BodyMesh>(body);
    return colliders;
}

struct BodyDistance::Impl {
    explicit Impl(const BodyMesh& body) : hierarchy(triangles_of(body)) {}

    static std::vector<Triangle> triangles_of(const BodyMesh& body) {
        std::vector<Triangle> out;
        out.reserve(body.triangles.size());
        for (const auto& t : body.triangles) {
            out.push_back({{to_v(body.positions.at(t[0])), to_v(body.positions.at(t[1])),
                            to_v(body.positions.at(t[2]))}});
        }
        return out;
    }

    Hierarchy hierarchy;
};

BodyDistance::BodyDistance(const BodyMesh& body) : impl_(std::make_unique<const Impl>(body)) {
}
BodyDistance::BodyDistance(BodyDistance&&) noexcept = default;
BodyDistance& BodyDistance::operator=(BodyDistance&&) noexcept = default;
BodyDistance::~BodyDistance() = default;

double BodyDistance::signed_distance(Vec3d world) const {
    const V p{world.x, world.y, world.z};
    const double d = length(impl_->hierarchy.closest(p) - p);
    return std::abs(impl_->hierarchy.winding(p)) >= 0.5 ? -d : d;
}

Vec3d BodyDistance::closest_point(Vec3d world) const {
    const V q = impl_->hierarchy.closest({world.x, world.y, world.z});
    return {q.x, q.y, q.z};
}

bool BodyDistance::has_way_out(Vec3d inside) const {
    constexpr double beyond = 0.001; // m
    const Vec3d skin = closest_point(inside);
    const double k = beyond / std::abs(signed_distance(inside));
    return signed_distance({skin.x + k * (skin.x - inside.x), skin.y + k * (skin.y - inside.y),
                            skin.z + k * (skin.z - inside.z)}) > 0.5 * beyond;
}

namespace {

// The pull-out pass repeats until no vertex is more than this short of its offset (m), at most
// this many times.
constexpr double pull_out_tolerance_m = 1e-6;
constexpr int pull_out_passes = 32;
// Each pass averages the lifts over a ball of this many times the deepest shortfall.
constexpr double pull_out_spread = 8.0;

// Points grouped by cubic cells of one size, to find those within a cell's size of a point.
class Cells {
public:
    Cells(std::span<const V> x, double size) : x_(x), size_(size), sorted_(x.size()) {
        for (std::uint32_t v = 0; v < x.size(); ++v) {
            sorted_[v] = {key(cell(x[v].x), cell(x[v].y), cell(x[v].z)), v};
        }
        std::sort(sorted_.begin(), sorted_.end());
    }

    // Calls f(j, r²) for every point j within the cell size of p, r its distance over the size,
    // in the order of the points.
    template <class F>
    void near(V p, const F& f) const {
        const std::int64_t ci = cell(p.x);
        const std::int64_t cj = cell(p.y);
        const std::int64_t ck = cell(p.z);
        for (std::int64_t i = ci - 1; i <= ci + 1; ++i) {
            for (std::int64_t j = cj - 1; j <= cj + 1; ++j) {
                for (std::int64_t k = ck - 1; k <= ck + 1; ++k) {
                    const std::int64_t wanted = key(i, j, k);
                    auto it = std::lower_bound(sorted_.begin(), sorted_.end(),
                                               std::pair{wanted, std::uint32_t{0}});
                    for (; it != sorted_.end() && it->first == wanted; ++it) {
                        const V d = x_[it->second] - p;
                        const double r2 = dot(d, d) / (size_ * size_);
                        if (r2 < 1.0) {
                            f(it->second, r2);
                        }
                    }
                }
            }
        }
    }

private:
    [[nodiscard]] std::int64_t cell(double c) const {
        return static_cast<std::int64_t>(std::floor(c / size_));
    }

    static std::int64_t key(std::int64_t i, std::int64_t j, std::int64_t k) {
        constexpr std::uint64_t low = (std::uint64_t{1} << 20U) - 1;
        return static_cast<std::int64_t>((static_cast<std::uint64_t>(i) & low) << 40U |
                                         (static_cast<std::uint64_t>(j) & low) << 20U |
                                         (static_cast<std::uint64_t>(k) & low));
    }

    std::span<const V> x_;
    double size_;
    std::vector<std::pair<std::int64_t, std::uint32_t>> sorted_;
};

} // namespace

std::size_t pull_out_of_body(const BodyDistance& body, const Model& model, double min_contact_m,
                             std::span<Vec3f> points) {
    const SimMesh& mesh = model.mesh;
    if (points.size() != mesh.positions.size() ||
        model.params.vertices.size() != mesh.positions.size()) {
        throw std::invalid_argument(
            "pull_out_of_body: one point and one vertex parameter per vertex");
    }
    const auto contact = [&](std::size_t v) {
        return std::max(static_cast<double>(model.params.vertices.at(v).thickness), min_contact_m);
    };
    const std::size_t n = points.size();
    double gap = 0.0;
    for (std::size_t v = 0; v < n; ++v) {
        gap = std::max(gap, 2.0 * contact(v));
    }
    std::vector<double> offset(n);
    for (std::size_t piece = 0; piece + 1 < mesh.piece_vertex_offset.size(); ++piece) {
        const double layer = mesh.layers.empty() ? 0.0 : mesh.layers.at(piece);
        for (std::uint32_t v = mesh.piece_vertex_offset[piece];
             v < mesh.piece_vertex_offset[piece + 1]; ++v) {
            offset[v] = contact(v) + layer * gap;
        }
    }
    std::vector<V> x(n);
    for (std::size_t v = 0; v < n; ++v) {
        x[v] = {points[v].x, points[v].y, points[v].z};
    }
    std::vector<V> lift(n);
    std::vector<std::uint8_t> moved(n, 0);
    for (int pass = 0; pass < pull_out_passes; ++pass) {
        // Each vertex's height h above its offset and the deepest shortfall D. Heights in
        // [-D, D] are squeezed into [0, D]: a vertex's own lift is (D - h) / 2 along its outward
        // direction, from its nearest surface point towards it outside, away from it inside.
        std::vector<double> height(n);
        double depth = 0.0;
        for (std::size_t v = 0; v < n; ++v) {
            height[v] = body.signed_distance({x[v].x, x[v].y, x[v].z}) - offset[v];
            depth = std::max(depth, -height[v]);
        }
        if (!(depth > pull_out_tolerance_m)) {
            break;
        }
        for (std::size_t v = 0; v < n; ++v) {
            lift[v] = V{};
            if (!(height[v] < depth)) {
                continue;
            }
            const Vec3d q = body.closest_point({x[v].x, x[v].y, x[v].z});
            const V d = x[v] - V{q.x, q.y, q.z};
            const double len = length(d);
            if (len > 0.0) {
                const double sign = height[v] + offset[v] < 0.0 ? -1.0 : 1.0;
                lift[v] = (sign * 0.5 * (depth - height[v]) / len) * d;
            }
        }
        // Every vertex moves by the lifts averaged over a ball of radius 8 D round it. Cloth
        // started close to other cloth (the layers of a fold, pieces overlapping at a corner,
        // fractions of a millimetre apart) only stays uncrossed if neighbouring points move
        // almost alike: the averaged field changes slowly enough over a triangle that the flat
        // triangles between the moved vertices keep their order, layer over layer and piece over
        // piece. The lifts themselves change direction wherever the nearest surface point jumps
        // and size wherever the cloth meets the body at an angle, and moved the knife-pleated
        // skirt's stacked faces through each other. Averaging lifts the deepest vertices short of
        // their offsets; the next pass, with a smaller D, carries on.
        const Cells cells(x, pull_out_spread * depth);
        std::vector<V> step(n);
        for (std::size_t v = 0; v < n; ++v) {
            V sum{};
            double weight = 0.0;
            cells.near(x[v], [&](std::uint32_t j, double r2) {
                const double w = (1.0 - r2) * (1.0 - r2);
                sum = sum + w * lift[j];
                weight += w;
            });
            step[v] = (1.0 / weight) * sum;
        }
        for (std::size_t v = 0; v < n; ++v) {
            if (length(step[v]) > 0.0) {
                x[v] = x[v] + step[v];
                moved[v] = 1;
            }
        }
    }
    for (std::size_t v = 0; v < n; ++v) {
        if (moved[v] != 0) {
            points[v] = {static_cast<float>(x[v].x), static_cast<float>(x[v].y),
                         static_cast<float>(x[v].z)};
        }
    }
    return static_cast<std::size_t>(std::count(moved.begin(), moved.end(), std::uint8_t{1}));
}

namespace detail {

std::vector<float> builtin_values(const avatar::BodyModel& model, const pattern::Body& body) {
    std::vector<float> values = model.default_values();
    for (const auto& [name, value] : body.parameters) {
        if (const std::optional<std::size_t> i = model.find_parameter(name)) {
            values[*i] = static_cast<float>(value);
        }
    }
    return values;
}

std::optional<std::vector<avatar::Mat3>> pose_rotations(const avatar::BodyModel& model,
                                                        pattern::Pose pose) {
    switch (pose) {
    case pattern::Pose::a:
        return std::vector<avatar::Mat3>{};
    case pattern::Pose::t:
        return model.pose_rotations("t");
    case pattern::Pose::relaxed:
        return model.pose_rotations("relaxed");
    }
    return std::nullopt;
}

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
                shape = model->shape(builtin_values(*model, scene.body));
                pose = pose_rotations(*model, scene.body.pose);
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

} // namespace detail

namespace {

// The built-in body shaped by `values` (one per parameter) and posed (FR-AVA-05); empty if the
// model cannot shape or pose it. The A pose is the model's rest pose.
BodyMesh shaped_body_mesh(const avatar::BodyModel& model, std::span<const float> values,
                          pattern::Pose pose = pattern::Pose::a) {
    BodyMesh mesh;
    const std::optional<avatar::Shape> shape = model.shape(values);
    if (!shape) {
        return mesh; // empty: build_distance_grid refuses it with sim.error.body_empty
    }
    std::vector<avatar::Vec3> vertices = shape->vertices;
    const auto rotations = detail::pose_rotations(model, pose);
    if (!rotations) {
        return mesh;
    }
    if (!rotations->empty()) {
        const auto posed = model.pose(*shape, *rotations);
        if (!posed) {
            return mesh;
        }
        vertices = posed->vertices;
    }
    for (const avatar::Vec3& v : vertices) {
        mesh.positions.push_back({v.x, v.y, v.z});
    }
    mesh.triangles.assign(model.triangles().begin(), model.triangles().end());
    return mesh;
}

// An imported avatar placed by its gizmo transform (FR-AVA-07): scaled, rotated, then moved.
void place_body(BodyMesh& mesh, const pattern::BodyTransform& t) {
    constexpr double m_per_mm = 0.001;
    for (Vec3f& p : mesh.positions) {
        const pattern::Point3 r =
            pattern::rotate_xyz({t.scale * p.x, t.scale * p.y, t.scale * p.z}, t.rotation_deg);
        p = {static_cast<float>(r.x + t.position_mm.x * m_per_mm),
             static_cast<float>(r.y + t.position_mm.y * m_per_mm),
             static_cast<float>(r.z + t.position_mm.z * m_per_mm)};
    }
}

bool has_extension(std::string_view file, std::string_view ext) {
    return file.size() > ext.size() &&
           std::equal(
               ext.begin(), ext.end(), file.substr(file.size() - ext.size()).begin(),
               [](char a, char b) { return a == std::tolower(static_cast<unsigned char>(b)); });
}

} // namespace

BodyMesh rest_body_mesh(const avatar::BodyModel& model) {
    return shaped_body_mesh(model, model.default_values());
}

std::optional<BodyMesh>
scene_body_mesh(const pattern::Body& body,
                const std::map<std::string, std::vector<std::uint8_t>>& files, Message& error) {
    if (body.source == pattern::BodySource::builtin) {
        std::string reason;
        const std::optional<avatar::BodyModel> model = avatar::BodyModel::builtin(reason);
        if (!model) {
            error = Message{"sim.error.body_builtin", {}};
            return std::nullopt;
        }
        return shaped_body_mesh(*model, detail::builtin_values(*model, body), body.pose);
    }
    const auto found = files.find(body.file);
    if (found == files.end()) {
        error = Message{"container.error.missing_file", {{"name", body.file}}};
        return std::nullopt;
    }
    const std::vector<std::uint8_t>& bytes = found->second;
    std::optional<BodyMesh> mesh;
    if (has_extension(body.file, ".obj")) {
        const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        mesh = io::import_obj_mesh(text, body.scale, error);
    } else if (has_extension(body.file, ".gltf") || has_extension(body.file, ".glb")) {
        mesh = io::import_gltf_mesh(bytes, body.file, files, body.scale, error);
    } else if (has_extension(body.file, ".fbx")) {
        mesh = io::import_fbx_mesh(bytes, body.scale, error);
    } else {
        error = Message{"sim.error.body_format", {{"name", body.file}}};
        return std::nullopt;
    }
    if (mesh && body.transform) {
        place_body(*mesh, *body.transform);
    }
    return mesh;
}

std::optional<ColliderSet>
scene_colliders(const pattern::Body& body,
                const std::map<std::string, std::vector<std::uint8_t>>& files, Message& error) {
    const std::optional<BodyMesh> mesh = scene_body_mesh(body, files, error);
    if (!mesh) {
        return std::nullopt;
    }
    return body_colliders(*mesh, error);
}

void hold_to_body(ConstraintSet& constraints, const BodyMesh& body) {
    const auto at = [&](std::uint32_t k) {
        const Vec3f& p = body.positions[k];
        return detail::Vd{p.x, p.y, p.z};
    };
    for (Pin& pin : constraints.pins) {
        if (!pin.to_body) {
            continue;
        }
        const detail::Vd p{pin.target.x, pin.target.y, pin.target.z};
        double nearest = std::numeric_limits<double>::infinity();
        for (std::uint32_t k = 0; k < body.triangles.size(); ++k) {
            const auto& t = body.triangles[k];
            const detail::Vd a = at(t[0]);
            const detail::Vd b = at(t[1]);
            const detail::Vd c = at(t[2]);
            const detail::TrianglePoint on = detail::closest_on_triangle(p, a, b, c);
            const detail::Vd off = p - (on.w[0] * a + on.w[1] * b + on.w[2] * c);
            if (const double far = detail::length(off); far < nearest) {
                nearest = far;
                const detail::SurfaceFrame f = detail::surface_frame(a, b, c);
                pin.carried = {k,
                               on.w,
                               {detail::dot(off, f.along), detail::dot(off, f.across),
                                detail::dot(off, f.normal)}};
            }
        }
    }
}

} // namespace fuail::sim
