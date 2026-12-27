// SVG import (FR-IMP-01). Shapes are converted to cubic and straight segments in millimetres
// with y up, then sorted into piece outlines, stitch lines, holes and internal lines by
// containment. Every stage has a budget, so a small hostile file cannot exhaust memory or time
// (NFR-QUAL-05).
#include "import_shared.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/svg.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fast_float/fast_float.h>
#include <limits>
#include <numbers>
#include <pugixml.hpp>
#include <string>
#include <system_error>
#include <utility>

namespace fuail::io {

namespace {

using pattern::Node;
using pattern::SegmentKind;
using pattern::Vec2;

using shared::in_range;

constexpr double merge_distance = 1e-6;      // mm: closer nodes are one node
constexpr double arc_tolerance = 0.005;      // mm: half the 0.01 mm budget for arcs
constexpr double contain_tolerance = 0.01;   // mm: a point this close to a loop counts as inside
constexpr double flatten_tolerance = 0.01;   // mm
constexpr double cut_line_tolerance = 0.001; // mm: a cut line that seam allowances are read from
constexpr double css_px_per_inch = 96.0;
constexpr double illustrator_px_per_inch = 72.0; // Adobe Illustrator writes px at 72 per inch
constexpr int max_depth = 256;                   // element nesting
constexpr int max_arc_segments = 4096;
constexpr double page_tolerance = 0.5; // mm: an artboard rectangle matches the page this closely
// A stitch line is a near-uniform inset: along each cut-line edge its distance varies by at most
// the larger of these.
constexpr double inset_spread = 0.1; // mm
constexpr double inset_spread_ratio = 0.02;
constexpr std::size_t containment_samples = 256; // points of a shape tested against a loop
// Budgets for one file: segments drawn, flattened points, and polygon edges visited by
// containment tests.
constexpr std::size_t max_segments = 200'000;
constexpr std::size_t max_points = 1'000'000;
constexpr std::size_t max_work = 200'000'000;

// x' = a x + c y + e, y' = b x + d y + f.
struct Affine {
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;

    [[nodiscard]] Vec2 apply(Vec2 p) const {
        return {a * p.x + c * p.y + e, b * p.x + d * p.y + f};
    }
};

// `m` applied after `n`.
Affine operator*(const Affine& m, const Affine& n) {
    return {m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b,       m.a * n.c + m.c * n.d,
            m.b * n.c + m.d * n.d, m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f};
}

double radians(double degrees) {
    return degrees * std::numbers::pi / 180.0;
}

// Largest singular value of the linear part.
double max_stretch(const Affine& m) {
    const double s = m.a * m.a + m.b * m.b + m.c * m.c + m.d * m.d;
    const double det = m.a * m.d - m.b * m.c;
    return std::sqrt(0.5 * (s + std::sqrt(std::max(0.0, s * s - 4.0 * det * det))));
}

double distance(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

// ---- Text scanning ----------------------------------------------------------------------

bool is_space(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}

bool is_digit(char ch) {
    return ch >= '0' && ch <= '9';
}

class Scanner {
public:
    explicit Scanner(std::string_view text) : s_(text) {}

    [[nodiscard]] bool done() const { return i_ >= s_.size(); }
    [[nodiscard]] char peek() const { return done() ? '\0' : s_[i_]; }
    void advance() { ++i_; }

    void skip_space() {
        while (!done() && is_space(s_[i_])) {
            ++i_;
        }
    }
    void skip_comma_space() {
        skip_space();
        if (peek() == ',') {
            ++i_;
            skip_space();
        }
    }
    [[nodiscard]] bool number_starts() const {
        const char ch = peek();
        return is_digit(ch) || ch == '.' || ch == '-' || ch == '+';
    }

    // An SVG number: sign, digits with an optional fraction, optional exponent. "1.5.5" reads as
    // 1.5 then .5; "1e" stops before the e. Finite values only.
    std::optional<double> number() {
        skip_space();
        std::size_t j = i_;
        if (j < s_.size() && (s_[j] == '+' || s_[j] == '-')) {
            ++j;
        }
        const std::size_t first = j;
        bool digits = false;
        while (j < s_.size() && is_digit(s_[j])) {
            ++j;
            digits = true;
        }
        if (j < s_.size() && s_[j] == '.') {
            ++j;
            while (j < s_.size() && is_digit(s_[j])) {
                ++j;
                digits = true;
            }
        }
        if (!digits) {
            return std::nullopt;
        }
        if (j < s_.size() && (s_[j] == 'e' || s_[j] == 'E')) {
            std::size_t k = j + 1;
            if (k < s_.size() && (s_[k] == '+' || s_[k] == '-')) {
                ++k;
            }
            if (k < s_.size() && is_digit(s_[k])) {
                while (k < s_.size() && is_digit(s_[k])) {
                    ++k;
                }
                j = k;
            }
        }
        double value = 0.0;
        const char* begin = s_.data() + first;
        const char* end = s_.data() + j;
        const auto result = fast_float::from_chars(begin, end, value);
        if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(value)) {
            return std::nullopt;
        }
        if (s_[i_] == '-') {
            value = -value;
        }
        i_ = j;
        return value;
    }

    // An arc flag: a single 0 or 1, which may run straight into the next number.
    std::optional<bool> flag() {
        skip_space();
        const char ch = peek();
        if (ch != '0' && ch != '1') {
            return std::nullopt;
        }
        ++i_;
        return ch == '1';
    }

    // Letters, for transform function names and units.
    std::string_view word() {
        const std::size_t start = i_;
        while (!done() && ((s_[i_] >= 'a' && s_[i_] <= 'z') || (s_[i_] >= 'A' && s_[i_] <= 'Z'))) {
            ++i_;
        }
        return s_.substr(start, i_ - start);
    }

private:
    std::string_view s_;
    std::size_t i_ = 0;
};

// A length with an optional absolute unit, in millimetres; `physical` says whether a physical
// unit (not px) was written. Percentages and other units are not accepted.
struct Length {
    double mm = 0.0;
    bool physical = false;
};

std::optional<Length> parse_length(std::string_view text, double mm_per_px) {
    Scanner scan(text);
    const std::optional<double> value = scan.number();
    if (!value) {
        return std::nullopt;
    }
    const std::string_view unit = scan.word();
    scan.skip_space();
    if (!scan.done()) {
        return std::nullopt;
    }
    struct Unit {
        std::string_view name;
        double mm;
        bool physical;
    };
    const Unit units[] = {{"", mm_per_px, false},  {"px", mm_per_px, false},
                          {"mm", 1.0, true},       {"cm", 10.0, true},
                          {"in", 25.4, true},      {"pt", 25.4 / 72.0, true},
                          {"pc", 25.4 / 6.0, true}};
    for (const Unit& u : units) {
        if (u.name == unit) {
            return Length{*value * u.mm, u.physical};
        }
    }
    return std::nullopt;
}

// A length inside the drawing, in user units (a unit suffix converts through px: one user unit is
// one px).
std::optional<double> user_length(const pugi::xml_node& element, const char* name, double fallback,
                                  double mm_per_px) {
    const pugi::xml_attribute attr = element.attribute(name);
    if (!attr) {
        return fallback;
    }
    const std::optional<Length> length = parse_length(attr.value(), mm_per_px);
    if (!length) {
        return std::nullopt;
    }
    return length->mm / mm_per_px;
}

std::optional<std::vector<double>> number_list(std::string_view text) {
    Scanner scan(text);
    std::vector<double> out;
    scan.skip_space();
    while (!scan.done()) {
        const std::optional<double> v = scan.number();
        if (!v) {
            return std::nullopt;
        }
        out.push_back(*v);
        scan.skip_comma_space();
    }
    return out;
}

std::optional<Affine> parse_transform(std::string_view text) {
    Scanner scan(text);
    Affine m;
    scan.skip_space();
    while (!scan.done()) {
        const std::string_view name = scan.word();
        scan.skip_space();
        if (name.empty() || scan.peek() != '(') {
            return std::nullopt;
        }
        scan.advance();
        std::vector<double> v;
        scan.skip_space();
        while (scan.peek() != ')') {
            const std::optional<double> n = scan.number();
            if (!n || v.size() >= 6) {
                return std::nullopt;
            }
            v.push_back(*n);
            scan.skip_comma_space();
        }
        scan.advance();
        Affine t;
        const std::size_t k = v.size();
        if (name == "matrix" && k == 6) {
            t = {v[0], v[1], v[2], v[3], v[4], v[5]};
        } else if (name == "translate" && (k == 1 || k == 2)) {
            t.e = v[0];
            t.f = k == 2 ? v[1] : 0.0;
        } else if (name == "scale" && (k == 1 || k == 2)) {
            t.a = v[0];
            t.d = k == 2 ? v[1] : v[0];
        } else if (name == "rotate" && (k == 1 || k == 3)) {
            const double r = radians(v[0]);
            const Affine rot{std::cos(r), std::sin(r), -std::sin(r), std::cos(r), 0.0, 0.0};
            if (k == 3) {
                t = Affine{1, 0, 0, 1, v[1], v[2]} * rot * Affine{1, 0, 0, 1, -v[1], -v[2]};
            } else {
                t = rot;
            }
        } else if (name == "skewX" && k == 1) {
            t.c = std::tan(radians(v[0]));
        } else if (name == "skewY" && k == 1) {
            t.b = std::tan(radians(v[0]));
        } else {
            return std::nullopt;
        }
        m = m * t;
        scan.skip_comma_space();
    }
    return m;
}

// ---- Geometry under construction --------------------------------------------------------

// A segment in millimetres, y up. Lines leave p1 and p2 unused.
struct Seg {
    bool cubic = false;
    Vec2 p0, p1, p2, p3;
};

struct Subpath {
    std::vector<Seg> segs;
    bool closed = false;
};

// Builds subpaths from drawing commands in user units, storing them transformed by `m`. Every
// stored point is checked against the coordinate limit, and every segment is counted against
// the file's budget in `segments`; after either fails nothing more is stored.
class Builder {
public:
    Builder(const Affine& m, std::size_t& segments) : m_(m), segments_(segments) {}

