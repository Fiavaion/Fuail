// The drafting tools: slash and spread, fullness, pleats and tucks (FR-PAT-09, FR-SEW-11).
// Millimetres throughout, y up.
#pragma once

#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace fuail::pattern {

// Why a tool refused; the command turns it into a message naming the argument at fault.
enum class DraftFault : std::uint8_t {
    none,
    from,  // not a place to cut from: a dart, the fold, or not on the outline
    to,    // the same for the other end
    line,  // the line does not run through the cloth from one end to the other
    width, // too wide for the length of the line, or for the spacing
    paint, // the painted maps would grow too large
};

// A cut across a piece, from one place on its outline to another, opened by moving the cloth to
// its right (looking along the line) away. An end opened by 0 is a hinge.
struct Slash {
    EdgePoint from;
    EdgePoint to;
    double open_from = 0.0;
    double open_to = 0.0;
    // New nodes: the line's ends, then the far side of the opening at each.
    std::array<Uuid, 4> ids{};
};

// Where the opening lies afterwards: `near` is the side that stayed.
struct Opening {
    Vec2 near_from;
    Vec2 near_to;
    Vec2 far_from;
    Vec2 far_to;
    Uuid gap_from; // the new edges across the opening; nil at a hinge
    Uuid gap_to;
};

// Slashes and spreads. Every edge the line does not cut keeps its shape, and what lies on the
// cloth goes with it: marks, darts, seams, pins, tacks and paint, on a linked partner too.
// On success `before`, the project that seams are later compared with, becomes the result.
DraftFault slash(Project& before, Project& project, const Uuid& piece, const Slash& cut,
                 Opening* opening = nullptr);

// Spreads a piece evenly between two of its edges with `count` slashes; the openings add up to
// open_from along edge `from` and open_to along edge `to`. Four ids for each slash.
DraftFault add_fullness(Project& before, Project& project, const Uuid& piece, const Uuid& from,
                        const Uuid& to, int count, double open_from, double open_to,
                        std::span<const Uuid> ids);

enum class PleatKind : std::uint8_t { knife, box, inverted, tuck };

// Pleats or tucks along parallel lines. The first line runs from `from`, on the edge where the
// pleats are held, to `to`; the others follow to its right. Each folds under by `depth_mm`.
struct Pleats {
    PleatKind kind = PleatKind::knife;
    EdgePoint from;
    EdgePoint to;
    int count = 1;
    double depth_mm = 20.0;
    double spacing_mm = 40.0; // from one pleat to the next, as they lie folded
    bool turned = false;      // knife pleats only: the folds point the other way
    double strength = 2.0;    // of the pressed folds: the bending multiplier
    std::optional<double>
        stitched_mm; // tucks only: how far they are sewn; the whole length if absent
};

// How many new ids one pleat needs.
[[nodiscard]] std::size_t ids_per_pleat(PleatKind kind);

// Opens the piece at each line and adds the fold lines and the sewing that holds the folds.
DraftFault add_pleats(Project& before, Project& project, const Uuid& piece, const Pleats& pleats,
                      std::span<const Uuid> ids);

} // namespace fuail::pattern
