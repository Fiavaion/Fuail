// PDF pattern import (FR-IMP-04): the lines drawn on a PDF's pages, the pages joined into one
// sheet, and the kinds of line chosen from it as pattern pieces. What is read:
// docs/formats/pdf-import.md.
#pragma once

#include <fuail/core/geometry.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::io::pdf {

// One kind of line in a file: everything drawn on the same layer with the same pen. A pattern
// printed in several sizes gives each size a layer, a colour or a dash of its own.
struct LineKind {
    std::string layer;              // empty: on no layer
    std::array<double, 3> colour{}; // red, green and blue, 0 to 1
    double width = 0.0;             // mm
    std::vector<double> dash{};     // mm on, off, on, ...; empty: solid
    bool filled = false;            // a filled shape without a line round it, such as lettering
    bool shown = true;              // false: on a layer that the file switches off
    std::size_t count = 0;          // paths of this kind

    [[nodiscard]] bool same_pen(const LineKind& other) const;
};

struct Subpath {
    std::vector<pattern::Cubic>
        segments; // mm on the page, y up; a straight one has p1 = p0, p2 = p3
    bool closed = false;
};

struct Path {
    std::size_t kind = 0; // in Drawing::kinds
    std::vector<Subpath> parts;
};

struct Page {
    double width = 0.0; // mm, as the page is seen
    double height = 0.0;
    std::vector<Path> paths{};
};

// Where each page's lower left corner goes on the sheet, mm; nullopt: the page is left out.
using Layout = std::vector<std::optional<pattern::Vec2>>;

struct Drawing {
    std::vector<Page> pages;
    std::vector<LineKind> kinds;
    std::optional<Layout> joined;  // join_on_marks()
    std::vector<Message> warnings; // what could not be read
};

// Reads the lines of every page at 1:1. Text and pictures are left out; clipping is not applied,
// but a shape wholly off its page is dropped. A damaged file is read as far as it goes. On failure
// (not a PDF, locked with a password, nothing drawn, beyond fixed budgets) returns nullopt and sets
// `error`; never throws.
[[nodiscard]] std::optional<Drawing> read(std::string_view bytes, Message& error);

// The pages of a tiled pattern joined by what neighbours both show: the lines that run over the
// join, and the marks on it. Pages that join no other are left out. Nullopt when the pages do not
// overlap in this way.
[[nodiscard]] std::optional<Layout> join_on_marks(const Drawing& drawing);

// Pages set out in rows from the top left, by hand.
struct Grid {
    std::size_t first_page = 0; // pages before it are left out
    std::size_t columns = 1;
    bool down_first = false; // the second page is below the first, not to its right
    // How much of each page is under or over its neighbour, margins included, mm.
    pattern::Vec2 overlap{};
};

enum class Pages : std::uint8_t {
    joined,  // as Drawing::joined says
    apart,   // each on its own, in one row
    by_hand, // as the grid says
};

// What to bring in from a drawing.
struct Choice {
    Pages pages = Pages::apart;
    Grid grid;
    std::vector<bool> kinds; // of Drawing::kinds
};

// The choice to start with: pages joined if their marks say how, and every kind of line but filled
// shapes and layers switched off.
[[nodiscard]] Choice usual_choice(const Drawing& drawing);

struct Pieces {
    std::vector<pattern::Piece> pieces; // each passes pattern::validate
    std::vector<Message> warnings;
};

// The chosen lines as pieces, sorted into outlines, stitch lines, holes and marks as import_svg
// does. Lines whose ends meet are joined; what two pages both show counts once, and what stands in
// the same place on most pages (a frame, a logo) is left out. On failure returns nullopt and sets
// `error`; never throws.
[[nodiscard]] std::optional<Pieces> to_pieces(const Drawing& drawing, const Choice& choice,
                                              UuidSource& ids, Message& error,
                                              i18n::Language names = i18n::Language::en);

// A kind of line in words: its layer, or its colour, dash and thickness.
[[nodiscard]] std::string describe(const LineKind& kind, const i18n::Translator& tr);

} // namespace fuail::io::pdf
