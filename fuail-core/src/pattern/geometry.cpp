#include <fuail/core/geometry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <span>
#include <vector>

namespace fuail::pattern {

namespace {

double norm(Vec2 v) {
    return std::hypot(v.x, v.y);
}

// 5-point Gauss–Legendre nodes and weights on [-1, 1].
constexpr std::array<double, 5> gl_x{0.0, -0.5384693101056831, 0.5384693101056831,
                                     -0.9061798459386640, 0.9061798459386640};
constexpr std::array<double, 5> gl_w{0.5688888888888889, 0.4786286704993665, 0.4786286704993665,
                                     0.2369268850561891, 0.2369268850561891};

double speed_integral(const Cubic& c, double a, double b) {
    const double half = 0.5 * (b - a);
    const double mid = 0.5 * (a + b);
    double sum = 0.0;
    for (std::size_t k = 0; k < gl_x.size(); ++k) {
        sum += gl_w[k] * norm(derivative_at(c, mid + half * gl_x[k]));
    }
    return half * sum;
}

double adaptive_length(const Cubic& c, double a, double b, double whole, double tolerance,
                       int depth) {
    const double mid = 0.5 * (a + b);
    const double left = speed_integral(c, a, mid);
    const double right = speed_integral(c, mid, b);
    if (depth >= 24 || std::abs(left + right - whole) <= tolerance) {
        return left + right;
    }
    return adaptive_length(c, a, mid, left, 0.5 * tolerance, depth + 1) +
           adaptive_length(c, mid, b, right, 0.5 * tolerance, depth + 1);
}

double chord_scale(const Cubic& c) {
    return norm(c.p1 - c.p0) + norm(c.p2 - c.p1) + norm(c.p3 - c.p2);
}

double distance_to_line(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len = norm(ab);
    if (len == 0.0) {
        return norm(p - a);
    }
    return std::abs(cross(ab, p - a)) / len;
}

void flatten_cubic(const Cubic& c, double tolerance, int depth, std::vector<Vec2>& out) {
    // Emits the start point of every flat-enough piece.
    if (depth >= 16 || (distance_to_line(c.p1, c.p0, c.p3) <= tolerance &&
                        distance_to_line(c.p2, c.p0, c.p3) <= tolerance)) {
        out.push_back(c.p0);
        return;
    }
    const auto [first, second] = split(c, 0.5);
    flatten_cubic(first, tolerance, depth + 1, out);
    flatten_cubic(second, tolerance, depth + 1, out);
}

void flatten_segment(const Node& from, const Node& to, double tolerance, std::vector<Vec2>& out) {
    if (from.segment == SegmentKind::line) {
        out.push_back(from.position);
        return;
    }
    flatten_cubic(segment_curve(from, to), tolerance, 0, out);
}

} // namespace

Cubic segment_curve(const Node& from, const Node& to) {
    if (from.segment == SegmentKind::cubic) {
        return {from.position, from.handle_out, from.handle_in, to.position};
    }
    const Vec2 d = to.position - from.position;
    return {from.position, from.position + (1.0 / 3.0) * d, from.position + (2.0 / 3.0) * d,
            to.position};
}

Vec2 point_at(const Cubic& c, double t) {
    const double u = 1.0 - t;
    return (u * u * u) * c.p0 + (3.0 * u * u * t) * c.p1 + (3.0 * u * t * t) * c.p2 +
           (t * t * t) * c.p3;
}

Vec2 derivative_at(const Cubic& c, double t) {
    const double u = 1.0 - t;
    return (3.0 * u * u) * (c.p1 - c.p0) + (6.0 * u * t) * (c.p2 - c.p1) +
           (3.0 * t * t) * (c.p3 - c.p2);
}

std::pair<Cubic, Cubic> split(const Cubic& c, double t) {
    const auto lerp = [t](Vec2 a, Vec2 b) { return a + t * (b - a); };
    const Vec2 a = lerp(c.p0, c.p1);
    const Vec2 b = lerp(c.p1, c.p2);
    const Vec2 d = lerp(c.p2, c.p3);
    const Vec2 ab = lerp(a, b);
    const Vec2 bd = lerp(b, d);
    const Vec2 mid = lerp(ab, bd);
    return {Cubic{c.p0, a, ab, mid}, Cubic{mid, bd, d, c.p3}};
}

double length_to(const Cubic& c, double t) {
    t = std::clamp(t, 0.0, 1.0);
    if (t == 0.0) {
        return 0.0;
    }
    const double tolerance = 1e-10 * std::max(chord_scale(c), 1e-12);
    return adaptive_length(c, 0.0, t, speed_integral(c, 0.0, t), tolerance, 0);
}

double length(const Cubic& c) {
    return length_to(c, 1.0);
}

double parameter_at_fraction(const Cubic& c, double fraction) {
    fraction = std::clamp(fraction, 0.0, 1.0);
    const double total = length(c);
    if (total == 0.0 || fraction == 0.0 || fraction == 1.0) {
        return fraction;
    }
    const double target = fraction * total;
    double lo = 0.0;
    double hi = 1.0;
    double t = fraction;
    for (int i = 0; i < 60; ++i) {
        const double f = length_to(c, t) - target;
        if (std::abs(f) <= 1e-12 * total) {
            break;
        }
        (f > 0.0 ? hi : lo) = t;
        const double speed = norm(derivative_at(c, t));
        const double newton = speed > 0.0 ? t - f / speed : -1.0;
        t = newton > lo && newton < hi ? newton : 0.5 * (lo + hi);
    }
    return t;
}

Nearest nearest_point(const Cubic& c, SegmentKind kind, Vec2 p) {
    if (kind == SegmentKind::line) {
        const Vec2 ab = c.p3 - c.p0;
        const double len2 = dot(ab, ab);
        const double t = len2 > 0.0 ? std::clamp(dot(p - c.p0, ab) / len2, 0.0, 1.0) : 0.0;
        return {t, norm(p - (c.p0 + t * ab))};
    }
    // A coarse scan, then golden-section search in the best bracket.
    constexpr int coarse = 32;
    const auto distance = [&](double t) { return norm(point_at(c, t) - p); };
    double best_t = 0.0;
    double best = distance(0.0);
    for (int i = 1; i <= coarse; ++i) {
        const double t = static_cast<double>(i) / coarse;
        if (const double d = distance(t); d < best) {
            best = d;
            best_t = t;
        }
    }
    double lo = std::max(0.0, best_t - 1.0 / coarse);
    double hi = std::min(1.0, best_t + 1.0 / coarse);
    const double ratio = (std::sqrt(5.0) - 1.0) / 2.0;
    for (int i = 0; i < 48; ++i) {
        const double a = hi - ratio * (hi - lo);
        const double b = lo + ratio * (hi - lo);
        if (distance(a) < distance(b)) {
            hi = b;
        } else {
            lo = a;
        }
    }
    const double t = 0.5 * (lo + hi);
    const double d = distance(t);
    return d < best ? Nearest{t, d} : Nearest{best_t, best};
}

Cubic loop_segment(std::span<const Node> nodes, std::size_t i) {
    return segment_curve(nodes[i], nodes[(i + 1) % nodes.size()]);
}

double loop_length(std::span<const Node> nodes) {
    double total = 0.0;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        total += length(loop_segment(nodes, i));
    }
    return total;
}

