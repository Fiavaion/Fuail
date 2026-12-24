// Live update of a running simulation (FR-SIM-07, D8): parameter patches for an edit that keeps
// the mesh, and the transfer of the garment's state through pattern coordinates for one that
// remeshes.
#include <fuail/core/sim.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace fuail::sim {
namespace {

using pattern::Vec2;

// Barycentric weights of p in the triangle (a, b, c); unclamped, so outside it some are negative.
// Empty for a degenerate triangle.
std::optional<std::array<double, 3>> weights(Vec2 p, Vec2 a, Vec2 b, Vec2 c) {
    const double det = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    if (std::abs(det) < 1e-12) {
        return std::nullopt;
    }
    const double wb = ((p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y)) / det;
    const double wc = ((b.x - a.x) * (p.y - a.y) - (p.x - a.x) * (b.y - a.y)) / det;
    return std::array{1.0 - wb - wc, wb, wc};
}

// The point of the segment ab nearest p: its squared distance from p, and its fraction along ab.
struct Nearest {
    double d2 = 0.0;
    double t = 0.0;
};

Nearest nearest_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double len2 = dx * dx + dy * dy;
    const double t =
        len2 > 0.0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0, 1.0) : 0.0;
    const double ex = a.x + t * dx - p.x;
    const double ey = a.y + t * dy - p.y;
    return {ex * ex + ey * ey, t};
}

// How far inside a triangle a point on its edge still counts, in barycentric weight.
constexpr double inside_tolerance = 1e-9;

// The position of pattern point p in old piece `piece` of `from`.
Vec3f old_position(const SimMesh& from, std::span<const Vec3f> positions, std::size_t piece,
                   Vec2 p) {
    std::uint32_t best = no_index;
    std::array<double, 3> best_w{};
    double best_d2 = std::numeric_limits<double>::infinity();
    for (std::uint32_t t = from.piece_triangle_offset[piece];
         t < from.piece_triangle_offset[piece + 1]; ++t) {
        const auto& tri = from.triangles[t];
        const Vec2 a = from.pattern_mm[tri[0]];
        const Vec2 b = from.pattern_mm[tri[1]];
        const Vec2 c = from.pattern_mm[tri[2]];
        const std::optional<std::array<double, 3>> w = weights(p, a, b, c);
        if (!w) {
            continue;
        }
        if ((*w)[0] >= -inside_tolerance && (*w)[1] >= -inside_tolerance &&
            (*w)[2] >= -inside_tolerance) {
            best = t;
            best_w = *w;
            break;
        }
        // Outside: the nearest point of the triangle's edges.
        const std::array<Vec2, 3> corner{a, b, c};
        for (std::size_t i = 0; i < 3; ++i) {
            const std::size_t j = (i + 1) % 3;
            const Nearest n = nearest_on_segment(p, corner[i], corner[j]);
            if (n.d2 < best_d2) {
                best_d2 = n.d2;
                best = t;
                best_w = {};
                best_w[i] = 1.0 - n.t;
                best_w[j] = n.t;
            }
        }
    }
    if (best == no_index) {
        throw std::invalid_argument("sim: a piece to transfer from has no triangles");
    }
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    for (std::size_t i = 0; i < 3; ++i) {
        const Vec3f& q = positions[from.triangles[best][i]];
        x += best_w[i] * q.x;
        y += best_w[i] * q.y;
        z += best_w[i] * q.z;
    }
    return {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
}

template <typename T>
void patch_differences(const std::vector<T>& from, const std::vector<T>& to,
                       std::vector<ElementParamPatch>& out, auto make) {
    for (std::size_t i = 0; i < to.size(); ++i) {
        if (!(from[i] == to[i])) {
            out.emplace_back(make(static_cast<std::uint32_t>(i), to[i]));
        }
    }
}

} // namespace

bool same_topology(const Model& a, const Model& b) {
    return a.mesh.pieces == b.mesh.pieces &&
           a.mesh.piece_vertex_offset == b.mesh.piece_vertex_offset &&
           a.mesh.piece_triangle_offset == b.mesh.piece_triangle_offset &&
           a.mesh.pattern_mm == b.mesh.pattern_mm && a.mesh.triangles == b.mesh.triangles &&
           a.mesh.hinges == b.mesh.hinges && a.mesh.layers == b.mesh.layers &&
           a.constraints.sewing == b.constraints.sewing;
}

std::vector<ElementParamPatch> param_patches(const ElementParams& from, const ElementParams& to) {
    if (from.triangles.size() != to.triangles.size() || from.hinges.size() != to.hinges.size() ||
        from.vertices.size() != to.vertices.size()) {
        throw std::invalid_argument("sim: element parameters of different meshes");
    }
    std::vector<ElementParamPatch> out;
    patch_differences(from.triangles, to.triangles, out,
                      [](std::uint32_t i, const TriangleParams& p) { return TrianglePatch{i, p}; });
    patch_differences(from.hinges, to.hinges, out,
                      [](std::uint32_t i, const HingeParams& p) { return HingePatch{i, p}; });
    patch_differences(from.vertices, to.vertices, out,
                      [](std::uint32_t i, const VertexParams& p) { return VertexPatch{i, p}; });
    return out;
}

std::vector<Vec3f> transfer_positions(const SimMesh& from, std::span<const Vec3f> positions,
                                      const SimMesh& to) {
    if (positions.size() != from.positions.size()) {
        throw std::invalid_argument("sim: positions do not match the mesh to transfer from");
    }
    std::vector<Vec3f> out(to.positions.size());
    for (std::size_t piece = 0; piece < to.pieces.size(); ++piece) {
        const std::uint32_t v0 = to.piece_vertex_offset[piece];
        const std::uint32_t v1 = to.piece_vertex_offset[piece + 1];
        const auto found = std::find(from.pieces.begin(), from.pieces.end(), to.pieces[piece]);
        if (found == from.pieces.end()) {
            for (std::uint32_t v = v0; v < v1; ++v) {
                const Vec3f& p = to.positions[v];
                out[v] = {static_cast<float>(to.origin.x + p.x),
                          static_cast<float>(to.origin.y + p.y),
                          static_cast<float>(to.origin.z + p.z)};
            }
            continue;
        }
        const auto old = static_cast<std::size_t>(found - from.pieces.begin());
        const std::uint32_t o0 = from.piece_vertex_offset[old];
        const std::uint32_t o1 = from.piece_vertex_offset[old + 1];
        if (o1 - o0 == v1 - v0 && std::equal(to.pattern_mm.begin() + v0, to.pattern_mm.begin() + v1,
                                             from.pattern_mm.begin() + o0)) {
            std::copy(positions.begin() + o0, positions.begin() + o1, out.begin() + v0);
            continue;
        }
        for (std::uint32_t v = v0; v < v1; ++v) {
            out[v] = old_position(from, positions, old, to.pattern_mm[v]);
        }
    }
    return out;
}

} // namespace fuail::sim
