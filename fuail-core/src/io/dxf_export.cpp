// DXF-AAMA / ASTM D6673 pattern export (FR-EXP-06): R12 text, one block and one INSERT for each
// piece, in millimetres. Layers: docs/formats/dxf-aama.md.
#include "text_encoding.hpp"

#include <fuail/core/construction.hpp>
#include <fuail/core/dxf.hpp>
#include <fuail/core/geometry.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <string>
#include <string_view>

namespace fuail::pattern {

namespace {

constexpr double tolerance = 0.02;     // mm, of the points along a curve
constexpr double text_height = 5.0;    // mm
constexpr double smooth_degrees = 1.0; // a node that turns less than this is not a corner

class Writer {
public:
    void pair(int code, std::string_view value) {
        out_ += std::to_string(code);
        out_ += "\r\n";
        out_ += value;
        out_ += "\r\n";
    }
    void number(int code, double value) {
        std::array<char, 40> buffer{};
        const auto end =
            std::to_chars(buffer.data(), buffer.data() + buffer.size(),
                          std::abs(value) < 5e-7 ? 0.0 : value, std::chars_format::fixed, 6);
        pair(code, {buffer.data(), end.ptr});
    }
    void at(Vec2 p, int code = 10) {
        number(code, p.x);
        number(code + 10, p.y);
    }
    void entity(std::string_view type, std::string_view layer) {
        pair(0, type);
        pair(8, layer);
    }
    void polyline(std::string_view layer, std::span<const Vec2> points, bool closed) {
        entity("POLYLINE", layer);
        pair(66, "1");
        at({});
        pair(70, closed ? "1" : "0");
        for (const Vec2 p : points) {
            entity("VERTEX", layer);
            at(p);
        }
        entity("SEQEND", layer);
    }
    void line(std::string_view layer, Vec2 a, Vec2 b) {
        entity("LINE", layer);
        at(a);
        at(b, 11);
    }
    void point(std::string_view layer, Vec2 p) {
        entity("POINT", layer);
        at(p);
    }
    void text(std::string_view layer, Vec2 p, const std::string& value) {
        std::string one_line = value;
        std::ranges::replace_if(
            one_line, [](char c) { return static_cast<unsigned char>(c) < 0x20; }, ' ');
        entity("TEXT", layer);
        at(p);
        number(40, text_height);
        pair(1, io::to_windows_1252(one_line, std::nullopt));
    }
    [[nodiscard]] std::string take() { return std::move(out_); }

private:
    std::string out_;
};

Vec2 direction(Vec2 v) {
    const double length = std::hypot(v.x, v.y);
    return length == 0.0 ? Vec2{} : (1.0 / length) * v;
}

// A line of nodes as a polyline, with its corners on layer 2 and the points along its curves on
// layer 3. A straight segment touches corners only, or a reader would bend it.
void curve(Writer& w, std::string_view layer, std::span<const Node> nodes, bool closed) {
    const std::vector<Vec2> points =
        closed ? flatten_loop(nodes, tolerance) : flatten_path(nodes, tolerance);
    w.polyline(layer, points, closed);
    std::vector<Vec2> corners;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const std::size_t before = (i + nodes.size() - 1) % nodes.size();
        const bool inner = closed || (i > 0 && i + 1 < nodes.size());
        bool smooth = false;
        if (inner && nodes[before].segment == SegmentKind::cubic &&
            nodes[i].segment == SegmentKind::cubic) {
            const Vec2 in = direction(derivative_at(loop_segment(nodes, before), 1.0));
            const Vec2 out = direction(derivative_at(loop_segment(nodes, i), 0.0));
            smooth = dot(in, out) > std::cos(smooth_degrees * std::numbers::pi / 180.0);
        }
        if (!smooth) {
            corners.push_back(nodes[i].position);
        }
    }
    for (const Vec2 p : corners) {
        w.point("2", p);
    }
    for (const Vec2 p : points) {
        if (std::ranges::find(corners, p) == corners.end()) {
            w.point("3", p);
        }
    }
}

void piece_block(Writer& w, const Piece& piece, const std::string& block) {
    w.entity("BLOCK", "1");
    w.pair(2, block);
    w.pair(70, "0");
    w.at({});
    // The cut line, then the stitch line, which is the outline Fuáil and other readers sew.
    w.polyline("1", cut_line(piece, tolerance), true);
    curve(w, "14", piece.outline, true);
    for (const Hole& h : piece.holes) {
        curve(w, "11", h.nodes, true);
    }
    for (const Path& p : piece.internals) {
        curve(w, "8", p.nodes, p.closed);
    }
    for (const Notch& notch : piece.notches) {
        const auto edge = std::ranges::find(piece.outline, notch.edge, &Node::id);
        if (edge == piece.outline.end()) {
            continue;
        }
        const Cubic c =
            loop_segment(piece.outline, static_cast<std::size_t>(edge - piece.outline.begin()));
        w.point("4", point_at(c, parameter_at_fraction(c, notch.fraction)));
    }
    for (const InternalPoint& p : piece.points) {
        w.point("13", p.position);
    }
    if (piece.fold_edge) {
        const auto edge = std::ranges::find(piece.outline, *piece.fold_edge, &Node::id);
        if (edge != piece.outline.end()) {
            const Cubic c =
                loop_segment(piece.outline, static_cast<std::size_t>(edge - piece.outline.begin()));
            w.line("6", c.p0, c.p3);
        }
    }
    if (piece.grainline) {
        w.line("7", piece.grainline->start, piece.grainline->end);
    }
    Vec2 at = outline_centre(piece);
    w.text("1", at, "Piece Name: " + piece.name);
    at.y -= 1.5 * text_height;
    w.text("1", at, "Quantity: " + std::to_string(piece.quantity));
    w.entity("ENDBLK", "1");
}

} // namespace

std::string export_dxf(const Project& project) {
    Writer w;
    const auto section = [&w](std::string_view name) {
        w.pair(0, "SECTION");
        w.pair(2, name);
    };
    section("HEADER");
    w.pair(9, "$ACADVER");
    w.pair(1, "AC1009");
    w.pair(9, "$DWGCODEPAGE");
    w.pair(3, "ANSI_1252");
    w.pair(9, "$INSUNITS");
    w.pair(70, "4");
    w.pair(9, "$MEASUREMENT");
    w.pair(70, "1");
    w.pair(0, "ENDSEC");
    section("BLOCKS");
    const auto block = [](std::size_t i) { return "PIECE" + std::to_string(i + 1); };
    for (std::size_t i = 0; i < project.pieces.size(); ++i) {
        piece_block(w, project.pieces[i], block(i));
    }
    w.pair(0, "ENDSEC");
    section("ENTITIES");
    w.text("1", {}, "Units: METRIC");
    for (std::size_t i = 0; i < project.pieces.size(); ++i) {
        w.entity("INSERT", "1");
        w.pair(2, block(i));
        w.at({});
    }
    w.pair(0, "ENDSEC");
    w.pair(0, "EOF");
    return w.take();
}

} // namespace fuail::pattern
