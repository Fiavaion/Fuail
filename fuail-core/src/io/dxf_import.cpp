// DXF-AAMA / ASTM D6673 import (FR-IMP-02). Layer conventions and sources:
// docs/formats/dxf-aama.md. The reader is tolerant: what it cannot use becomes a warning, and
// only a file that is not ASCII DXF at all, or that holds no usable piece, is an error.
#include <fuail/core/dxf.hpp>
#include <fuail/core/geometry.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <set>
#include <span>
#include <string>
#include <utility>

namespace fuail::pattern {

namespace {

constexpr double arc_tolerance_mm = 0.005;  // arcs as cubics, well inside 0.01 mm
constexpr double match_tolerance_mm = 0.01; // points closer than this coincide
constexpr double fold_tolerance_mm = 0.05;  // a mirror line on an outline edge
constexpr double max_seam_allowance = 100.0;
constexpr int max_arc_pieces = 64;

// ---------------------------------------------------------------------------------------------
// Group code / value pairs

struct Pair {
    int code = 0;
    std::string_view value;
    std::size_t line = 0; // of the group code, from 1
};

std::string_view trim(std::string_view s) {
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    while (!s.empty() && space(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && space(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

Message at_line(const char* key, std::size_t line) {
    return Message{key, {{"line", std::to_string(line)}}};
}

// Splits the text into pairs, dropping 999 comments.
bool tokenize(std::string_view text, std::vector<Pair>& out, Message& error) {
    std::size_t pos = 0;
    std::size_t line = 0;
    const auto next_line = [&](std::string_view& result) {
        if (pos >= text.size()) {
            return false;
        }
        std::size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        result = text.substr(pos, end - pos);
        pos = end + 1;
        ++line;
        return true;
    };
    std::string_view code_text;
    while (next_line(code_text)) {
        code_text = trim(code_text);
        if (code_text.empty() && pos >= text.size()) {
            break; // a final blank line
        }
        int code = 0;
        const char* end = code_text.data() + code_text.size();
        const auto [stop, ec] = std::from_chars(code_text.data(), end, code);
        if (ec != std::errc{} || stop != end) {
            error = at_line("dxf.error.syntax", line);
            return false;
        }
        const std::size_t code_line = line;
        std::string_view value;
        if (!next_line(value)) {
            error = at_line("dxf.error.syntax", code_line);
            return false;
        }
        if (code != 999) {
            out.push_back({code, trim(value), code_line});
        }
    }
    return true;
}

// ---------------------------------------------------------------------------------------------
// File structure: header variables, blocks and entities

struct Entity {
    std::string_view type;
    std::span<const Pair> pairs;
    std::vector<std::span<const Pair>> vertices; // POLYLINE only
};

struct Block {
    std::string name;
    std::span<const Pair> header;
    std::vector<Entity> entities;
};

struct File {
    std::optional<std::span<const Pair>> insunits;
    std::optional<std::span<const Pair>> measurement;
    std::vector<Block> blocks;
    std::vector<Entity> entities;
};

class Parser {
public:
    explicit Parser(const std::vector<Pair>& pairs) : t_(pairs) {}

    File parse() {
        File file;
        while (i_ < t_.size() && !at("EOF")) {
            if (!at("SECTION")) {
                ++i_; // stray pair between sections
                continue;
            }
            ++i_;
            std::string_view name;
            if (i_ < t_.size() && t_[i_].code == 2) {
                name = t_[i_].value;
                ++i_;
            }
            if (name == "HEADER") {
                header(file);
            } else if (name == "BLOCKS") {
                blocks(file);
            } else if (name == "ENTITIES") {
                body();
                while (i_ < t_.size() && !at("ENDSEC") && !at("EOF")) {
                    file.entities.push_back(entity());
                }
            } else {
                while (i_ < t_.size() && !at("ENDSEC") && !at("EOF")) {
                    ++i_;
                }
            }
            if (at("ENDSEC")) {
                ++i_;
            }
        }
        return file;
    }

private:
    const std::vector<Pair>& t_;
    std::size_t i_ = 0;

    bool at(std::string_view value) const {
        return i_ < t_.size() && t_[i_].code == 0 && t_[i_].value == value;
    }

    // The pairs up to the next code 0.
    std::span<const Pair> body() {
        const std::size_t start = i_;
        while (i_ < t_.size() && t_[i_].code != 0) {
            ++i_;
        }
        return {t_.data() + start, i_ - start};
    }

    Entity entity() { // t_[i_] has code 0
        Entity e;
        e.type = t_[i_].value;
        ++i_;
        e.pairs = body();
        if (e.type == "POLYLINE") {
            while (at("VERTEX")) {
                ++i_;
                e.vertices.push_back(body());
            }
            if (at("SEQEND")) {
                ++i_;
                body();
            }
        }
        return e;
    }

    void header(File& file) {
        while (i_ < t_.size() && t_[i_].code != 0) {
            if (t_[i_].code != 9) {
                ++i_;
                continue;
            }
            const std::string_view name = t_[i_].value;
            ++i_;
            const std::size_t start = i_;
            while (i_ < t_.size() && t_[i_].code != 9 && t_[i_].code != 0) {
                ++i_;
            }
            const std::span<const Pair> values{t_.data() + start, i_ - start};
            if (name == "$INSUNITS") {
                file.insunits = values;
            } else if (name == "$MEASUREMENT") {
                file.measurement = values;
            }
        }
    }

    void blocks(File& file) {
        body();
        while (i_ < t_.size() && !at("ENDSEC") && !at("EOF")) {
            if (!at("BLOCK")) {
                entity(); // stray entity outside a block
                continue;
            }
            ++i_;
            Block block;
            block.header = body();
            for (const Pair& p : block.header) {
                if (p.code == 2) {
                    block.name = std::string(p.value);
                    break;
                }
            }
            while (i_ < t_.size() && !at("ENDBLK") && !at("ENDSEC") && !at("EOF")) {
                block.entities.push_back(entity());
            }
            if (at("ENDBLK")) {
                ++i_;
                body();
            }
            file.blocks.push_back(std::move(block));
        }
    }
};

// ---------------------------------------------------------------------------------------------
// Geometry in the file's own units

struct Shape {
    std::string layer;
    std::vector<Vec2> pts;
    std::vector<double> bulge; // per vertex: the arc of the segment that starts there
    bool closed = false;
};

struct Mark {
    std::string layer;
    Vec2 p;
};

struct Label {
    std::string text;
    Vec2 p;
};

struct InsertRef {
    std::string block;
    Vec2 at;
    double sx = 1.0;
    double sy = 1.0;
    double rotation_degrees = 0.0;
};

struct Geometry {
    std::vector<Shape> shapes;
    std::vector<Mark> marks;
    std::vector<Label> labels;
    std::vector<InsertRef> inserts;
};

class Context {
public:
    std::optional<Message> error;
    std::vector<Message> warnings;

    double real(const Pair& p) {
        std::string_view s = p.value;
        if (!s.empty() && s.front() == '+') {
            s.remove_prefix(1);
        }
        double v = 0.0;
        const auto [stop, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (ec != std::errc{} || stop != s.data() + s.size() || !std::isfinite(v)) {
            fail(p);
            return 0.0;
        }
        return v;
    }

    long long integer(const Pair& p) {
        std::string_view s = p.value;
        if (!s.empty() && s.front() == '+') {
            s.remove_prefix(1);
        }
        long long v = 0;
        const auto [stop, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (ec != std::errc{} || stop != s.data() + s.size()) {
            fail(p);
            return 0;
        }
        return v;
    }

    // The first value with this code, or the fallback.
    double real(std::span<const Pair> pairs, int code, double fallback) {
        for (const Pair& p : pairs) {
            if (p.code == code) {
                return real(p);
            }
        }
        return fallback;
    }
    long long integer(std::span<const Pair> pairs, int code, long long fallback) {
        for (const Pair& p : pairs) {
            if (p.code == code) {
                return integer(p);
            }
        }
        return fallback;
    }

    void warn_once(const char* key, const char* name, std::string value) {
        if (warned_.insert(std::string(key) + '\n' + value).second) {
            warnings.push_back(Message{key, {{name, std::move(value)}}});
        }
    }
    void warn(const char* key, const char* name, std::string value) {
        warnings.push_back(Message{key, {{name, std::move(value)}}});
    }

private:
    std::set<std::string> warned_;

    void fail(const Pair& p) {
        if (!error) {
            error = at_line("dxf.error.bad_number", p.line);
        }
    }
};

std::string text_of(std::span<const Pair> pairs, int code) {
    for (const Pair& p : pairs) {
        if (p.code == code) {
            return std::string(p.value);
        }
    }
    return {};
}

Vec2 point_of(Context& ctx, std::span<const Pair> pairs, int x_code) {
    return {ctx.real(pairs, x_code, 0.0), ctx.real(pairs, x_code + 10, 0.0)};
}

void add_vertex(Context& ctx, Shape& shape, std::span<const Pair> pairs) {
    shape.pts.push_back(point_of(ctx, pairs, 10));
    shape.bulge.push_back(ctx.real(pairs, 42, 0.0));
}

void collect(Context& ctx, const Entity& e, Geometry& g) {
    const std::string layer = text_of(e.pairs, 8);
    if (e.type == "LINE") {
        Shape s{layer, {point_of(ctx, e.pairs, 10), point_of(ctx, e.pairs, 11)}, {0.0, 0.0}};
        g.shapes.push_back(std::move(s));
    } else if (e.type == "POINT") {
        g.marks.push_back({layer, point_of(ctx, e.pairs, 10)});
    } else if (e.type == "CIRCLE" || e.type == "ARC") {
        const Vec2 c = point_of(ctx, e.pairs, 10);
        const double r = ctx.real(e.pairs, 40, 0.0);
        if (e.type == "CIRCLE" && layer == "13") {
            g.marks.push_back({layer, c}); // a drill hole drawn as a circle
            return;
        }
        if (!(r > 0.0)) {
            return;
        }
        const auto on = [&](double degrees) {
            const double a = degrees * std::numbers::pi / 180.0;
            return Vec2{c.x + r * std::cos(a), c.y + r * std::sin(a)};
        };
        if (e.type == "CIRCLE") {
            g.shapes.push_back({layer, {on(0.0), on(180.0)}, {1.0, 1.0}, true});
            return;
        }
        const double start = ctx.real(e.pairs, 50, 0.0);
        double sweep = std::fmod(ctx.real(e.pairs, 51, 0.0) - start, 360.0);
        if (sweep <= 0.0) {
            sweep += 360.0;
        }
        const double b = std::tan(sweep * std::numbers::pi / 180.0 / 8.0);
        g.shapes.push_back(
            {layer, {on(start), on(start + 0.5 * sweep), on(start + sweep)}, {b, b, 0.0}});
    } else if (e.type == "LWPOLYLINE") {
        Shape s{layer, {}, {}, (ctx.integer(e.pairs, 70, 0) & 1) != 0};
        for (const Pair& p : e.pairs) {
            if (p.code == 10) {
                s.pts.push_back({ctx.real(p), 0.0});
                s.bulge.push_back(0.0);
            } else if (p.code == 20 && !s.pts.empty()) {
                s.pts.back().y = ctx.real(p);
            } else if (p.code == 42 && !s.bulge.empty()) {
                s.bulge.back() = ctx.real(p);
            }
        }
        g.shapes.push_back(std::move(s));
    } else if (e.type == "POLYLINE") {
        Shape s{layer, {}, {}, (ctx.integer(e.pairs, 70, 0) & 1) != 0};
        for (const std::span<const Pair> v : e.vertices) {
            if ((ctx.integer(v, 70, 0) & (16 | 64 | 128)) == 0) { // not a spline frame or mesh
                add_vertex(ctx, s, v);
            }
        }
        g.shapes.push_back(std::move(s));
    } else if (e.type == "TEXT") {
        g.labels.push_back({text_of(e.pairs, 1), point_of(ctx, e.pairs, 10)});
    } else if (e.type == "MTEXT") {
        std::string text;
        for (const Pair& p : e.pairs) {
            if (p.code == 3) {
                text += p.value;
            }
        }
        g.labels.push_back({text + text_of(e.pairs, 1), point_of(ctx, e.pairs, 10)});
    } else if (e.type == "INSERT") {
        g.inserts.push_back({text_of(e.pairs, 2), point_of(ctx, e.pairs, 10),
                             ctx.real(e.pairs, 41, 1.0), ctx.real(e.pairs, 42, 1.0),
                             ctx.real(e.pairs, 50, 0.0)});
    } else if (e.type != "ATTDEF" && e.type != "ATTRIB" && e.type != "VIEWPORT") {
        ctx.warn_once("dxf.warning.unsupported_entity", "entity", std::string(e.type));
    }
}

// ---------------------------------------------------------------------------------------------
// Units

std::string upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return out;
}

// The text after `prefix` (matched without regard to case), trimmed; nullopt if absent.
std::optional<std::string_view> after_prefix(std::string_view text, std::string_view prefix) {
    text = trim(text);
    if (text.size() < prefix.size() || upper(text.substr(0, prefix.size())) != upper(prefix)) {
        return std::nullopt;
    }
    return trim(text.substr(prefix.size()));
}

void read_units(Context& ctx, const File& file, const std::vector<const Geometry*>& all,
                DxfImport& result) {
    for (const Geometry* g : all) {
        for (const Label& label : g->labels) {
            const auto value = after_prefix(label.text, "Units:");
            if (!value) {
                continue;
            }
            const std::string u = upper(*value);
            if (u == "METRIC" || u == "MM" || u == "MILLIMETERS" || u == "MILLIMETRES") {
                result.mm_per_unit = 1.0;
            } else if (u == "CM" || u == "CENTIMETERS" || u == "CENTIMETRES") {
                result.mm_per_unit = 10.0;
            } else if (u == "ENGLISH" || u == "IN" || u == "INCH" || u == "INCHES") {
                result.mm_per_unit = 25.4;
            } else {
                ctx.warn_once("dxf.warning.units_unknown", "units", std::string(*value));
                continue;
            }
            result.units_from_file = true;
            return;
        }
    }
    if (file.insunits) {
        const long long code = ctx.integer(*file.insunits, 70, 0);
        static constexpr std::pair<long long, double> table[] = {
            {1, 25.4}, {2, 304.8}, {4, 1.0}, {5, 10.0}, {6, 1000.0}};
        for (const auto& [value, mm] : table) {
            if (code == value) {
                result.mm_per_unit = mm;
                result.units_from_file = true;
                return;
            }
        }
        if (code != 0) { // 0 means "unitless"
            ctx.warn_once("dxf.warning.units_unknown", "units", std::to_string(code));
        }
    }
    if (file.measurement) {
        const long long code = ctx.integer(*file.measurement, 70, -1);
        if (code == 0 || code == 1) {
            result.mm_per_unit = code == 0 ? 25.4 : 1.0;
            result.units_from_file = true;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Plane geometry helpers

double norm(Vec2 v) {
    return std::hypot(v.x, v.y);
}

Vec2 unit(Vec2 v) {
    const double n = norm(v);
    return n > 0.0 ? (1.0 / n) * v : Vec2{};
}

double distance_to_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double len2 = dot(ab, ab);
    const double t = len2 > 0.0 ? std::clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
    return norm(p - (a + t * ab));
}

double distance_to_polygon(Vec2 p, const std::vector<Vec2>& poly) {
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < poly.size(); ++i) {
        best = std::min(best, distance_to_segment(p, poly[i], poly[(i + 1) % poly.size()]));
    }
    return best;
}

bool inside(Vec2 p, const std::vector<Vec2>& poly) {
    bool in = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        if ((poly[i].y > p.y) != (poly[j].y > p.y) &&
            p.x <
                (poly[j].x - poly[i].x) * (p.y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x) {
            in = !in;
        }
    }
    return in;
}

double polygon_area(const std::vector<Vec2>& poly) {
    double a = 0.0;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        a += cross(poly[i], poly[(i + 1) % poly.size()]);
    }
    return 0.5 * a;
}

struct Affine {
    double xx = 1.0, xy = 0.0, yx = 0.0, yy = 1.0, tx = 0.0, ty = 0.0;

    Vec2 operator()(Vec2 p) const { return {xx * p.x + xy * p.y + tx, yx * p.x + yy * p.y + ty}; }
};

// ---------------------------------------------------------------------------------------------
// Shapes to pattern nodes

bool near(Vec2 a, Vec2 b, double tolerance) {
    return norm(a - b) <= tolerance;
}

void reverse_shape(Shape& s) {
    const std::size_t n = s.pts.size();
    std::reverse(s.pts.begin(), s.pts.end());
    std::vector<double> bulge(n, 0.0);
    for (std::size_t i = 0; i + 1 < n; ++i) {
        bulge[i] = -s.bulge[n - 2 - i];
    }
    s.bulge = std::move(bulge);
}

// Closes open shapes whose ends meet, and joins open shapes end to end (boundaries drawn as
// separate lines).
std::vector<Shape> chain(std::vector<Shape> shapes, double tolerance) {
    const auto close_if_ends_meet = [tolerance](Shape& s) {
        if (!s.closed && s.pts.size() >= 3 && near(s.pts.front(), s.pts.back(), tolerance)) {
            s.pts.pop_back();
            s.bulge.pop_back();
            s.closed = true;
        }
    };
    for (Shape& s : shapes) {
        close_if_ends_meet(s);
    }
    bool joined = true;
    while (joined) {
        joined = false;
        for (std::size_t a = 0; a < shapes.size() && !joined; ++a) {
            for (std::size_t b = 0; b < shapes.size() && !joined; ++b) {
                Shape& sa = shapes[a];
                Shape& sb = shapes[b];
                if (a == b || sa.closed || sb.closed || sa.pts.empty() || sb.pts.empty()) {
                    continue;
                }
                if (near(sa.pts.back(), sb.pts.back(), tolerance)) {
                    reverse_shape(sb);
                }
                if (!near(sa.pts.back(), sb.pts.front(), tolerance)) {
                    continue;
                }
                sa.bulge.back() = sb.bulge.front();
                sa.pts.insert(sa.pts.end(), sb.pts.begin() + 1, sb.pts.end());
                sa.bulge.insert(sa.bulge.end(), sb.bulge.begin() + 1, sb.bulge.end());
                shapes.erase(shapes.begin() + static_cast<std::ptrdiff_t>(b));
                close_if_ends_meet(shapes[a < b ? a : a - 1]);
                joined = true;
            }
        }
    }
    return shapes;
}

struct Loop {
    std::vector<Node> nodes; // ids not yet assigned
    bool closed = false;
};

// One arc segment as cubics, each within `tolerance` of the circle.
void append_arc(std::vector<Node>& out, std::vector<bool>& smooth, Vec2 p0, Vec2 p1, double bulge,
                double tolerance) {
    const double theta = 4.0 * std::atan(bulge); // signed sweep, anticlockwise positive
    const Vec2 chord = p1 - p0;
    const double c = norm(chord);
    const Vec2 left{-chord.y / c, chord.x / c};
    const Vec2 centre = 0.5 * (p0 + p1) + (0.5 * c * (1.0 - bulge * bulge) / (2.0 * bulge)) * left;
    const double r = norm(p0 - centre);
    // The standard quarter-circle cubic deviates by at most 2.8e-4 r; the error scales as the
    // sixth power of the sweep.
    double pieces = std::ceil(std::abs(theta) / (std::numbers::pi / 2.0));
    const double ratio = tolerance / (2.8e-4 * r);
    if (ratio < 1.0) {
        pieces = std::ceil(std::abs(theta) / (std::numbers::pi / 2.0 * std::pow(ratio, 1.0 / 6.0)));
    }
    const int n = std::isfinite(pieces)
                      ? std::clamp(static_cast<int>(std::min(pieces, 1e6)), 1, max_arc_pieces)
                      : 1;
    const double phi = theta / n;
    const double k = 4.0 / 3.0 * std::tan(phi / 4.0) * r;
    const double a0 = std::atan2(p0.y - centre.y, p0.x - centre.x);
    const auto on = [&](double a) { return centre + r * Vec2{std::cos(a), std::sin(a)}; };
    const auto tangent = [](double a) { return Vec2{-std::sin(a), std::cos(a)}; };
    for (int m = 0; m < n; ++m) {
        const double a = a0 + m * phi;
        Node node;
        node.position = m == 0 ? p0 : on(a);
        const Vec2 end = m == n - 1 ? p1 : on(a + phi);
        node.segment = SegmentKind::cubic;
        node.handle_out = node.position + k * tangent(a);
        node.handle_in = end - k * tangent(a + phi);
        out.push_back(node);
        smooth.push_back(false);
    }
}

// The tangent of a curve through smooth node k (chord-length weighted Catmull-Rom).
Vec2 smooth_tangent(const std::vector<Node>& nodes, std::size_t prev, std::size_t k,
                    std::size_t next) {
    const Vec2 t = unit(nodes[k].position - nodes[prev].position) +
                   unit(nodes[next].position - nodes[k].position);
    return norm(t) > 0.0 ? unit(t) : unit(nodes[next].position - nodes[k].position);
}

Loop to_loop(Shape s, const std::vector<Vec2>& turns, const std::vector<Vec2>& curves,
             double tolerance, double arc_tolerance, const Affine& transform) {
    // Drop repeated points.
    for (std::size_t i = 0; i + 1 < s.pts.size();) {
        if (near(s.pts[i], s.pts[i + 1], 0.01 * tolerance)) {
            s.bulge[i] = s.bulge[i + 1];
            s.pts.erase(s.pts.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            s.bulge.erase(s.bulge.begin() + static_cast<std::ptrdiff_t>(i) + 1);
        } else {
            ++i;
        }
    }
    if (s.closed && s.pts.size() > 1 && near(s.pts.front(), s.pts.back(), 0.01 * tolerance)) {
        s.pts.pop_back();
        s.bulge.pop_back();
    }
    const std::size_t n = s.pts.size();
    const std::size_t segments = s.closed ? n : (n == 0 ? 0 : n - 1);
    const auto on_list = [tolerance](Vec2 p, const std::vector<Vec2>& list) {
        return std::any_of(list.begin(), list.end(), [&](Vec2 q) { return near(p, q, tolerance); });
    };

    Loop loop;
    loop.closed = s.closed;
    std::vector<bool> smooth;
    for (std::size_t k = 0; k < n; ++k) {
        const bool has_segment = k < segments;
        const bool interior = s.closed || (k > 0 && k + 1 < n);
        const double before = k > 0 ? s.bulge[k - 1] : (s.closed ? s.bulge[n - 1] : 0.0);
        const double own = has_segment ? s.bulge[k] : 0.0;
        if (has_segment && own != 0.0 && !near(s.pts[k], s.pts[(k + 1) % n], 0.0)) {
            append_arc(loop.nodes, smooth, s.pts[k], s.pts[(k + 1) % n], own, arc_tolerance);
            continue;
        }
        Node node;
        node.position = s.pts[k];
        loop.nodes.push_back(node);
        smooth.push_back(interior && before == 0.0 && own == 0.0 && n >= 3 &&
                         on_list(s.pts[k], curves) && !on_list(s.pts[k], turns));
    }

    // Curves through runs of curve points: every point stays on the outline.
    const std::size_t m = loop.nodes.size();
    std::vector<Vec2> tangents(m);
    for (std::size_t k = 0; k < m; ++k) {
        if (smooth[k]) {
            tangents[k] = smooth_tangent(loop.nodes, (k + m - 1) % m, k, (k + 1) % m);
        }
    }
    const std::size_t node_segments = loop.closed ? m : (m == 0 ? 0 : m - 1);
    for (std::size_t i = 0; i < node_segments; ++i) {
        const std::size_t j = (i + 1) % m;
        Node& a = loop.nodes[i];
        const Vec2 pa = a.position;
        const Vec2 pb = loop.nodes[j].position;
        if (a.segment != SegmentKind::line || !(smooth[i] || smooth[j])) {
            continue;
        }
        const Vec2 chord = unit(pb - pa);
        // A corner end takes the tangent that mirrors the smooth end's about the chord.
        const Vec2 ta = smooth[i] ? tangents[i] : unit(2.0 * chord - tangents[j]);
        const Vec2 tb = smooth[j] ? tangents[j] : unit(2.0 * chord - tangents[i]);
        const double third = norm(pb - pa) / 3.0;
        a.segment = SegmentKind::cubic;
        a.handle_out = pa + third * ta;
        a.handle_in = pb - third * tb;
    }

    for (Node& node : loop.nodes) {
        node.position = transform(node.position);
        if (node.segment == SegmentKind::cubic) {
            node.handle_out = transform(node.handle_out);
            node.handle_in = transform(node.handle_in);
        }
    }
    return loop;
}

// ---------------------------------------------------------------------------------------------
// Pieces

bool is_notch_layer(const std::string& layer) {
    return layer == "4" || layer == "80" || layer == "81" || layer == "82" || layer == "83";
}

bool is_known_layer(const std::string& layer) {
    static const std::set<std::string> known{"1",  "2",  "3",  "4",  "5",  "6",  "7",  "8",
                                             "9",  "10", "11", "12", "13", "14", "15", "19",
                                             "80", "81", "82", "83", "84", "85", "86", "87"};
    return known.contains(layer);
}

struct Nearest {
    std::size_t edge = 0;
    double fraction = 0.0;
    double distance = std::numeric_limits<double>::infinity();
};

Nearest nearest_on_outline(const std::vector<Node>& outline, Vec2 p) {
    Nearest best;
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const Cubic c = loop_segment(outline, i);
        double t = 0.0;
        if (outline[i].segment == SegmentKind::line) {
            const Vec2 d = c.p3 - c.p0;
            const double len2 = dot(d, d);
            t = len2 > 0.0 ? std::clamp(dot(p - c.p0, d) / len2, 0.0, 1.0) : 0.0;
        } else {
            constexpr int samples = 32;
            double best_d = std::numeric_limits<double>::infinity();
            for (int s = 0; s <= samples; ++s) {
                const double ts = static_cast<double>(s) / samples;
                const double d = norm(point_at(c, ts) - p);
                if (d < best_d) {
                    best_d = d;
                    t = ts;
                }
            }
            double lo = std::max(0.0, t - 1.0 / samples);
            double hi = std::min(1.0, t + 1.0 / samples);
            for (int it = 0; it < 60; ++it) { // ternary search near the best sample
                const double m1 = lo + (hi - lo) / 3.0;
                const double m2 = hi - (hi - lo) / 3.0;
                if (norm(point_at(c, m1) - p) < norm(point_at(c, m2) - p)) {
                    hi = m2;
                } else {
                    lo = m1;
                }
            }
            t = 0.5 * (lo + hi);
        }
        const double d = norm(point_at(c, t) - p);
        if (d < best.distance) {
            const double total = length(c);
            const double fraction = outline[i].segment == SegmentKind::line || total == 0.0
                                        ? t
                                        : length_to(c, t) / total;
            best = {i, std::clamp(fraction, 0.0, 1.0), d};
        }
    }
    return best;
}

std::vector<Node> with_ids(std::vector<Node> nodes, UuidSource& ids) {
    for (Node& n : nodes) {
        n.id = ids.next();
    }
    return nodes;
}

std::string piece_name(const Geometry& g, const std::string& fallback) {
    for (const Label& label : g.labels) {
        if (const auto name = after_prefix(label.text, "Piece Name:"); name && !name->empty()) {
            return std::string(*name);
        }
    }
    return fallback;
}

std::optional<Piece> build_piece(Context& ctx, const Geometry& g, const Affine& transform,
                                 double mm_per_source_unit, const std::string& fallback_name,
                                 UuidSource& ids) {
    const std::string name = piece_name(g, fallback_name);
    if (!(mm_per_source_unit > 0.0) || !std::isfinite(mm_per_source_unit)) {
        ctx.warn("dxf.warning.invalid_piece", "piece", name);
        return std::nullopt;
    }
    const double tolerance = match_tolerance_mm / mm_per_source_unit;
    const double arc_tolerance = arc_tolerance_mm / mm_per_source_unit;

    std::vector<Vec2> turns;
    std::vector<Vec2> curves;
    for (const Mark& m : g.marks) {
        if (m.layer == "2") {
            turns.push_back(m.p);
        } else if (m.layer == "3") {
            curves.push_back(m.p);
        }
    }

    // Shapes by role. Boundary-like layers are chained first.
    std::vector<Shape> cut;
    std::vector<Shape> sew;
    std::vector<Shape> cutouts;
    std::vector<Shape> rest;
    for (const Shape& s : g.shapes) {
        (s.layer == "1"    ? cut
         : s.layer == "14" ? sew
         : s.layer == "11" ? cutouts
                           : rest)
            .push_back(s);
    }
    cut = chain(std::move(cut), tolerance);
    sew = chain(std::move(sew), tolerance);
    cutouts = chain(std::move(cutouts), tolerance);
    const auto loop = [&](const Shape& s) {
        return to_loop(s, turns, curves, tolerance, arc_tolerance, transform);
    };

    // The outline is the stitch line (FR-PAT-06): the sew line if there is one, else the cut
    // line. The largest closed loop wins; any other becomes an internal line.
    const bool from_sew = std::any_of(sew.begin(), sew.end(),
                                      [](const Shape& s) { return s.closed && s.pts.size() >= 2; });
    std::vector<Loop> candidates;
    std::vector<Loop> marks;
    for (const Shape& s : from_sew ? sew : cut) {
        (s.closed ? candidates : marks).push_back(loop(s));
    }
    std::vector<Loop> cut_loops;
    if (from_sew) {
        for (const Shape& s : cut) {
            if (s.closed) {
                cut_loops.push_back(loop(s));
            }
        }
    }
    const auto biggest = [](const std::vector<Loop>& loops) {
        return std::max_element(loops.begin(), loops.end(), [](const Loop& a, const Loop& b) {
            return std::abs(signed_area(a.nodes)) < std::abs(signed_area(b.nodes));
        });
    };
    if (candidates.empty()) {
        ctx.warn("dxf.warning.no_boundary", "piece", name);
        return std::nullopt;
    }
    const auto chosen = biggest(candidates);
    if (chosen->nodes.size() < 2) {
        ctx.warn("dxf.warning.invalid_piece", "piece", name);
        return std::nullopt;
    }
    Piece piece;
    piece.id = ids.next();
    piece.name = name;
    piece.outline = chosen->nodes;
    if (signed_area(piece.outline) < 0.0) {
        reverse_loop(piece.outline);
    }
    piece.outline = with_ids(std::move(piece.outline), ids);
    if (candidates.size() > 1 || !marks.empty()) {
        ctx.warn("dxf.warning.extra_boundary", "piece", name);
    }
    for (auto it = candidates.begin(); it != candidates.end(); ++it) {
        if (it != chosen) {
            marks.push_back(std::move(*it));
        }
    }

    // Seam allowance: the distance from the middle of each stitch-line edge to the cut line.
    if (!cut_loops.empty()) {
        const std::vector<Vec2> cut_line = flatten_loop(biggest(cut_loops)->nodes, 0.001);
        for (std::size_t i = 0; i < piece.outline.size(); ++i) {
            const double d =
                distance_to_polygon(point_at(loop_segment(piece.outline, i), 0.5), cut_line);
            piece.outline[i].seam_allowance =
                std::isfinite(d)
                    ? std::clamp(std::round(d * 100.0) / 100.0, 0.0, max_seam_allowance)
                    : 0.0;
        }
    }

    for (const Shape& s : cutouts) {
        Loop l = loop(s);
        if (!s.closed) {
            marks.push_back(std::move(l));
            continue;
        }
        const double area = signed_area(l.nodes);
        if (l.nodes.size() < 2 || !(std::abs(area) >= 1e-6)) {
            ctx.warn("dxf.warning.degenerate_shape", "piece", name);
            continue;
        }
        if (area > 0.0) {
            reverse_loop(l.nodes);
        }
        piece.holes.push_back(Hole{ids.next(), with_ids(std::move(l.nodes), ids)});
    }

    std::vector<Vec2> notch_points;
    for (const Mark& m : g.marks) {
        const Vec2 p = transform(m.p);
        if (is_notch_layer(m.layer)) {
            notch_points.push_back(p);
        } else if (m.layer == "13" || m.layer == "15") { // 15: Seamly2D's second drill layer
            piece.points.push_back(InternalPoint{ids.next(), p, PointKind::drill});
        } else if (!is_known_layer(m.layer)) {
            ctx.warn_once("dxf.warning.unknown_layer", "layer", m.layer);
            piece.points.push_back(InternalPoint{ids.next(), p, PointKind::mark});
        }
    }

    for (const Shape& s : rest) {
        if (s.pts.empty()) {
            continue;
        }
        const Vec2 first = transform(s.pts.front());
        const Vec2 last = transform(s.pts.back());
        if (is_notch_layer(s.layer)) { // a notch drawn as a line: the end on the outline
            notch_points.push_back(nearest_on_outline(piece.outline, first).distance <=
                                           nearest_on_outline(piece.outline, last).distance
                                       ? first
                                       : last);
        } else if (s.layer == "7") { // the longest straight piece is the grain, not the arrows
            for (std::size_t k = 0; k + 1 < s.pts.size(); ++k) {
                const Vec2 a = transform(s.pts[k]);
                const Vec2 b = transform(s.pts[k + 1]);
                if (s.bulge[k] == 0.0 && a != b &&
                    (!piece.grainline ||
                     norm(b - a) > norm(piece.grainline->end - piece.grainline->start))) {
                    piece.grainline = Grainline{a, b};
                }
            }
        } else if (s.layer == "6") {
            bool on_edge = false;
            for (std::size_t i = 0; i < piece.outline.size() && !on_edge; ++i) {
                const Vec2 e0 = piece.outline[i].position;
                const Vec2 e1 = piece.outline[(i + 1) % piece.outline.size()].position;
                on_edge = piece.outline[i].segment == SegmentKind::line &&
                          norm(e1 - e0) > fold_tolerance_mm &&
                          distance_to_segment(e0, first, last) <= fold_tolerance_mm &&
                          distance_to_segment(e1, first, last) <= fold_tolerance_mm;
                if (on_edge && !piece.fold_edge) {
                    piece.fold_edge = piece.outline[i].id;
                }
            }
            if (!on_edge && first != last) {
                ctx.warn("dxf.warning.mirror_not_edge", "piece", name);
                Path fold{ids.next(), PathKind::fold, false, {}};
                fold.nodes = with_ids({Node{{}, first}, Node{{}, last}}, ids);
                piece.internals.push_back(std::move(fold));
            }
        } else if (s.layer == "8" || s.layer == "5" || s.layer == "9" || s.layer == "10" ||
                   !is_known_layer(s.layer)) {
            if (!is_known_layer(s.layer)) {
                ctx.warn_once("dxf.warning.unknown_layer", "layer", s.layer);
            }
            marks.push_back(loop(s));
        }
        // Other known layers (turn and curve points, text, validation curves) add no geometry.
    }

    for (Loop& l : marks) {
        if (l.nodes.size() < 2) {
            ctx.warn("dxf.warning.degenerate_shape", "piece", name);
            continue;
        }
        // A closed internal shape is a region (a pocket or interfacing outline).
        piece.internals.push_back(Path{ids.next(), l.closed ? PathKind::region : PathKind::mark,
                                       l.closed, with_ids(std::move(l.nodes), ids)});
    }

    for (const Vec2 p : notch_points) {
        const Nearest at = nearest_on_outline(piece.outline, p);
        piece.notches.push_back(
            Notch{ids.next(), piece.outline[at.edge].id, at.fraction, NotchKind::slit});
    }

    if (validate(Project{{piece}, {}})) {
        ctx.warn("dxf.warning.invalid_piece", "piece", name);
        return std::nullopt;
    }
    return piece;
}

// Splits loose model-space geometry into pieces: one per closed boundary, and everything else
// to the boundary that contains it (or the nearest).
std::vector<Geometry> split_loose(const Geometry& g, double tolerance) {
    std::vector<Shape> outer;
    for (const char* layer : {"1", "14"}) {
        std::vector<Shape> on_layer;
        for (const Shape& s : g.shapes) {
            if (s.layer == layer) {
                on_layer.push_back(s);
            }
        }
        for (Shape& s : chain(std::move(on_layer), tolerance)) {
            if (s.closed && s.pts.size() >= 2) {
                outer.push_back(std::move(s));
            }
        }
        if (!outer.empty()) {
            break; // the cut lines when present, else the sew lines
        }
    }
    std::vector<Geometry> parts(outer.size());
    if (outer.empty()) {
        return parts;
    }
    const auto owner = [&outer](Vec2 p) {
        std::size_t best = 0;
        double best_distance = std::numeric_limits<double>::infinity();
        double best_area = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < outer.size(); ++i) {
            const double d = inside(p, outer[i].pts) ? 0.0 : distance_to_polygon(p, outer[i].pts);
            const double a = std::abs(polygon_area(outer[i].pts));
            if (d < best_distance || (d == best_distance && a < best_area)) {
                best = i;
                best_distance = d;
                best_area = a;
            }
        }
        return best;
    };
    for (const Shape& s : g.shapes) {
        if (!s.pts.empty()) {
            parts[owner(s.pts.front())].shapes.push_back(s);
        }
    }
    for (const Mark& m : g.marks) {
        parts[owner(m.p)].marks.push_back(m);
    }
    for (const Label& l : g.labels) {
        parts[owner(l.p)].labels.push_back(l);
    }
    return parts;
}

// The transform from a block's coordinates to millimetres for one INSERT.
Affine insert_transform(const InsertRef& ins, Vec2 base, double mm_per_unit) {
    const double a = ins.rotation_degrees * std::numbers::pi / 180.0;
    const double u = mm_per_unit;
    Affine t;
    t.xx = u * std::cos(a) * ins.sx;
    t.xy = -u * std::sin(a) * ins.sy;
    t.yx = u * std::sin(a) * ins.sx;
    t.yy = u * std::cos(a) * ins.sy;
    t.tx = u * ins.at.x - (t.xx * base.x + t.xy * base.y);
    t.ty = u * ins.at.y - (t.yx * base.x + t.yy * base.y);
    return t;
}

} // namespace

std::optional<DxfImport> import_dxf(std::string_view text, UuidSource& ids, Message& error) {
    error = {};
    if (text.starts_with("AutoCAD Binary DXF")) {
        error = Message{"dxf.error.binary", {}};
        return std::nullopt;
    }
    std::vector<Pair> pairs;
    if (!tokenize(text, pairs, error)) {
        return std::nullopt;
    }
    if (pairs.empty() || pairs.front().code != 0 || pairs.front().value != "SECTION") {
        error = Message{"dxf.error.not_dxf", {}};
        return std::nullopt;
    }
    const File file = Parser(pairs).parse();

    Context ctx;
    struct BlockGeometry {
        std::string name;
        Vec2 base;
        Geometry g;
    };
    std::vector<BlockGeometry> blocks;
    for (const Block& b : file.blocks) {
        BlockGeometry bg{b.name, point_of(ctx, b.header, 10), {}};
        for (const Entity& e : b.entities) {
            collect(ctx, e, bg.g);
        }
        if (!bg.g.inserts.empty()) { // nested blocks are not expanded
            ctx.warn_once("dxf.warning.unsupported_entity", "entity", "INSERT");
        }
        blocks.push_back(std::move(bg));
    }
    Geometry model;
    for (const Entity& e : file.entities) {
        collect(ctx, e, model);
    }
    std::vector<const Geometry*> all{&model};
    for (const BlockGeometry& b : blocks) {
        all.push_back(&b.g);
    }
    DxfImport result;
    read_units(ctx, file, all, result);
    if (ctx.error) {
        error = *ctx.error;
        return std::nullopt;
    }
    const double u = result.mm_per_unit;

    if (!model.inserts.empty()) {
        for (const InsertRef& ins : model.inserts) {
            const auto block =
                std::find_if(blocks.begin(), blocks.end(),
                             [&ins](const BlockGeometry& b) { return b.name == ins.block; });
            if (block == blocks.end()) {
                ctx.warn_once("dxf.warning.missing_block", "block", ins.block);
                continue;
            }
            const double scale = u * std::max(std::abs(ins.sx), std::abs(ins.sy));
            if (auto piece = build_piece(ctx, block->g, insert_transform(ins, block->base, u),
                                         scale, ins.block, ids)) {
                result.pieces.push_back(std::move(*piece));
            }
        }
    } else {
        const Affine t{u, 0.0, 0.0, u, 0.0, 0.0};
        for (const Geometry& part : split_loose(model, match_tolerance_mm / u)) {
            if (auto piece = build_piece(ctx, part, t, u, std::string{}, ids)) {
                result.pieces.push_back(std::move(*piece));
            }
        }
    }
    if (result.pieces.empty()) {
        error = Message{"dxf.error.no_pieces", {}};
        return std::nullopt;
    }
    result.warnings = std::move(ctx.warnings);
    return result;
}

} // namespace fuail::pattern
