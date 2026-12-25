// Quaternions and vectors for recorded movement. Double precision; stored vectors are float.
#pragma once

#include <fuail/core/motion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace fuail::motion {

struct V3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

inline V3 wide(Vec3 v) {
    return {v.x, v.y, v.z};
}
inline Vec3 narrow(V3 v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}
inline V3 operator+(V3 a, V3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline V3 operator-(V3 a, V3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline V3 operator*(double s, V3 v) {
    return {s * v.x, s * v.y, s * v.z};
}
inline double dot(V3 a, V3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline V3 cross(V3 a, V3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline double size(V3 v) {
    return std::sqrt(dot(v, v));
}
// A zero vector stays one.
inline V3 unit(V3 v) {
    const double n = size(v);
    return n > 0.0 ? (1.0 / n) * v : v;
}

inline Quat operator*(Quat a, Quat b) {
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
            a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
inline Quat inverse(Quat q) {
    return {q.w, -q.x, -q.y, -q.z};
}
inline V3 operator*(Quat q, V3 v) {
    const V3 u{q.x, q.y, q.z};
    const V3 t = 2.0 * cross(u, v);
    return v + q.w * t + cross(u, t);
}
// No length gives no turn.
inline Quat normalised(Quat q) {
    const double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    return n > 1e-12 ? Quat{q.w / n, q.x / n, q.y / n, q.z / n} : Quat{};
}
inline Quat about(V3 axis, double radians) {
    const V3 a = std::sin(0.5 * radians) * unit(axis);
    return {std::cos(0.5 * radians), a.x, a.y, a.z};
}
// The smallest turn that takes the direction of `a` to that of `b`.
inline Quat between(V3 a, V3 b) {
    a = unit(a);
    b = unit(b);
    const double c = dot(a, b);
    if (c < -1.0 + 1e-9) { // opposite: half a turn about anything square to it
        const V3 other = std::abs(a.x) < 0.9 ? V3{1, 0, 0} : V3{0, 1, 0};
        return about(cross(a, other), std::numbers::pi);
    }
    const V3 n = cross(a, b);
    return normalised({1.0 + c, n.x, n.y, n.z});
}
// Part of the way from `a` to `b`, the short way round.
inline Quat mix(Quat a, Quat b, double t) {
    double c = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (c < 0.0) {
        b = {-b.w, -b.x, -b.y, -b.z};
        c = -c;
    }
    double u = 1.0 - t;
    double v = t;
    if (c < 1.0 - 1e-9) {
        const double angle = std::acos(c);
        u = std::sin(u * angle) / std::sin(angle);
        v = std::sin(v * angle) / std::sin(angle);
    }
    return normalised({u * a.w + v * b.w, u * a.x + v * b.x, u * a.y + v * b.y, u * a.z + v * b.z});
}
// The turn whose images of the X, Y and Z axes are x, y and z.
inline Quat from_axes(V3 x, V3 y, V3 z) {
    const double trace = x.x + y.y + z.z;
    if (trace > 0.0) {
        const double s = 2.0 * std::sqrt(trace + 1.0);
        return normalised({0.25 * s, (y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s});
    }
    if (x.x > y.y && x.x > z.z) {
        const double s = 2.0 * std::sqrt(1.0 + x.x - y.y - z.z);
        return normalised({(y.z - z.y) / s, 0.25 * s, (y.x + x.y) / s, (z.x + x.z) / s});
    }
    if (y.y > z.z) {
        const double s = 2.0 * std::sqrt(1.0 + y.y - x.x - z.z);
        return normalised({(z.x - x.z) / s, (y.x + x.y) / s, 0.25 * s, (z.y + y.z) / s});
    }
    const double s = 2.0 * std::sqrt(1.0 + z.z - x.x - y.y);
    return normalised({(x.y - y.x) / s, (z.x + x.z) / s, (z.y + y.z) / s, 0.25 * s});
}
inline Quat from_matrix(const Mat3& m) {
    return from_axes({m.m[0], m.m[3], m.m[6]}, {m.m[1], m.m[4], m.m[7]}, {m.m[2], m.m[5], m.m[8]});
}
inline Mat3 to_matrix(Quat q) {
    const Vec3 x = narrow(q * V3{1, 0, 0});
    const Vec3 y = narrow(q * V3{0, 1, 0});
    const Vec3 z = narrow(q * V3{0, 0, 1});
    return {{x.x, y.x, z.x, x.y, y.y, z.y, x.z, y.z, z.z}};
}

} // namespace fuail::motion
