// Measurement definitions, tapes, the fit and arrangement points (FR-AVA-02, 03, 06). The
// definitions are written out in docs/formats/measurements.md; keep the two in step.

#include <fuail/core/measure.hpp>
#include <fuail/core/pattern.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <thread>
#include <unordered_map>
#include <utility>

namespace fuail::avatar {

namespace {

constexpr double m_to_mm = 1000.0;

struct D3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

D3 operator+(D3 a, D3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
D3 operator-(D3 a, D3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
D3 operator*(double s, D3 v) {
    return {s * v.x, s * v.y, s * v.z};
}
double dot(D3 a, D3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
D3 cross(D3 a, D3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double norm(D3 v) {
    return std::sqrt(dot(v, v));
}
D3 unit(D3 v) {
    return (1.0 / norm(v)) * v;
}
D3 to_d(Vec3 v) {
    return {v.x, v.y, v.z};
}
Vec3 to_f(D3 v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}
D3 mul(const Mat3& r, D3 v) {
    const auto& m = r.m;
    return {m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z,
            m[6] * v.x + m[7] * v.y + m[8] * v.z};
}

constexpr D3 up{0.0, 1.0, 0.0};

double polyline_length(const std::vector<D3>& points, bool closed) {
    double length = 0.0;
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        length += norm(points[i + 1] - points[i]);
    }
    if (closed && points.size() > 2) {
        length += norm(points.front() - points.back());
    }
    return length;
}

Tape make_tape(const std::vector<D3>& points, bool closed) {
    Tape tape;
    tape.closed = closed;
    tape.length_mm = polyline_length(points, closed) * m_to_mm;
    tape.points.reserve(points.size());
    for (const D3& p : points) {
        tape.points.push_back(to_f(p));
    }
    return tape;
}

// The body points the definitions use: landmarks and joint heads of one shape, in metres.
struct Anatomy {
    D3 crown, nape, neck_front, acromion_l, acromion_r, bust_l, underbust_front, waist_front,
        waist_back, high_hip_front, hip_back, crotch, elbow_l, bicep_l, wrist_l, thigh_l, calf_l;
    D3 neck_lower, neck_middle, head;
    D3 upperarm_l, lowerarm_l, hand_l, upperarm_r, lowerarm_r, hand_r;
    D3 upperleg_l, lowerleg_l, foot_l, upperleg_r, lowerleg_r;
};

std::optional<Anatomy> anatomy(const BodyModel& model, const Shape& shape) {
    if (shape.vertices.size() != model.vertex_count() ||
        shape.heads.size() != model.joints().size()) {
        return std::nullopt;
    }
    bool ok = true;
    const auto landmark = [&](std::string_view name) {
        const std::optional<std::uint32_t> v = model.find_landmark(name);
        ok = ok && v.has_value();
        return v ? to_d(shape.vertices[*v]) : D3{};
    };
    const auto joint = [&](std::string_view name) {
        const std::optional<std::size_t> j = model.find_joint(name);
        ok = ok && j.has_value();
        return j ? to_d(shape.heads[*j]) : D3{};
    };
    Anatomy a{landmark("crown"),
              landmark("nape"),
              landmark("neck_front"),
              landmark("acromion_l"),
              landmark("acromion_r"),
              landmark("bust_l"),
              landmark("underbust_front"),
              landmark("waist_front"),
              landmark("waist_back"),
              landmark("high_hip_front"),
              landmark("hip_back"),
              landmark("crotch"),
              landmark("elbow_l"),
              landmark("bicep_l"),
              landmark("wrist_l"),
              landmark("thigh_l"),
              landmark("calf_l"),
              joint("neck01"),
              joint("neck02"),
              joint("head"),
              joint("upperarm01.L"),
              joint("lowerarm01.L"),
              joint("wrist.L"),
              joint("upperarm01.R"),
              joint("lowerarm01.R"),
              joint("wrist.R"),
              joint("upperleg01.L"),
              joint("lowerleg01.L"),
              joint("foot.L"),
              joint("upperleg01.R"),
              joint("lowerleg01.R")};
    if (!ok) {
        return std::nullopt;
    }
    return a;
}

// The section of the body mesh by a plane: the points where mesh edges cross it, the segments
// joining them within each triangle, and the connected loop (component) of each point.
struct Section {
    std::vector<D3> points;
    std::vector<std::array<std::uint32_t, 2>> segments;
    std::vector<std::uint32_t> component;
};

Section cut(const BodyModel& model, const Shape& shape, D3 origin, D3 normal) {
    std::vector<double> side(shape.vertices.size());
    for (std::size_t v = 0; v < side.size(); ++v) {
        side[v] = dot(to_d(shape.vertices[v]) - origin, normal);
    }
    Section out;
    std::vector<std::uint32_t> parent;
    std::unordered_map<std::uint64_t, std::uint32_t> on_edge;
    const auto point_on = [&](std::uint32_t a, std::uint32_t b) {
        if (a > b) {
            std::swap(a, b);
        }
        const std::uint64_t key = (std::uint64_t{a} << 32U) | b;
        const auto [it, added] =
            on_edge.try_emplace(key, static_cast<std::uint32_t>(out.points.size()));
        if (added) {
            const double t = side[a] / (side[a] - side[b]);
            const D3 pa = to_d(shape.vertices[a]);
            out.points.push_back(pa + t * (to_d(shape.vertices[b]) - pa));
            parent.push_back(it->second);
        }
        return it->second;
    };
    // Union-find root, compressing the path behind it.
    const auto root_of = [&parent](std::uint32_t i) {
        std::uint32_t root = i;
        while (parent[root] != root) {
            root = parent[root];
        }
        while (parent[i] != root) {
            const std::uint32_t next = parent[i];
            parent[i] = root;
            i = next;
        }
        return root;
    };
    for (const auto& t : model.triangles()) {
        const std::array<bool, 3> above{side[t[0]] >= 0.0, side[t[1]] >= 0.0, side[t[2]] >= 0.0};
        if (above[0] == above[1] && above[1] == above[2]) {
            continue;
        }
        std::array<std::uint32_t, 2> ends{};
        std::size_t n = 0;
        for (std::size_t e = 0; e < 3; ++e) {
            const std::size_t f = (e + 1) % 3;
            if (above[e] != above[f]) {
                ends[n++] = point_on(t[e], t[f]);
            }
        }
        out.segments.push_back(ends);
        const std::uint32_t ra = root_of(ends[0]);
        const std::uint32_t rb = root_of(ends[1]);
        parent[std::max(ra, rb)] = std::min(ra, rb);
    }
    out.component.resize(out.points.size());
    for (std::uint32_t i = 0; i < out.points.size(); ++i) {
        out.component[i] = root_of(i);
    }
    return out;
}

// The component of a section whose centroid lies nearest `reference`; ties to the lowest.
std::uint32_t nearest_component(const Section& s, D3 reference) {
    std::vector<D3> sum(s.points.size());
    std::vector<std::uint32_t> count(s.points.size(), 0);
    for (std::size_t i = 0; i < s.points.size(); ++i) {
        sum[s.component[i]] = sum[s.component[i]] + s.points[i];
        ++count[s.component[i]];
    }
    std::uint32_t best = 0;
    double best_distance = std::numeric_limits<double>::infinity();
    for (std::uint32_t c = 0; c < count.size(); ++c) {
        if (count[c] == 0) {
            continue;
        }
        const double d = norm((1.0 / count[c]) * sum[c] - reference);
        if (d < best_distance) {
            best_distance = d;
            best = c;
        }
    }
    return best;
}

// The component of the section point nearest p.
std::uint32_t component_at(const Section& s, D3 p) {
    std::size_t best = 0;
    double best_distance = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < s.points.size(); ++i) {
        const double d = norm(s.points[i] - p);
        if (d < best_distance) {
            best_distance = d;
            best = i;
        }
    }
    return s.component[best];
}

std::vector<D3> points_of(const Section& s, std::uint32_t component) {
    std::vector<D3> out;
    for (std::size_t i = 0; i < s.points.size(); ++i) {
        if (s.component[i] == component) {
            out.push_back(s.points[i]);
        }
    }
    return out;
}

// Two unit vectors spanning the plane with this normal.
std::pair<D3, D3> plane_basis(D3 normal) {
    const D3 e1 = unit(cross(normal, std::abs(normal.y) < 0.9 ? up : D3{1.0, 0.0, 0.0}));
    return {e1, cross(normal, e1)};
}

struct P2 {
    double u = 0.0;
    double v = 0.0;
    std::size_t index = 0;
};

double turn(const P2& o, const P2& a, const P2& b) {
    return (a.u - o.u) * (b.v - o.v) - (a.v - o.v) * (b.u - o.u);
}

bool before(const P2& a, const P2& b) {
    return a.u != b.u ? a.u < b.u : (a.v != b.v ? a.v < b.v : a.index < b.index);
}

// A girth: the convex hull of a closed section, as a tape pulled round it.
Tape hull_girth(const std::vector<D3>& points, D3 normal) {
    const auto [e1, e2] = plane_basis(normal);
    std::vector<P2> p(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        p[i] = {dot(points[i], e1), dot(points[i], e2), i};
    }
    std::sort(p.begin(), p.end(), before);
    if (p.size() < 3) {
        return {};
    }
    // Andrew's monotone chain, anticlockwise, collinear points dropped.
    std::vector<P2> hull(2 * p.size());
    std::size_t k = 0;
    for (const P2& q : p) {
        while (k >= 2 && turn(hull[k - 2], hull[k - 1], q) <= 0.0) {
            --k;
        }
        hull[k++] = q;
    }
    const std::size_t lower = k + 1;
    for (std::size_t i = p.size() - 1; i-- > 0;) {
        while (k >= lower && turn(hull[k - 2], hull[k - 1], p[i]) <= 0.0) {
            --k;
        }
        hull[k++] = p[i];
    }
    hull.resize(k - 1);
    std::vector<D3> loop;
    loop.reserve(hull.size());
    for (const P2& q : hull) {
        loop.push_back(points[q.index]);
    }
    return make_tape(loop, true);
}

// A tape pulled taut from a to b over the section points on the `outward` side of the chord
// (in the section's plane): the upper convex hull of the points between a and b.
Tape taut_path(const std::vector<D3>& points, D3 a, D3 b, D3 normal, D3 outward) {
    const double length = norm(b - a);
    const D3 along = (1.0 / length) * (b - a);
    D3 out = unit(cross(normal, along));
    if (dot(out, outward) < 0.0) {
        out = -1.0 * out;
    }
    std::vector<D3> all{a};
    std::vector<P2> p{{0.0, 0.0, 0}};
    for (const D3& q : points) {
        const double u = dot(q - a, along);
        if (u > 0.0 && u < length) {
            p.push_back({u, dot(q - a, out), all.size()});
            all.push_back(q);
        }
    }
    p.push_back({length, 0.0, all.size()});
    all.push_back(b);
    std::sort(p.begin() + 1, p.end() - 1, before);
    std::vector<P2> hull;
    for (const P2& q : p) {
        while (hull.size() >= 2 && turn(hull[hull.size() - 2], hull.back(), q) >= 0.0) {
            hull.pop_back();
        }
        hull.push_back(q);
    }
    std::vector<D3> path;
    path.reserve(hull.size());
    for (const P2& q : hull) {
        path.push_back(all[q.index]);
    }
    return make_tape(path, false);
}

// The girth of the body section by a plane, round the loop nearest `reference`.
Tape girth(const BodyModel& model, const Shape& shape, D3 origin, D3 normal, D3 reference) {
    const Section s = cut(model, shape, origin, normal);
    if (s.points.empty()) {
        return {};
    }
    return hull_girth(points_of(s, nearest_component(s, reference)), normal);
}

// The point of the line from `from` to `to` at height y.
D3 at_height(D3 from, D3 to, double y) {
    return from + ((y - from.y) / (to.y - from.y)) * (to - from);
}

// The point of the line through `from` and `to` nearest p.
D3 on_axis(D3 from, D3 to, D3 p) {
    const D3 axis = unit(to - from);
    return from + dot(p - from, axis) * axis;
}

D3 torso_reference(const Anatomy& a, double y) {
    return {0.0, y, 0.5 * (a.waist_front.z + a.waist_back.z)};
}

Tape level_torso_girth(const BodyModel& model, const Shape& shape, const Anatomy& a, double y) {
    return girth(model, shape, {0.0, y, 0.0}, up, torso_reference(a, y));
}

Tape vertical(D3 top) {
    return make_tape({{top.x, 0.0, top.z}, top}, false);
}

// One measurement's tape by its definition (docs/formats/measurements.md).
Tape measurement_tape(const BodyModel& model, const Shape& shape, const Anatomy& a,
                      std::string_view name) {
    if (name == "height") {
        return vertical(a.crown);
    }
    if (name == "bust") {
        return level_torso_girth(model, shape, a, a.bust_l.y);
    }
    if (name == "underbust") {
        return level_torso_girth(model, shape, a, a.underbust_front.y);
    }
    if (name == "waist") {
        return level_torso_girth(model, shape, a, a.waist_front.y);
    }
    if (name == "high_hip") {
        return level_torso_girth(model, shape, a, a.high_hip_front.y);
    }
    if (name == "hip") {
        return level_torso_girth(model, shape, a, a.hip_back.y);
    }
    if (name == "shoulder_width") {
        const D3 normal = unit(cross(a.acromion_r - a.acromion_l, a.nape - a.acromion_l));
        const Section s = cut(model, shape, a.nape, normal);
        return taut_path(s.points, a.acromion_l, a.acromion_r, normal, {0.0, 0.0, -1.0});
    }
    if (name == "neck") {
        return girth(model, shape, a.neck_middle, unit(a.head - a.neck_lower), a.neck_middle);
    }
    if (name == "bicep") {
        const D3 normal = unit(a.lowerarm_l - a.upperarm_l);
        return girth(model, shape, a.bicep_l, normal,
                     on_axis(a.upperarm_l, a.lowerarm_l, a.bicep_l));
    }
    if (name == "wrist") {
        const D3 normal = unit(a.hand_l - a.lowerarm_l);
        return girth(model, shape, a.wrist_l, normal, on_axis(a.lowerarm_l, a.hand_l, a.wrist_l));
    }
    if (name == "arm_length") {
        return make_tape({a.acromion_l, a.elbow_l, a.wrist_l}, false);
    }
    if (name == "back_waist_length") {
        const D3 normal{1.0, 0.0, 0.0};
        const Section s = cut(model, shape, a.nape, normal);
        return taut_path(s.points, a.nape, a.waist_back, normal, {0.0, 0.0, -1.0});
    }
    if (name == "inseam") {
        return make_tape({a.crotch, {a.crotch.x, 0.0, a.crotch.z}}, false);
    }
    if (name == "thigh") {
        return girth(model, shape, a.thigh_l, up,
                     at_height(a.upperleg_l, a.lowerleg_l, a.thigh_l.y));
    }
    if (name == "calf") {
        return girth(model, shape, a.calf_l, up, at_height(a.lowerleg_l, a.foot_l, a.calf_l.y));
    }
    return {};
}

bool is_girth(std::string_view name) {
    return name != "height" && name != "shoulder_width" && name != "arm_length" &&
           name != "back_waist_length" && name != "inseam";
}

bool is_measurement(std::string_view name) {
    return std::find(pattern::measurement_names.begin(), pattern::measurement_names.end(), name) !=
           pattern::measurement_names.end();
}

std::string one_decimal(double value) {
    std::array<char, 32> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value,
                                      std::chars_format::fixed, 1);
    return {buffer.data(), result.ptr};
}

// Solves the symmetric positive definite system A x = b (n x n, row-major) in place by
// Cholesky; false if A is not positive definite.
bool solve_spd(std::vector<double> a, std::vector<double>& b, std::size_t n) {
    for (std::size_t j = 0; j < n; ++j) {
        double d = a[j * n + j];
        for (std::size_t k = 0; k < j; ++k) {
            d -= a[j * n + k] * a[j * n + k];
        }
        if (!(d > 0.0)) {
            return false;
        }
        a[j * n + j] = std::sqrt(d);
        for (std::size_t i = j + 1; i < n; ++i) {
            double s = a[i * n + j];
            for (std::size_t k = 0; k < j; ++k) {
                s -= a[i * n + k] * a[j * n + k];
            }
            a[i * n + j] = s / a[j * n + j];
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t k = 0; k < i; ++k) {
            b[i] -= a[i * n + k] * b[k];
        }
        b[i] /= a[i * n + i];
    }
    for (std::size_t i = n; i-- > 0;) {
        for (std::size_t k = i + 1; k < n; ++k) {
            b[i] -= a[k * n + i] * b[k];
        }
        b[i] /= a[i * n + i];
    }
    return true;
}

// The fit's parameters: how strongly a parameter is held near its default where the targets
// leave it free (in tolerances per unit of the parameter), the finite-difference step, and when
// to stop.
constexpr double prior_weight = 0.02;
constexpr double step = 0.01;
constexpr int max_iterations = 40;
constexpr double close_enough = 0.25; // of each tolerance
constexpr double stall = 1e-4;        // the smallest relative drop in cost worth another step
constexpr double fit_rounding = 1e4;  // fitted values are kept to 1e-4

// The arrangement points (docs/formats/project.md, measurements.md): which section of the body
// each lies on, which way is out, and its clearance.
struct ArrangementSpec {
    D3 origin;    // a point of the section's plane
    D3 normal;    // the plane's normal; for a limb, along the limb towards the body
    D3 reference; // picks the section's loop
    D3 outward;   // the frame's z, before projecting into the plane
    D3 frame_up;  // the frame's y, before making it normal to z
    double base_clearance = 0.0;
    // The stretch of body a piece placed there covers, as two positions along `normal`: the
    // wrap clears the body's loops across it (the torso's level loops, or a limb's), not just the
    // point's own loop.
    std::pair<double, double> span{};
    // The front and back bodice share one wrap round the torso, so that the side seams of a front
    // and a back placed there start near each other, and lie halfway up their span, where the
    // middle of a bodice belongs.
    bool encircles = false;
};

constexpr double torso_clearance = 0.02;
constexpr int span_levels = 12;     // loops through a point's span, less one
constexpr double limb_reach = 0.75; // how far up a limb its span runs
constexpr double limb_clearance = 0.015;

std::optional<ArrangementSpec> arrangement_spec(const Anatomy& a, std::string_view name) {
    const double shoulder_level = 0.5 * (a.acromion_l.y + a.acromion_r.y);
    const auto torso = [&a](double y, D3 outward, double low, double high) {
        return ArrangementSpec{
            {0.0, y, 0.0},       up, torso_reference(a, y), outward, up, torso_clearance,
            std::pair{low, high}};
    };
    // A limb point's span runs from the distal joint three quarters of the way to the proximal
    // one: further up, a cut across the limb starts to take in the torso.
    const auto limb = [](D3 proximal, D3 distal, D3 outward, double clearance) {
        const D3 middle = 0.5 * (proximal + distal);
        const D3 axis = unit(proximal - distal);
        const std::pair span{dot(distal, axis),
                             dot(distal + limb_reach * (proximal - distal), axis)};
        return ArrangementSpec{middle, axis, middle, outward, axis, clearance, span};
    };
    const auto bodice = [&](D3 outward) {
        ArrangementSpec spec = torso(a.bust_l.y, outward, a.hip_back.y, shoulder_level);
        spec.encircles = true;
        return spec;
    };
    const D3 front{0.0, 0.0, 1.0};
    const D3 back{0.0, 0.0, -1.0};
    const D3 left{1.0, 0.0, 0.0};
    const D3 right{-1.0, 0.0, 0.0};
    const double side_level = 0.5 * (a.bust_l.y + a.waist_front.y);
    if (name == "front_bodice") {
        return bodice(front);
    }
    if (name == "back_bodice") {
        return bodice(back);
    }
    if (name == "side_l") {
        return torso(side_level, left, a.waist_front.y, a.bust_l.y);
    }
    if (name == "side_r") {
        return torso(side_level, right, a.waist_front.y, a.bust_l.y);
    }
    if (name == "waist_front") {
        return torso(a.waist_front.y, front, a.hip_back.y, a.waist_front.y);
    }
    if (name == "waist_back") {
        return torso(a.waist_front.y, back, a.hip_back.y, a.waist_front.y);
    }
    if (name == "collar") {
        const D3 neck_axis{0.0, a.nape.y, 0.5 * (a.nape.z + a.neck_front.z)};
        return ArrangementSpec{
            a.nape, up, neck_axis, back, up, limb_clearance, {a.nape.y, a.nape.y}};
    }
    if (name == "upper_arm_l") {
        return limb(a.upperarm_l, a.lowerarm_l, left, limb_clearance);
    }
    if (name == "upper_arm_r") {
        return limb(a.upperarm_r, a.lowerarm_r, right, limb_clearance);
    }
    if (name == "forearm_l") {
        return limb(a.lowerarm_l, a.hand_l, left, limb_clearance);
    }
    if (name == "forearm_r") {
        return limb(a.lowerarm_r, a.hand_r, right, limb_clearance);
    }
    if (name == "thigh_l") {
        return limb(a.upperleg_l, a.lowerleg_l, front, torso_clearance);
    }
    if (name == "thigh_r") {
        return limb(a.upperleg_r, a.lowerleg_r, front, torso_clearance);
    }
    return std::nullopt;
}

// The farthest crossing of the ray from c along d with the section's segments of one component;
// distance along d, or nullopt if the ray meets none.
std::optional<double> ray_exit(const Section& s, std::uint32_t component, D3 c, D3 d, D3 e) {
    std::optional<double> best;
    for (const auto& [i, j] : s.segments) {
        if (s.component[i] != component) {
            continue;
        }
        const double pu = dot(s.points[i] - c, d);
        const double pv = dot(s.points[i] - c, e);
        const double qu = dot(s.points[j] - c, d);
        const double qv = dot(s.points[j] - c, e);
        if ((pv >= 0.0) == (qv >= 0.0)) {
            continue;
        }
        const double u = pu + (qu - pu) * pv / (pv - qv);
        if (u > 0.0 && (!best || u > *best)) {
            best = u;
        }
    }
    return best;
}

} // namespace

double measurement_tolerance_mm(std::string_view name) {
    if (!is_measurement(name)) {
        return 0.0;
    }
    return is_girth(name) ? 10.0 : 5.0;
}

std::optional<std::vector<Measurement>> measure(const BodyModel& model, const Shape& shape) {
    const std::optional<Anatomy> a = anatomy(model, shape);
    if (!a) {
        return std::nullopt;
    }
    std::vector<Measurement> out;
    for (const std::string_view name : pattern::measurement_names) {
        Tape tape = measurement_tape(model, shape, *a, name);
        const double value = tape.length_mm;
        out.push_back({name, value, std::move(tape)});
    }
    return out;
}

std::optional<CustomTape> custom_tape(const BodyModel& model, const Shape& shape, Vec3 a, Vec3 b) {
    if (shape.vertices.size() != model.vertex_count()) {
        return std::nullopt;
    }
    const D3 pa = to_d(a);
    const D3 pb = to_d(b);
    if (!(norm(pb - pa) > 0.0)) {
        return std::nullopt;
    }
    // The surface's mean outward normal at the two ends: the area-weighted normals of the
    // triangles at each end's nearest vertex.
    const auto nearest = [&shape](D3 p) {
        std::size_t best = 0;
        double best_distance = std::numeric_limits<double>::infinity();
        for (std::size_t v = 0; v < shape.vertices.size(); ++v) {
            const double d = norm(to_d(shape.vertices[v]) - p);
            if (d < best_distance) {
                best_distance = d;
                best = v;
            }
        }
        return best;
    };
    const std::size_t va = nearest(pa);
    const std::size_t vb = nearest(pb);
    D3 outward;
    for (const auto& t : model.triangles()) {
        if (t[0] == va || t[1] == va || t[2] == va || t[0] == vb || t[1] == vb || t[2] == vb) {
            const D3 p0 = to_d(shape.vertices[t[0]]);
            outward =
                outward + cross(to_d(shape.vertices[t[1]]) - p0, to_d(shape.vertices[t[2]]) - p0);
        }
    }
    const D3 along = unit(pb - pa);
    D3 normal = cross(along, outward);
    if (!(norm(normal) > 1e-12)) {
        normal = cross(along, std::abs(along.y) < 0.9 ? up : D3{1.0, 0.0, 0.0});
        outward = cross(normal, along);
    }
    normal = unit(normal);
    // Only the loops of the section that hold the two ends.
    const Section s = cut(model, shape, pa, normal);
    std::vector<D3> points;
    if (!s.points.empty()) {
        const std::uint32_t ca = component_at(s, pa);
        const std::uint32_t cb = component_at(s, pb);
        for (std::size_t i = 0; i < s.points.size(); ++i) {
            if (s.component[i] == ca || s.component[i] == cb) {
                points.push_back(s.points[i]);
            }
        }
    }
    return CustomTape{make_tape({pa, pb}, false), taut_path(points, pa, pb, normal, outward)};
}

std::optional<FitResult> fit(const BodyModel& model,
                             const std::map<std::string, double>& targets_mm,
                             const std::map<std::string, double>& fixed) {
    const std::span<const Parameter> parameters = model.parameters();
    std::vector<double> x(parameters.size());
    std::vector<bool> held(parameters.size(), false);
    for (std::size_t p = 0; p < parameters.size(); ++p) {
        x[p] = parameters[p].default_value;
    }
    for (const auto& [name, value] : fixed) {
        const std::optional<std::size_t> p = model.find_parameter(name);
        if (!p || !std::isfinite(value)) {
            return std::nullopt;
        }
        x[*p] = std::clamp(value, static_cast<double>(parameters[*p].anchors.front()),
                           static_cast<double>(parameters[*p].anchors.back()));
        held[*p] = true;
    }
    struct Target {
        std::string_view name;
        double value_mm;
        double tolerance_mm;
    };
    std::vector<Target> targets;
    for (const std::string_view name : pattern::measurement_names) {
        const auto found = targets_mm.find(std::string(name));
        if (found != targets_mm.end()) {
            if (!std::isfinite(found->second)) {
                return std::nullopt;
            }
            targets.push_back({name, found->second, measurement_tolerance_mm(name)});
        }
    }
    if (targets.size() != targets_mm.size()) {
        return std::nullopt; // an unknown measurement name
    }
    std::vector<std::size_t> free;
    for (std::size_t p = 0; p < parameters.size(); ++p) {
        if (!held[p]) {
            free.push_back(p);
        }
    }
    const std::vector<double> start = x;

    // The measurements of the targets for parameter values x; nullopt if the model does not
    // have the definitions' landmarks.
    const auto measured =
        [&](const std::vector<double>& values) -> std::optional<std::vector<double>> {
        std::vector<float> v(values.size());
        std::transform(values.begin(), values.end(), v.begin(),
                       [](double value) { return static_cast<float>(value); });
        const std::optional<Shape> shape = model.shape(v);
        if (!shape) {
            return std::nullopt;
        }
        const std::optional<Anatomy> a = anatomy(model, *shape);
        if (!a) {
            return std::nullopt;
        }
        std::vector<double> out;
        out.reserve(targets.size());
        for (const Target& t : targets) {
            out.push_back(measurement_tape(model, *shape, *a, t.name).length_mm);
        }
        return out;
    };
    // Residuals in tolerances: one per target, then the pull of each free parameter to its start.
    const auto residuals = [&](const std::vector<double>& values, const std::vector<double>& m) {
        std::vector<double> r;
        r.reserve(targets.size() + free.size());
        for (std::size_t i = 0; i < targets.size(); ++i) {
            r.push_back((m[i] - targets[i].value_mm) / targets[i].tolerance_mm);
        }
        for (const std::size_t p : free) {
            r.push_back(prior_weight * (values[p] - start[p]));
        }
        return r;
    };
    const auto cost = [](const std::vector<double>& r) {
        return std::inner_product(r.begin(), r.end(), r.begin(), 0.0);
    };
    const auto lowest = [&](std::size_t p) {
        return static_cast<double>(parameters[p].anchors.front());
    };
    const auto highest = [&](std::size_t p) {
        return static_cast<double>(parameters[p].anchors.back());
    };

    std::optional<std::vector<double>> m = measured(x);
    if (!m) {
        return std::nullopt;
    }
    std::vector<double> r = residuals(x, *m);
    double current = cost(r);
    double damping = 1e-3;
    const std::size_t n = free.size();
    const std::size_t threads = std::max(1U, std::thread::hardware_concurrency());
    for (int iteration = 0; iteration < max_iterations && n > 0 && !targets.empty(); ++iteration) {
        const bool all_close =
            std::all_of(r.begin(), r.begin() + static_cast<std::ptrdiff_t>(targets.size()),
                        [](double e) { return std::abs(e) < close_enough; });
        if (all_close) {
            break;
        }
        // Jacobian of the target residuals by forward differences, stepping inwards at a bound.
        // Columns are independent, so threads share them out; each is computed the same way
        // whatever the thread count, which keeps the fit deterministic.
        std::vector<double> jacobian(targets.size() * n);
        std::vector<char> failed(n, 0);
        const auto column = [&](std::size_t k) {
            const std::size_t p = free[k];
            const double h = x[p] + step <= highest(p) ? step : -step;
            std::vector<double> moved = x;
            moved[p] += h;
            const std::optional<std::vector<double>> mk = measured(moved);
            if (!mk) {
                failed[k] = 1;
                return;
            }
            for (std::size_t i = 0; i < targets.size(); ++i) {
                jacobian[i * n + k] = ((*mk)[i] - (*m)[i]) / (h * targets[i].tolerance_mm);
            }
        };
        {
            const std::size_t workers = std::min<std::size_t>(n, threads);
            std::vector<std::thread> pool;
            pool.reserve(workers);
            for (std::size_t w = 0; w < workers; ++w) {
                pool.emplace_back([&column, w, workers, n] {
                    for (std::size_t k = w; k < n; k += workers) {
                        column(k);
                    }
                });
            }
            for (std::thread& t : pool) {
                t.join();
            }
        }
        if (std::find(failed.begin(), failed.end(), 1) != failed.end()) {
            return std::nullopt;
        }
        // Normal equations, with the prior's diagonal.
        std::vector<double> jtj(n * n, 0.0);
        std::vector<double> gradient(n, 0.0);
        for (std::size_t a = 0; a < n; ++a) {
            for (std::size_t b = 0; b < n; ++b) {
                double sum = 0.0;
                for (std::size_t i = 0; i < targets.size(); ++i) {
                    sum += jacobian[i * n + a] * jacobian[i * n + b];
                }
                jtj[a * n + b] = sum;
            }
            jtj[a * n + a] += prior_weight * prior_weight;
            double g = prior_weight * r[targets.size() + a];
            for (std::size_t i = 0; i < targets.size(); ++i) {
                g += jacobian[i * n + a] * r[i];
            }
            gradient[a] = g;
        }
        // A parameter at a bound that the descent direction pushes further out stays put this
        // step (the active set), so the step is not bent by clamping.
        std::vector<bool> blocked(n, false);
        for (std::size_t k = 0; k < n; ++k) {
            const std::size_t p = free[k];
            blocked[k] = (x[p] <= lowest(p) && gradient[k] > 0.0) ||
                         (x[p] >= highest(p) && gradient[k] < 0.0);
        }
        bool accepted = false;
        for (int attempt = 0; attempt < 12 && !accepted; ++attempt) {
            std::vector<double> lhs = jtj;
            std::vector<double> delta(n);
            for (std::size_t a = 0; a < n; ++a) {
                lhs[a * n + a] *= 1.0 + damping;
                delta[a] = -gradient[a];
                if (blocked[a]) {
                    for (std::size_t b = 0; b < n; ++b) {
                        lhs[a * n + b] = lhs[b * n + a] = a == b ? 1.0 : 0.0;
                    }
                    delta[a] = 0.0;
                }
            }
            if (!solve_spd(std::move(lhs), delta, n)) {
                damping *= 4.0;
                continue;
            }
            std::vector<double> trial = x;
            for (std::size_t k = 0; k < n; ++k) {
                const std::size_t p = free[k];
                trial[p] = std::clamp(x[p] + delta[k], lowest(p), highest(p));
            }
            std::optional<std::vector<double>> mt = measured(trial);
            if (!mt) {
                return std::nullopt;
            }
            std::vector<double> rt = residuals(trial, *mt);
            const double c = cost(rt);
            if (c < current) {
                accepted = true;
                const bool stalled = current - c < stall * current;
                x = std::move(trial);
                m = std::move(mt);
                r = std::move(rt);
                current = c;
                damping = std::max(damping / 3.0, 1e-7);
                if (stalled) {
                    iteration = max_iterations;
                }
            } else {
                damping *= 4.0;
            }
        }
        if (!accepted) {
            break;
        }
    }

    // Keep tidy values, and report the body they give.
    FitResult result;
    result.values.resize(x.size());
    for (std::size_t p = 0; p < x.size(); ++p) {
        const double rounded = std::round(x[p] * fit_rounding) / fit_rounding;
        result.values[p] = static_cast<float>(std::clamp(rounded, lowest(p), highest(p)));
    }
    m = measured(std::vector<double>(result.values.begin(), result.values.end()));
    if (!m) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < targets.size(); ++i) {
        const Target& t = targets[i];
        const double achieved = (*m)[i];
        const bool met = std::abs(achieved - t.value_mm) <= t.tolerance_mm;
        result.measurements.push_back(
            {std::string(t.name), t.value_mm, achieved, t.tolerance_mm, met});
        if (!met) {
            result.unmet.push_back(Message{
                "body.fit.unmet." + std::string(t.name),
                {{"target", one_decimal(t.value_mm)}, {"achieved", one_decimal(achieved)}}});
        }
    }
    return result;
}

std::optional<ArrangementFrame> arrangement_frame(const BodyModel& model, const Shape& shape,
                                                  std::string_view name,
                                                  std::span<const Mat3> pose) {
    const std::optional<Anatomy> a = anatomy(model, shape);
    if (!a || (!pose.empty() && pose.size() != model.joints().size())) {
        return std::nullopt;
    }
    const std::optional<ArrangementSpec> spec = arrangement_spec(*a, name);
    if (!spec) {
        return std::nullopt;
    }
    const D3 n = unit(spec->normal);
    const Section s = cut(model, shape, spec->origin, n);
    if (s.points.empty()) {
        return std::nullopt;
    }
    const std::uint32_t component = nearest_component(s, spec->reference);
    const std::vector<D3> loop = points_of(s, component);
    D3 centre;
    for (const D3& p : loop) {
        centre = centre + p;
    }
    centre = (1.0 / static_cast<double>(loop.size())) * centre;
    const D3 d = unit(spec->outward - dot(spec->outward, n) * n);
    const D3 e = cross(n, d);
    const std::optional<double> exit = ray_exit(s, component, centre, d, e);
    if (!exit) {
        return std::nullopt;
    }
    // The loops the wrap must clear: this one and those across its span, each point as (along e,
    // along d) offsets from the centre.
    std::vector<std::pair<double, double>> around;
    const auto add_loop = [&](const std::vector<D3>& points) {
        for (const D3& p : points) {
            around.emplace_back(dot(p - centre, e), dot(p - centre, d));
        }
    };
    add_loop(loop);
    const auto [low, high] = spec->span;
    std::size_t below_arms = around.size(); // how many of them lie no higher than the point's own
    for (int k = 0; k <= span_levels && high > low; ++k) {
        const double h = low + (high - low) * k / span_levels;
        const D3 level = centre + (h - dot(centre, n)) * n;
        const Section other = cut(model, shape, level, n);
        if (!other.points.empty()) {
            add_loop(points_of(other, nearest_component(other, level)));
            if (h <= dot(centre, n)) {
                below_arms = around.size();
            }
        }
    }
    // The origin stands the base clearance beyond the furthest any of them reaches out along d (a
    // hollow such as the cleavage, or a belly below the bust). The wrap is the smallest circle
    // through the origin, centred on the line back from it along d, that keeps every loop point
    // at least half the base clearance inside it: for a point e across and delta behind the
    // origin, r >= (e^2 + delta^2 - m^2) / (2 (delta - m)), with delta >= 2m.
    double front = 0.0;
    double behind = 0.0;
    for (const auto& [across, out] : around) {
        front = std::max(front, out);
        behind = std::min(behind, out);
    }
    double reach = front + spec->base_clearance;
    const double margin = 0.5 * spec->base_clearance;
    double wrap = reach;
    for (const auto& [across, out] : around) {
        const double delta = reach - out;
        wrap = std::max(wrap, (across * across + delta * delta - margin * margin) /
                                  (2.0 * (delta - margin)));
    }
    if (spec->encircles) {
        // The circle about the middle of the loops, front to back, that keeps those below the arms
        // the base clearance inside: higher up they take in the arms, which a bodice is cut to
        // miss.
        const double middle = 0.5 * (front + behind);
        wrap = 0.5 * (front - behind) + spec->base_clearance;
        for (const auto& [across, out] : std::span(around).first(below_arms)) {
            wrap = std::max(wrap, std::hypot(across, out - middle) + spec->base_clearance);
        }
        reach = middle + wrap;
    }
    const double clearance = reach - *exit;
    const D3 surface = centre + *exit * d;
    D3 origin = centre + reach * d;
    if (spec->encircles) {
        origin = origin + (0.5 * (low + high) - dot(origin, n)) * n;
    }
    D3 z = d;
    D3 y = unit(spec->frame_up - dot(spec->frame_up, z) * z);
    if (!pose.empty()) {
        // Carried by the joint that most moves the body vertex nearest the surface point.
        std::size_t nearest = 0;
        double best = std::numeric_limits<double>::infinity();
        for (std::size_t v = 0; v < shape.vertices.size(); ++v) {
            const double dist = norm(to_d(shape.vertices[v]) - surface);
            if (dist < best) {
                best = dist;
                nearest = v;
            }
        }
        const std::optional<std::vector<SkinTransform>> skin = model.skin_transforms(shape, pose);
        if (!skin) {
            return std::nullopt;
        }
        const SkinTransform& t = (*skin)[model.skin_joints()[nearest * model.influences()]];
        origin = mul(t.rotation, origin) + to_d(t.translation);
        z = unit(mul(t.rotation, z));
        y = unit(mul(t.rotation, y));
        y = unit(y - dot(y, z) * z);
    }
    const D3 x = cross(y, z);
    return ArrangementFrame{to_f(origin),
                            to_f(x),
                            to_f(y),
                            to_f(z),
                            static_cast<float>(clearance),
                            static_cast<float>(wrap)};
}

} // namespace fuail::avatar
