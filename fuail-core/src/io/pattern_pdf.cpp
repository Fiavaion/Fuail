// Paper patterns (FR-EXP-05; M5 criterion C9). The pieces are packed onto one large sheet, which is
// then printed whole or cut into tiles that share a strip along their joins.
#include "pdf_writer.hpp"

#include <fuail/core/construction.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/pattern_pdf.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace fuail::io {

namespace {

using pattern::Piece;
using pattern::Vec2;

constexpr double tolerance = 0.02; // mm, of flattened curves
constexpr double gap = 12.0;       // mm between pieces
constexpr double margin = 10.0;    // mm: what a printer may leave blank at an edge
constexpr double footer = 17.0;    // mm: the bottom margin of a tile, with its label
constexpr double overlap = 10.0;   // mm shared by neighbouring tiles
constexpr double diamond = 4.0;    // mm from a registration mark's centre to its corners
constexpr double square = 100.0;   // mm, the test square
constexpr double notch_length = 5.0;
constexpr double cut_width = 0.4;
constexpr double thin_width = 0.2;
constexpr double text_size = 4.2; // mm, about 12 pt
constexpr std::size_t max_pages = 500;

constexpr std::array<double, 2> stitch_dash{4.0, 2.0};
constexpr std::array<double, 2> internal_dash{1.5, 1.5};
constexpr std::array<double, 4> fold_dash{10.0, 2.0, 2.0, 2.0};

struct Box {
    Vec2 low{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    Vec2 high{-std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};

    void add(Vec2 p) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    [[nodiscard]] double width() const { return high.x - low.x; }
    [[nodiscard]] double height() const { return high.y - low.y; }
};

double length(Vec2 v) {
    return std::hypot(v.x, v.y);
}

// A piece and what is worked out from it once.
struct Sheet {
    const Piece* piece = nullptr;
    std::vector<Vec2> cut; // the cut line, or the stitch line without seam allowances
    bool allowance = false;
    std::vector<std::vector<Vec2>> lines; // everything drawn, flattened, to find the tiles it is on
    Box box;                              // of `lines`
    Vec2 at;                              // where the piece's own origin goes on the large sheet
};

struct NotchLine {
    Vec2 base;    // on the stitch line
    Vec2 along;   // unit tangent
    Vec2 outward; // unit normal
    double allowance = 0.0;
    pattern::NotchKind kind = pattern::NotchKind::slit;
};

std::vector<NotchLine> notches(const Piece& piece) {
    std::vector<NotchLine> out;
    for (const pattern::Notch& notch : piece.notches) {
        const auto edge = std::ranges::find(piece.outline, notch.edge, &pattern::Node::id);
        if (edge == piece.outline.end()) {
            continue;
        }
        const pattern::Cubic c = pattern::loop_segment(
            piece.outline, static_cast<std::size_t>(edge - piece.outline.begin()));
        const double t = pattern::parameter_at_fraction(c, notch.fraction);
        Vec2 tangent = pattern::derivative_at(c, t);
        if (length(tangent) == 0.0) {
            tangent = c.p3 - c.p0;
        }
        if (length(tangent) == 0.0) {
            continue;
        }
        tangent = (1.0 / length(tangent)) * tangent;
        // The outline runs anticlockwise, so the outside is to the right.
        out.push_back({pattern::point_at(c, t),
                       tangent,
                       {tangent.y, -tangent.x},
                       edge->seam_allowance,
                       notch.kind});
    }
    return out;
}

Sheet measured(const Piece& piece) {
    Sheet s;
    s.piece = &piece;
    s.allowance =
        std::ranges::any_of(piece.outline, [](const auto& n) { return n.seam_allowance > 0.0; });
    s.cut = pattern::cut_line(piece, tolerance);
    const auto closed = [&s](std::vector<Vec2> points) {
        points.push_back(points.front());
        s.lines.push_back(std::move(points));
    };
    closed(s.cut);
    closed(pattern::flatten_loop(piece.outline, tolerance));
    for (const pattern::Path& p : piece.internals) {
        if (p.closed) {
            closed(pattern::flatten_loop(p.nodes, tolerance));
        } else {
            s.lines.push_back(pattern::flatten_path(p.nodes, tolerance));
        }
    }
    if (piece.grainline) {
        s.lines.push_back({piece.grainline->start, piece.grainline->end});
    }
    for (const pattern::InternalPoint& p : piece.points) {
        s.lines.push_back({p.position, p.position});
    }
    for (const std::vector<Vec2>& line : s.lines) {
        std::ranges::for_each(line, [&s](Vec2 p) { s.box.add(p); });
    }
    // Room for the lines' own width at the edge of the paper.
    s.box.low = s.box.low - Vec2{cut_width, cut_width};
    s.box.high = s.box.high + Vec2{cut_width, cut_width};
    return s;
}

// Places the sheets in rows no wider than `width`, tallest first, from the top left; the sheet's
// bottom left corner is the origin. Returns the size used.
Vec2 pack(std::vector<Sheet>& sheets, double width) {
    std::vector<std::size_t> order(sheets.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, std::ranges::greater{},
                             [&](std::size_t i) { return sheets[i].box.height(); });
    double x = 0.0;
    double top = 0.0;
    double row = 0.0;
    double used = 0.0;
    for (const std::size_t i : order) {
        Sheet& s = sheets[i];
        if (x > 0.0 && x + s.box.width() > width) {
            x = 0.0;
            top -= row + gap;
            row = 0.0;
        }
        s.at = Vec2{x, top - s.box.height()} - s.box.low;
        x += s.box.width() + gap;
        row = std::max(row, s.box.height());
        used = std::max(used, x - gap);
    }
    const double height = row - top;
    for (Sheet& s : sheets) {
        s.at.y += height;
    }
    return {used, height};
}

// Whether any of the segment is inside the rectangle (Liang and Barsky's clipping).
bool crosses(Vec2 a, Vec2 b, const Box& box) {
    double enter = 0.0;
    double leave = 1.0;
    const Vec2 d = b - a;
    for (const auto& [step, room] : {std::pair{-d.x, a.x - box.low.x},
                                     {d.x, box.high.x - a.x},
                                     {-d.y, a.y - box.low.y},
                                     {d.y, box.high.y - a.y}}) {
        if (step == 0.0) {
            if (room < 0.0) {
                return false;
            }
        } else if (step < 0.0) {
            enter = std::max(enter, room / step);
        } else {
            leave = std::min(leave, room / step);
        }
    }
    return enter <= leave;
}

bool inside(Vec2 p, std::span<const Vec2> polygon) {
    bool in = false;
    for (std::size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
        const Vec2 a = polygon[i];
        const Vec2 b = polygon[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < a.x + (p.y - a.y) / (b.y - a.y) * (b.x - a.x)) {
            in = !in;
        }
    }
    return in;
}

// Whether the piece has paper in the box: a line of it, or its middle.
bool covers(const Sheet& s, Box box) {
    box.low = box.low - s.at;
    box.high = box.high - s.at;
    if (s.box.low.x > box.high.x || s.box.high.x < box.low.x || s.box.low.y > box.high.y ||
        s.box.high.y < box.low.y) {
        return false;
    }
    for (const std::vector<Vec2>& line : s.lines) {
        for (std::size_t i = 0; i + 1 < line.size(); ++i) {
            if (crosses(line[i], line[i + 1], box)) {
                return true;
            }
        }
    }
    return inside(0.5 * (box.low + box.high), s.cut);
}

// The large sheet cut into tiles. Row 0 is the top one.
struct Tiling {
    Vec2 page;
    Vec2 tile; // what a page shows of the large sheet
    Vec2 sheet;
    std::size_t columns = 0;
    std::size_t rows = 0;
    std::vector<std::size_t> number; // of each tile's page, from 2; 0 for a tile with nothing on it
    std::size_t used = 0;

