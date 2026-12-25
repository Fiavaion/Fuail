#include "import_shared.hpp"

#include <fuail/core/geometry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace fuail::io::shared {

namespace {

using pattern::Cubic;
using pattern::Node;
using pattern::SegmentKind;
using pattern::Vec2;

double norm(Vec2 v) {
    return std::hypot(v.x, v.y);
}

// Points pattern::flatten_loop emits for one cubic. Each halving divides the control polygon's
// second differences by at least 4, and a piece whose second differences are all within the
// tolerance passes the flatness test (each inner control point lies within the larger of them
// of the chord), so depth k suffices once max |second difference| / 4^k <= tolerance. The
// flattener stops at depth 16.
std::size_t cubic_bound(const Cubic& c, double tolerance) {
    const double d =
        std::max(norm(c.p0 - 2.0 * c.p1 + c.p2), norm(c.p1 - 2.0 * c.p2 + c.p3)) * 2.0; // margin
    unsigned depth = 0;
    double reach = d;
    while (depth < 16U && !(reach <= tolerance)) {
        reach *= 0.25;
        ++depth;
    }
    return std::size_t{1} << depth;
}

constexpr std::array<std::pair<pattern::PathKind, std::string_view>, 5> kind_names{{
    {pattern::PathKind::mark, "mark"},
    {pattern::PathKind::fold, "fold"},
    {pattern::PathKind::pleat, "pleat"},
    {pattern::PathKind::placement, "placement"},
    {pattern::PathKind::region, "region"},
}};

} // namespace

bool in_range(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::abs(p.x) <= coordinate_limit_mm &&
           std::abs(p.y) <= coordinate_limit_mm;
}

std::size_t flatten_bound(std::span<const Node> nodes, double tolerance, bool closed) {
    if (nodes.empty()) {
        return 0;
    }
    const std::size_t segments = closed ? nodes.size() : nodes.size() - 1;
    std::size_t total = closed ? 0 : 1; // an open path also emits its last node
    for (std::size_t i = 0; i < segments; ++i) {
        const Node& from = nodes[i];
        total += from.segment == SegmentKind::line
                     ? 1
                     : cubic_bound(pattern::segment_curve(from, nodes[(i + 1) % nodes.size()]),
                                   tolerance);
    }
    return total;
}

double distance_to_polygon(Vec2 p, std::span<const Vec2> polygon) {
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
        const Vec2 a = polygon[j];
        const Vec2 ab = polygon[i] - a;
        const double len2 = pattern::dot(ab, ab);
        const double t = len2 > 0.0 ? std::clamp(pattern::dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
        const Vec2 d = p - (a + t * ab);
        best = std::min(best, pattern::dot(d, d));
    }
    return std::sqrt(best);
}

namespace {

// How far from `p` in the unit direction `out` the polygon's boundary is; infinity if it is not
// that way.
double distance_along(Vec2 p, Vec2 out, std::span<const Vec2> polygon) {
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
        const Vec2 a = polygon[j] - p;
        const Vec2 ab = polygon[i] - polygon[j];
        const double across = pattern::cross(out, ab);
        if (across == 0.0) {
            continue;
        }
        const double t = pattern::cross(a, ab) / across;  // along `out`
        const double u = pattern::cross(a, out) / across; // along the side
        if (t >= 0.0 && u >= 0.0 && u <= 1.0) {
            best = std::min(best, t);
        }
    }
    return best;
}

} // namespace

