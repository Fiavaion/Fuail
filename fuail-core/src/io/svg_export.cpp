// SVG pattern export (FR-EXP-05). The document is in millimetres; SVG user coordinates are the
// model's with y negated, so the import reads every node back exactly where it was. Each element
// names its role in `data-fuail-role`, so the import reads holes, regions, the grainline and
// notches back as what they were.
#include "import_shared.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/svg.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <span>
#include <string>

namespace fuail::io {

namespace {

using pattern::Node;
using pattern::SegmentKind;
using pattern::Vec2;

constexpr double margin = 10.0;      // mm round the pattern
constexpr double notch_length = 5.0; // mm, into the piece
constexpr double label_size = 10.0;  // mm, the piece name's text height

// Shortest text that reads back as the same double.
std::string num(double v) {
    if (v == 0.0) {
        return "0"; // also turns -0 into 0
    }
    std::array<char, 32> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), v);
    return {buffer.data(), result.ptr};
}

std::string point(Vec2 p) {
    return num(p.x) + ' ' + num(-p.y);
}

std::string escape(std::string_view text) {
    std::string out;
    for (const char ch : text) {
        switch (ch) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            // XML 1.0 allows no control characters other than tab and line breaks.
            if (static_cast<unsigned char>(ch) >= 0x20 || ch == '\t' || ch == '\n' || ch == '\r') {
                out += ch;
            }
        }
    }
    return out;
}

// Path data for nodes: each segment drawn explicitly, closed loops ending in Z.
std::string path_data(std::span<const Node> nodes, bool closed) {
    std::string d = "M " + point(nodes[0].position);
    const std::size_t count = closed ? nodes.size() : nodes.size() - 1;
    for (std::size_t i = 0; i < count; ++i) {
        const Node& from = nodes[i];
        const Node& to = nodes[(i + 1) % nodes.size()];
        if (from.segment == SegmentKind::cubic) {
            d += " C " + point(from.handle_out) + ' ' + point(from.handle_in) + ' ' +
                 point(to.position);
        } else {
            d += " L " + point(to.position);
        }
    }
    if (closed) {
        d += " Z";
    }
    return d;
}

std::string line(Vec2 a, Vec2 b, std::string_view extra) {
    std::string out = "<line x1=\"" + num(a.x) + "\" y1=\"" + num(-a.y) + "\" x2=\"" + num(b.x) +
                      "\" y2=\"" + num(-b.y) + '"';
    if (!extra.empty()) {
        out += ' ';
        out += extra;
    }
    return out + "/>\n";
}

struct Bounds {
    double min_x = std::numeric_limits<double>::infinity();
    double min_y = std::numeric_limits<double>::infinity();
    double max_x = -std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();

    void add(Vec2 p) {
        min_x = std::min(min_x, p.x);
        min_y = std::min(min_y, p.y);
        max_x = std::max(max_x, p.x);
        max_y = std::max(max_y, p.y);
    }
    void add(std::span<const Vec2> points) {
        for (const Vec2 p : points) {
            add(p);
        }
    }
    [[nodiscard]] bool empty() const { return min_x > max_x; }
};

} // namespace

std::string export_svg(const pattern::Project& project) {
    Bounds all;
    for (const pattern::Piece& piece : project.pieces) {
        all.add(pattern::flatten_loop(piece.outline, 0.01));
        for (const pattern::Path& p : piece.internals) {
            all.add(pattern::flatten_path(p.nodes, 0.01));
        }
        if (const std::optional<pattern::Grainline>& grain = piece.grainline; grain.has_value()) {
            all.add(grain->start);
            all.add(grain->end);
        }
    }
    if (all.empty()) {
        all.add(Vec2{});
    }
    // In SVG coordinates (y down) the drawing spans x min..max and y -max_y..-min_y.
    const double x0 = all.min_x - margin;
    const double y0 = -all.max_y - margin;
    const double width = all.max_x - all.min_x + 2.0 * margin;
    const double height = all.max_y - all.min_y + 2.0 * margin;

    std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    out += "<svg xmlns=\"http://www.w3.org/2000/svg\" "
           "xmlns:inkscape=\"http://www.inkscape.org/namespaces/inkscape\" width=\"" +
           num(width) + "mm\" height=\"" + num(height) + "mm\" viewBox=\"" + num(x0) + ' ' +
           num(y0) + ' ' + num(width) + ' ' + num(height) + "\">\n";
    out += "<defs><marker id=\"fuail-arrow\" viewBox=\"0 0 10 10\" refX=\"10\" refY=\"5\" "
           "markerWidth=\"6\" markerHeight=\"6\" orient=\"auto\"><path d=\"M 0 0 L 10 5 L 0 10 "
           "Z\"/></marker></defs>\n";
    for (const pattern::Piece& piece : project.pieces) {
        out += "<g id=\"piece-" + piece.id.to_string() + "\" inkscape:label=\"" +
               escape(piece.name) + "\" fill=\"none\" stroke=\"#000000\" stroke-width=\"0.5\">\n";
        out += "<path data-fuail-role=\"outline\" d=\"" + path_data(piece.outline, true) + "\"/>\n";
        for (const pattern::Hole& h : piece.holes) {
            out += "<path data-fuail-role=\"hole\" d=\"" + path_data(h.nodes, true) + "\"/>\n";
        }
        for (const pattern::Path& p : piece.internals) {
            out += "<path data-fuail-role=\"" + std::string(shared::path_kind_name(p.kind)) +
                   "\" stroke-dasharray=\"2 1\" d=\"" + path_data(p.nodes, p.closed) + "\"/>\n";
        }
        if (const std::optional<pattern::Grainline>& grain = piece.grainline; grain.has_value()) {
            out += line(grain->start, grain->end,
                        "data-fuail-role=\"grainline\" marker-end=\"url(#fuail-arrow)\"");
        }
        for (const pattern::Notch& notch : piece.notches) {
            const auto it = std::find_if(piece.outline.begin(), piece.outline.end(),
                                         [&notch](const Node& n) { return n.id == notch.edge; });
            if (it == piece.outline.end()) {
                continue;
            }
            const pattern::Cubic c = pattern::loop_segment(
                piece.outline, static_cast<std::size_t>(it - piece.outline.begin()));
            const double t = pattern::parameter_at_fraction(c, notch.fraction);
            Vec2 tangent = pattern::derivative_at(c, t);
            if (std::hypot(tangent.x, tangent.y) == 0.0) {
                tangent = c.p3 - c.p0;
            }
            const double len = std::hypot(tangent.x, tangent.y);
            if (len == 0.0) {
                continue;
            }
            // The outline runs anticlockwise, so the inside is to the left.
            const Vec2 inward{-tangent.y / len, tangent.x / len};
            const Vec2 at = pattern::point_at(c, t);
            out += line(at, at + notch_length * inward,
                        notch.kind == pattern::NotchKind::v
                            ? "data-fuail-role=\"notch\" data-fuail-kind=\"v\""
                            : "data-fuail-role=\"notch\" data-fuail-kind=\"slit\"");
        }
        Bounds own;
        own.add(pattern::flatten_loop(piece.outline, 0.01));
        out += "<text x=\"" + num(0.5 * (own.min_x + own.max_x)) + "\" y=\"" +
               num(-0.5 * (own.min_y + own.max_y)) + "\" font-size=\"" + num(label_size) +
               "\" text-anchor=\"middle\" fill=\"#000000\" stroke=\"none\">" + escape(piece.name) +
               "</text>\n";
        out += "</g>\n";
    }
    out += "</svg>\n";
    return out;
}

} // namespace fuail::io
