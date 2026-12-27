#include <fuail/core/construction.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace fuail::pattern {

namespace {

double norm(Vec2 v) {
    return std::hypot(v.x, v.y);
}

Vec2 second_derivative_at(const Cubic& c, double t) {
    const Vec2 a = c.p2 - 2.0 * c.p1 + c.p0;
    const Vec2 b = c.p3 - 2.0 * c.p2 + c.p1;
    return (6.0 * (1.0 - t)) * a + (6.0 * t) * b;
}

// The unit normal on the right of the direction of travel: outward for an anticlockwise
// outline. Where the derivative vanishes (a handle on its node) the chord nearby stands in.
Vec2 outward_normal(const Cubic& c, double t) {
    Vec2 d = derivative_at(c, t);
    if (norm(d) < 1e-12) {
        const double h = 1e-4;
        d = point_at(c, std::min(1.0, t + h)) - point_at(c, std::max(0.0, t - h));
    }
    const double n = norm(d);
    return n > 0.0 ? Vec2{d.y / n, -d.x / n} : Vec2{};
}

double distance_to_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    const double s = len2 > 0.0 ? std::clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
    return norm(p - (a + s * ab));
}

// The offset of one segment as a polyline whose chords stay within `tolerance` of it, in at
// most 1024 chords, so a hostile curve cannot cost unbounded time or memory (2 mm chords on a
// 2 m curve are still within 0.05 mm wherever its radius of curvature is 10 mm or more).
void offset_points(const Cubic& c, double offset, double t0, double t1, Vec2 p0, Vec2 p1,
                   double tolerance, int depth, std::vector<Vec2>& out) {
    const auto at = [&](double t) { return point_at(c, t) + offset * outward_normal(c, t); };
    const double tm = 0.5 * (t0 + t1);
    const Vec2 pm = at(tm);
    // Check two interior points as well as the middle, so an S-bend is not missed.
    const bool flat = distance_to_segment(pm, p0, p1) <= tolerance &&
                      distance_to_segment(at(0.5 * (t0 + tm)), p0, p1) <= tolerance &&
                      distance_to_segment(at(0.5 * (tm + t1)), p0, p1) <= tolerance;
    if (depth >= 10 || (depth >= 1 && flat)) {
        out.push_back(p1);
        return;
    }
    offset_points(c, offset, t0, tm, p0, pm, tolerance, depth + 1, out);
    offset_points(c, offset, tm, t1, pm, p1, tolerance, depth + 1, out);
}

// Adds the offset of one segment to `out`, which ends where the segment before it did if the two
// are parts of one curve.
void offset_segment(const Cubic& c, SegmentKind kind, double offset, double tolerance,
                    std::vector<Vec2>& out) {
    const Vec2 start = c.p0 + offset * outward_normal(c, 0.0);
    const Vec2 end = c.p3 + offset * outward_normal(c, 1.0);
    if (out.empty()) {
        out.push_back(start);
    }
    if (kind == SegmentKind::line) {
        out.push_back(end);
    } else {
        offset_points(c, offset, 0.0, 1.0, start, end, tolerance, 0, out);
    }
}

// Whether the offset of a curve turns back on itself: it runs backwards where its radius would be
// negative.
bool folds_back(const Cubic& c, double offset) {
    constexpr int samples = 32;
    for (int i = 0; i <= samples; ++i) {
        const double t = static_cast<double>(i) / samples;
        const Vec2 d = derivative_at(c, t);
        const double speed = norm(d);
        if (speed * speed * speed + offset * cross(d, second_derivative_at(c, t)) < 0.0) {
            return true;
        }
    }
    return false;
}

// A stretch of the stitch line without corners and with one seam allowance: the edges from `first`,
// `count` of them. A curve is often many short edges, as pattern CAD writes it.
struct Run {
    std::size_t first = 0;
    std::size_t count = 0;
};

