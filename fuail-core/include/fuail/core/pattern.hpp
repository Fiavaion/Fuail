// The pattern model: pieces, outlines, internal lines and marks (ADR 0002, FR-PAT-01, FR-PAT-03,
// FR-PAT-08, FR-IMP-07). The pattern is the source of truth (D8); everything is millimetres in
// one 2D layout space with y up (D10).
#pragma once

#include <fuail/core/fabric.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/uuid.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::pattern {

// The largest coordinate a valid project holds, in mm (10 km, far beyond any pattern). Bounding
// coordinates keeps every area and length finite.
inline constexpr double max_coordinate = 1e7;

struct Vec2 {
    double x = 0.0;
    double y = 0.0;

    friend bool operator==(const Vec2&, const Vec2&) = default;
};

inline Vec2 operator+(Vec2 a, Vec2 b) {
    return {a.x + b.x, a.y + b.y};
}
inline Vec2 operator-(Vec2 a, Vec2 b) {
    return {a.x - b.x, a.y - b.y};
}
inline Vec2 operator*(double s, Vec2 a) {
    return {s * a.x, s * a.y};
}
inline double dot(Vec2 a, Vec2 b) {
    return a.x * b.x + a.y * b.y;
}
inline double cross(Vec2 a, Vec2 b) {
    return a.x * b.y - a.y * b.x;
}

enum class SegmentKind : std::uint8_t { line, cubic };

// A point on an outline or path, and the segment that starts at it and runs to the next node
// (on a closed loop the last node's segment returns to the first).
struct Node {
    Uuid id;
    Vec2 position;
    SegmentKind segment = SegmentKind::line;
    Vec2 handle_out; // cubic only: the control point after this node
    Vec2 handle_in;  // cubic only: the control point before the next node
    // Outline nodes only: seam allowance of the segment from this node, mm (FR-PAT-06).
    double seam_allowance = 0.0;

    friend bool operator==(const Node&, const Node&) = default;
};

// Internal lines and shapes (FR-PAT-03). `region` paths are closed (interfacing, pockets).
enum class PathKind : std::uint8_t { mark, fold, pleat, placement, region };

struct Path {
    Uuid id;
    PathKind kind = PathKind::mark;
    bool closed = false;
    std::vector<Node> nodes; // at least 2

    friend bool operator==(const Path&, const Path&) = default;
};

// A hole cut out of a piece: a closed loop, stored clockwise.
struct Hole {
    Uuid id;
    std::vector<Node> nodes;

    friend bool operator==(const Hole&, const Hole&) = default;
};

enum class PointKind : std::uint8_t { drill, mark };

struct InternalPoint {
    Uuid id;
    Vec2 position;
    PointKind kind = PointKind::drill;

    friend bool operator==(const InternalPoint&, const InternalPoint&) = default;
};

enum class NotchKind : std::uint8_t { slit, v };

// A notch on the outline edge that starts at node `edge`, at an arc-length fraction along it.
struct Notch {
    Uuid id;
    Uuid edge;
    double fraction = 0.0; // [0, 1]
    NotchKind kind = NotchKind::slit;

    friend bool operator==(const Notch&, const Notch&) = default;
};

// A dart cut into the outline: three consecutive outline nodes (FR-PAT-04). The legs are the
// segments leg_a -> apex and apex -> leg_b; sewing closes them.
struct Dart {
    Uuid id;
    Uuid leg_a;
    Uuid apex;
    Uuid leg_b;

    friend bool operator==(const Dart&, const Dart&) = default;
};

// The warp direction, from start to end (FR-PAT-08).
struct Grainline {
    Vec2 start;
    Vec2 end;

    friend bool operator==(const Grainline&, const Grainline&) = default;
};

// A linked symmetric pair (FR-PAT-05): a piece kept as the mirror image of partner in the line
// axis_start-axis_end. Both pieces of a pair carry it, naming each other, with the same axis.
// Every identity in one piece is the other's XOR-ed with the two pieces' ids XOR-ed together.
struct Symmetry {
    Uuid partner;
    Vec2 axis_start;
    Vec2 axis_end;

    friend bool operator==(const Symmetry&, const Symmetry&) = default;
};

