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
    // false the scale assumed `px_per_inch` user units per inch and the user must confirm it.
    bool scale_from_file = false;
    // The size of a px: 96 per inch (CSS), or 72 when the file is from Adobe Illustrator, which
    // writes px at 72 per inch (a `svg.warning.illustrator_px` warning then says so).
    double px_per_inch = 96.0;
};

// Reads SVG text. Closed shapes become pieces (outlines anticlockwise). A closed shape inside a
// piece is a hole (clockwise) when it is a subpath of the piece's own path element; the stitch
// line when it is a near-uniform inset of the piece (the outer shape is then the cut line and
// gives each edge's seam allowance, FR-PAT-06); otherwise a `region` internal line. Stitch lines
// and regions come with a warning so the user checks them. An unfilled page-sized rectangle
// round every other shape (an artboard) is left out with a warning. Open paths inside a piece
// become its `mark` lines. Elements written by export_svg carry a `data-fuail-role` attribute,
// which is followed instead of these rules. Unnamed pieces are called by the `svg.piece_name`
// string in `names`. Geometry farther than 1e6 mm from the origin is left out with a warning;
// a file beyond fixed budgets of segments, points or work is refused (`svg.error.too_complex`).
// On failure returns nullopt and sets `error` (a string-table key with its values); never
// throws.
[[nodiscard]] std::optional<SvgImport> import_svg(std::string_view text, UuidSource& ids,
                                                  Message& error,
                                                  i18n::Language names = i18n::Language::en);

// Scales all geometry about the origin, for the two-point scale confirmation (FR-IMP-01).
void rescale(std::vector<pattern::Piece>& pieces, double factor);

// Moves all geometry of imported pieces, which mirror nothing yet.
void translate(std::vector<pattern::Piece>& pieces, pattern::Vec2 offset);

// The factor that makes the distance from `a` to `b` equal `real_distance_mm`; nullopt when the
// points coincide or the distance is not a positive finite number.
[[nodiscard]] std::optional<double> scale_factor(pattern::Vec2 a, pattern::Vec2 b,
                                                 double real_distance_mm);

// The project's pieces as an SVG in millimetres: one group per piece with the stitch line,
// holes, internal lines, grainline (with arrowhead), notches and the piece name. Each element
// carries `data-fuail-role` (outline, hole, the internal line's kind, grainline or notch; a
// notch also `data-fuail-kind`), so import_svg reads it back as the same parts.
[[nodiscard]] std::string export_svg(const pattern::Project& project);

} // namespace fuail::io
