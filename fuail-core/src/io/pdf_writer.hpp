// A small PDF 1.7 writer for paper patterns (FR-EXP-05): pages in millimetres with y up, lines,
// curves and text in the standard Helvetica font. The same calls give the same bytes: no date and
// no random id is written.
#pragma once

#include <fuail/core/pattern.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::io {

enum class Align : std::uint8_t { left, centre, right };

// The width of `text` in Helvetica of `size` mm.
[[nodiscard]] double text_width(std::string_view text, double size);

// `text` broken at spaces into lines no wider than `width` mm; a longer word keeps its own line.
[[nodiscard]] std::vector<std::string> wrap_text(std::string_view text, double size, double width);

class PdfPage {
public:
    PdfPage(double width_mm, double height_mm);

    // Between save() and restore(): everything is moved by `offset` and shown only inside the
    // rectangle, which is given in page coordinates.
    void save_clipped(pattern::Vec2 low, pattern::Vec2 high, pattern::Vec2 offset);
    void restore();

    void line_width(double mm);
    void dash(std::span<const double> mm); // empty: solid
    void grey(double level);               // 0 black, 1 white; for lines, fills and text

    void line(pattern::Vec2 a, pattern::Vec2 b);
    void rectangle(pattern::Vec2 low, pattern::Vec2 high);
    void polygon(std::span<const pattern::Vec2> points, bool filled);
    // The nodes' own lines and Bezier curves, not flattened.
    void path(std::span<const pattern::Node> nodes, bool closed);

    // `at` is on the baseline. Characters outside Windows-1252 print as "?".
    void text(pattern::Vec2 at, double size, std::string_view text, Align align = Align::left);

private:
    friend class PdfDocument;
    void number(double v);
    void point(pattern::Vec2 p);

    double width_;
    double height_;
    std::string content_;
};

class PdfDocument {
public:
    // The page stays valid while the document does.
    PdfPage& add_page(double width_mm, double height_mm);
    [[nodiscard]] std::size_t pages() const { return pages_.size(); }
    // The file. Viewers that honour it are told to print without scaling.
    [[nodiscard]] std::string bytes() const;

private:
    std::deque<PdfPage> pages_;
};

} // namespace fuail::io