    void move_to(Vec2 p) {
        begin(p);
        pending_ = false;
    }
    void line_to(Vec2 p) {
        continue_after_close();
        push({false, m_.apply(cur_), {}, {}, m_.apply(p)});
        cur_ = p;
    }
    void cubic_to(Vec2 c1, Vec2 c2, Vec2 p) {
        continue_after_close();
        push({true, m_.apply(cur_), m_.apply(c1), m_.apply(c2), m_.apply(p)});
        cur_ = p;
    }
    void close() {
        if (!subs_.empty() && !pending_) {
            subs_.back().closed = true;
            cur_ = start_;
            pending_ = true; // drawing on without a move starts a new subpath here
        }
    }

    // An elliptical arc in centre form: centre, radii, x-axis rotation (radians), start angle
    // and sweep. Ends exactly at `end` when given.
    void arc(Vec2 centre, double rx, double ry, double phi, double theta, double sweep,
             std::optional<Vec2> end) {
        if (failed()) {
            return;
        }
        const double cp = std::cos(phi);
        const double sp = std::sin(phi);
        // The arc's own linear map: rotation times radii; with m_, its stretch bounds the error.
        const Affine local{cp * rx, sp * rx, -sp * ry, cp * ry, centre.x, centre.y};
        const Affine whole = m_ * local;
        const double stretch = max_stretch(whole);
        // Checked before any segment is made: the arc and its control points stay within 1.2
        // radii of the centre (a quarter turn's controls reach 1.14).
        const Vec2 middle = whole.apply({0.0, 0.0});
        if (!(std::abs(middle.x) + 1.2 * stretch <= shared::coordinate_limit_mm) ||
            !(std::abs(middle.y) + 1.2 * stretch <= shared::coordinate_limit_mm)) {
            out_of_range_ = true;
            return;
        }
        // The cubic for a circular arc of angle a errs by about 2.7e-4 (a / (pi/2))^6 radii.
        double step = 0.5 * std::numbers::pi *
                      std::pow(arc_tolerance / (2.73e-4 * std::max(stretch, 1e-300)), 1.0 / 6.0);
        // Whole divisions of a quarter turn, so circles, ellipses and rounded corners keep their
        // extreme points as nodes.
        step = 0.5 * std::numbers::pi / std::ceil(0.5 * std::numbers::pi / step);
        const double count = std::ceil(std::abs(sweep) / step * (1.0 - 1e-12));
        const int n = std::isfinite(count)
                          ? std::clamp(static_cast<int>(std::min(count, 1e9)), 1, max_arc_segments)
                          : max_arc_segments;
        if (segments_ + static_cast<std::size_t>(n) > max_segments) {
            over_budget_ = true;
            return;
        }
        const double delta = sweep / n;
        const double k = 4.0 / 3.0 * std::tan(delta / 4.0);
        const auto at = [&local](double t) { return local.apply({std::cos(t), std::sin(t)}); };
        const auto tangent = [&local](double t) {
            return Vec2{local.a * -std::sin(t) + local.c * std::cos(t),
                        local.b * -std::sin(t) + local.d * std::cos(t)};
        };
        for (int i = 0; i < n; ++i) {
            const double t0 = theta + delta * i;
            const double t1 = theta + delta * (i + 1);
            const Vec2 p = (i + 1 == n && end) ? *end : at(t1);
            cubic_to(at(t0) + k * tangent(t0), p - k * tangent(t1), p);
        }
    }

    // The SVG endpoint form (implementation notes F.6.5 and F.6.6).
    void arc_to(double rx, double ry, double phi_degrees, bool large, bool sweep, Vec2 p) {
        const Vec2 p1 = cur_;
        if (p1 == p) {
            return;
        }
        rx = std::abs(rx);
        ry = std::abs(ry);
        if (rx == 0.0 || ry == 0.0) {
            line_to(p);
            return;
        }
        const double phi = radians(std::fmod(phi_degrees, 360.0));
        const double cp = std::cos(phi);
        const double sp = std::sin(phi);
        const double dx = 0.5 * (p1.x - p.x);
        const double dy = 0.5 * (p1.y - p.y);
        const double x1 = cp * dx + sp * dy;
        const double y1 = -sp * dx + cp * dy;
        const double lambda = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
        if (lambda > 1.0) {
            rx *= std::sqrt(lambda);
            ry *= std::sqrt(lambda);
        }
        const double num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
        const double den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
        double coef = den > 0.0 ? std::sqrt(std::max(0.0, num / den)) : 0.0;
        if (large == sweep) {
            coef = -coef;
        }
        const double cx1 = coef * rx * y1 / ry;
        const double cy1 = -coef * ry * x1 / rx;
        const Vec2 centre{cp * cx1 - sp * cy1 + 0.5 * (p1.x + p.x),
                          sp * cx1 + cp * cy1 + 0.5 * (p1.y + p.y)};
        const auto angle = [](Vec2 u, Vec2 v) { return std::atan2(cross(u, v), dot(u, v)); };
        const Vec2 u{(x1 - cx1) / rx, (y1 - cy1) / ry};
        const Vec2 v{(-x1 - cx1) / rx, (-y1 - cy1) / ry};
        const double theta = angle({1.0, 0.0}, u);
        double delta = angle(u, v);
        if (!sweep && delta > 0.0) {
            delta -= 2.0 * std::numbers::pi;
        } else if (sweep && delta < 0.0) {
            delta += 2.0 * std::numbers::pi;
        }
        if (!std::isfinite(centre.x) || !std::isfinite(centre.y) || !std::isfinite(delta)) {
            line_to(p);
            return;
        }
        arc(centre, rx, ry, phi, theta, delta, p);
    }