struct Piece {
    Uuid id;
    std::string name;
    int quantity = 1;          // pieces to cut
    std::vector<Node> outline; // the stitch line: closed, anticlockwise, at least 2 nodes
    std::vector<Hole> holes;
    std::vector<Path> internals;
    std::vector<InternalPoint> points;
    std::vector<Notch> notches;
    std::vector<Dart> darts;
    std::optional<Grainline> grainline;
    std::optional<Uuid> fold_edge; // a straight outline edge cut on the fold
    std::optional<Symmetry> symmetry;

    friend bool operator==(const Piece&, const Piece&) = default;
};

// A raster image shown 1:1 behind the pattern for tracing (FR-IMP-07). The image file lives in
// the project container under `image`.
struct Background {
    Uuid id;
    std::string image;
    Vec2 origin; // where the image's bottom-left corner sits, mm
    double mm_per_pixel = 1.0;
    double rotation_degrees = 0.0; // anticlockwise about `origin`
    double opacity = 1.0;
    bool locked = true;
    bool visible = true;

    friend bool operator==(const Background&, const Background&) = default;
};

// A place on a piece's outline, on a hole, or on an internal path: the UUID of the node that starts
// the segment, and an arc-length fraction along that segment (ADR 0002).
struct EdgePoint {
    Uuid edge;
    double fraction = 0.0;

    friend bool operator==(const EdgePoint&, const EdgePoint&) = default;
};

// One stretch of a piece's outline, of a hole, or of one internal path, sewn as part of a seam
// (FR-SEW-01, FR-SEW-02; ADR 0003). It covers the loop or path from `from` to `to` in the loop's
// own direction: on a closed loop it may run past node 0, and a `to` at the same place as `from`
// covers the whole loop. `from.fraction` is in [0, 1) and `to.fraction` in (0, 1]. Dart legs inside
// the stretch are not sewn (the dart is closed first); a run never ends on a dart leg or touches
// the fold edge. `reversed` sews the stretch from `to` back to `from`.
struct SeamRun {
    Uuid piece;
    EdgePoint from;
    EdgePoint to;
    bool reversed = false;

    friend bool operator==(const SeamRun&, const SeamRun&) = default;
};

// A seam (FR-SEW-01 to 03): side `a` sewn to side `b`. Each side is one or more runs, sewn one
// after the other; the sides are matched by arc length, so unequal lengths gather or ease. No two
// runs of one seam overlap.
struct Seam {
    Uuid id;
    std::vector<SeamRun> a;
    std::vector<SeamRun> b;

    friend bool operator==(const Seam&, const Seam&) = default;
};

// A fabric of the project (FR-FAB-02): the content of a .fufab file and the UUID that assignments
// name. Projects carry copies, so they open the same on any machine.
struct ProjectFabric {
    Uuid id;
    fabric::Fabric fabric;

    friend bool operator==(const ProjectFabric&, const ProjectFabric&) = default;
};

struct Project {
    std::vector<Piece> pieces;
    std::vector<Background> backgrounds;
    std::vector<Seam> seams;
    std::vector<ProjectFabric> fabrics;
    // Piece UUID to fabric UUID (FR-FAB-02). A piece without an entry is cut from the default
    // fabric, the calico preset (ADR 0003).
    std::map<Uuid, Uuid> assignments;

    friend bool operator==(const Project&, const Project&) = default;
};

// Finds a node of a piece's outline; nullptr if absent.
[[nodiscard]] const Node* find_outline_node(const Piece& piece, const Uuid& id);
[[nodiscard]] Piece* find_piece(Project& project, const Uuid& id);
[[nodiscard]] const Piece* find_piece(const Project& project, const Uuid& id);

// Checks every rule of ADRs 0002 and 0003 and docs/formats/project.md: finite numbers, unique
// UUIDs, valid references, winding, non-degenerate outlines, names and image paths in valid UTF-8,
// seam runs, fabric values and assignments. Returns the first problem found.
[[nodiscard]] std::optional<Message> validate(const Project& project);

// True when 	ext is well-formed UTF-8 (no overlong forms, surrogates or code points past
// U+10FFFF), the encoding project.json requires.
[[nodiscard]] bool is_utf8(std::string_view text);

} // namespace fuail::pattern