std::vector<Vec2> offset_run(const std::vector<Node>& nodes, const Run& run, double tolerance) {
    const double offset = nodes[run.first].seam_allowance;
    bool folded = false;
    const auto line_at = [&](double distance, double within) {
        std::vector<Vec2> out;
        for (std::size_t k = 0; k < run.count; ++k) {
            const std::size_t i = (run.first + k) % nodes.size();
            const Cubic c = loop_segment(nodes, i);
            offset_segment(c, nodes[i].segment, distance, within, out);
            folded = folded || (nodes[i].segment == SegmentKind::cubic && folds_back(c, offset));
        }
        return out;
    };
    std::vector<Vec2> out = line_at(offset, tolerance);
    if (!folded) {
        return out;
    }
    // Where the curve bends towards the cut line more tightly than the seam allowance, the offset
    // turns back and forms a loop closer to the stitch line than the allowance. Take that out. The
    // loop leaves the true line at a shallow angle, so finding its end needs finer points.
    constexpr double fine = 0.002;
    const std::vector<Vec2> stitch = line_at(0.0, fine);
    std::vector<Vec2> kept;
    for (const Vec2 p : line_at(offset, fine)) {
        const auto too_near = [&](std::size_t i) {
            return distance_to_segment(p, stitch[i], stitch[i + 1]) < offset - 2.0 * fine;
        };
        bool keep = true;
        for (std::size_t i = 0; i + 1 < stitch.size() && keep; ++i) {
            keep = !too_near(i);
        }
        if (keep) {
            kept.push_back(p);
        }
    }
    // With fewer left the whole stretch is tighter than its allowance.
    return kept.size() >= 2 ? kept : out;
}

// The stitch line's runs, in order. A loop without corners is one run.
std::vector<Run> runs_of(const std::vector<Node>& nodes) {
    constexpr double corner = 0.02; // radians
    const std::size_t n = nodes.size();
    std::vector<std::size_t> starts;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t before = (i + n - 1) % n;
        const Vec2 in = outward_normal(loop_segment(nodes, before), 1.0);
        const Vec2 out = outward_normal(loop_segment(nodes, i), 0.0);
        if (nodes[before].seam_allowance != nodes[i].seam_allowance || dot(in, out) <= 0.0 ||
            std::abs(cross(in, out)) > corner) {
            starts.push_back(i);
        }
    }
    if (starts.empty()) {
        return {{0, n}};
    }
    std::vector<Run> runs;
    for (std::size_t k = 0; k < starts.size(); ++k) {
        const std::size_t next = k + 1 < starts.size() ? starts[k + 1] : starts[0] + n;
        runs.push_back({starts[k], next - starts[k]});
    }
    return runs;
}

// Where segments a0-a1 and b0-b1 cross, if they do.
std::optional<Vec2> crossing(Vec2 a0, Vec2 a1, Vec2 b0, Vec2 b1) {
    const Vec2 r = a1 - a0;
    const Vec2 s = b1 - b0;
    const double denom = cross(r, s);
    if (std::abs(denom) < 1e-15) {
        return std::nullopt;
    }
    const double u = cross(b0 - a0, s) / denom;
    const double v = cross(b0 - a0, r) / denom;
    if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) {
        return std::nullopt;
    }
    return a0 + u * r;
}

// Joins the end of `a` to the start of `b` at a corner of the stitch line at `corner`. Both keep
// at least two points, so the next corner can still be joined; cut_line drops the duplicates.
void join(std::vector<Vec2>& a, std::vector<Vec2>& b, Vec2 corner, double limit) {
    if (norm(a.back() - b.front()) < 1e-9) {
        return;
    }
    // Inside corner: the offsets cross near the corner. Trim both back to the crossing.
    constexpr std::size_t search = 64;
    const std::size_t a_first = a.size() > search + 1 ? a.size() - search - 1 : 0;
    const std::size_t b_last = std::min(b.size() - 1, search);
    for (std::size_t i = a.size() - 1; i > a_first; --i) {
        for (std::size_t j = 0; j < b_last; ++j) {
            if (const std::optional<Vec2> x = crossing(a[i - 1], a[i], b[j], b[j + 1])) {
                a.resize(i);
                a.push_back(*x);
                b.erase(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(j));
                b.front() = *x;
                return;
            }
        }
    }
    // Outside corner: extend both edges until they meet (a mitre), unless that runs too far. The
    // old end points lie on the extensions, so the mitre replaces them.
    const Vec2 da = a.back() - a[a.size() - 2];
    const Vec2 db = b[1] - b.front();
    const double denom = cross(da, db);
    if (std::abs(denom) > 1e-12 * norm(da) * norm(db)) {
        const double s = cross(b.front() - a.back(), db) / denom;
        const double u = cross(b.front() - a.back(), da) / denom;
        const Vec2 mitre = a.back() + s * da;
        if (s >= 0.0 && u <= 0.0 && norm(mitre - corner) <= limit) {
            a.back() = mitre;
            b.front() = mitre;
        }
    }
}

} // namespace

