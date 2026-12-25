// The pattern on paper at 1:1 (FR-EXP-05): A4 or A3 pages to tape together, or one long sheet for
// a plotter. What each page holds: docs/formats/pattern-pdf.md.
#pragma once

#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace fuail::io {

enum class Paper : std::uint8_t { a4, a3, roll };

inline constexpr double min_roll_width_mm = 300.0;
inline constexpr double max_roll_width_mm = 3000.0;

struct PatternPdfOptions {
    Paper paper = Paper::a4;
    double roll_width_mm = 914.0; // Paper::roll only: 36 inches, the usual plotter roll
    std::string title{};          // printed on the first page, for example the project's name
    i18n::Language language = i18n::Language::en; // of the words printed
};

struct PatternPdf {
    std::string bytes;
    std::size_t pages = 0; // with the first page, which holds the instructions and test square
};

// Every piece once, the right way up, laid out side by side to save paper: the cut line, the stitch
// line, holes, internal lines, notches, points and grainline, with its name and how many to cut.
// On failure returns nullopt and sets `error`: no pieces, a piece wider than the roll, or a pattern
// that needs more than 500 pages.
[[nodiscard]] std::optional<PatternPdf> export_pattern_pdf(const pattern::Project& project,
                                                           const PatternPdfOptions& options,
                                                           Message& error);

} // namespace fuail::io
