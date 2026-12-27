#include "curve_fit.hpp"

#include <fuail/core/geometry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>

namespace fuail::digitise {

using pattern::Cubic;
using pattern::Node;
using pattern::Vec2;

namespace {

// How a corner is told from a curve: the edge's direction is read over this length on each side,
// leaving out the part next to the corner, which scissors, print and blur make round.
constexpr double corner_reach_mm = 12.0;
constexpr double corner_gap_mm = 3.0;
constexpr double least_corner = 20.0 * std::numbers::pi / 180.0;
// A curve turns twice as far over twice the length; a corner turns no further.
constexpr double curve_growth = 1.6;
// A corner found by carrying the edges on lies no further than this from the traced one.
constexpr double most_corner_shift_mm = 6.0;

double norm(Vec2 v) {
    return std::hypot(v.x, v.y);
}

Vec2 unit(Vec2 v) {
    const double n = norm(v);
    return n > 0.0 ? (1.0 / n) * v : Vec2{1.0, 0.0};
}

// The points of a closed outline by number, going round as often as needed.
class Ring {
public:
    explicit Ring(std::span<const Vec2> points) : points_(points) {}
    [[nodiscard]] std::ptrdiff_t size() const {
        return static_cast<std::ptrdiff_t>(points_.size());
    }
    [[nodiscard]] Vec2 operator[](std::ptrdiff_t i) const {
        return points_[static_cast<std::size_t>(((i % size()) + size()) % size())];
    }

private:
    std::span<const Vec2> points_;
};

// The direction of the best line through points from..to, pointing from the first to the last.
Vec2 direction(const Ring& ring, std::ptrdiff_t from, std::ptrdiff_t to) {
    Vec2 mean;
    for (std::ptrdiff_t i = from; i <= to; ++i) {
        mean = mean + ring[i];
    }
    mean = (1.0 / static_cast<double>(to - from + 1)) * mean;
    double xx = 0.0;
    double xy = 0.0;
    double yy = 0.0;
    for (std::ptrdiff_t i = from; i <= to; ++i) {
        const Vec2 d = ring[i] - mean;
        xx += d.x * d.x;
        xy += d.x * d.y;
        yy += d.y * d.y;
    }
    const double angle = 0.5 * std::atan2(2.0 * xy, xx - yy);
    const Vec2 along{std::cos(angle), std::sin(angle)};
    return dot(along, ring[to] - ring[from]) < 0.0 ? -1.0 * along : along;
}

double turn_at(const Ring& ring, std::ptrdiff_t i, std::ptrdiff_t gap, std::ptrdiff_t reach) {
    const Vec2 before = direction(ring, i - reach, i - gap);
    const Vec2 after = direction(ring, i + gap, i + reach);
    return std::atan2(cross(before, after), dot(before, after));
}

std::vector<std::ptrdiff_t> find_corners(const Ring& ring, double spacing) {
    const auto steps = [spacing](double mm) {
        return std::max<std::ptrdiff_t>(1, std::lround(mm / spacing));
    };
    const std::ptrdiff_t gap = steps(corner_gap_mm);
    const std::ptrdiff_t reach = steps(corner_reach_mm);
    if (ring.size() <= 4 * reach) {
        return {};
    }
    std::vector<double> turns;
    turns.reserve(static_cast<std::size_t>(ring.size()));
    for (std::ptrdiff_t i = 0; i < ring.size(); ++i) {
        turns.push_back(std::abs(turn_at(ring, i, gap, reach)));
    }
    std::vector<std::ptrdiff_t> out;
    for (std::ptrdiff_t i = 0; i < ring.size(); ++i) {
        const double here = turns[static_cast<std::size_t>(i)];
        if (here < least_corner) {
            continue;
        }
        bool sharpest = true;
        for (std::ptrdiff_t k = -reach; k <= reach && sharpest; ++k) {
            const auto other = static_cast<std::size_t>((i + k + ring.size()) % ring.size());
            sharpest = turns[other] < here || (turns[other] == here && k >= 0);
        }
        if (sharpest && std::abs(turn_at(ring, i, 2 * gap, 2 * reach)) < curve_growth * here) {
            out.push_back(i);
        }
    }
    return out;
}

// One side of a corner as a parabola in the distance from it: where, which way and how it bends.
struct Side {
    Vec2 at;
    Vec2 slope;
    Vec2 bend;