std::vector<Vec2> cut_line(const Piece& piece, double tolerance) {
    const std::vector<Node>& nodes = piece.outline;
    const std::size_t n = nodes.size();
    if (n < 2) {
        return {};
    }
    const std::vector<Run> runs = runs_of(nodes);
    std::vector<std::vector<Vec2>> parts;
    parts.reserve(runs.size());
    for (const Run& run : runs) {
        parts.push_back(offset_run(nodes, run, tolerance));
    }
    for (std::size_t i = 0; i < runs.size() && runs.size() > 1; ++i) {
        const std::size_t next = (i + 1) % runs.size();
        const Node& corner = nodes[runs[next].first];
        const double limit =
            4.0 * std::max(nodes[runs[i].first].seam_allowance, corner.seam_allowance);
        if (parts[next].size() >= 2 && parts[i].size() >= 2) {
            join(parts[i], parts[next], corner.position, limit);
        }
    }
    std::vector<Vec2> out;
    for (const std::vector<Vec2>& part : parts) {
        for (const Vec2& p : part) {
            if (out.empty() || norm(p - out.back()) > 1e-9) {
                out.push_back(p);
            }
        }
    }
    if (out.size() > 1 && norm(out.front() - out.back()) <= 1e-9) {
        out.pop_back();
    }
    return out;
}

Closest closest_point(const Cubic& c, Vec2 p) {
    constexpr int samples = 16;
    double best_t = 0.0;
    double best = norm(c.p0 - p);
    for (int i = 1; i <= samples; ++i) {
        const double t = static_cast<double>(i) / samples;
        const double d = norm(point_at(c, t) - p);
        if (d < best) {
            best = d;
            best_t = t;
        }
    }
    // Newton on (B(t) - p) . B'(t) = 0.
    double t = best_t;
    for (int k = 0; k < 8; ++k) {
        const Vec2 r = point_at(c, t) - p;
        const Vec2 d1 = derivative_at(c, t);
        const double f = dot(r, d1);
        const double df = dot(d1, d1) + dot(r, second_derivative_at(c, t));
        if (df <= 0.0) {
            break;
        }
        t = std::clamp(t - f / df, 0.0, 1.0);
    }
    const double d = norm(point_at(c, t) - p);
    return d < best ? Closest{t, d} : Closest{best_t, best};
}

std::optional<double> outline_distance(const Piece& piece, EdgePosition from, EdgePosition to) {
    const std::size_t n = piece.outline.size();
    std::vector<double> start(n + 1, 0.0);
    std::optional<double> a;
    std::optional<double> b;
    for (std::size_t i = 0; i < n; ++i) {
        const double len = length(loop_segment(piece.outline, i));
        start[i + 1] = start[i] + len;
        if (piece.outline[i].id == from.edge) {
            a = start[i] + std::clamp(from.fraction, 0.0, 1.0) * len;
        }
        if (piece.outline[i].id == to.edge) {
            b = start[i] + std::clamp(to.fraction, 0.0, 1.0) * len;
        }
    }
    if (!a || !b) {
        return std::nullopt;
    }
    const double d = *b - *a;
    return d >= 0.0 ? d : d + start[n];
}

Vec2 reflect(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const double len2 = dot(d, d);
    const Vec2 v = p - a;
    const Vec2 along = (dot(v, d) / len2) * d;
    return a + 2.0 * along - v;
}

Uuid uuid_mask(const Uuid& id) {
    Uuid m = id;
    m.bytes[6] = static_cast<std::uint8_t>(m.bytes[6] & 0x0fU); // version nibble
    m.bytes[8] = static_cast<std::uint8_t>(m.bytes[8] & 0x3fU); // variant bits
    return m;
}

Uuid xor_uuid(const Uuid& a, const Uuid& b) {
    Uuid out;
    for (std::size_t i = 0; i < out.bytes.size(); ++i) {
        out.bytes[i] = static_cast<std::uint8_t>(a.bytes[i] ^ b.bytes[i]);
    }
    return out;
}

