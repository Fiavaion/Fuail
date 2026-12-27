// Where a fabric's print falls on a piece (FR-VIS-02, ADR 0011): the texture coordinates of the
// viewports and the exports.
#pragma once

#include <fuail/core/pattern.hpp>

namespace fuail::fabric {

// The print's frame on a piece, in pattern space.
struct PrintFrame {
    pattern::Vec2 origin;  // mm
    pattern::Vec2 across;  // unit: the image's x axis
    pattern::Vec2 along;   // unit: its y axis, upwards
    double width_mm = 1.0; // of the image on the cloth
};

// The fabric's print on `piece`, as the project places it: from the grainline's start (without
// one, the middle of the outline's bounding box and the y axis), moved, turned and scaled by the
// piece's Print if it has one.
[[nodiscard]] PrintFrame print_frame(const pattern::Project& project, const pattern::Piece& piece);

// A pattern point in the print: x from the image's left edge, y up from its bottom edge, both in
// widths of the image. Whole numbers are repeats across; up it, the image's height over its width.
[[nodiscard]] pattern::Vec2 print_point(const PrintFrame& frame, pattern::Vec2 point_mm);

// What a piece is cut from: its assigned fabric, or the default.
[[nodiscard]] const Fabric& fabric_of(const pattern::Project& project, const Uuid& piece);

} // namespace fuail::fabric
