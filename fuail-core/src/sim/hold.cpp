// Strengthen and Solidify (FR-SIM-06): one piece's parameters while it is held.
#include "elements.hpp"

#include <fuail/core/sim.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace fuail::sim {

namespace {

using V = detail::V3<double>;

// Calls act(hinge index) for each hinge that lies in the piece.
template <typename Act>
void each_hinge(const SimMesh& mesh, std::size_t piece, Act act) {
    const std::uint32_t first = mesh.piece_vertex_offset.at(piece);
    const std::uint32_t last = mesh.piece_vertex_offset.at(piece + 1);
    for (std::size_t h = 0; h < mesh.hinges.size(); ++h) {
        if (std::ranges::all_of(mesh.hinges[h].v,
                                [&](std::uint32_t v) { return v >= first && v < last; })) {
            act(h);
        }
    }
}

void multiply(TriangleParams& t, double factor) {
    for (float* const k : {&t.stretch_warp, &t.stretch_weft, &t.shear, &t.limit_stiffness}) {
        *k = static_cast<float>(*k * factor);
    }
}

// (S^2)^(-1/2) of the triangle's metric S^2 = F^T F, or the identity for a triangle with no area
// left: with F = R S, the rest matrix times this makes the deformation gradient the rotation R.
std::array<double, 3> unstretch(const std::array<V, 3>& x, const std::array<float, 4>& rest) {
    const V e1 = x[1] - x[0];
    const V e2 = x[2] - x[0];
    const V u = static_cast<double>(rest[0]) * e1 + static_cast<double>(rest[2]) * e2;
    const V v = static_cast<double>(rest[1]) * e1 + static_cast<double>(rest[3]) * e2;
    const double uu = dot(u, u);
    const double uv = dot(u, v);
    const double vv = dot(v, v);
    // S = (M + s I) / t for the 2x2 metric M, with s = sqrt(det M) and t = sqrt(tr M + 2 s).
    const double s = std::sqrt(std::max(0.0, uu * vv - uv * uv)); // the area's stretch
    constexpr double least_area = 0.01;
    if (!(s > least_area)) {
        return {1.0, 0.0, 1.0};
    }
    const double t = std::sqrt(uu + vv + 2.0 * s);
    const double k = 1.0 / (t * s); // 1 / (t det S)
    return {k * (vv + s), -k * uv, k * (uu + s)};
}

} // namespace

void strengthen(const SimMesh& mesh, std::span<const std::uint8_t> on, double factor,
                ElementParams& params) {
    if (on.size() != mesh.pieces.size()) {
        throw std::invalid_argument("strengthen: one entry per piece");
    }
    std::vector<std::uint8_t> strong(mesh.positions.size());
    for (std::size_t p = 0; p < on.size(); ++p) {
        if (on[p] == 0) {
            continue;
        }
        for (std::uint32_t t = mesh.piece_triangle_offset[p]; t < mesh.piece_triangle_offset[p + 1];
             ++t) {
            multiply(params.triangles.at(t), factor);
        }
        std::fill(strong.begin() + mesh.piece_vertex_offset[p],
                  strong.begin() + mesh.piece_vertex_offset[p + 1], std::uint8_t{1});
    }
    for (std::size_t h = 0; h < mesh.hinges.size(); ++h) {
        if (std::ranges::any_of(mesh.hinges[h].v,
                                [&](std::uint32_t v) { return strong[v] != 0; })) {
            float& k = params.hinges.at(h).stiffness;
            k = static_cast<float>(k * factor);
        }
    }
}

PieceShape piece_shape(const Model& model, std::span<const Vec3f> positions, std::size_t piece) {
    const SimMesh& mesh = model.mesh;
    if (positions.size() != mesh.positions.size()) {
        throw std::invalid_argument("piece_shape: positions do not match the model");
    }
    const auto at = [&](std::uint32_t v) {
        const Vec3f& p = positions[v];
        return V{p.x, p.y, p.z};
    };
    PieceShape shape;
    for (std::uint32_t t = mesh.piece_triangle_offset.at(piece);
         t < mesh.piece_triangle_offset.at(piece + 1); ++t) {
        const std::array<std::uint32_t, 3>& v = mesh.triangles[t];
        shape.unstretch.push_back(
            unstretch({at(v[0]), at(v[1]), at(v[2])}, model.params.triangles.at(t).rest));
    }
    each_hinge(mesh, piece, [&](std::size_t h) {
        const std::array<std::uint32_t, 4>& v = mesh.hinges[h].v;
        shape.angles.push_back(static_cast<float>(
            detail::hinge_angle<double>({at(v[0]), at(v[1]), at(v[2]), at(v[3])}, nullptr)));
    });
    return shape;
}

void solidify(const SimMesh& mesh, std::size_t piece, const PieceShape& shape, double strength,
              ElementParams& params) {
    const std::uint32_t first = mesh.piece_triangle_offset.at(piece);
    const std::uint32_t last = mesh.piece_triangle_offset.at(piece + 1);
    if (shape.unstretch.size() != last - first) {
        throw std::invalid_argument("solidify: the shape is not of this piece");
    }
    for (std::uint32_t t = first; t < last; ++t) {
        TriangleParams& p = params.triangles.at(t);
        p.compression = 1.0F;
        const auto& [uu, uv, vv] = shape.unstretch[t - first];
        // Each row (b_u, b_v) times the symmetric inverse stretch.
        for (const std::size_t row : {0U, 2U}) {
            const double bu = p.rest.at(row);
            const double bv = p.rest.at(row + 1);
            p.rest.at(row) = static_cast<float>(bu * uu + bv * uv);
            p.rest.at(row + 1) = static_cast<float>(bu * uv + bv * vv);
        }
    }
    std::size_t next = 0;
    each_hinge(mesh, piece, [&](std::size_t h) {
        if (next == shape.angles.size()) {
            throw std::invalid_argument("solidify: the shape is not of this piece");
        }
        HingeParams& p = params.hinges.at(h);
        p.stiffness = static_cast<float>(p.stiffness * strength);
        p.rest_angle = shape.angles[next++];
    });
}

} // namespace fuail::sim