double signed_area(std::span<const Node> nodes) {
    // Green's theorem: 0.5 * integral of (x y' - y x') dt. The integrand of a cubic is a
    // polynomial of degree 5, which 3-point Gauss–Legendre integrates exactly.
    constexpr std::array<double, 3> x3{-0.7745966692414834, 0.0, 0.7745966692414834};
    constexpr std::array<double, 3> w3{5.0 / 9.0, 8.0 / 9.0, 5.0 / 9.0};
    double area = 0.0;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const Cubic c = loop_segment(nodes, i);
        for (std::size_t k = 0; k < x3.size(); ++k) {
            const double t = 0.5 + 0.5 * x3[k];
            area += 0.5 * w3[k] * cross(point_at(c, t), derivative_at(c, t));
        }
    }
    return 0.5 * area; // the factor 0.5 maps [-1, 1] onto [0, 1]
}

void reverse_loop(std::vector<Node>& nodes) {
    const std::size_t k = nodes.size();
    if (k < 2) {
        return;
    }
    std::vector<Node> reversed(k);
    for (std::size_t j = 0; j < k; ++j) {
        const Node& at = nodes[(k - j) % k];          // the node that lands in slot j
        const Node& segment = nodes[(k - j - 1) % k]; // its new outgoing segment, reversed
        Node& out = reversed[j];
        out.id = at.id;
        out.position = at.position;
        out.segment = segment.segment;
        out.handle_out = segment.handle_in;
        out.handle_in = segment.handle_out;
        out.seam_allowance = segment.seam_allowance;
    }
    nodes = std::move(reversed);
}

std::vector<Vec2> flatten_loop(std::span<const Node> nodes, double tolerance) {
    std::vector<Vec2> out;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        flatten_segment(nodes[i], nodes[(i + 1) % nodes.size()], tolerance, out);
    }
    return out;
}

std::vector<Vec2> flatten_path(std::span<const Node> nodes, double tolerance) {
    std::vector<Vec2> out;
    for (std::size_t i = 0; i + 1 < nodes.size(); ++i) {
        flatten_segment(nodes[i], nodes[i + 1], tolerance, out);
    }
    if (!nodes.empty()) {
        out.push_back(nodes.back().position);
    }
    return out;
}

namespace {

// Even-odd test against a closed polyline.
bool inside_polygon(const std::vector<Vec2>& polygon, Vec2 p) {
    bool inside = false;
    if (polygon.empty()) {
        return inside;
    }
    for (std::size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
        const Vec2 a = polygon[i];
        const Vec2 b = polygon[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y)) {
            inside = !inside;
        }
    }
    return inside;
}