    [[nodiscard]] Vec2 current() const { return cur_; }
    [[nodiscard]] bool out_of_range() const { return out_of_range_; }
    [[nodiscard]] bool over_budget() const { return over_budget_; }
    std::vector<Subpath> take() { return std::move(subs_); }

private:
    Affine m_;
    std::size_t& segments_;
    std::vector<Subpath> subs_;
    Vec2 cur_;
    Vec2 start_;
    bool pending_ = true;
    bool out_of_range_ = false;
    bool over_budget_ = false;

    [[nodiscard]] bool failed() const { return out_of_range_ || over_budget_; }

    void push(const Seg& s) {
        if (failed()) {
            return;
        }
        if (!in_range(s.p0) || !in_range(s.p3) ||
            (s.cubic && (!in_range(s.p1) || !in_range(s.p2)))) {
            out_of_range_ = true;
            return;
        }
        if (++segments_ > max_segments) {
            over_budget_ = true;
            return;
        }
        subs_.back().segs.push_back(s);
    }

    void begin(Vec2 p) {
        if (subs_.empty() || !subs_.back().segs.empty()) {
            subs_.emplace_back();
        }
        subs_.back().closed = false;
        cur_ = p;
        start_ = p;
    }
    void continue_after_close() {
        if (pending_) {
            begin(cur_);
            pending_ = false;
        }
    }
};

Vec2 reflect(Vec2 control, Vec2 about) {
    return about + (about - control);
}

// Path data (SVG 1.1 §8.3, all commands). Returns false if the data had an error; what came
// before the error is kept, as SVG renderers do.
bool parse_path_data(std::string_view d, Builder& b) {
    Scanner scan(d);
    char command = '\0';
    char previous = '\0';
    Vec2 last_control; // the second control point of the last C/S, or the control of Q/T
    const auto pair = [&scan]() -> std::optional<Vec2> {
        const std::optional<double> x = scan.number();
        if (!x) {
            return std::nullopt;
        }
        scan.skip_comma_space();
        const std::optional<double> y = scan.number();
        if (!y) {
            return std::nullopt;
        }
        return Vec2{*x, *y};
    };
    scan.skip_space();
    while (!scan.done()) {
        const char ch = scan.peek();
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
            command = ch;
            scan.advance();
        } else if (command == '\0' || command == 'z' || command == 'Z' || !scan.number_starts()) {
            return false;
        }
        const bool relative = command >= 'a' && command <= 'z';
        const Vec2 origin = relative ? b.current() : Vec2{};
        const char upper = relative ? static_cast<char>(command - 'a' + 'A') : command;
        if (upper != 'M' && previous == '\0') {
            return false; // path data must start with a move
        }
        switch (upper) {
        case 'M': {
            const std::optional<Vec2> p = pair();
            if (!p) {
                return false;
            }
            b.move_to(origin + *p);
            command = relative ? 'l' : 'L'; // further pairs are lines
            break;
        }
        case 'L': {
            const std::optional<Vec2> p = pair();
            if (!p) {
                return false;
            }
            b.line_to(origin + *p);
            break;
        }
        case 'H': {
            const std::optional<double> x = scan.number();
            if (!x) {
                return false;
            }
            b.line_to({origin.x + *x, b.current().y});
            break;
        }
        case 'V': {
            const std::optional<double> y = scan.number();
            if (!y) {
                return false;
            }
            b.line_to({b.current().x, origin.y + *y});
            break;
        }
        case 'C': {
            const std::optional<Vec2> c1 = pair();
            scan.skip_comma_space();
            const std::optional<Vec2> c2 = c1 ? pair() : std::nullopt;
            scan.skip_comma_space();
            const std::optional<Vec2> p = c2 ? pair() : std::nullopt;
            if (!p) {
                return false;
            }
            b.cubic_to(origin + *c1, origin + *c2, origin + *p);
            last_control = origin + *c2;
            break;
        }
        case 'S': {
            const std::optional<Vec2> c2 = pair();
            scan.skip_comma_space();
            const std::optional<Vec2> p = c2 ? pair() : std::nullopt;
            if (!p) {
                return false;
            }
            const Vec2 c1 = (previous == 'C' || previous == 'S')
                                ? reflect(last_control, b.current())
                                : b.current();
            b.cubic_to(c1, origin + *c2, origin + *p);
            last_control = origin + *c2;
            break;
        }
        case 'Q':
        case 'T': {
            std::optional<Vec2> q;
            if (upper == 'Q') {
                q = pair();
                scan.skip_comma_space();
                if (q) {
                    q = origin + *q;
                }
            } else {
                q = (previous == 'Q' || previous == 'T') ? reflect(last_control, b.current())
                                                         : b.current();
            }
            const std::optional<Vec2> p = q ? pair() : std::nullopt;
            if (!p) {
                return false;
            }
            // A quadratic is exactly the cubic with controls two thirds of the way to q.
            const Vec2 p0 = b.current();
            const Vec2 p3 = origin + *p;
            b.cubic_to(p0 + (2.0 / 3.0) * (*q - p0), p3 + (2.0 / 3.0) * (*q - p3), p3);
            last_control = *q;
            break;
        }
        case 'A': {
            const std::optional<double> rx = scan.number();
            scan.skip_comma_space();
            const std::optional<double> ry = rx ? scan.number() : std::nullopt;
            scan.skip_comma_space();
            const std::optional<double> phi = ry ? scan.number() : std::nullopt;
            scan.skip_comma_space();
            const std::optional<bool> large = phi ? scan.flag() : std::nullopt;
            scan.skip_comma_space();
            const std::optional<bool> sweep = large ? scan.flag() : std::nullopt;
            scan.skip_comma_space();
            const std::optional<Vec2> p = sweep ? pair() : std::nullopt;
            if (!p) {
                return false;
            }
            b.arc_to(*rx, *ry, *phi, *large, *sweep, origin + *p);
            break;
        }
        case 'Z':
            b.close();
            break;
        default:
            return false;
        }
        previous = upper;
        scan.skip_comma_space();
    }
    return true;
}

// ---- Elements -----------------------------------------------------------------------------

struct Shape {
    std::vector<Seg> segs;
    bool closed = false;
    std::string name;       // label or id, possibly empty
    std::string element;    // for warnings
    std::size_t serial = 0; // the drawing element it came from, in document order
    bool fill_none = false; // drawn unfilled
    std::string role;       // data-fuail-role, written by Fuáil's own export
    std::string kind;       // data-fuail-kind (a notch's kind)
};

std::string_view local_name(const pugi::xml_node& node) {
    std::string_view name = node.name();
    const std::size_t colon = name.find(':');
    if (colon != std::string_view::npos) {
        if (name.substr(0, colon) != "svg") {
            return {}; // another namespace's element (editor metadata): not drawing
        }
        name.remove_prefix(colon + 1);
    }
    return name;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && is_space(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && is_space(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

// A presentation property: the style attribute's declaration when there is one, else the
// attribute of that name; empty when neither is given.
std::string_view property(const pugi::xml_node& node, const char* name) {
    std::string_view style = node.attribute("style").value();
    while (!style.empty()) {
        const std::size_t semicolon = style.find(';');
        const std::string_view item = style.substr(0, semicolon);
        const std::size_t colon = item.find(':');
        if (colon != std::string_view::npos && trim(item.substr(0, colon)) == name) {
            return trim(item.substr(colon + 1));
        }
        if (semicolon == std::string_view::npos) {
            break;
        }
        style.remove_prefix(semicolon + 1);
    }
    return trim(node.attribute(name).value());
}

bool hidden(const pugi::xml_node& node) {
    return property(node, "display") == "none";
}

// Conditional processing (SVG 1.1 §5.8): no extension is supported, so requiredExtensions always
// fails; requiredFeatures passes (SVG 2 dropped it and browsers treat it as true), and so does
// systemLanguage, since a pattern has no language-specific geometry.
bool conditions_pass(const pugi::xml_node& node) {
    return !node.attribute("requiredExtensions");
}

std::string label_of(const pugi::xml_node& node) {
    const char* label = node.attribute("inkscape:label").value();
    return *label != '\0' ? std::string(label) : std::string(node.attribute("id").value());
}

bool is_layer(const pugi::xml_node& node) {
    return std::string_view(node.attribute("inkscape:groupmode").value()) == "layer";
}

// preserveAspectRatio (SVG 1.1 §7.8): the viewBox placed in a width x height viewport.
std::optional<Affine> fit_view_box(std::string_view aspect, const std::vector<double>& box,
                                   double width, double height) {
    Scanner scan(aspect);
    scan.skip_space();
    std::string_view align = scan.word();
    if (align == "defer") {
        scan.skip_space();
        align = scan.word();
    }
    scan.skip_space();
    const std::string_view mode = scan.word();
    scan.skip_space();
    if (!scan.done() || (!mode.empty() && mode != "meet" && mode != "slice")) {
        return std::nullopt;
    }
    double sx = width / box[2];
    double sy = height / box[3];
    double ax = 0.5;
    double ay = 0.5;
    if (align != "none") {
        if (!align.empty()) {
            const auto part = [](std::string_view p) -> std::optional<double> {
                if (p == "Min") {
                    return 0.0;
                }
                if (p == "Mid") {
                    return 0.5;
                }
                if (p == "Max") {
                    return 1.0;
                }
                return std::nullopt;
            };
            const std::optional<double> x = align.size() == 8 && align[0] == 'x' && align[4] == 'Y'
                                                ? part(align.substr(1, 3))
                                                : std::nullopt;
            const std::optional<double> y = x ? part(align.substr(5, 3)) : std::nullopt;
            if (!y) {
                return std::nullopt;
            }
            ax = *x;
            ay = *y;
        }
        sx = sy = mode == "slice" ? std::max(sx, sy) : std::min(sx, sy);
    }
    return Affine{sx,
                  0.0,
                  0.0,
                  sy,
                  -box[0] * sx + ax * (width - box[2] * sx),
                  -box[1] * sy + ay * (height - box[3] * sy)};
}

// What a drawing element inherits from its ancestors.
struct Scope {
    Affine m;
    std::string group_name; // the label of the nearest enclosing group that is not a layer
    int depth = 0;
    std::optional<Vec2> viewport; // width and height in user units, for percentages
    bool fill_none = false;
};

class Reader {
public:
    explicit Reader(double mm_per_px) : mm_per_px_(mm_per_px) {}

    std::vector<Shape> shapes;
    std::vector<Message> warnings;
    bool over_budget = false;

    void warn(const char* key, const pugi::xml_node& node) {
        std::string element = node.attribute("id").value();
        if (element.empty()) {
            element = node.name();
        }
        warnings.push_back(Message{key, {{"element", element}}});
    }

    void visit(const pugi::xml_node& node, const Scope& scope) {
        for (const pugi::xml_node& child : node.children()) {
            if (over_budget) {
                return;
            }
            if (child.type() == pugi::node_element) {
                element(child, scope);
            }
        }
    }

private:
    double mm_per_px_;
    std::size_t segments_ = 0;
    std::size_t serial_ = 0;

    static bool shape_element(std::string_view name) {
        return name == "path" || name == "rect" || name == "circle" || name == "ellipse" ||
               name == "line" || name == "polyline" || name == "polygon";
    }

    void element(const pugi::xml_node& child, const Scope& scope) {
        const std::string_view name = local_name(child);
        if (name.empty() || hidden(child) || !conditions_pass(child)) {
            return;
        }
        if (name == "use") {
            warn("svg.warning.use_ignored", child);
            return;
        }
        const bool group = name == "g" || name == "a" || name == "switch" || name == "svg";
        if (!group && !shape_element(name)) {
            return; // defs, symbol, clipPath, mask, text, metadata and the like
        }
        Scope inner = scope;
        if (const pugi::xml_attribute t = child.attribute("transform")) {
            const std::optional<Affine> local = parse_transform(t.value());
            if (!local) {
                warn("svg.warning.bad_transform", child);
                return;
            }
            inner.m = scope.m * *local;
        }
        if (const std::string_view fill = property(child, "fill"); !fill.empty()) {
            inner.fill_none = fill == "none";
        }
        if (!group) {
            const std::string own = label_of(child);
            shape(child, name, inner, own.empty() ? scope.group_name : own);
            return;
        }
        if (scope.depth >= max_depth) {
            warn("svg.warning.too_deep", child);
            return;
        }
        inner.depth = scope.depth + 1;
        if (!is_layer(child)) {
            if (std::string own = label_of(child); !own.empty()) {
                inner.group_name = std::move(own);
            }
        }
        if (name == "svg" && !nested_viewport(child, scope, inner)) {
            warn("svg.warning.bad_shape", child);
            return;
        }
        if (name == "switch") {
            // Only the first child whose conditions pass is drawn. Illustrator puts its private
            // data in a foreignObject first, then the drawing.
            for (const pugi::xml_node& option : child.children()) {
                const std::string_view option_name =
                    option.type() == pugi::node_element ? local_name(option) : std::string_view{};
                if (!option_name.empty() && option_name != "foreignObject" &&
                    conditions_pass(option)) {
                    element(option, inner);
                    break;
                }
            }
            return;
        }
        visit(child, inner);
    }

    // A nested svg element's viewport (SVG 1.1 §7.9): x, y, width and height in the parent's
    // user units (percentages of the parent viewport), with the viewBox fitted into it.
    bool nested_viewport(const pugi::xml_node& node, const Scope& parent, Scope& inner) const {
        const auto length = [&](const char* name, std::string_view fallback,
                                bool horizontal) -> std::optional<double> {
            const pugi::xml_attribute attr = node.attribute(name);
            const std::string_view text = attr ? trim(attr.value()) : fallback;
            if (!text.empty() && text.back() == '%') {
                Scanner scan(text.substr(0, text.size() - 1));
                const std::optional<double> v = scan.number();
                scan.skip_space();
                if (!v || !scan.done() || !parent.viewport) {
                    return std::nullopt;
                }
                return *v / 100.0 * (horizontal ? parent.viewport->x : parent.viewport->y);
            }
            const std::optional<Length> l = parse_length(text, mm_per_px_);
            return l ? std::optional<double>(l->mm / mm_per_px_) : std::nullopt;
        };
        const std::optional<double> x = length("x", "0", true);
        const std::optional<double> y = length("y", "0", false);
        if (!x || !y) {
            return false;
        }
        const Affine view{1.0, 0.0, 0.0, 1.0, *x, *y};
        const pugi::xml_attribute vb = node.attribute("viewBox");
        if (!vb) {
            // Without a viewBox only the position matters; the size is still needed for
            // percentages inside, when it can be known.
            const std::optional<double> w = length("width", "100%", true);
            const std::optional<double> h = length("height", "100%", false);
            inner.viewport = w && h ? std::optional<Vec2>(Vec2{*w, *h}) : std::nullopt;
            inner.m = inner.m * view;
            return true;
        }
        const std::optional<double> w = length("width", "100%", true);
        const std::optional<double> h = length("height", "100%", false);
        const std::optional<std::vector<double>> box = number_list(vb.value());
        if (!w || !h || !(*w > 0.0) || !(*h > 0.0) || !box || box->size() != 4 ||
            !((*box)[2] > 0.0) || !((*box)[3] > 0.0)) {
            return false;
        }
        const std::optional<Affine> fit =
            fit_view_box(node.attribute("preserveAspectRatio").value(), *box, *w, *h);
        if (!fit) {
            return false;
        }
        inner.m = inner.m * view * *fit;
        inner.viewport = Vec2{(*box)[2], (*box)[3]};
        return true;
    }

    void shape(const pugi::xml_node& node, std::string_view name, const Scope& scope,
               const std::string& label) {
        Builder b(scope.m, segments_);
        const auto length = [&](const char* attr, double fallback) {
            return user_length(node, attr, fallback, mm_per_px_);
        };
        bool ok = true;
        if (name == "path") {
            ok = parse_path_data(node.attribute("d").value(), b);
        } else if (name == "rect") {
            ok = rect(node, b);
        } else if (name == "circle" || name == "ellipse") {
            const std::optional<double> cx = length("cx", 0.0);
            const std::optional<double> cy = length("cy", 0.0);
            std::optional<double> rx;
            std::optional<double> ry;
            if (name == "circle") {
                rx = length("r", 0.0);
                ry = rx;
            } else {
                rx = length("rx", 0.0);
                ry = length("ry", 0.0);
            }
            ok = cx && cy && rx && ry && *rx >= 0.0 && *ry >= 0.0;
            if (ok && *rx > 0.0 && *ry > 0.0) {
                b.move_to({*cx + *rx, *cy});
                b.arc({*cx, *cy}, *rx, *ry, 0.0, 0.0, 2.0 * std::numbers::pi, Vec2{*cx + *rx, *cy});
                b.close();
            }
        } else if (name == "line") {
            const std::optional<double> x1 = length("x1", 0.0);
            const std::optional<double> y1 = length("y1", 0.0);
            const std::optional<double> x2 = length("x2", 0.0);
            const std::optional<double> y2 = length("y2", 0.0);
            ok = x1 && y1 && x2 && y2;
            if (ok) {
                b.move_to({*x1, *y1});
                b.line_to({*x2, *y2});
            }
        } else { // polyline, polygon
            const std::optional<std::vector<double>> v =
                number_list(node.attribute("points").value());
            ok = v && v->size() % 2 == 0;
            if (v && v->size() >= 2) {
                b.move_to({(*v)[0], (*v)[1]});
                for (std::size_t i = 2; i + 1 < v->size(); i += 2) {
                    b.line_to({(*v)[i], (*v)[i + 1]});
                }
                if (name == "polygon") {
                    b.close();
                }
            }
        }
        if (b.over_budget()) {
            over_budget = true;
            return;
        }
        if (b.out_of_range()) {
            warn("svg.warning.out_of_range", node);
            return;
        }
        if (!ok) {
            warn("svg.warning.bad_shape", node);
        }
        const std::size_t serial = serial_++;
        for (Subpath& sub : b.take()) {
            if (sub.segs.empty()) {
                continue;
            }
            Shape s{std::move(sub.segs),
                    sub.closed,
                    label,
                    node.attribute("id").value(),
                    serial,
                    scope.fill_none,
                    node.attribute("data-fuail-role").value(),
                    node.attribute("data-fuail-kind").value()};
            if (s.element.empty()) {
                s.element = node.name();
            }
            shapes.push_back(std::move(s));
        }
    }

    // A rectangle with optional rounded corners (SVG 1.1 §9.2).
    bool rect(const pugi::xml_node& node, Builder& b) const {
        const auto length = [&](const char* attr, double fallback) {
            return user_length(node, attr, fallback, mm_per_px_);
        };
        const std::optional<double> x = length("x", 0.0);
        const std::optional<double> y = length("y", 0.0);
        const std::optional<double> w = length("width", 0.0);
        const std::optional<double> h = length("height", 0.0);
        std::optional<double> rx = length("rx", -1.0);
        std::optional<double> ry = length("ry", -1.0);
        if (!x || !y || !w || !h || !rx || !ry || *w < 0.0 || *h < 0.0) {
            return false;
        }
        if (*w == 0.0 || *h == 0.0) {
            return true; // not drawn
        }
        if (*rx < 0.0) {
            rx = std::max(*ry, 0.0);
        }
        if (*ry < 0.0) {
            ry = rx;
        }
        const double r1 = std::min(*rx, 0.5 * *w);
        const double r2 = std::min(*ry, 0.5 * *h);
        const double x0 = *x;
        const double y0 = *y;
        const double x1 = x0 + *w;
        const double y1 = y0 + *h;
        const double pi = std::numbers::pi;
        b.move_to({x0 + r1, y0});
        b.line_to({x1 - r1, y0});
        if (r1 > 0.0 && r2 > 0.0) {
            b.arc({x1 - r1, y0 + r2}, r1, r2, 0.0, -0.5 * pi, 0.5 * pi, Vec2{x1, y0 + r2});
        }
        b.line_to({x1, y1 - r2});
        if (r1 > 0.0 && r2 > 0.0) {
            b.arc({x1 - r1, y1 - r2}, r1, r2, 0.0, 0.0, 0.5 * pi, Vec2{x1 - r1, y1});
        }
        b.line_to({x0 + r1, y1});
        if (r1 > 0.0 && r2 > 0.0) {
            b.arc({x0 + r1, y1 - r2}, r1, r2, 0.0, 0.5 * pi, 0.5 * pi, Vec2{x0, y1 - r2});
        }
        b.line_to({x0, y0 + r2});
        if (r1 > 0.0 && r2 > 0.0) {
            b.arc({x0 + r1, y0 + r2}, r1, r2, 0.0, pi, 0.5 * pi, Vec2{x0 + r1, y0});
        }
        b.close();
        return true;
    }
};

// ---- Sorting shapes into pieces --------------------------------------------------------------

// Nodes (nil ids) from segments: zero-length segments dropped, closed loops closed by a line
// when their ends differ. Open paths whose ends meet are treated as closed.
std::vector<Node> to_nodes(std::vector<Seg> segs, bool& closed) {
    std::erase_if(segs, [](const Seg& s) {
        return distance(s.p0, s.p3) < merge_distance &&
               (!s.cubic ||
                (distance(s.p1, s.p0) < merge_distance && distance(s.p2, s.p0) < merge_distance));
    });
    std::vector<Node> nodes;
    if (segs.empty()) {
        return nodes;
    }
    if (distance(segs.back().p3, segs.front().p0) < merge_distance) {
        closed = true;
    } else if (closed) {
        segs.push_back({false, segs.back().p3, {}, {}, segs.front().p0});
    }
    for (const Seg& s : segs) {
        Node n;
        n.position = s.p0;
        if (s.cubic) {
            n.segment = SegmentKind::cubic;
            n.handle_out = s.p1;
            n.handle_in = s.p2;
        }
        nodes.push_back(n);
    }
    if (!closed) {
        Node last;
        last.position = segs.back().p3;
        nodes.push_back(last);
    }
    return nodes;
}

struct Box {
    double min_x = std::numeric_limits<double>::infinity();
    double min_y = std::numeric_limits<double>::infinity();
    double max_x = -std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();

    static Box of(const std::vector<Vec2>& points) {
        Box b;
        for (const Vec2 p : points) {
            b.min_x = std::min(b.min_x, p.x);
            b.min_y = std::min(b.min_y, p.y);
            b.max_x = std::max(b.max_x, p.x);
            b.max_y = std::max(b.max_y, p.y);
        }
        return b;
    }
    [[nodiscard]] bool contains(const Box& o, double tolerance) const {
        return o.min_x >= min_x - tolerance && o.max_x <= max_x + tolerance &&
               o.min_y >= min_y - tolerance && o.max_y <= max_y + tolerance;
    }
    [[nodiscard]] bool matches(const Box& o, double tolerance) const {
        return std::abs(min_x - o.min_x) <= tolerance && std::abs(max_x - o.max_x) <= tolerance &&
               std::abs(min_y - o.min_y) <= tolerance && std::abs(max_y - o.max_y) <= tolerance;
    }
};

// Polygon edges visited by containment tests, against the file's budget.
class Work {
public:
    bool spend(std::size_t edges) {
        used_ += edges;
        return used_ <= max_work;
    }
    [[nodiscard]] bool exhausted() const { return used_ > max_work; }

private:
    std::size_t used_ = 0;
};

// Inside the polygon, or within contain_tolerance of its boundary.
bool inside(Vec2 p, const std::vector<Vec2>& poly) {
    constexpr double tolerance2 = contain_tolerance * contain_tolerance;
    bool in = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const Vec2 a = poly[i];
        const Vec2 b = poly[j];
        const Vec2 ab = b - a;
        const double len2 = dot(ab, ab);
        const double t = len2 > 0.0 ? std::clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
        const Vec2 d = p - (a + t * ab);
        if (dot(d, d) <= tolerance2) {
            return true;
        }
        if ((a.y > p.y) != (b.y > p.y) && p.x < ab.x * (p.y - a.y) / ab.y + a.x) {
            in = !in;
        }
    }
    return in;
}

// True when the points (with bounding box `box`) lie inside the polygon. Up to
// containment_samples points, evenly spaced, are tested, which bounds the cost for very detailed
// shapes; shapes in pattern files nest or lie apart rather than cross.
bool holds(const std::vector<Vec2>& polygon, const Box& polygon_box,
           const std::vector<Vec2>& points, const Box& box, Work& work) {
    if (!polygon_box.contains(box, contain_tolerance)) {
        return false;
    }
    const std::size_t stride =
        std::max<std::size_t>(1, (points.size() + containment_samples - 1) / containment_samples);
    for (std::size_t i = 0; i < points.size(); i += stride) {
        if (!work.spend(polygon.size()) || !inside(points[i], polygon)) {
            return false;
        }
    }
    return true;
}

// The loops' bounding boxes filed in a grid, so the loops that could hold a shape are found
// without testing every loop. A loop's box is filed in each cell it covers, or, when it covers
// many, in a short list of large loops that every query returns.
class BoxIndex {
public:
    explicit BoxIndex(const std::vector<Box>& boxes) {
        for (const Box& b : boxes) {
            all_.min_x = std::min(all_.min_x, b.min_x);
            all_.min_y = std::min(all_.min_y, b.min_y);
            all_.max_x = std::max(all_.max_x, b.max_x);
            all_.max_y = std::max(all_.max_y, b.max_y);
        }
        side_ = std::clamp<std::size_t>(
            static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(boxes.size())))), 1,
            1024);
        cells_.resize(side_ * side_);
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            const std::size_t x0 = column(boxes[i].min_x);
            const std::size_t x1 = column(boxes[i].max_x);
            const std::size_t y0 = row(boxes[i].min_y);
            const std::size_t y1 = row(boxes[i].max_y);
            if ((x1 - x0 + 1) * (y1 - y0 + 1) > max_cells) {
                large_.push_back(i);
                continue;
            }
            for (std::size_t x = x0; x <= x1; ++x) {
                for (std::size_t y = y0; y <= y1; ++y) {
                    cells_[y * side_ + x].push_back(i);
                }
            }
        }
    }

    // Calls visit(i) for every loop whose box might contain `p` (each at most once).
    template <typename Visit>
    void around(Vec2 p, Visit visit) const {
        for (const std::size_t i : cells_[row(p.y) * side_ + column(p.x)]) {
            visit(i);
        }
        for (const std::size_t i : large_) {
            visit(i);
        }
    }