Piece mirrored(const Piece& piece, Vec2 a, Vec2 b, const Uuid& mask) {
    const auto map = [a, b](Vec2 p) { return reflect(p, a, b); };
    const auto id = [&mask](const Uuid& u) { return xor_uuid(u, mask); };
    const auto map_nodes = [&](std::vector<Node>& nodes) {
        for (Node& n : nodes) {
            n.id = id(n.id);
            n.position = map(n.position);
            if (n.segment == SegmentKind::cubic) {
                n.handle_out = map(n.handle_out);
                n.handle_in = map(n.handle_in);
            }
        }
    };
    Piece out = piece;
    out.id = id(piece.id);
    map_nodes(out.outline);
    // A reflection turns the loop round; reversing restores the winding. The edge that started
    // at node k now runs backwards from node k + 1, so references to it move there.
    reverse_loop(out.outline);
    const std::size_t n = piece.outline.size();
    const auto next_of = [&](const Uuid& edge) {
        for (std::size_t k = 0; k < n; ++k) {
            if (piece.outline[k].id == edge) {
                return id(piece.outline[(k + 1) % n].id);
            }
        }
        return id(edge); // not on the outline; validate() reports it
    };
    for (Hole& h : out.holes) {
        h.id = id(h.id);
        map_nodes(h.nodes);
        reverse_loop(h.nodes);
    }
    for (Path& p : out.internals) {
        p.id = id(p.id);
        map_nodes(p.nodes);
    }
    for (InternalPoint& p : out.points) {
        p.id = id(p.id);
        p.position = map(p.position);
    }
    for (Notch& notch : out.notches) {
        notch.id = id(notch.id);
        notch.edge = next_of(notch.edge);
        notch.fraction = 1.0 - notch.fraction;
    }
    for (Dart& d : out.darts) {
        d = Dart{id(d.id), id(d.leg_b), id(d.apex), id(d.leg_a)};
    }
    if (out.grainline) {
        out.grainline = Grainline{map(piece.grainline->start), map(piece.grainline->end)};
    }
    if (out.fold_edge) {
        out.fold_edge = next_of(*piece.fold_edge);
    }
    return out;
}

std::optional<Snap> snap(const Project& project, Vec2 cursor, const SnapSettings& s) {
    std::optional<Snap> best;
    double best_distance = s.radius_mm;
    const auto consider = [&](Vec2 p, SnapKind kind, const Uuid& piece, const Uuid& target,
                              double fraction) {
        const double d = norm(p - cursor);
        if (d <= best_distance) {
            best_distance = d;
            best = Snap{p, kind, piece, target, fraction};
        }
    };
    if (s.points) {
        for (const Piece& piece : project.pieces) {
            for (const Node& n : piece.outline) {
                consider(n.position, SnapKind::point, piece.id, n.id, 0.0);
            }
            for (const Hole& h : piece.holes) {
                for (const Node& n : h.nodes) {
                    consider(n.position, SnapKind::point, piece.id, n.id, 0.0);
                }
            }
            for (const Path& path : piece.internals) {
                for (const Node& n : path.nodes) {
                    consider(n.position, SnapKind::point, piece.id, n.id, 0.0);
                }
            }
            for (const InternalPoint& p : piece.points) {
                consider(p.position, SnapKind::point, piece.id, p.id, 0.0);
            }
        }
        if (best) {
            return best;
        }
    }
    if (s.edges) {
        for (const Piece& piece : project.pieces) {
            for (std::size_t i = 0; i < piece.outline.size(); ++i) {
                const Cubic c = loop_segment(piece.outline, i);
                const Closest hit = closest_point(c, cursor);
                const double total = length(c);
                const double fraction = total > 0.0 ? length_to(c, hit.t) / total : 0.0;
                consider(point_at(c, hit.t), SnapKind::edge, piece.id, piece.outline[i].id,
                         fraction);
            }
        }
        if (best) {
            return best;
        }
    }
    std::optional<double> gx;
    std::optional<double> gy;
    for (const double x : s.vertical_guides) {
        if (std::abs(x - cursor.x) <= s.radius_mm &&
            (!gx || std::abs(x - cursor.x) < std::abs(*gx - cursor.x))) {
            gx = x;
        }
    }
    for (const double y : s.horizontal_guides) {
        if (std::abs(y - cursor.y) <= s.radius_mm &&
            (!gy || std::abs(y - cursor.y) < std::abs(*gy - cursor.y))) {
            gy = y;
        }
    }
    if (gx || gy) {
        return Snap{{gx.value_or(cursor.x), gy.value_or(cursor.y)}, SnapKind::guide, {}, {}, 0.0};
    }
    if (s.from && s.angle_step_degrees > 0.0) {
        const Vec2 d = cursor - *s.from;
        const double r = norm(d);
        if (r > 0.0) {
            const double step = s.angle_step_degrees * std::numbers::pi / 180.0;
            const double a = std::round(std::atan2(d.y, d.x) / step) * step;
            return Snap{*s.from + r * Vec2{std::cos(a), std::sin(a)}, SnapKind::angle, {}, {}, 0.0};
        }
    }
    if (s.grid && s.grid_mm > 0.0) {
        return Snap{{std::round(cursor.x / s.grid_mm) * s.grid_mm,
                     std::round(cursor.y / s.grid_mm) * s.grid_mm},
                    SnapKind::grid,
                    {},
                    {},
                    0.0};
    }
    return std::nullopt;
}

} // namespace fuail::pattern