OutlinePoint nearest_on_outline(std::span<const Node> outline, Vec2 p) {
    std::size_t best_edge = 0;
    double best_t = 0.0;
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const Cubic c = pattern::loop_segment(outline, i);
        if (outline[i].segment == SegmentKind::line) {
            const Vec2 d = c.p3 - c.p0;
            const double len2 = pattern::dot(d, d);
            const double t =
                len2 > 0.0 ? std::clamp(pattern::dot(p - c.p0, d) / len2, 0.0, 1.0) : 0.0;
            const double dist = norm(pattern::point_at(c, t) - p);
            if (dist < best) {
                best = dist;
                best_t = t;
                best_edge = i;
            }
            continue;
        }
        // The curve lies inside its control points' box: skip it when the box is farther away
        // than the best so far.
        const double min_x = std::min({c.p0.x, c.p1.x, c.p2.x, c.p3.x});
        const double max_x = std::max({c.p0.x, c.p1.x, c.p2.x, c.p3.x});
        const double min_y = std::min({c.p0.y, c.p1.y, c.p2.y, c.p3.y});
        const double max_y = std::max({c.p0.y, c.p1.y, c.p2.y, c.p3.y});
        const double gap_x = std::max({min_x - p.x, 0.0, p.x - max_x});
        const double gap_y = std::max({min_y - p.y, 0.0, p.y - max_y});
        if (std::hypot(gap_x, gap_y) >= best) {
            continue;
        }
        constexpr int samples = 32;
        double t = 0.0;
        double sampled = std::numeric_limits<double>::infinity();
        for (int s = 0; s <= samples; ++s) {
            const double ts = static_cast<double>(s) / samples;
            const double d = norm(pattern::point_at(c, ts) - p);
            if (d < sampled) {
                sampled = d;
                t = ts;
            }
        }
        double lo = std::max(0.0, t - 1.0 / samples);
        double hi = std::min(1.0, t + 1.0 / samples);
        for (int it = 0; it < 60; ++it) { // ternary search near the best sample
            const double m1 = lo + (hi - lo) / 3.0;
            const double m2 = hi - (hi - lo) / 3.0;
            if (norm(pattern::point_at(c, m1) - p) < norm(pattern::point_at(c, m2) - p)) {
                hi = m2;
            } else {
                lo = m1;
            }
        }
        t = 0.5 * (lo + hi);
        const double dist = norm(pattern::point_at(c, t) - p);
        if (dist < best) {
            best = dist;
            best_t = t;
            best_edge = i;
        }
    }
    OutlinePoint result{best_edge, best_t, best};
    if (!outline.empty() && outline[best_edge].segment == SegmentKind::cubic) {
        const Cubic c = pattern::loop_segment(outline, best_edge);
        const double total = pattern::length(c);
        result.fraction = total == 0.0 ? best_t : pattern::length_to(c, best_t) / total;
    }
    result.fraction = std::clamp(result.fraction, 0.0, 1.0);
    return result;
}

void seam_allowance_from_cut_line(std::vector<Node>& outline, std::span<const Vec2> cut_line) {
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const Cubic c = pattern::loop_segment(outline, i);
        const Vec2 middle = pattern::point_at(c, 0.5);
        double allowance = distance_to_polygon(middle, cut_line);
        // Straight out from the edge rather than to the nearest cut line, which by a corner belongs
        // to the next edge. The outline runs anticlockwise, so out is to the right.
        const Vec2 along = pattern::derivative_at(c, 0.5);
        if (allowance > 0.005 && norm(along) > 0.0) {
            const Vec2 out = (1.0 / norm(along)) * Vec2{along.y, -along.x};
            const double straight = distance_along(middle, out, cut_line);
            if (straight <= max_seam_allowance_mm) {
                allowance = straight;
            }
        }
        outline[i].seam_allowance =
            std::isfinite(allowance)
                ? std::clamp(std::round(allowance * 100.0) / 100.0, 0.0, max_seam_allowance_mm)
                : 0.0;
    }
}

std::string_view path_kind_name(pattern::PathKind kind) {
    for (const auto& [k, name] : kind_names) {
        if (k == kind) {
            return name;
        }
    }
    return "mark";
}

std::optional<pattern::PathKind> path_kind_from_name(std::string_view name) {
    for (const auto& [k, n] : kind_names) {
        if (n == name) {
            return k;
        }
    }
    return std::nullopt;
}

} // namespace fuail::io::shared