    [[nodiscard]] Vec2 point(double s) const { return at + s * slope + (s * s) * bend; }
    [[nodiscard]] Vec2 tangent(double s) const { return slope + (2.0 * s) * bend; }
};

Side side_of(const Ring& ring, std::ptrdiff_t corner, std::ptrdiff_t gap, std::ptrdiff_t reach,
             std::ptrdiff_t way) {
    // Least squares of (1, s, s^2) by its 3 x 3 normal equations.
    std::array<std::array<double, 5>, 3> m{};
    for (std::ptrdiff_t k = gap; k <= reach; ++k) {
        const auto s = static_cast<double>(k);
        const std::array powers{1.0, s, s * s};
        const Vec2 p = ring[corner + way * k];
        for (std::size_t r = 0; r < 3; ++r) {
            for (std::size_t c = 0; c < 3; ++c) {
                m[r][c] += powers[r] * powers[c];
            }
            m[r][3] += powers[r] * p.x;
            m[r][4] += powers[r] * p.y;
        }
    }
    for (std::size_t r = 0; r < 3; ++r) { // Gauss-Jordan; the matrix is positive definite
        const double pivot = m[r][r];
        for (double& v : m[r]) {
            v /= pivot;
        }
        for (std::size_t other = 0; other < 3; ++other) {
            if (other != r) {
                const double f = m[other][r];
                for (std::size_t c = 0; c < 5; ++c) {
                    m[other][c] -= f * m[r][c];
                }
            }
        }
    }
    return {{m[0][3], m[0][4]}, {m[1][3], m[1][4]}, {m[2][3], m[2][4]}};
}

// Where the two sides of a corner meet when carried on past the rounded part.
Vec2 sharp_corner(const Ring& ring, std::ptrdiff_t corner, double spacing) {
    const auto gap = std::max<std::ptrdiff_t>(1, std::lround(corner_gap_mm / spacing));
    const auto reach =
        std::max<std::ptrdiff_t>(gap + 4, std::lround(1.5 * corner_reach_mm / spacing));
    const Side a = side_of(ring, corner, gap, reach, -1);
    const Side b = side_of(ring, corner, gap, reach, 1);
    double s = 0.0;
    double t = 0.0;
    for (int i = 0; i < 20; ++i) {
        const Vec2 miss = a.point(s) - b.point(t);
        const Vec2 da = a.tangent(s);
        const Vec2 db = b.tangent(t);
        const double determinant = cross(da, db);
        if (std::abs(determinant) < 1e-9) {
            return ring[corner];
        }
        // da * ds - db * dt = -miss
        s += cross(db, miss) / determinant;
        t += cross(da, miss) / determinant;
    }
    const Vec2 found = 0.5 * (a.point(s) + b.point(t));
    return std::isfinite(found.x) && std::isfinite(found.y) &&
                   norm(found - ring[corner]) < most_corner_shift_mm
               ? found
               : ring[corner];
}

// --- Bézier fitting (after Schneider, "An algorithm for automatically fitting digitized curves",
// Graphics Gems, 1990) --------------------------------------------------------------------------

std::vector<double> chord_parameters(std::span<const Vec2> points) {
    std::vector<double> t{0.0};
    for (std::size_t i = 1; i < points.size(); ++i) {
        t.push_back(t.back() + norm(points[i] - points[i - 1]));
    }
    for (double& v : t) {
        v /= std::max(t.back(), 1e-12);
    }
    t.back() = 1.0;
    return t;
}

Cubic with_tangents(std::span<const Vec2> points, std::span<const double> t, Vec2 from, Vec2 to) {
    const Vec2 a = points.front();
    const Vec2 d = points.back();
    double c00 = 0.0;
    double c01 = 0.0;
    double c11 = 0.0;
    double x0 = 0.0;
    double x1 = 0.0;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const double u = 1.0 - t[i];
        const double b1 = 3.0 * t[i] * u * u;
        const double b2 = 3.0 * t[i] * t[i] * u;
        const Vec2 a1 = b1 * from;
        const Vec2 a2 = b2 * to;
        const Vec2 rest = points[i] - ((u * u * u + b1) * a + (t[i] * t[i] * t[i] + b2) * d);
        c00 += dot(a1, a1);
        c01 += dot(a1, a2);
        c11 += dot(a2, a2);
        x0 += dot(a1, rest);
        x1 += dot(a2, rest);
    }
    const double determinant = c00 * c11 - c01 * c01;
    const double chord = norm(d - a);
    double first = determinant != 0.0 ? (x0 * c11 - x1 * c01) / determinant : 0.0;
    double second = determinant != 0.0 ? (c00 * x1 - c01 * x0) / determinant : 0.0;
    if (!(first > 1e-3 * chord) || !(second > 1e-3 * chord) || first > 3.0 * chord ||
        second > 3.0 * chord) {
        first = chord / 3.0;
        second = first;
    }
    return {a, a + first * from, d + second * to, d};
}

struct Worst {
    double distance = 0.0;
    std::size_t at = 0;
};

Worst worst_of(const Cubic& c, std::span<const Vec2> points, std::span<const double> t) {
    Worst w{0.0, points.size() / 2};
    for (std::size_t i = 1; i + 1 < points.size(); ++i) {
        const double d = norm(point_at(c, t[i]) - points[i]);
        if (d > w.distance) {
            w = {d, i};
        }
    }
    return w;
}

// The curve's direction at the end of a run of points, looking into it.
Vec2 end_direction(std::span<const Vec2> points, bool at_start) {
    const std::size_t n = std::min<std::size_t>(points.size() - 1, 8);
    Vec2 sum;
    for (std::size_t k = 1; k <= n; ++k) {
        const Vec2 d =
            at_start ? points[k] - points.front() : points[points.size() - 1 - k] - points.back();
        sum = sum + unit(d);
    }
    return unit(sum);
}

void fit_run(std::span<const Vec2> points, Vec2 from, Vec2 to, double tolerance,
             std::vector<Cubic>& out) {
    std::vector<double> t = chord_parameters(points);
    Cubic best = with_tangents(points, t, from, to);
    Worst worst = worst_of(best, points, t);
    constexpr int refinements = 12;
    for (int i = 0; i < refinements && worst.distance > tolerance; ++i) {
        for (std::size_t k = 1; k + 1 < points.size(); ++k) {
            t[k] = nearest_point(best, pattern::SegmentKind::cubic, points[k]).t;
        }
        const Cubic next = with_tangents(points, t, from, to);
        const Worst found = worst_of(next, points, t);
        if (found.distance >= worst.distance) {
            break;
        }
        best = next;
        worst = found;
    }
    constexpr std::size_t fewest = 8;
    if (worst.distance <= tolerance || points.size() < 2 * fewest) {
        out.push_back(best);
        return;
    }
    const std::size_t at = std::clamp(worst.at, fewest, points.size() - 1 - fewest);
    const std::size_t near = std::min<std::size_t>(6, fewest);
    const Vec2 through = unit(points[at + near] - points[at - near]);
    fit_run(points.first(at + 1), from, -1.0 * through, tolerance, out);
    fit_run(points.subspan(at), through, to, tolerance, out);
}

bool straight(std::span<const Vec2> points, double tolerance) {
    const Vec2 along = unit(points.back() - points.front());
    return std::ranges::all_of(
        points, [&](Vec2 p) { return std::abs(cross(along, p - points.front())) <= tolerance; });
}

} // namespace

