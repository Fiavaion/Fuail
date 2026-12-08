// Seams in the pattern window (FR-SEW-01 to 04; ADR 0003): where a run lies, in sewing order, for
// drawing seam lines and the ticks that pair the two sides; runs from what the Sew tool picked;
// and seam numbers. The Sew tool's input handling is Editor members, in seams.cpp. No UI library.
#pragma once

#include "editor.hpp"

#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace fuail::app::editor {

// Where the two sides of a seam are tied together on screen, as fractions of each side's length.
inline constexpr std::array<double, 5> seam_ticks{0.0, 0.25, 0.5, 0.75, 1.0};
// Points per segment stretch when drawing (and hit-testing) a seam line.
inline constexpr int seam_samples = 16;

// Points along a run in sewing order (from `to` back to `from` when reversed): `samples` + 1 per
// stretch of a segment it covers. Empty for a run that is not valid on the piece.
[[nodiscard]] std::vector<Vec2> run_points(const pattern::Piece& piece, const pattern::SeamRun& run,
                                           int samples);

// The place at fraction `s` (0 to 1) of a run's sewn length, in sewing order; nullopt for a run
// that is not valid on the piece.
[[nodiscard]] std::optional<Vec2> run_point(const pattern::Piece& piece,
                                            const pattern::SeamRun& run, double s);

// The place at fraction `s` of a seam side's sewn length, its runs sewn one after the other, as
// the two sides are paired (ADR 0003); nullopt when a run is not valid.
[[nodiscard]] std::optional<Vec2> side_point(const pattern::Project& project,
                                             std::span<const pattern::SeamRun> side, double s);

// A run sewing the whole segment that starts at node `edge`.
[[nodiscard]] pattern::SeamRun whole_segment(const Uuid& piece, const Uuid& edge);

// A run between two places on one track of the piece (outline, hole or internal line), sewn from
// `start` towards `end`; nullopt when they are on different tracks or at the same place.
[[nodiscard]] std::optional<pattern::SeamRun> free_run(const pattern::Piece& piece,
                                                       const EdgeHit& start, const EdgeHit& end);

// The seam's number as shown, counting from 1 in project order; 0 if there is no such seam.
[[nodiscard]] std::size_t seam_number(const pattern::Project& project, const Uuid& seam);

// The seams with a run on the piece, in project order.
[[nodiscard]] std::vector<const pattern::Seam*> seams_on_piece(const pattern::Project& project,
                                                               const Uuid& piece);

// Whether a seam's difference in length (mm) is worth showing: 0.05 mm or more either way.
[[nodiscard]] bool shows_mismatch(double mismatch_mm);

// A rectangle on screen, in pixels.
struct ScreenBox {
    Vec2 min;
    Vec2 max;
};

// Where a seam's label goes: its box and, when the box is moved well away from the seam, the
// place on the seam a leader line runs to.
struct LabelPlace {
    ScreenBox box;
    Vec2 anchor;
    bool leader = false;
};

// Where to put a seam's label, `half` its half-size in pixels (its panel included) and `font_px`
// the font size, which carries the UI scale. It goes between the middles of the two sides if
// that place covers nothing in `taken` (piece names, tags, labels placed so far) and is inside the
// canvas; otherwise at the first such place beside either side's line, nearest the middle first,
// then farther out with a leader line. With no such place: nullopt, so the label is left out at
// this zoom, unless `always` (the selected seam, or one whose label carries a warning such as
// "twisted"): then the place inside the canvas that covers least. Also nullopt when a side is
// not valid.
[[nodiscard]] std::optional<LabelPlace>
place_seam_label(const pattern::Project& project, const pattern::Seam& seam, const View& view,
                 Vec2 half, double font_px, std::span<const ScreenBox> taken, bool always);

} // namespace fuail::app::editor
