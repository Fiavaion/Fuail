// SVG pattern import with the scale confirmation step (FR-IMP-01) and SVG pattern export
// (FR-EXP-05). Millimetres with y up in the model (D10); SVG's y points down.
#pragma once

#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::io {

struct SvgImport {
    std::vector<pattern::Piece> pieces; // each passes pattern::validate
    std::vector<Message> warnings;      // what was skipped, and why
    double mm_per_user_unit = 0.0;      // the scale used
    // True when the root's width or height is in a physical unit (mm, cm, in, pt, pc). When
    // false the scale assumed 96 user units per inch and the user must confirm it.
    bool scale_from_file = false;
};

// Reads SVG text. Closed shapes become pieces (outlines anticlockwise); closed shapes inside a
// piece become its holes (clockwise); open paths inside a piece become its `mark` lines.
// Unnamed pieces are called by the `svg.piece_name` string in `names`. On failure returns
// nullopt and sets `error` (a string-table key with its values); never throws.
[[nodiscard]] std::optional<SvgImport> import_svg(std::string_view text, UuidSource& ids,
                                                  Message& error,
                                                  i18n::Language names = i18n::Language::en);

// Scales all geometry about the origin, for the two-point scale confirmation (FR-IMP-01).
void rescale(std::vector<pattern::Piece>& pieces, double factor);

// The factor that makes the distance from `a` to `b` equal `real_distance_mm`; nullopt when the
// points coincide or the distance is not a positive finite number.
[[nodiscard]] std::optional<double> scale_factor(pattern::Vec2 a, pattern::Vec2 b,
                                                 double real_distance_mm);

// The project's pieces as an SVG in millimetres: one group per piece with the stitch line,
// holes, internal lines, grainline (with arrowhead), notches and the piece name.
[[nodiscard]] std::string export_svg(const pattern::Project& project);

} // namespace fuail::io
