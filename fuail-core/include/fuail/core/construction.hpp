// Pattern construction helpers: the cut line from seam allowances (FR-PAT-06), measuring along
// the outline (FR-PAT-07), mirroring (FR-PAT-05) and snapping (FR-PAT-12). Millimetres
// throughout, y up.
#pragma once

#include <fuail/core/geometry.hpp>
#include <fuail/core/pattern.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace fuail::pattern {

// The cut line: the stitch line moved outward by each edge's seam allowance, as a closed
// anticlockwise polyline within `tolerance` mm of the exact offset. Corners are mitred, as a
// pattern cutter extends two seam allowances until they meet; a mitre longer than four times
// the larger allowance is cut square (bevelled). Inside corners are trimmed where the two
// offsets cross. An outline with no seam allowance gives its own flattened stitch line.
[[nodiscard]] std::vector<Vec2> cut_line(const Piece& piece, double tolerance = 0.05);

// The closest point of a segment to `p`: its Bézier parameter and distance.
struct Closest {
    double t = 0.0;
    double distance = 0.0;
};
[[nodiscard]] Closest closest_point(const Cubic& c, Vec2 p);

// A place on an outline: the edge that starts at node `edge`, and an arc-length fraction.
struct EdgePosition {
    Uuid edge;
    double fraction = 0.0;
};

// Arc length along the outline, anticlockwise, from `from` to `to`; nullopt if either edge is
// not on the outline. Going all the way round from a position to itself gives 0.
[[nodiscard]] std::optional<double> outline_distance(const Piece& piece, EdgePosition from,
                                                     EdgePosition to);

// Reflection of `p` in the line through `a` and `b` (a != b).
[[nodiscard]] Vec2 reflect(Vec2 p, Vec2 a, Vec2 b);

// A mirror image of `piece` in the line a–b, with every UUID XOR-ed with `mask` (whose version
// and variant bits are zero, so the results are still version 4 UUIDs, and mirroring twice with
// the same mask gives back the original identities). The outline and holes are re-wound so they
// stay anticlockwise and clockwise; darts keep their legs in outline order.
[[nodiscard]] Piece mirrored(const Piece& piece, Vec2 a, Vec2 b, const Uuid& mask);

// `id` with its version and variant bits cleared, for use as a mask.
[[nodiscard]] Uuid uuid_mask(const Uuid& id);
[[nodiscard]] Uuid xor_uuid(const Uuid& a, const Uuid& b);

// --- snapping ----------------------------------------------------------------------------------

enum class SnapKind : std::uint8_t { point, edge, guide, angle, grid };

struct SnapSettings {
    double radius_mm = 3.0; // how close the cursor must be, in pattern millimetres
    bool points = true;     // outline nodes, internal-line nodes, internal points
    bool edges = true;      // the nearest place on an outline edge
    bool grid = false;
    double grid_mm = 10.0;
    // Angle snapping from `from`: the direction is rounded to a multiple of `angle_step_degrees`.
    std::optional<Vec2> from;
    double angle_step_degrees = 15.0;
    std::vector<double> vertical_guides;   // x positions, mm
    std::vector<double> horizontal_guides; // y positions, mm
};

struct Snap {
    Vec2 position;
    SnapKind kind = SnapKind::point;
    // For point and edge snaps: the piece, and the node (point snaps) or edge (edge snaps).
    Uuid piece;
    Uuid target;
    double fraction = 0.0; // edge snaps: the arc-length fraction along `target`
};

// Where the cursor snaps to, if anywhere. Points win over edges, edges over guides, guides over
// angles, angles over the grid; within a kind, the nearest wins.
[[nodiscard]] std::optional<Snap> snap(const Project& project, Vec2 cursor,
                                       const SnapSettings& settings);

} // namespace fuail::pattern