private:
    static constexpr std::size_t max_cells = 16;
    Box all_;
    std::size_t side_ = 1;
    std::vector<std::vector<std::size_t>> cells_;
    std::vector<std::size_t> large_;

    [[nodiscard]] std::size_t cell(double v, double lo, double hi) const {
        const double f = hi > lo ? (v - lo) / (hi - lo) : 0.0;
        const double c = std::floor(f * static_cast<double>(side_));
        return c > 0.0 ? std::min(static_cast<std::size_t>(c), side_ - 1) : 0;
    }
    [[nodiscard]] std::size_t column(double x) const { return cell(x, all_.min_x, all_.max_x); }
    [[nodiscard]] std::size_t row(double y) const { return cell(y, all_.min_y, all_.max_y); }
};

enum class Role : std::uint8_t { piece, hole, region, stitch, dropped };

struct Loop {
    std::vector<Node> nodes;
    std::vector<Vec2> polygon;
    Box box;
    double area = 0.0; // absolute
    const Shape* shape = nullptr;
    int parent = -1;
    Role role = Role::piece;
    int owner = -1;  // the piece loop it belongs to (itself for a piece)
    int stitch = -1; // a piece's stitch line, when its own loop is the cut line (FR-PAT-06)
    pattern::PathKind kind = pattern::PathKind::region;
};