bool near_loop(std::span<const Node> nodes, Vec2 p, double tolerance) {
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (nearest_point(loop_segment(nodes, i), nodes[i].segment, p).distance <= tolerance) {
            return true;
        }
    }
    return false;
}

} // namespace

bool piece_contains(const Piece& piece, Vec2 p, double tolerance) {
    // Flattened ten times finer than the tolerance, the polygons classify every point farther
    // than the tolerance from the curves correctly; nearer points are inside anyway.
    const double flatness = 0.1 * tolerance;
    bool inside = inside_polygon(flatten_loop(piece.outline, flatness), p);
    for (const Hole& h : piece.holes) {
        if (inside && inside_polygon(flatten_loop(h.nodes, flatness), p)) {
            inside = false;
        }
    }
    return inside || near_loop(piece.outline, p, tolerance) ||
           std::any_of(piece.holes.begin(), piece.holes.end(),
                       [&](const Hole& h) { return near_loop(h.nodes, p, tolerance); });
}

Extent outline_bounds(const Piece& piece) {
    Vec2 low{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    Vec2 high = -1.0 * low;
    const auto include = [&](Vec2 v) {
        low = {std::min(low.x, v.x), std::min(low.y, v.y)};
        high = {std::max(high.x, v.x), std::max(high.y, v.y)};
    };
    for (std::size_t i = 0; i < piece.outline.size(); ++i) {
        const Cubic c = loop_segment(piece.outline, i);
        include(c.p0);
        // Interior extremes per axis: the roots in (0, 1) of the derivative a t^2 + b t + k.
        const auto extremes = [&](double p0, double p1, double p2, double p3) {
            const double a = -p0 + 3.0 * p1 - 3.0 * p2 + p3;
            const double b = 2.0 * (p0 - 2.0 * p1 + p2);
            const double k = p1 - p0;
            std::array<double, 2> roots{-1.0, -1.0};
            if (std::abs(a) < 1e-12 * (std::abs(b) + std::abs(k) + 1e-300)) {
                if (b != 0.0) {
                    roots[0] = -k / b;
                }
            } else if (const double d = b * b - 4.0 * a * k; d >= 0.0) {
                roots = {(-b + std::sqrt(d)) / (2.0 * a), (-b - std::sqrt(d)) / (2.0 * a)};
            }
            for (const double t : roots) {
                if (t > 0.0 && t < 1.0) {
                    include(point_at(c, t));
                }
            }
        };
        extremes(c.p0.x, c.p1.x, c.p2.x, c.p3.x);
        extremes(c.p0.y, c.p1.y, c.p2.y, c.p3.y);
    }
    return {low, high};
}

Vec2 outline_centre(const Piece& piece) {
    const Extent box = outline_bounds(piece);
    return 0.5 * (box.low + box.high);
}

Point3 rotate_xyz(Point3 v, Point3 degrees) {
    const double to_radians = std::numbers::pi / 180.0;
    const Point3 a{degrees.x * to_radians, degrees.y * to_radians, degrees.z * to_radians};
    v = {v.x, std::cos(a.x) * v.y - std::sin(a.x) * v.z, std::sin(a.x) * v.y + std::cos(a.x) * v.z};
    v = {std::cos(a.y) * v.x + std::sin(a.y) * v.z, v.y,
         -std::sin(a.y) * v.x + std::cos(a.y) * v.z};
    return {std::cos(a.z) * v.x - std::sin(a.z) * v.y, std::sin(a.z) * v.x + std::cos(a.z) * v.y,
            v.z};
}

Point3 place_point(const Placement& placement, Vec2 centre, Vec2 p, double lift) {
    const Vec2 local = p - centre;
    Point3 v{local.x, local.y, lift};
    if (placement.wrap_radius_mm) {
        const double r = *placement.wrap_radius_mm;
        v.x = (r + lift) * std::sin(local.x / r);
        v.z = (r + lift) * std::cos(local.x / r) - r;
    }
    if (placement.bend && local.y > placement.bend->height_mm) {
        const double h = placement.bend->height_mm;
        const double r = placement.bend->radius_mm;
        const double s = local.y - h;
        v.y = h + r * std::sin(s / r);
        v.z -= r - r * std::cos(s / r);
    }
    v = rotate_xyz(v, placement.rotation_deg);
    const Point3& t = placement.position_mm;
    return {v.x + t.x, v.y + t.y, v.z + t.z};
}

Point3 place_point(const Piece& piece, const Placement& placement, Vec2 p) {
    return place_point(placement, outline_centre(piece), p);
}

Point3 turn_of(Point3 x, Point3 y, Point3 z) {
    constexpr double to_degrees = 180.0 / std::numbers::pi;
    const double about_y = std::asin(std::clamp(-x.z, -1.0, 1.0));
    if (std::abs(x.z) > 1.0 - 1e-12) { // turned a quarter about Y: X and Z turn as one
        return {std::atan2(-z.y, y.y) * to_degrees, about_y * to_degrees, 0.0};
    }
    return {std::atan2(y.z, z.z) * to_degrees, about_y * to_degrees,
            std::atan2(x.y, x.x) * to_degrees};
}

} // namespace fuail::pattern
