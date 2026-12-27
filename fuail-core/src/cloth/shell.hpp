// The garment's surface at one moment as the exports write it: vertices sewn together brought to
// one place, with one normal and one thickness, so that a seam leaves no crack.
#pragma once

#include <fuail/core/cloth.hpp>
#include <fuail/core/sim.hpp>

#include <cmath>
#include <span>
#include <vector>

namespace fuail::cloth::detail {

[[nodiscard]] inline sim::Vec3f plus(sim::Vec3f a, sim::Vec3f b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
[[nodiscard]] inline sim::Vec3f minus(sim::Vec3f a, sim::Vec3f b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
[[nodiscard]] inline sim::Vec3f times(float s, sim::Vec3f a) {
    return {s * a.x, s * a.y, s * a.z};
}
[[nodiscard]] inline sim::Vec3f cross(sim::Vec3f a, sim::Vec3f b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
// The formats ask for unit normals, so one without a direction points up.
[[nodiscard]] inline sim::Vec3f unit(sim::Vec3f a) {
    const float n = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    return n > 0.0F ? times(1.0F / n, a) : sim::Vec3f{0.0F, 1.0F, 0.0F};
}

struct Shell {
    std::vector<sim::Vec3f> positions{}; // the middle of the cloth
    std::vector<sim::Vec3f> normals{};   // of the right side
    std::vector<float> half{};           // the thickness, m

    // On the right side (1) or the wrong side (-1).
    [[nodiscard]] sim::Vec3f point(std::uint32_t v, float side) const {
        return plus(positions[v], times(side * half[v], normals[v]));
    }
};

// `thick` false: no thickness at all.
[[nodiscard]] Shell shell(const Surface& cloth, const sim::SimMesh& mesh,
                          std::span<const sim::Vec3f> positions, bool thick);

} // namespace fuail::cloth::detail