std::vector<Node> fit_outline(std::span<const Vec2> points, double spacing, double tolerance,
                              UuidSource& ids) {
    const Ring ring(points);
    std::vector<std::ptrdiff_t> corners = find_corners(ring, spacing);
    const bool smooth = corners.empty();
    if (smooth) { // a closed curve, cut at two places
        corners = {0, ring.size() / 2};
    }
    std::vector<Vec2> places;
    places.reserve(corners.size());
    for (const std::ptrdiff_t c : corners) {
        places.push_back(smooth ? ring[c] : sharp_corner(ring, c, spacing));
    }
    const auto gap = static_cast<std::ptrdiff_t>(std::ceil(corner_gap_mm / spacing));
    std::vector<Node> out;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const std::size_t next = (i + 1) % corners.size();
        const std::ptrdiff_t first = corners[i];
        const std::ptrdiff_t last = corners[next] + (next <= i ? ring.size() : 0);
        // Without the rounded points beside the corners.
        std::vector<Vec2> run{places[i]};
        const std::ptrdiff_t skip = smooth ? 1 : std::min(gap, (last - first) / 4 + 1);
        for (std::ptrdiff_t k = first + skip; k <= last - skip; ++k) {
            run.push_back(ring[k]);
        }
        run.push_back(places[next]);
        std::vector<Cubic> curves;
        // What is left of the lens's distortion bows a long straight edge a little.
        constexpr double bow = 0.0015; // of its length
        const bool line = straight(run, std::max(tolerance, bow * norm(run.back() - run.front())));
        if (line) {
            curves.push_back({run.front(), run.front(), run.back(), run.back()});
        } else {
            const auto through = [&](std::ptrdiff_t k) { return unit(ring[k + 4] - ring[k - 4]); };
            fit_run(run, smooth ? through(first) : end_direction(run, true),
                    smooth ? -1.0 * through(last) : end_direction(run, false), tolerance, curves);
        }
        for (const Cubic& c : curves) {
            Node node;
            node.id = ids.next();
            node.position = c.p0;
            if (!line) {
                node.segment = pattern::SegmentKind::cubic;
                node.handle_out = c.p1;
                node.handle_in = c.p2;
            }
            out.push_back(node);
        }
    }
    return out;
}

} // namespace fuail::digitise
