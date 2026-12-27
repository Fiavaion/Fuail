// Evaluation of pattern segments and loops (FR-PAT-01, FR-PAT-07): points, lengths, areas,
// flattening. Millimetres throughout.
#pragma once

#include <fuail/core/pattern.hpp>

#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace fuail::pattern {

// The segment from `from` to `to`, as the four Bézier control points (a line is a cubic with
// its handles on the line, at thirds).
struct Cubic {
    Vec2 p0, p1, p2, p3;
};
[[nodiscard]] Cubic segment_curve(const Node& from, const Node& to);

[[nodiscard]] Vec2 point_at(const Cubic& c, double t);
[[nodiscard]] Vec2 derivative_at(const Cubic& c, double t);
// Splits at t by de Casteljau: the two halves.
[[nodiscard]] std::pair<Cubic, Cubic> split(const Cubic& c, double t);

// Arc length, to about 1e-9 relative.
[[nodiscard]] double length(const Cubic& c);
// Arc length from t = 0 to t.
[[nodiscard]] double length_to(const Cubic& c, double t);
// The Bézier parameter at an arc-length fraction in [0, 1].
[[nodiscard]] double parameter_at_fraction(const Cubic& c, double fraction);

// The point of a segment nearest to p: its Bézier parameter and its distance from p. A line is
// solved exactly; a curve by a coarse scan and a golden-section search, to about 1e-11 in t.
struct Nearest {
    double t = 0.0;
    double distance = 0.0;
};
[[nodiscard]] Nearest nearest_point(const Cubic& c, SegmentKind kind, Vec2 p);

// Segment i of a closed loop runs from nodes[i] to nodes[(i + 1) % size]; of an open path,
// from nodes[i] to nodes[i + 1].
[[nodiscard]] Cubic loop_segment(std::span<const Node> nodes, std::size_t i);
// Total length of a closed loop.
[[nodiscard]] double loop_length(std::span<const Node> nodes);

// Signed area enclosed by a closed loop (anticlockwise positive), exact for cubics.
[[nodiscard]] double signed_area(std::span<const Node> nodes);
// Reverses a closed loop's direction without changing its shape. Node 0 stays first; seam
// allowances move with the stretch of outline they belong to.
void reverse_loop(std::vector<Node>& nodes);

// Polyline approximation of a closed loop, every point within `tolerance` mm of the curve. The
// first point of each segment is included; the loop is not closed by a repeated point.
[[nodiscard]] std::vector<Vec2> flatten_loop(std::span<const Node> nodes, double tolerance);
// The same for an open path (the last node is included).
[[nodiscard]] std::vector<Vec2> flatten_path(std::span<const Node> nodes, double tolerance);

// Whether p lies on the cloth of a piece (ADR 0005): inside its outline and outside its holes, or
// within `tolerance` mm (above 0) of the outline or a hole.
[[nodiscard]] bool piece_contains(const Piece& piece, Vec2 p, double tolerance);

// The bounding box of a piece's outline: of the curves themselves, not their handles.
struct Extent {
    Vec2 low;
    Vec2 high;
};
[[nodiscard]] Extent outline_bounds(const Piece& piece);

// Its centre. The origin of the piece's own frame (ADR 0005).
[[nodiscard]] Vec2 outline_centre(const Piece& piece);

// `v` rotated by `degrees` as extrinsic rotations about the world X, then Y, then Z axes (the
// matrix Rz * Ry * Rx, each angle anticlockwise looking down its positive axis), as placements and
// imported avatars are turned (ADRs 0005, 0007).
[[nodiscard]] Point3 rotate_xyz(Point3 v, Point3 degrees);
// The degrees that turn the X, Y and Z axes onto x, y and z, which are of unit length and at right
// angles, right-handed: rotate_xyz()'s inverse.
[[nodiscard]] Point3 turn_of(Point3 x, Point3 y, Point3 z);

// Where pattern-space point p of a piece starts in 3D, mm (ADR 0005). With `centre` the piece's
// outline_centre(), the local point (x, y) = p - centre is placed at (x, y, 0), the right side of
// the cloth facing +Z. With a wrap radius R it is bent onto a vertical cylinder first:
// x' = R sin(x / R), z' = R cos(x / R) - R, so the centre stays at the origin and the sides curve
// back towards -Z (round a body behind the piece), keeping lengths along x. With a bend {h, R}
// the part above local height h then turns back over a horizontal axis: for y > h, with
// s = y - h, y' = h + R sin(s / R) and z' = z - R (1 - cos(s / R)), so it is continuous at h,
// curves towards -Z (over the top of a body behind the piece) and keeps lengths along y; a point
// pi R / 2 above h lies R above h and R behind. It is then rotated by rotation_deg as extrinsic
// rotations about the world X, then Y, then Z axes (the matrix Rz * Ry * Rx, each angle
// anticlockwise looking down its positive axis), then translated by position_mm.
// `lift` puts the point that far, mm, off the piece's own surface, towards its right side.
[[nodiscard]] Point3 place_point(const Placement& placement, Vec2 centre, Vec2 p,
                                 double lift = 0.0);
// The same, finding the piece's centre (once per call: pass the centre for many points).
[[nodiscard]] Point3 place_point(const Piece& piece, const Placement& placement, Vec2 p);

} // namespace fuail::pattern