struct Open {
    const Shape* shape = nullptr;
    std::vector<Node> nodes;
    std::vector<Vec2> points;
    Box box;
};

// True when `inner` is a near-uniform inset of `outer`: along each edge of `outer` the distance
// to `inner` is the same to within inset_spread (or inset_spread_ratio of it), and between
// contain_tolerance and the largest seam allowance. Sampled at a quarter, half and three
// quarters of each edge, clear of the corners, where a cut line's offset bends.
bool is_inset(const Loop& outer, const Loop& inner, Work& work) {
    for (std::size_t i = 0; i < outer.nodes.size(); ++i) {
        const pattern::Cubic c = pattern::loop_segment(outer.nodes, i);
        double lo = std::numeric_limits<double>::infinity();
        double hi = 0.0;
        for (const double t : {0.25, 0.5, 0.75}) {
            if (!work.spend(inner.polygon.size())) {
                return false;
            }
            const double d = shared::distance_to_polygon(pattern::point_at(c, t), inner.polygon);
            lo = std::min(lo, d);
            hi = std::max(hi, d);
        }
        if (!(lo > contain_tolerance) || !(hi <= shared::max_seam_allowance_mm) ||
            !(hi - lo <= std::max(inset_spread, inset_spread_ratio * hi))) {
            return false;
        }
    }
    return true;
}

