#include "camera.hpp"

#include <algorithm>
#include <cmath>

namespace fuail::app::editor {

namespace {

Vec3d operator+(Vec3d a, Vec3d b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Vec3d operator-(Vec3d a, Vec3d b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vec3d operator*(double s, Vec3d a) {
    return {s * a.x, s * a.y, s * a.z};
}
double dot(Vec3d a, Vec3d b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Vec3d cross(Vec3d a, Vec3d b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec3d unit(Vec3d a) {
    const double n = std::sqrt(dot(a, a));
    return n > 0.0 ? (1.0 / n) * a : a;
}

constexpr double min_distance_m = 0.05;
constexpr double max_distance_m = 50.0;
// The share of the view's height round a framed box.
constexpr double frame_margin = 1.1;

} // namespace

void OrbitCamera::frame(Vec3d min, Vec3d max) {
    target_ = 0.5 * (min + max);
    const double radius = 0.5 * std::sqrt(dot(max - min, max - min));
    distance_ = std::clamp(frame_margin * radius / std::sin(0.5 * fov_y_rad), min_distance_m,
                           max_distance_m);
    yaw_ = 0.0;
    pitch_ = 0.0;
}

void OrbitCamera::orbit(double yaw_rad, double pitch_rad) {
    yaw_ += yaw_rad;
    pitch_ = std::clamp(pitch_ + pitch_rad, -max_pitch_rad, max_pitch_rad);
}

void OrbitCamera::pan(double right_share, double up_share) {
    const double height = 2.0 * distance_ * std::tan(0.5 * fov_y_rad);
    target_ = target_ + (right_share * height) * right() + (up_share * height) * up();
}

void OrbitCamera::zoom(double factor) {
    distance_ = std::clamp(distance_ * factor, min_distance_m, max_distance_m);
}

void OrbitCamera::look_from(Vec3d eye, Vec3d target) {
    const Vec3d back = eye - target;
    target_ = target;
    distance_ = std::clamp(std::sqrt(dot(back, back)), min_distance_m, max_distance_m);
    yaw_ = std::atan2(back.x, back.z);
    pitch_ = std::clamp(std::asin(std::clamp(back.y / distance_, -1.0, 1.0)), -max_pitch_rad,
                        max_pitch_rad);
}

void OrbitCamera::move(Vec3d by) {
    target_ = target_ + by;
}

Vec3d OrbitCamera::eye() const {
    const Vec3d back{std::cos(pitch_) * std::sin(yaw_), std::sin(pitch_),
                     std::cos(pitch_) * std::cos(yaw_)};
    return target_ + distance_ * back;
}

Vec3d OrbitCamera::forward() const {
    return unit(target_ - eye());
}

Vec3d OrbitCamera::right() const {
    return unit(cross(forward(), {0.0, 1.0, 0.0}));
}

Vec3d OrbitCamera::up() const {
    return cross(right(), forward());
}

std::array<float, 16> OrbitCamera::view_projection(double aspect) const {
    const Vec3d e = eye();
    const Vec3d f = forward();
    const Vec3d r = right();
    const Vec3d u = up();
    const double near = std::max(0.01, 0.02 * distance_);
    const double far = 10.0 * distance_ + 10.0;
    const double sy = 1.0 / std::tan(0.5 * fov_y_rad);
    const double sx = sy / aspect;
    const double a = far / (near - far);
    const double b = near * far / (near - far);
    // Rows of the view matrix: camera x = r, y = u, z = -f, about the eye.
    const std::array<std::array<double, 4>, 3> view{
        {{r.x, r.y, r.z, -dot(r, e)}, {u.x, u.y, u.z, -dot(u, e)}, {-f.x, -f.y, -f.z, dot(f, e)}}};
    // P * V, row by row: x' = sx x, y' = sy y, z' = a z + b, w' = -z.
    std::array<std::array<double, 4>, 4> m{};
    for (std::size_t c = 0; c < 4; ++c) {
        m[0][c] = sx * view[0][c];
        m[1][c] = sy * view[1][c];
        m[2][c] = a * view[2][c] + (c == 3 ? b : 0.0);
        m[3][c] = -view[2][c];
    }
    std::array<float, 16> out{};
    for (std::size_t c = 0; c < 4; ++c) {
        for (std::size_t r_i = 0; r_i < 4; ++r_i) {
            out[c * 4 + r_i] = static_cast<float>(m[r_i][c]);
        }
    }
    return out;
}

Ray OrbitCamera::ray(double x, double y, double aspect) const {
    const double t = std::tan(0.5 * fov_y_rad);
    return {eye(), unit(forward() + (x * t * aspect) * right() + (y * t) * up())};
}

std::optional<RayHit> ray_triangle(const Ray& ray, Vec3d p0, Vec3d p1, Vec3d p2) {
    // Möller-Trumbore.
    const Vec3d e1 = p1 - p0;
    const Vec3d e2 = p2 - p0;
    const Vec3d h = cross(ray.direction, e2);
    const double det = dot(e1, h);
    if (std::abs(det) < 1e-14) {
        return std::nullopt;
    }
    const double inv = 1.0 / det;
    const Vec3d s = ray.origin - p0;
    const double u = inv * dot(s, h);
    if (u < 0.0 || u > 1.0) {
        return std::nullopt;
    }
    const Vec3d q = cross(s, e1);
    const double v = inv * dot(ray.direction, q);
    if (v < 0.0 || u + v > 1.0) {
        return std::nullopt;
    }
    const double distance = inv * dot(e2, q);
    if (distance <= 0.0) {
        return std::nullopt;
    }
    return RayHit{distance, {1.0 - u - v, u, v}};
}

std::optional<std::array<double, 2>> OrbitCamera::project(Vec3d p, double aspect) const {
    const Vec3d d = p - eye();
    const double depth = dot(d, forward());
    if (depth <= 0.0) {
        return std::nullopt;
    }
    const double t = std::tan(0.5 * fov_y_rad);
    return std::array<double, 2>{dot(d, right()) / (depth * t * aspect),
                                 dot(d, up()) / (depth * t)};
}

} // namespace fuail::app::editor