    [[nodiscard]] Vec2 step() const { return {tile.x - overlap, tile.y - overlap}; }
    // A tile's top left corner on the large sheet.
    [[nodiscard]] Vec2 corner(std::size_t row, std::size_t column) const {
        return {static_cast<double>(column) * step().x,
                sheet.y - static_cast<double>(row) * step().y};
    }
    [[nodiscard]] Box box(std::size_t row, std::size_t column) const {
        const Vec2 top_left = corner(row, column);
        return {{top_left.x, top_left.y - tile.y}, {top_left.x + tile.x, top_left.y}};
    }
    [[nodiscard]] std::size_t at(std::size_t row, std::size_t column) const {
        return row < rows && column < columns ? number[row * columns + column] : 0;
    }
    // Rows are letters (A, B, … Z, AA, AB …) and columns are numbers, so a tile is "B3".
    [[nodiscard]] static std::string name(std::size_t row, std::size_t column) {
        std::string letters;
        for (std::size_t r = row + 1; r > 0; r = (r - 1) / 26) {
            letters.insert(letters.begin(), static_cast<char>('A' + (r - 1) % 26));
        }
        return letters + std::to_string(column + 1);
    }
};

std::size_t tiles_along(double length, double tile) {
    const double more = std::max(0.0, length - tile) / (tile - overlap);
    return 1 + static_cast<std::size_t>(std::ceil(more - 1e-9));
}

// Packs the pieces at the number of columns that needs the fewest pages. nullopt: over max_pages.
std::optional<Tiling> best_tiling(std::vector<Sheet>& sheets, Vec2 page) {
    double widest = 0.0;
    double all = 0.0;
    double area = 0.0;
    for (const Sheet& s : sheets) {
        widest = std::max(widest, s.box.width());
        all += s.box.width() + gap;
        area += std::abs(pattern::signed_area(s.piece->outline));
    }
    Tiling t;
    t.page = page;
    t.tile = {page.x - 2.0 * margin, page.y - margin - footer};
    if (area > static_cast<double>(max_pages) * t.tile.x * t.tile.y ||
        widest > static_cast<double>(max_pages) * t.tile.x) {
        return std::nullopt;
    }
    std::optional<Tiling> best;
    std::vector<Sheet> best_sheets;
    const std::size_t last = std::min(max_pages, tiles_along(all, t.tile.x));
    for (std::size_t columns = tiles_along(widest, t.tile.x); columns <= last; ++columns) {
        t.sheet = pack(sheets, static_cast<double>(columns) * t.step().x + overlap);
        t.columns = tiles_along(t.sheet.x, t.tile.x);
        if (t.sheet.y > static_cast<double>(max_pages) * t.tile.y) {
            continue;
        }
        t.rows = tiles_along(t.sheet.y, t.tile.y);
        if (t.rows * t.columns > 4 * max_pages) {
            continue;
        }
        t.number.assign(t.rows * t.columns, 0);
        t.used = 0;
        for (std::size_t i = 0; i < t.number.size(); ++i) {
            // The strips on its left and at its top are already on the pages before it.
            Box box = t.box(i / t.columns, i % t.columns);
            box.low.x += i % t.columns > 0 ? overlap : 0.0;
            box.high.y -= i / t.columns > 0 ? overlap : 0.0;
            if (std::ranges::any_of(sheets, [&](const Sheet& s) { return covers(s, box); })) {
                t.number[i] = ++t.used + 1;
            }
        }
        if (t.used + 1 <= max_pages && (!best || t.used < best->used)) {
            best = t;
            best_sheets = sheets;
        }
    }
    if (best) {
        sheets = std::move(best_sheets);
    }
    return best;
}

// A place for the piece's name: the point of a grid deepest inside the cut line, and its depth.
std::pair<Vec2, double> label_place(const Sheet& s) {
    constexpr int cells = 24;
    std::pair<Vec2, double> best{0.5 * (s.box.low + s.box.high), 0.0};
    for (int i = 1; i < cells; ++i) {
        for (int j = 1; j < cells; ++j) {
            const Vec2 p{s.box.low.x + s.box.width() * i / cells,
                         s.box.low.y + s.box.height() * j / cells};
            if (!inside(p, s.cut)) {
                continue;
            }
            double depth = std::numeric_limits<double>::infinity();
            for (std::size_t k = 0; k < s.cut.size(); ++k) {
                const Vec2 a = s.cut[k];
                const Vec2 ab = s.cut[(k + 1) % s.cut.size()] - a;
                const double square_length = pattern::dot(ab, ab);
                const double t =
                    square_length == 0.0
                        ? 0.0
                        : std::clamp(pattern::dot(p - a, ab) / square_length, 0.0, 1.0);
                depth = std::min(depth, length(p - a - t * ab));
            }
            if (depth > best.second) {
                best = {p, depth};
            }
        }
    }
    return best;
}

std::vector<pattern::Node> moved(std::span<const pattern::Node> nodes, Vec2 by) {
    std::vector<pattern::Node> out(nodes.begin(), nodes.end());
    for (pattern::Node& n : out) {
        n.position = n.position + by;
        n.handle_out = n.handle_out + by;
        n.handle_in = n.handle_in + by;
    }
    return out;
}

void draw_notch(PdfPage& page, const NotchLine& n, Vec2 at) {
    // From the stitch line to the cut edge, where the scissors go; into the piece without a seam
    // allowance.
    const Vec2 base = n.base + at;
    const Vec2 tip =
        n.allowance > 0.0 ? base + n.allowance * n.outward : base - notch_length * n.outward;
    if (n.kind == pattern::NotchKind::slit) {
        page.line(base, tip);
        return;
    }
    const double half = 0.4 * length(tip - base);
    const Vec2 point = n.allowance > 0.0 ? base : tip;
    const Vec2 edge = n.allowance > 0.0 ? tip : base;
    page.line(point, edge + half * n.along);
    page.line(point, edge - half * n.along);
}

void draw_piece(PdfPage& page, const Sheet& s, Vec2 origin, const i18n::Translator& tr) {
    const Piece& piece = *s.piece;
    const Vec2 at = s.at + origin;
    page.grey(0.0);
    page.line_width(cut_width);
    page.dash({});
    if (s.allowance) {
        std::vector<Vec2> cut = s.cut;
        std::ranges::for_each(cut, [at](Vec2& p) { p = p + at; });
        page.polygon(cut, false);
        page.line_width(thin_width);
        page.dash(stitch_dash);
    }
    page.path(moved(piece.outline, at), true);
    page.dash({});
    page.line_width(cut_width);
    for (const pattern::Hole& h : piece.holes) {
        page.path(moved(h.nodes, at), true);
    }
    page.line_width(thin_width);
    page.dash(internal_dash);
    for (const pattern::Path& p : piece.internals) {
        page.path(moved(p.nodes, at), p.closed);
    }
    if (piece.fold_edge) {
        const auto edge = std::ranges::find(piece.outline, *piece.fold_edge, &pattern::Node::id);
        if (edge != piece.outline.end()) {
            const auto i = static_cast<std::size_t>(edge - piece.outline.begin());
            const pattern::Cubic c = pattern::loop_segment(piece.outline, i);
            page.line_width(2.0 * cut_width);
            page.dash(fold_dash);
            page.line(c.p0 + at, c.p3 + at);
            page.line_width(thin_width);
        }
    }
    page.dash({});
    for (const NotchLine& n : notches(piece)) {
        draw_notch(page, n, at);
    }
    for (const pattern::InternalPoint& p : piece.points) {
        const Vec2 c = p.position + at;
        page.line(c - Vec2{2.0, 0.0}, c + Vec2{2.0, 0.0});
        page.line(c - Vec2{0.0, 2.0}, c + Vec2{0.0, 2.0});
    }
    if (piece.grainline && piece.grainline->start != piece.grainline->end) {
        const Vec2 a = piece.grainline->start + at;
        const Vec2 b = piece.grainline->end + at;
        const Vec2 along = (1.0 / length(b - a)) * (b - a);
        const Vec2 side{-along.y, along.x};
        page.line(a, b);
        const Vec2 back = b - std::min(6.0, length(b - a)) * along;
        page.polygon(std::array{b, back + 1.5 * side, back - 1.5 * side}, true);
    }

    std::vector<std::string> words{
        piece.name, tr.format("pdf.cut", {{"count", std::to_string(piece.quantity)}})};
    if (piece.fold_edge) {
        words.emplace_back(tr.get("pdf.fold"));
    }
    const auto [middle, depth] = label_place(s);
    double widest = 0.0;
    for (const std::string& w : words) {
        widest = std::max(widest, text_width(w, 1.0));
    }
    const double size =
        std::clamp(1.6 * depth / std::max(widest, 1.2 * static_cast<double>(words.size())), 1.5,
                   1.6 * text_size);
    // Beside the grainline when that runs through the same place.
    Vec2 p = middle + at;
    p.y += (0.6 * static_cast<double>(words.size()) - 1.0) * size;
    for (const std::string& w : words) {
        page.text(p, size, w, Align::centre);
        p.y -= 1.2 * size;
    }
}

// The square that shows whether the printer kept the size.
void draw_test_square(PdfPage& page, Vec2 low, const i18n::Translator& tr) {
    page.grey(0.0);
    page.dash({});
    page.line_width(thin_width);
    page.rectangle(low, low + Vec2{square, square});
    const Vec2 middle = low + Vec2{0.5 * square, 0.0};
    page.text(middle + Vec2{0.0, 4.0}, text_size, tr.get("pdf.square"), Align::centre);
}

// Lines of text down the page from `top`; returns where the next would start.
Vec2 paragraph(PdfPage& page, Vec2 top, double width, double size, std::string_view words) {
    for (const std::string& line : wrap_text(words, size, width)) {
        top.y -= 1.3 * size;
        page.text(top, size, line);
    }
    top.y -= 0.8 * size;
    return top;
}

// The first page: what to do, the test square, and a small map of how the tiles join.
void draw_cover(PdfPage& page, const Tiling& t, const std::vector<Sheet>& sheets,
                const PatternPdfOptions& options, const i18n::Translator& tr) {
    const double width = t.page.x - 2.0 * margin;
    Vec2 at{margin, t.page.y - margin};
    at = paragraph(page, at, width, 1.8 * text_size,
                   options.title.empty() ? tr.get("pdf.title") : std::string_view(options.title));
    at = paragraph(page, at, width, text_size,
                   tr.format("pdf.pages", {{"count", std::to_string(t.used + 1)},
                                           {"paper", options.paper == Paper::a4 ? "A4" : "A3"},
                                           {"columns", std::to_string(t.columns)},
                                           {"rows", std::to_string(t.rows)}}));
    at = paragraph(page, at, width, text_size, tr.get("pdf.scale"));
    at = paragraph(page, at, width, text_size, tr.get("pdf.join"));
    at = paragraph(page, at, width, text_size, tr.get("pdf.lines"));
    draw_test_square(page, {margin, at.y - square}, tr);

    // The map takes what is left: below the square on A4, or beside it when that is roomier.
    const Box below{{margin, margin}, {t.page.x - margin, at.y - square - 8.0}};
    const Box beside{{margin + square + 8.0, margin}, {t.page.x - margin, at.y}};
    const Vec2 last = t.corner(t.rows - 1, t.columns - 1);
    const Vec2 whole{last.x + t.tile.x, t.sheet.y - last.y + t.tile.y};
    const auto scale_in = [&whole](const Box& b) {
        return std::min(b.width() / whole.x, b.height() / whole.y);
    };
    const Box& room = scale_in(below) >= scale_in(beside) ? below : beside;
    const double scale = std::min(scale_in(room), 0.25);
    const auto on_map = [&](Vec2 p) { // from the large sheet
        return Vec2{room.low.x + scale * p.x, room.high.y - scale * (t.sheet.y - p.y)};
    };
    page.line_width(thin_width);
    for (std::size_t row = 0; row < t.rows; ++row) {
        for (std::size_t column = 0; column < t.columns; ++column) {
            if (t.at(row, column) == 0) {
                continue;
            }
            const Vec2 low = t.corner(row, column) - Vec2{0.0, t.step().y};
            page.grey(0.6);
            page.rectangle(on_map(low), on_map(low + t.step()));
            page.grey(0.0);
            const double size = std::min(text_size, 0.25 * scale * t.step().x);
            page.text(on_map(low) + Vec2{0.4 * size, 0.4 * size}, size, Tiling::name(row, column));
        }
    }
    page.line_width(thin_width);
    for (const Sheet& s : sheets) {
        std::vector<Vec2> cut;
        cut.reserve(s.cut.size());
        for (const Vec2 p : s.cut) {
            cut.push_back(on_map(p + s.at));
        }
        page.polygon(cut, false);
    }
}

void draw_diamond(PdfPage& page, Vec2 c) {
    page.polygon(std::array{c + Vec2{diamond, 0.0}, c + Vec2{0.0, diamond}, c - Vec2{diamond, 0.0},
                            c - Vec2{0.0, diamond}},
                 false);
    page.line(c - Vec2{diamond, 0.0}, c + Vec2{diamond, 0.0});
    page.line(c - Vec2{0.0, diamond}, c + Vec2{0.0, diamond});
}

void draw_tile(PdfPage& page, const Tiling& t, std::size_t row, std::size_t column,
               const std::vector<Sheet>& sheets, const i18n::Translator& tr) {
    const Vec2 low{margin, footer};
    const Vec2 high = low + t.tile;
    const Box shown = t.box(row, column);
    const Vec2 origin = low - shown.low; // from the large sheet to the page
    page.save_clipped(low, high, {});
    // A strip under the next page, on the right and at the bottom, and the marks on its edge. The
    // same marks are on the page that goes over it, cut in half by its frame.
    const Vec2 step = t.step();
    const Vec2 top_left{low.x, high.y};
    const auto strip = [&](Vec2 a, Vec2 b, const std::string& next, Vec2 name_at) {
        page.grey(0.92);
        page.polygon(std::array{a, Vec2{b.x, a.y}, b, Vec2{a.x, b.y}}, true);
        page.grey(0.35);
        page.text(name_at, 0.8 * text_size, next, Align::centre);
    };
    if (t.at(row, column + 1) != 0) {
        const Vec2 a{top_left.x + step.x, low.y};
        strip(a, high, Tiling::name(row, column + 1),
              {a.x + 0.5 * overlap, top_left.y - 0.5 * step.y});
    }
    if (t.at(row + 1, column) != 0) {
        const Vec2 b{high.x, top_left.y - step.y};
        strip(low, b, Tiling::name(row + 1, column),
              {top_left.x + 0.5 * step.x, low.y + 0.35 * overlap});
    }
    page.grey(0.35);
    page.line_width(thin_width);
    page.dash({});
    for (const double part : {0.25, 0.75}) {
        for (const std::size_t side : {std::size_t{0}, std::size_t{1}}) {
            const bool sideways =
                side == 0 ? column > 0 && t.at(row, column - 1) != 0 : t.at(row, column + 1) != 0;
            if (sideways) {
                draw_diamond(page, top_left + Vec2{side == 0 ? 0.0 : step.x, -part * step.y});
            }
            const bool upright =
                side == 0 ? row > 0 && t.at(row - 1, column) != 0 : t.at(row + 1, column) != 0;
            if (upright) {
                draw_diamond(page, top_left + Vec2{part * step.x, side == 0 ? 0.0 : -step.y});
            }
        }
    }
    for (const Sheet& s : sheets) {
        if (covers(s, shown)) {
            draw_piece(page, s, origin, tr);
        }
    }
    page.restore();
    page.grey(0.35);
    page.dash({});
    page.line_width(thin_width);
    page.rectangle(low, high);
    page.grey(0.0);
    page.text({margin, footer - 1.4 * text_size}, text_size,
              tr.format("pdf.page", {{"tile", Tiling::name(row, column)},
                                     {"number", std::to_string(t.at(row, column))},
                                     {"count", std::to_string(t.used + 1)}}));
}

} // namespace

std::optional<PatternPdf> export_pattern_pdf(const pattern::Project& project,
                                             const PatternPdfOptions& options, Message& error) {
    error = {};
    if (project.pieces.empty()) {
        error = {"pdf.error.no_pieces", {}};
        return std::nullopt;
    }
    i18n::Translator tr;
    tr.set_language(options.language);
    std::vector<Sheet> sheets;
    sheets.reserve(project.pieces.size());
    for (const Piece& piece : project.pieces) {
        sheets.push_back(measured(piece));
    }
    PdfDocument pdf;
    if (options.paper == Paper::roll) {
        const double width = options.roll_width_mm - 2.0 * margin;
        for (const Sheet& s : sheets) {
            if (s.box.width() > width) {
                error = {"pdf.error.too_wide", {{"piece", s.piece->name}}};
                return std::nullopt;
            }
        }
        const Vec2 used = pack(sheets, width);
        const double header = square + gap;
        PdfPage& page = pdf.add_page(options.roll_width_mm, used.y + header + 2.0 * margin);
        for (const Sheet& s : sheets) {
            draw_piece(page, s, {margin, margin}, tr);
        }
        const double top = margin + used.y + header;
        draw_test_square(page, {margin, top - square}, tr);
        const double text_left = margin + square + 8.0;
        const double text_room = std::min(200.0, options.roll_width_mm - margin - text_left);
        Vec2 at{text_left, top};
        at = paragraph(page, at, text_room, 1.8 * text_size,
                       options.title.empty() ? tr.get("pdf.title")
                                             : std::string_view(options.title));
        at = paragraph(page, at, text_room, text_size, tr.get("pdf.scale"));
        paragraph(page, at, text_room, text_size, tr.get("pdf.lines"));
        return PatternPdf{pdf.bytes(), pdf.pages()};
    }

    const Vec2 page_size = options.paper == Paper::a4 ? Vec2{210.0, 297.0} : Vec2{297.0, 420.0};
    const std::optional<Tiling> tiling = best_tiling(sheets, page_size);
    if (!tiling) {
        error = {"pdf.error.too_large", {{"pages", std::to_string(max_pages)}}};
        return std::nullopt;
    }
    draw_cover(pdf.add_page(page_size.x, page_size.y), *tiling, sheets, options, tr);
    for (std::size_t row = 0; row < tiling->rows; ++row) {
        for (std::size_t column = 0; column < tiling->columns; ++column) {
            if (tiling->at(row, column) != 0) {
                draw_tile(pdf.add_page(page_size.x, page_size.y), *tiling, row, column, sheets, tr);
            }
        }
    }
    return PatternPdf{pdf.bytes(), pdf.pages()};
}

} // namespace fuail::io