void assign_ids(std::vector<Node>& nodes, UuidSource& ids) {
    for (Node& n : nodes) {
        n.id = ids.next();
    }
}

// Whether the file was written by Adobe Illustrator: its namespace on the root, or its
// generator comment before it.
bool from_illustrator(const pugi::xml_document& doc, const pugi::xml_node& root) {
    if (root.attribute("xmlns:i")) {
        return true;
    }
    for (const pugi::xml_node& node : doc.children()) {
        if (node.type() == pugi::node_comment &&
            std::string_view(node.value()).find("Adobe Illustrator") != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

} // namespace

std::optional<SvgImport> import_svg(std::string_view text, UuidSource& ids, Message& error,
                                    i18n::Language names) {
    pugi::xml_document doc;
    const pugi::xml_parse_result parsed = doc.load_buffer(
        text.data(), text.size(), pugi::parse_default | pugi::parse_comments, pugi::encoding_utf8);
    if (!parsed) {
        error = Message{"svg.error.not_xml", {{"offset", std::to_string(parsed.offset)}}};
        return std::nullopt;
    }
    const pugi::xml_node root = doc.document_element();
    if (local_name(root) != "svg") {
        error = Message{"svg.error.not_svg", {}};
        return std::nullopt;
    }
    const auto too_complex = [&error]() -> std::optional<SvgImport> {
        error = Message{"svg.error.too_complex", {}};
        return std::nullopt;
    };

    // Scale: the root's width and height against its viewBox. The viewBox origin maps to the
    // model origin unmoved, so a translation never changes a pattern's position on re-import.
    SvgImport result;
    const bool illustrator = from_illustrator(doc, root);
    result.px_per_inch = illustrator ? illustrator_px_per_inch : css_px_per_inch;
    const double mm_per_px = 25.4 / result.px_per_inch;
    const auto dimension = [&root, mm_per_px](const char* name) -> std::optional<Length> {
        const pugi::xml_attribute attr = root.attribute(name);
        return attr ? parse_length(attr.value(), mm_per_px) : std::nullopt;
    };
    const std::optional<Length> width = dimension("width");
    const std::optional<Length> height = dimension("height");
    if ((width && !(width->mm > 0.0)) || (height && !(height->mm > 0.0))) {
        error = Message{"svg.error.bad_size", {}};
        return std::nullopt;
    }
    double scale = mm_per_px;
    std::optional<std::vector<double>> box;
    if (const pugi::xml_attribute vb = root.attribute("viewBox")) {
        box = number_list(vb.value());
        if (!box || box->size() != 4 || !((*box)[2] > 0.0) || !((*box)[3] > 0.0)) {
            error = Message{"svg.error.bad_size", {}};
            return std::nullopt;
        }
        if (width && height) {
            scale = std::min(width->mm / (*box)[2], height->mm / (*box)[3]); // "meet"
        } else if (width) {
            scale = width->mm / (*box)[2];
        } else if (height) {
            scale = height->mm / (*box)[3];
        }
    }
    if (!std::isfinite(scale) || !(scale > 0.0)) {
        error = Message{"svg.error.bad_size", {}};
        return std::nullopt;
    }
    result.mm_per_user_unit = scale;
    result.scale_from_file = (width && width->physical) || (height && height->physical);

    // The page, in model millimetres, for recognising an artboard rectangle.
    std::optional<Box> page;
    std::optional<Vec2> viewport;
    if (box) {
        const std::vector<double>& b = *box;
        page = Box{scale * b[0], -scale * (b[1] + b[3]), scale * (b[0] + b[2]), -scale * b[1]};
        viewport = Vec2{b[2], b[3]};
    } else if (width && height) {
        page = Box{0.0, -height->mm, width->mm, 0.0};
        viewport = Vec2{width->mm / scale, height->mm / scale};
    }

    Reader reader(mm_per_px);
    reader.visit(root, Scope{Affine{scale, 0.0, 0.0, -scale, 0.0, 0.0}, std::string(), 0, viewport,
                             property(root, "fill") == "none"});
    if (reader.over_budget) {
        return too_complex();
    }
    result.warnings = std::move(reader.warnings);
    if (illustrator && !result.scale_from_file) {
        result.warnings.push_back({"svg.warning.illustrator_px", {}});
    }

    // Closed loops and open paths, each checked for degeneracy; then the flattening budget.
    std::vector<Loop> loops;
    std::vector<Open> opens;
    std::size_t points = 0;
    for (Shape& s : reader.shapes) {
        bool closed = s.closed;
        std::vector<Node> nodes = to_nodes(std::move(s.segs), closed);
        if (closed) {
            const double area = nodes.size() >= 2 ? std::abs(pattern::signed_area(nodes)) : 0.0;
            if (!(area >= 1e-6)) {
                result.warnings.push_back({"svg.warning.degenerate", {{"element", s.element}}});
                continue;
            }
            points += shared::flatten_bound(nodes, flatten_tolerance, true);
            Loop loop;
            loop.nodes = std::move(nodes);
            loop.area = area;
            loop.shape = &s;
            loops.push_back(std::move(loop));
        } else if (nodes.size() >= 2) {
            points += shared::flatten_bound(nodes, flatten_tolerance, false);
            opens.push_back({&s, std::move(nodes), {}, {}});
        } else {
            result.warnings.push_back({"svg.warning.degenerate", {{"element", s.element}}});
        }
    }
    if (points > max_points) {
        return too_complex();
    }
    for (Loop& loop : loops) {
        loop.polygon = pattern::flatten_loop(loop.nodes, flatten_tolerance);
        loop.box = Box::of(loop.polygon);
    }
    for (Open& open : opens) {
        open.points = pattern::flatten_path(open.nodes, flatten_tolerance);
        open.box = Box::of(open.points);
    }

    // Containment: each loop's parent is the smallest larger loop that holds all of it (the
    // first in document order among equals). Candidates come from the box index.
    Work work;
    std::vector<Box> boxes;
    boxes.reserve(loops.size());
    for (const Loop& loop : loops) { // grown by the tolerance that holds() allows
        boxes.push_back({loop.box.min_x - contain_tolerance, loop.box.min_y - contain_tolerance,
                         loop.box.max_x + contain_tolerance, loop.box.max_y + contain_tolerance});
    }
    const BoxIndex index(boxes);
    for (Loop& loop : loops) {
        int parent = -1;
        index.around({loop.box.min_x, loop.box.min_y}, [&](std::size_t j) {
            const Loop& outer = loops[j];
            if (!work.spend(1) || !(loop.area < outer.area - 1e-6)) {
                return;
            }
            const Loop* best = parent < 0 ? nullptr : &loops[static_cast<std::size_t>(parent)];
            const bool better = best == nullptr || outer.area < best->area ||
                                (outer.area == best->area && static_cast<int>(j) < parent);
            if (better && holds(outer.polygon, outer.box, loop.polygon, loop.box, work)) {
                parent = static_cast<int>(j);
            }
        });
        loop.parent = parent;
        if (work.exhausted()) {
            return too_complex();
        }
    }
    std::vector<std::size_t> by_area(loops.size()); // parents come before their children
    for (std::size_t i = 0; i < by_area.size(); ++i) {
        by_area[i] = i;
    }
    std::stable_sort(by_area.begin(), by_area.end(), [&loops](std::size_t a, std::size_t b) {
        return loops[a].area > loops[b].area;
    });

    // An artboard (Affinity draws one): the only unfilled page-sized rectangle, holding every
    // other loop. It is the page, not a piece.
    if (page && loops.size() > 1) {
        int artboard = -1;
        int top_level = 0;
        for (std::size_t i = 0; i < loops.size(); ++i) {
            const Loop& l = loops[i];
            if (l.parent >= 0) {
                continue;
            }
            ++top_level;
            const double box_area = (l.box.max_x - l.box.min_x) * (l.box.max_y - l.box.min_y);
            const double box_perimeter =
                2.0 * ((l.box.max_x - l.box.min_x) + (l.box.max_y - l.box.min_y));
            if (l.shape->fill_none && l.box.matches(*page, page_tolerance) &&
                std::abs(box_area - l.area) <= page_tolerance * box_perimeter) {
                artboard = static_cast<int>(i);
            }
        }
        if (artboard >= 0 && top_level == 1) {
            loops[static_cast<std::size_t>(artboard)].role = Role::dropped;
            for (Loop& l : loops) {
                if (l.parent == artboard) {
                    l.parent = -1;
                }
            }
            result.warnings.push_back(
                {"svg.warning.artboard",
                 {{"element", loops[static_cast<std::size_t>(artboard)].shape->element}}});
        }
    }

    // Roles, parents first. A loop with no parent, or inside a hole, is a piece. Inside a piece
    // (or its stitch line) a loop is a hole when it is a subpath of the same element, the stitch
    // line when it is a near-uniform inset of the piece's own loop, and otherwise a region (an
    // internal line). Stitch lines and regions are guesses, so the user is warned to check them.
    // Fuáil's own export names each element's role.
    for (const std::size_t k : by_area) {
        Loop& loop = loops[k];
        if (loop.role == Role::dropped) {
            continue;
        }
        const int self = static_cast<int>(k);
        const std::string& tag = loop.shape->role;
        const std::optional<pattern::PathKind> tagged_kind = shared::path_kind_from_name(tag);
        const Loop* parent =
            loop.parent < 0 ? nullptr : &loops[static_cast<std::size_t>(loop.parent)];
        if (parent == nullptr || parent->role == Role::hole || tag == "outline") {
            loop.role = Role::piece;
            loop.owner = self;
            continue;
        }
        const int owner = parent->owner;
        Loop& piece = loops[static_cast<std::size_t>(owner)];
        loop.owner = owner;
        const auto warn = [&](const char* key) {
            result.warnings.push_back(
                {key, {{"element", loop.shape->element}, {"outer", parent->shape->element}}});
        };
        if (parent->role == Role::region) {
            loop.role = Role::region;
            if (tag.empty()) {
                warn("svg.warning.region");
            }
        } else if (tag == "hole" || (!tagged_kind && loop.shape->serial == parent->shape->serial)) {
            loop.role = Role::hole;
        } else if (tagged_kind) {
            loop.role = Role::region;
            loop.kind = *tagged_kind;
        } else if (parent->role == Role::piece && piece.stitch < 0 && is_inset(piece, loop, work)) {
            loop.role = Role::stitch;
            piece.stitch = self;
            warn("svg.warning.stitch_line");
        } else {
            loop.role = Role::region;
            warn("svg.warning.region");
        }
        if (work.exhausted()) {
            return too_complex();
        }
    }

    // Pieces in document order. The outline is the stitch line when there is one; the piece's
    // own loop is then the cut line, and gives the seam allowances.
    std::vector<int> piece_of(loops.size(), -1);
    const auto outline_loop = [&loops](std::size_t i) -> const Loop& {
        const int stitch = loops[i].stitch;
        return stitch >= 0 ? loops[static_cast<std::size_t>(stitch)] : loops[i];
    };
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (loops[i].role != Role::piece) {
            continue;
        }
        const Loop& outline = outline_loop(i);
        pattern::Piece piece;
        piece.id = ids.next();
        piece.name = loops[i].shape->name.empty() ? outline.shape->name : loops[i].shape->name;
        piece.outline = outline.nodes;
        if (pattern::signed_area(piece.outline) < 0.0) {
            pattern::reverse_loop(piece.outline);
        }
        assign_ids(piece.outline, ids);
        if (&outline != &loops[i]) {
            if (shared::flatten_bound(loops[i].nodes, cut_line_tolerance, true) > max_points) {
                return too_complex();
            }
            shared::seam_allowance_from_cut_line(
                piece.outline, pattern::flatten_loop(loops[i].nodes, cut_line_tolerance));
        }
        piece_of[i] = static_cast<int>(result.pieces.size());
        result.pieces.push_back(std::move(piece));
    }

    // Holes and internal lines, each piece's in document order.
    struct Internal {
        std::size_t serial;
        pattern::Path path;
    };
    std::vector<std::vector<Internal>> internals(result.pieces.size());
    for (std::size_t i = 0; i < loops.size(); ++i) {
        const Loop& loop = loops[i];
        if (loop.role != Role::hole && loop.role != Role::region) {
            continue;
        }
        const std::size_t owner =
            static_cast<std::size_t>(piece_of[static_cast<std::size_t>(loop.owner)]);
        std::vector<Node> nodes = loop.nodes;
        assign_ids(nodes, ids);
        if (loop.role == Role::hole) {
            pattern::Hole hole{ids.next(), std::move(nodes)};
            if (pattern::signed_area(hole.nodes) > 0.0) {
                pattern::reverse_loop(hole.nodes);
            }
            result.pieces[owner].holes.push_back(std::move(hole));
        } else {
            internals[owner].push_back(
                {loop.shape->serial, pattern::Path{ids.next(), loop.kind, true, std::move(nodes)}});
        }
    }
    for (Open& open : opens) {
        // The smallest piece whose outline holds the path.
        int owner = -1;
        int owner_loop = -1;
        double owner_area = 0.0;
        index.around({open.box.min_x, open.box.min_y}, [&](std::size_t i) {
            if (!work.spend(1) || loops[i].role != Role::piece) {
                return;
            }
            const Loop& outline = outline_loop(i);
            const bool better = owner < 0 || outline.area < owner_area ||
                                (outline.area == owner_area && static_cast<int>(i) < owner_loop);
            if (better && holds(outline.polygon, outline.box, open.points, open.box, work)) {
                owner = piece_of[i];
                owner_loop = static_cast<int>(i);
                owner_area = outline.area;
            }
        });
        if (work.exhausted()) {
            return too_complex();
        }
        if (owner < 0) {
            result.warnings.push_back(
                {"svg.warning.outside_piece", {{"element", open.shape->element}}});
            continue;
        }
        pattern::Piece& piece = result.pieces[static_cast<std::size_t>(owner)];
        const std::string& tag = open.shape->role;
        if (tag == "grainline" && !piece.grainline) {
            piece.grainline =
                pattern::Grainline{open.nodes.front().position, open.nodes.back().position};
            continue;
        }
        if (tag == "notch") {
            const shared::OutlinePoint at =
                shared::nearest_on_outline(piece.outline, open.nodes.front().position);
            piece.notches.push_back(
                {ids.next(), piece.outline[at.edge].id, at.fraction,
                 open.shape->kind == "v" ? pattern::NotchKind::v : pattern::NotchKind::slit});
            continue;
        }
        const std::optional<pattern::PathKind> kind = shared::path_kind_from_name(tag);
        pattern::Path path;
        path.id = ids.next();
        path.kind = kind && *kind != pattern::PathKind::region ? *kind : pattern::PathKind::mark;
        path.nodes = std::move(open.nodes);
        assign_ids(path.nodes, ids);
        internals[static_cast<std::size_t>(owner)].push_back({open.shape->serial, std::move(path)});
    }
    for (std::size_t p = 0; p < internals.size(); ++p) {
        std::stable_sort(internals[p].begin(), internals[p].end(),
                         [](const Internal& a, const Internal& b) { return a.serial < b.serial; });
        for (Internal& internal : internals[p]) {
            result.pieces[p].internals.push_back(std::move(internal.path));
        }
    }

    // Names, then the guarantee that every piece is valid on its own.
    i18n::Translator translator;
    translator.set_language(names);
    std::vector<pattern::Piece> valid;
    for (pattern::Piece& piece : result.pieces) {
        if (piece.name.empty() || !pattern::is_utf8(piece.name)) { // a mis-declared encoding
            const std::string number = std::to_string(valid.size() + 1);
            piece.name = translator.format("svg.piece_name", {{"number", number}});
        }
        pattern::Project alone;
        alone.pieces.push_back(piece);
        if (pattern::validate(alone)) {
            result.warnings.push_back({"svg.warning.invalid_piece", {{"element", piece.name}}});
            continue;
        }
        valid.push_back(std::move(piece));
    }
    result.pieces = std::move(valid);
    if (result.pieces.empty()) {
        error = Message{"svg.error.no_pieces", {}};
        return std::nullopt;
    }
    return result;
}

namespace {

// Puts every point of the pieces' geometry through `map`.
template <typename Map>
void map_points(std::vector<pattern::Piece>& pieces, const Map& map) {
    const auto nodes = [&map](std::vector<Node>& list) {
        for (Node& n : list) {
            n.position = map(n.position);
            if (n.segment == SegmentKind::cubic) {
                n.handle_out = map(n.handle_out);
                n.handle_in = map(n.handle_in);
            }
        }
    };
    for (pattern::Piece& piece : pieces) {
        nodes(piece.outline);
        for (pattern::Hole& h : piece.holes) {
            nodes(h.nodes);
        }
        for (pattern::Path& p : piece.internals) {
            nodes(p.nodes);
        }
        for (pattern::InternalPoint& p : piece.points) {
            p.position = map(p.position);
        }
        if (std::optional<pattern::Grainline>& grain = piece.grainline; grain.has_value()) {
            grain->start = map(grain->start);
            grain->end = map(grain->end);
        }
    }
}

} // namespace

void rescale(std::vector<pattern::Piece>& pieces, double factor) {
    map_points(pieces, [factor](Vec2 p) { return factor * p; });
}

void translate(std::vector<pattern::Piece>& pieces, Vec2 offset) {
    map_points(pieces, [offset](Vec2 p) { return p + offset; });
}

std::optional<double> scale_factor(Vec2 a, Vec2 b, double real_distance_mm) {
    const double measured = distance(a, b);
    if (!(measured > 0.0) || !std::isfinite(measured) || !(real_distance_mm > 0.0) ||
        !std::isfinite(real_distance_mm)) {
        return std::nullopt;
    }
    const double factor = real_distance_mm / measured;
    if (!std::isfinite(factor) || !(factor > 0.0)) {
        return std::nullopt;
    }
    return factor;
}

} // namespace fuail::io
