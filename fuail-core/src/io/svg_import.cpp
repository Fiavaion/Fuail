// SVG import (FR-IMP-01). Shapes are converted to cubic and straight segments in millimetres
// with y up, then sorted into piece outlines, holes and internal lines by containment.
#include <fuail/core/geometry.hpp>
#include <fuail/core/svg.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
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

constexpr double merge_distance = 1e-6;    // mm: closer nodes are one node
constexpr double arc_tolerance = 0.005;    // mm: half the 0.01 mm budget for arcs
constexpr double coordinate_limit = 1e6;   // mm: anything farther out is rejected
constexpr double contain_tolerance = 0.01; // mm: a point this close to a loop counts as inside
constexpr double flatten_tolerance = 0.01; // mm
constexpr double mm_per_px = 25.4 / 96.0;  // CSS: 96 px per inch
constexpr int max_depth = 256;             // element nesting
constexpr int max_arc_segments = 4096;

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
        const auto result = std::from_chars(begin, end, value);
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

std::optional<Length> parse_length(std::string_view text) {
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
    static constexpr Unit units[] = {{"", mm_per_px, false},  {"px", mm_per_px, false},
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

// A length inside the drawing, in user units (a unit suffix converts through CSS px).
std::optional<double> user_length(const pugi::xml_node& element, const char* name,
                                  double fallback) {
    const pugi::xml_attribute attr = element.attribute(name);
    if (!attr) {
        return fallback;
    }
    const std::optional<Length> length = parse_length(attr.value());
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

// Builds subpaths from drawing commands in user units, storing them transformed by `m`.
class Builder {
public:
    explicit Builder(const Affine& m) : m_(m) {}

    void move_to(Vec2 p) {
        begin(p);
        pending_ = false;
    }
    void line_to(Vec2 p) {
        continue_after_close();
        subs_.back().segs.push_back({false, m_.apply(cur_), {}, {}, m_.apply(p)});
        cur_ = p;
    }
    void cubic_to(Vec2 c1, Vec2 c2, Vec2 p) {
        continue_after_close();
        subs_.back().segs.push_back(
            {true, m_.apply(cur_), m_.apply(c1), m_.apply(c2), m_.apply(p)});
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
        const double cp = std::cos(phi);
        const double sp = std::sin(phi);
        // The arc's own linear map: rotation times radii; with m_, its stretch bounds the error.
        const Affine local{cp * rx, sp * rx, -sp * ry, cp * ry, centre.x, centre.y};
        const double stretch = max_stretch(m_ * local);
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
    std::vector<Subpath> take() { return std::move(subs_); }

private:
    Affine m_;
    std::vector<Subpath> subs_;
    Vec2 cur_;
    Vec2 start_;
    bool pending_ = true;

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
    std::string name;    // label or id, possibly empty
    std::string element; // for warnings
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

bool hidden(const pugi::xml_node& node) {
    if (trim(node.attribute("display").value()) == "none") {
        return true;
    }
    std::string_view style = node.attribute("style").value();
    while (!style.empty()) {
        const std::size_t semicolon = style.find(';');
        const std::string_view item = style.substr(0, semicolon);
        const std::size_t colon = item.find(':');
        if (colon != std::string_view::npos && trim(item.substr(0, colon)) == "display" &&
            trim(item.substr(colon + 1)) == "none") {
            return true;
        }
        if (semicolon == std::string_view::npos) {
            break;
        }
        style.remove_prefix(semicolon + 1);
    }
    return false;
}

std::string label_of(const pugi::xml_node& node) {
    const char* label = node.attribute("inkscape:label").value();
    return *label != '\0' ? std::string(label) : std::string(node.attribute("id").value());
}

bool is_layer(const pugi::xml_node& node) {
    return std::string_view(node.attribute("inkscape:groupmode").value()) == "layer";
}

class Reader {
public:
    std::vector<Shape> shapes;
    std::vector<Message> warnings;

    void warn(const char* key, const pugi::xml_node& node) {
        std::string element = node.attribute("id").value();
        if (element.empty()) {
            element = node.name();
        }
        warnings.push_back(Message{key, {{"element", element}}});
    }

    // `group_name` is the label of the nearest enclosing group that is not a layer.
    void visit(const pugi::xml_node& node, const Affine& parent, const std::string& group_name,
               int depth) {
        for (const pugi::xml_node& child : node.children()) {
            if (child.type() != pugi::node_element) {
                continue;
            }
            const std::string_view name = local_name(child);
            if (name.empty() || hidden(child)) {
                continue;
            }
            if (name == "use") {
                warn("svg.warning.use_ignored", child);
                continue;
            }
            const bool group = name == "g" || name == "a";
            if (!group && !shape_element(name)) {
                continue; // defs, symbol, clipPath, mask, text, metadata and the like
            }
            Affine m = parent;
            if (const pugi::xml_attribute t = child.attribute("transform")) {
                const std::optional<Affine> local = parse_transform(t.value());
                if (!local) {
                    warn("svg.warning.bad_transform", child);
                    continue;
                }
                m = parent * *local;
            }
            if (group) {
                if (depth >= max_depth) {
                    warn("svg.warning.too_deep", child);
                    continue;
                }
                std::string inner = group_name;
                if (!is_layer(child)) {
                    if (std::string own = label_of(child); !own.empty()) {
                        inner = std::move(own);
                    }
                }
                visit(child, m, inner, depth + 1);
                continue;
            }
            std::string own = label_of(child);
            shape(child, name, m, own.empty() ? group_name : own);
        }
    }

private:
    static bool shape_element(std::string_view name) {
        return name == "path" || name == "rect" || name == "circle" || name == "ellipse" ||
               name == "line" || name == "polyline" || name == "polygon";
    }

    void shape(const pugi::xml_node& node, std::string_view name, const Affine& m,
               const std::string& label) {
        Builder b(m);
        bool ok = true;
        if (name == "path") {
            ok = parse_path_data(node.attribute("d").value(), b);
        } else if (name == "rect") {
            ok = rect(node, b);
        } else if (name == "circle" || name == "ellipse") {
            const std::optional<double> cx = user_length(node, "cx", 0.0);
            const std::optional<double> cy = user_length(node, "cy", 0.0);
            std::optional<double> rx;
            std::optional<double> ry;
            if (name == "circle") {
                rx = user_length(node, "r", 0.0);
                ry = rx;
            } else {
                rx = user_length(node, "rx", 0.0);
                ry = user_length(node, "ry", 0.0);
            }
            ok = cx && cy && rx && ry && *rx >= 0.0 && *ry >= 0.0;
            if (ok && *rx > 0.0 && *ry > 0.0) {
                b.move_to({*cx + *rx, *cy});
                b.arc({*cx, *cy}, *rx, *ry, 0.0, 0.0, 2.0 * std::numbers::pi, Vec2{*cx + *rx, *cy});
                b.close();
            }
        } else if (name == "line") {
            const std::optional<double> x1 = user_length(node, "x1", 0.0);
            const std::optional<double> y1 = user_length(node, "y1", 0.0);
            const std::optional<double> x2 = user_length(node, "x2", 0.0);
            const std::optional<double> y2 = user_length(node, "y2", 0.0);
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
        if (!ok) {
            warn("svg.warning.bad_shape", node);
        }
        for (Subpath& sub : b.take()) {
            if (sub.segs.empty()) {
                continue;
            }
            shapes.push_back(
                {std::move(sub.segs), sub.closed, label, node.attribute("id").value()});
            if (shapes.back().element.empty()) {
                shapes.back().element = node.name();
            }
        }
    }

    // A rectangle with optional rounded corners (SVG 1.1 §9.2).
    static bool rect(const pugi::xml_node& node, Builder& b) {
        const std::optional<double> x = user_length(node, "x", 0.0);
        const std::optional<double> y = user_length(node, "y", 0.0);
        const std::optional<double> w = user_length(node, "width", 0.0);
        const std::optional<double> h = user_length(node, "height", 0.0);
        std::optional<double> rx = user_length(node, "rx", -1.0);
        std::optional<double> ry = user_length(node, "ry", -1.0);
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
            ry = *rx;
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

bool in_range(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::abs(p.x) <= coordinate_limit &&
           std::abs(p.y) <= coordinate_limit;
}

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

double distance_to_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    const double t = len2 > 0.0 ? std::clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
    return distance(p, a + t * ab);
}

// Inside the polygon, or within contain_tolerance of its boundary.
bool inside(Vec2 p, const std::vector<Vec2>& poly) {
    bool in = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const Vec2 a = poly[i];
        const Vec2 b = poly[j];
        if (distance_to_segment(p, a, b) <= contain_tolerance) {
            return true;
        }
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) {
            in = !in;
        }
    }
    return in;
}

bool all_inside(const std::vector<Vec2>& points, const std::vector<Vec2>& poly) {
    return std::all_of(points.begin(), points.end(), [&poly](Vec2 p) { return inside(p, poly); });
}

struct Loop {
    std::vector<Node> nodes;
    std::vector<Vec2> polygon;
    double area = 0.0; // absolute
    const Shape* shape = nullptr;
    int parent = -1;
    bool piece = false;
};

void assign_ids(std::vector<Node>& nodes, UuidSource& ids) {
    for (Node& n : nodes) {
        n.id = ids.next();
    }
}

} // namespace

std::optional<SvgImport> import_svg(std::string_view text, UuidSource& ids, Message& error,
                                    i18n::Language names) {
    pugi::xml_document doc;
    const pugi::xml_parse_result parsed =
        doc.load_buffer(text.data(), text.size(), pugi::parse_default, pugi::encoding_utf8);
    if (!parsed) {
        error = Message{"svg.error.not_xml", {{"offset", std::to_string(parsed.offset)}}};
        return std::nullopt;
    }
    const pugi::xml_node root = doc.document_element();
    if (local_name(root) != "svg") {
        error = Message{"svg.error.not_svg", {}};
        return std::nullopt;
    }

    // Scale: the root's width and height against its viewBox. The viewBox origin maps to the
    // model origin unmoved, so a translation never changes a pattern's position on re-import.
    SvgImport result;
    const auto dimension = [&root](const char* name) -> std::optional<Length> {
        const pugi::xml_attribute attr = root.attribute(name);
        return attr ? parse_length(attr.value()) : std::nullopt;
    };
    const std::optional<Length> width = dimension("width");
    const std::optional<Length> height = dimension("height");
    if ((width && !(width->mm > 0.0)) || (height && !(height->mm > 0.0))) {
        error = Message{"svg.error.bad_size", {}};
        return std::nullopt;
    }
    double scale = mm_per_px;
    if (const pugi::xml_attribute vb = root.attribute("viewBox")) {
        const std::optional<std::vector<double>> box = number_list(vb.value());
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

    Reader reader;
    reader.visit(root, Affine{scale, 0.0, 0.0, -scale, 0.0, 0.0}, std::string(), 0);
    result.warnings = std::move(reader.warnings);

    // Closed loops and open paths, each checked for range and degeneracy.
    std::vector<Loop> loops;
    std::vector<std::pair<const Shape*, std::vector<Node>>> opens;
    for (Shape& s : reader.shapes) {
        const bool ok = std::all_of(s.segs.begin(), s.segs.end(), [](const Seg& g) {
            return in_range(g.p0) && in_range(g.p3) &&
                   (!g.cubic || (in_range(g.p1) && in_range(g.p2)));
        });
        if (!ok) {
            result.warnings.push_back({"svg.warning.out_of_range", {{"element", s.element}}});
            continue;
        }
        bool closed = s.closed;
        std::vector<Node> nodes = to_nodes(std::move(s.segs), closed);
        if (closed) {
            const double area = nodes.size() >= 2 ? std::abs(pattern::signed_area(nodes)) : 0.0;
            if (!(area >= 1e-6)) {
                result.warnings.push_back({"svg.warning.degenerate", {{"element", s.element}}});
                continue;
            }
            Loop loop;
            loop.polygon = pattern::flatten_loop(nodes, flatten_tolerance);
            loop.nodes = std::move(nodes);
            loop.area = area;
            loop.shape = &s;
            loops.push_back(std::move(loop));
        } else if (nodes.size() >= 2) {
            opens.emplace_back(&s, std::move(nodes));
        } else {
            result.warnings.push_back({"svg.warning.degenerate", {{"element", s.element}}});
        }
    }

    // Containment: each loop's parent is the smallest larger loop that holds all of it. Loops
    // with no parent, or inside a hole, are pieces; loops directly inside a piece are holes.
    std::vector<std::size_t> by_area(loops.size());
    for (std::size_t i = 0; i < by_area.size(); ++i) {
        by_area[i] = i;
    }
    std::stable_sort(by_area.begin(), by_area.end(), [&loops](std::size_t a, std::size_t b) {
        return loops[a].area > loops[b].area;
    });
    for (std::size_t k = 0; k < by_area.size(); ++k) {
        Loop& loop = loops[by_area[k]];
        for (std::size_t j = k; j-- > 0;) {
            const Loop& outer = loops[by_area[j]];
            if (loop.area < outer.area - 1e-6 && all_inside(loop.polygon, outer.polygon)) {
                loop.parent = static_cast<int>(by_area[j]);
                break;
            }
        }
        loop.piece = loop.parent < 0 || !loops[static_cast<std::size_t>(loop.parent)].piece;
    }

    // Pieces in document order; holes and internal lines follow in document order too.
    std::vector<int> piece_of(loops.size(), -1);
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (!loops[i].piece) {
            continue;
        }
        pattern::Piece piece;
        piece.id = ids.next();
        piece.name = loops[i].shape->name;
        piece.outline = loops[i].nodes;
        if (pattern::signed_area(piece.outline) < 0.0) {
            pattern::reverse_loop(piece.outline);
        }
        assign_ids(piece.outline, ids);
        piece_of[i] = static_cast<int>(result.pieces.size());
        result.pieces.push_back(std::move(piece));
    }
    for (std::size_t i = 0; i < loops.size(); ++i) {
        if (loops[i].piece) {
            continue;
        }
        pattern::Hole hole;
        hole.id = ids.next();
        hole.nodes = loops[i].nodes;
        if (pattern::signed_area(hole.nodes) > 0.0) {
            pattern::reverse_loop(hole.nodes);
        }
        assign_ids(hole.nodes, ids);
        const int owner = piece_of[static_cast<std::size_t>(loops[i].parent)];
        result.pieces[static_cast<std::size_t>(owner)].holes.push_back(std::move(hole));
    }
    for (auto& [shape, nodes] : opens) {
        const std::vector<Vec2> points = pattern::flatten_path(nodes, flatten_tolerance);
        int owner = -1;
        double owner_area = 0.0;
        for (std::size_t i = 0; i < loops.size(); ++i) {
            if (loops[i].piece && (owner < 0 || loops[i].area < owner_area) &&
                all_inside(points, loops[i].polygon)) {
                owner = piece_of[i];
                owner_area = loops[i].area;
            }
        }
        if (owner < 0) {
            result.warnings.push_back({"svg.warning.outside_piece", {{"element", shape->element}}});
            continue;
        }
        pattern::Path path;
        path.id = ids.next();
        path.nodes = std::move(nodes);
        assign_ids(path.nodes, ids);
        result.pieces[static_cast<std::size_t>(owner)].internals.push_back(std::move(path));
    }

    // Names, then the guarantee that every piece is valid on its own.
    i18n::Translator translator;
    translator.set_language(names);
    std::vector<pattern::Piece> valid;
    for (pattern::Piece& piece : result.pieces) {
        if (piece.name.empty()) {
            const std::string number = std::to_string(valid.size() + 1);
            piece.name = translator.format("svg.piece_name", {{"number", number}});
        }
        if (pattern::validate(pattern::Project{{piece}, {}})) {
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

void rescale(std::vector<pattern::Piece>& pieces, double factor) {
    const auto nodes = [factor](std::vector<Node>& list) {
        for (Node& n : list) {
            n.position = factor * n.position;
            if (n.segment == SegmentKind::cubic) {
                n.handle_out = factor * n.handle_out;
                n.handle_in = factor * n.handle_in;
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
            p.position = factor * p.position;
        }
        if (piece.grainline) {
            piece.grainline->start = factor * piece.grainline->start;
            piece.grainline->end = factor * piece.grainline->end;
        }
    }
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
