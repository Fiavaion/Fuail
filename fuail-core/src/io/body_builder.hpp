// Collects the meshes of a glTF or FBX file into one body mesh (FR-AVA-07, NFR-QUAL-05): each
// mesh's vertices placed by its node's 4x4 matrix and scaled to metres, its triangles offset to
// the merged vertex numbering, and the same limits as the OBJ reader.
#pragma once

#include <fuail/core/sim.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace fuail::io::detail {

// Larger meshes are refused before they exhaust memory, as for OBJ.
inline constexpr std::size_t max_body_vertices = std::size_t{1} << 25U;
inline constexpr std::size_t max_body_triangles = std::size_t{1} << 25U;
// A position farther from the origin than this, m, is refused as damage.
inline constexpr double max_body_coordinate_m = 1e4;

// A column-major 4x4 matrix, as glTF and ufbx store them: m[col * 4 + row].
using Matrix = std::array<double, 16>;

enum class BuildResult : std::uint8_t { ok, too_large, bad_position };

class BodyBuilder {
public:
    explicit BodyBuilder(double scale_to_m) : scale_(scale_to_m) {}

    // Starts a mesh placed by `m`; the vertex numbers given to triangle() count from here. Where
    // `m` mirrors (negative determinant), triangles are turned over so they keep facing outwards.
    void begin(const Matrix& m) {
        m_ = m;
        first_ = mesh_.positions.size();
        const double det = m[0] * (m[5] * m[10] - m[9] * m[6]) -
                           m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
        mirrored_ = det < 0.0;
    }

    [[nodiscard]] BuildResult vertex(double x, double y, double z) {
        if (mesh_.positions.size() == max_body_vertices) {
            return BuildResult::too_large;
        }
        std::array<float, 3> p{};
        for (std::size_t r = 0; r < 3; ++r) {
            const double v = scale_ * (m_[r] * x + m_[4 + r] * y + m_[8 + r] * z + m_[12 + r]);
            if (!(std::abs(v) <= max_body_coordinate_m)) { // also refuses NaN
                return BuildResult::bad_position;
            }
            p[r] = static_cast<float>(v);
        }
        mesh_.positions.push_back({p[0], p[1], p[2]});
        return BuildResult::ok;
    }

    // Vertices of the current mesh, which the caller has checked are below its vertex count.
    [[nodiscard]] BuildResult triangle(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        if (mesh_.triangles.size() == max_body_triangles) {
            return BuildResult::too_large;
        }
        const auto at = [&](std::uint32_t v) { return static_cast<std::uint32_t>(first_ + v); };
        if (mirrored_) {
            mesh_.triangles.push_back({at(a), at(c), at(b)});
        } else {
            mesh_.triangles.push_back({at(a), at(b), at(c)});
        }
        return BuildResult::ok;
    }

    [[nodiscard]] sim::BodyMesh& mesh() { return mesh_; }

private:
    double scale_;
    Matrix m_{};
    std::size_t first_ = 0;
    bool mirrored_ = false;
    sim::BodyMesh mesh_;
};

} // namespace fuail::io::detail
