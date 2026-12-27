// The 3D window's camera (FR-SIM-06, NFR-UX-03): it orbits round a target point, pans and zooms,
// from the mouse or the keyboard, and turns a point of the view into a ray for picking cloth. World
// frame and units as the simulation: metres, +Y up, +Z the body's front. No ImGui or Dawn here.
#pragma once

#include <fuail/core/sim.hpp>

#include <array>
#include <optional>

namespace fuail::app::editor {

using sim::Vec3d;

struct Ray {
    Vec3d origin{};
    Vec3d direction{}; // unit length
};

// Where a ray meets a triangle in front of its origin (either side of it).
struct RayHit {
    double distance = 0.0;           // along the ray
    std::array<double, 3> weights{}; // of the triangle's corners
};
[[nodiscard]] std::optional<RayHit> ray_triangle(const Ray& ray, Vec3d p0, Vec3d p1, Vec3d p2);

class OrbitCamera {
public:
    static constexpr double fov_y_rad = 0.6109; // 35 degrees, vertical
    static constexpr double max_pitch_rad = 1.5;

    // Looks at the centre of the box from the front (+Z), far enough to see all of it.
    void frame(Vec3d min, Vec3d max);
    // Turns round the target: yaw about the world's up axis, pitch up and down (clamped).
    void orbit(double yaw_rad, double pitch_rad);
    // Moves the target and the eye together, in fractions of the view's height.
    void pan(double right, double up);
    // Moves towards the target (factor < 1) or away from it (factor > 1).
    void zoom(double factor);
    // Stands at `eye` and looks at `target`.
    void look_from(Vec3d eye, Vec3d target);
    // Moves the eye and the target by the same way, m.
    void move(Vec3d by);

    [[nodiscard]] Vec3d target() const { return target_; }
    [[nodiscard]] Vec3d eye() const;
    [[nodiscard]] Vec3d forward() const; // unit, from the eye towards the target
    [[nodiscard]] Vec3d right() const;   // unit
    [[nodiscard]] Vec3d up() const;      // unit

    // The view-projection matrix, column by column, for a view `aspect` wide per unit of
    // height: right-handed, depth 0 at the near plane and 1 at the far plane (WebGPU).
    [[nodiscard]] std::array<float, 16> view_projection(double aspect) const;
    // The ray through a point of the view, (-1, -1) bottom left to (1, 1) top right.
    [[nodiscard]] Ray ray(double x, double y, double aspect) const;
    // Where a world point appears in the view, as for ray(); nullopt behind the eye.
    [[nodiscard]] std::optional<std::array<double, 2>> project(Vec3d p, double aspect) const;

private:
    Vec3d target_{0.0, 0.0, 0.0};
    double distance_ = 3.0;
    double yaw_ = 0.0;
    double pitch_ = 0.0;
};

} // namespace fuail::app::editor
