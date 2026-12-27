// Where seam runs lie on a piece (FR-SEW-01 to 03, ADR 0003): the loop or path a run is on, and
// the stretches of segments it sews. Millimetres (D10).
#pragma once

#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace fuail::pattern {

// An outline, hole or internal path of a piece, as seams see it.
struct Track {
    Uuid id; // the piece's UUID for its outline; otherwise the hole's or path's
    std::span<const Node> nodes;
    bool closed = true;
    bool outline = false;
};

// The segment that starts at node `edge`: its track and index in the track's nodes.
struct TrackSegment {
    Track track;
    std::size_t segment = 0;
};

// Finds the segment that starts at node `edge` in the piece's outline, holes or internal paths;
// nullopt if there is none (an unknown node, or the last node of an open path).
[[nodiscard]] std::optional<TrackSegment> find_segment(const Piece& piece, const Uuid& edge);

// A stretch of one segment, between arc-length fractions from < to.
struct SegmentSpan {
    std::size_t segment = 0;
    double from = 0.0;
    double to = 1.0;
};

// The stretches a run covers, in the track's own direction from run.from to run.to (whatever
// run.reversed says), leaving out whole dart legs on the outline. Nullopt when the run's ends are
// not on one track of the piece, a fraction is out of range, or on an open path `to` does not come
// after `from`. Does not check darts or the fold edge (validate() does).
[[nodiscard]] std::optional<std::vector<SegmentSpan>> covered_spans(const Piece& piece,
                                                                    const SeamRun& run);

// The sewn length of those stretches, mm.
[[nodiscard]] double spans_length(const Track& track, std::span<const SegmentSpan> spans);

// What a seam measures (FR-SEW-03, FR-SEW-04; ADR 0003), mm.
struct SeamMeasure {
    double length_a = 0.0; // side a's sewn length, darts excluded
    double length_b = 0.0;
    double mismatch = 0.0; // length_a - length_b: above 0 side a is gathered or eased onto b
    // The two sides are paired by normalised arc length in sewing order. The seam is twisted when
    // some paired stretches of outline or hole have the cloth on the same side of their sewing
    // directions, joining the outside of one piece to the inside of the other. Internal lines
    // have cloth on both sides and are never twisted, nor are seams between layers: the same side
    // there lays one piece over the other, as a lining on its shell. Nor are seams pressed flat
    // (180 degrees), where the two sides lie one on the other: a collar's fall on its stand may
    // show its own right side or carry the stand's round. In a piece with folds pressed flat, two
    // runs of its own are judged by where the folds bring them (ADR 0014).
    bool twisted = false;
};

// Measures a seam of a valid project; nullopt if one of its runs is not valid.
[[nodiscard]] std::optional<SeamMeasure> measure_seam(const Project& project, const Seam& seam);

// A notch met while walking a seam (FR-PAT-09): how far from the seam's start it lies along each
// side, mm. The other side is missing where no notch there matches it.
struct WalkedNotch {
    std::optional<double> a;
    std::optional<double> b;
};

// Walks the two sides of a seam against each other from its start, as with paper pieces: every
// notch on the sewn stretches, matched with the one nearest to it on the other side by its share
// of the side's length, in sewing order. Empty for a seam that does not measure.
[[nodiscard]] std::vector<WalkedNotch> walk_seam(const Project& project, const Seam& seam);

// Keeps seams and elastics on their stretch after an edit (ADRs 0003, 0007), given the project
// before and after it. A run end whose segment no longer exists, or now ends at another node (split
// or merged, also on a rebuilt symmetric partner), moves to the place on its track nearest to where
// it was, searched on the segments between the nearest nodes either side of its old segment that
// still exist. An end landing on a node is written in the allowed form (`from` at fraction 0 of the
// segment after it, `to` at fraction 1 of the one before). Runs whose piece, hole or internal
// path is gone, or whose stretch collapsed, are removed, and so are seams left with an empty
// side and elastics whose run went. Runs on pieces or segments that `before` did not have are
// left as they are.
void reanchor_seams(const Project& before, Project& next);

} // namespace fuail::pattern
