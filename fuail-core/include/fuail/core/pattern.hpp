// The pattern model: pieces, outlines, internal lines and marks (ADR 0002, FR-PAT-01, FR-PAT-03,
// FR-PAT-08, FR-IMP-07). The pattern is the source of truth (D8); everything is millimetres in
// one 2D layout space with y up (D10).
#pragma once

#include <fuail/core/fabric.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace fuail::pattern {

// The largest coordinate a valid project holds, in mm (10 km, far beyond any pattern). Bounding
// coordinates keeps every area and length finite.
inline constexpr double max_coordinate = 1e7;

// The most pieces of one kind to cut.
inline constexpr int max_quantity = 1000;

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
    Vec2 handle_out{}; // cubic only: the control point after this node
    Vec2 handle_in{};  // cubic only: the control point before the next node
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
    // `fold` paths only (FR-SEW-07, ADR 0007): the rest angle, degrees, and the bending multiplier
    // of the hinges along the path.
    std::optional<double> fold_angle_deg{};
    std::optional<double> fold_strength{};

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
    // Welded seams keep bending continuous across the seam while draping (FR-SEW-05).
    bool welded = false;
    // FR-SEW-06 (ADR 0007): a multiplier on the membrane stiffness of the triangles and the bending
    // of the hinges that touch the seam line; and, on a welded seam only, the rest angle and
    // bending multiplier of the hinges across it.
    double stiffness = 1.0;
    std::optional<double> fold_angle_deg{};
    std::optional<double> fold_strength{};

    friend bool operator==(const Seam&, const Seam&) = default;
};

// A fabric of the project (FR-FAB-02): the content of a .fufab file and the UUID that assignments
// name. Projects carry copies, so they open the same on any machine.
struct ProjectFabric {
    Uuid id;
    fabric::Fabric fabric;

    friend bool operator==(const ProjectFabric&, const ProjectFabric&) = default;
};

// A point or angle triple in 3D (ADR 0005). World axes match the avatar runtime: +Y up, +Z the
// body's front, +X the body's left. Millimetres or degrees, as the field says (D10).
struct Point3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    friend bool operator==(const Point3&, const Point3&) = default;
};

// A point of the cloth (ADR 0005, D8): a pattern-space point, mm, inside or on the boundary of
// the piece. Never a mesh vertex.
struct ClothPoint {
    Uuid piece;
    Vec2 point_mm;

    friend bool operator==(const ClothPoint&, const ClothPoint&) = default;
};

// An elastic (FR-SEW-08, ADR 0007) along a stretch of an outline, hole or internal path: its rest
// length is `ratio` of the run's pattern length, and it pulls with `strength_n` newtons at 100%
// stretch. The run follows the seam-run rules; `reversed` has no effect.
struct Elastic {
    Uuid id;
    SeamRun run;
    double ratio = 1.0;
    double strength_n = 20.0;

    friend bool operator==(const Elastic&, const Elastic&) = default;
};

// A pin (FR-SEW-09): holds a cloth point to the world, at `world_mm` when given, otherwise where
// the point starts.
struct Pin {
    Uuid id;
    ClothPoint at;
    std::optional<Point3> world_mm;

    friend bool operator==(const Pin&, const Pin&) = default;
};

// A point of the body, mm, in the body's own frame.
struct BodyPoint {
    Point3 body_mm;

    friend bool operator==(const BodyPoint&, const BodyPoint&) = default;
};

// A tack (FR-SEW-09): joins cloth point `a` to another cloth point or to a body point.
struct Tack {
    Uuid id;
    ClothPoint a;
    std::variant<ClothPoint, BodyPoint> b;

    friend bool operator==(const Tack&, const Tack&) = default;
};

// A bend over a horizontal axis (FR-AVA-06, ADR 0007): the part of a piece above `height_mm` in
// its own frame turns back onto a cylinder of `radius_mm`, as a front folds over the shoulder.
struct Bend {
    double height_mm = 0.0;
    double radius_mm = 0.0;

    friend bool operator==(const Bend&, const Bend&) = default;
};

// Where a piece starts in 3D (ADR 0005), in its own frame: pattern space less the centre of the
// outline's bounding box, so moving a piece in the 2D layout does not move it in 3D. The frame is
// bent round a vertical cylinder of `wrap_radius_mm` when one is given, then over a horizontal
// one by `bend` when one is given, then rotated by `rotation_deg` (extrinsic X, then Y, then Z),
// then translated by `position_mm`. See place_point() in geometry.hpp.
//
// With an `arrangement` (FR-AVA-06, ADR 0007), one of arrangement_names and only on the built-in
// body, position_mm and rotation_deg are offsets in that arrangement point's frame. `layer`
// (FR-SEW-10) orders overlapping pieces: a higher layer starts and stays outside a lower one.
struct Placement {
    Uuid piece;
    Point3 position_mm;
    Point3 rotation_deg;
    std::optional<double> wrap_radius_mm;
    std::optional<Bend> bend{};
    std::optional<std::string> arrangement{};
    int layer = 0;

    friend bool operator==(const Placement&, const Placement&) = default;
};

enum class BodySource : std::uint8_t { builtin, mesh };

enum class Pose : std::uint8_t { a, t, relaxed };

// Where an imported avatar sits (FR-AVA-07): scaled by `scale` about its origin, after the body's
// unit scale, then rotated as placements are (extrinsic X, Y, Z), then moved by position_mm.
struct BodyTransform {
    Point3 position_mm;
    Point3 rotation_deg;
    double scale = 1.0;

    friend bool operator==(const BodyTransform&, const BodyTransform&) = default;
};

// The body the garment drapes on (FR-SIM-03, FR-AVA-01, 02, 05, 07; ADR 0007): the built-in body,
// shaped by its parameters and posed; or a mesh held in the project container under `file`,
// its units scaled to metres by `scale`.
struct Body {
    BodySource source = BodySource::builtin;
    // Built-in only. Parameter name (one of body_parameter_names()) to value, within that
    // parameter's range (body_parameter_range: 0 to 1 for the macros, -1 to 1 for the
    // measurement modifiers); a name that is absent takes the parameter's default.
    std::map<std::string, double> parameters{};
    // Built-in only. Measurement name (one of measurement_names) to the length the user entered
    // for the fit, mm.
    std::map<std::string, double> measurements{};
    Pose pose = Pose::a;                      // built-in only
    std::string file;                         // mesh only: a container member name
    double scale = 0.001;                     // mesh only: to metres; 0.001 for millimetres
    std::optional<BodyTransform> transform{}; // mesh only

    friend bool operator==(const Body&, const Body&) = default;
};

enum class Quality : std::uint8_t { draft, normal, fine };
enum class SolverChoice : std::uint8_t { automatic, cpu };

// Advanced simulation settings (FR-SIM-02): each one given overrides the quality preset's value.
struct SimulationOverrides {
    std::optional<double> particle_distance_mm; // 3 to 30 (FR-SIM-01)
    std::optional<int> substeps;                // 1 to max_substeps
    std::optional<int> iterations;              // 1 to max_iterations
    std::optional<double> gravity_m_s2;         // 0 to max_gravity_m_s2
    std::optional<double> air_damping;          // times each fabric's air drag, 0 to 10
    std::optional<double> global_damping;       // mass-proportional, 1/s, 0 to 100

    friend bool operator==(const SimulationOverrides&, const SimulationOverrides&) = default;
};

inline constexpr int max_substeps = 100;
inline constexpr int max_iterations = 1000;
inline constexpr double max_gravity_m_s2 = 100.0;
inline constexpr double max_air_damping = 10.0;
inline constexpr double max_global_damping_per_s = 100.0;
inline constexpr double max_wrap_radius_mm = 10'000.0;
inline constexpr double max_bend_mm = 10'000.0; // a bend's radius and the size of its height
inline constexpr double max_rotation_deg = 360.0;
inline constexpr double max_body_scale = 1000.0;
inline constexpr double min_body_transform_scale = 0.001;
inline constexpr double max_body_transform_scale = 1000.0;
inline constexpr double max_body_parameter = 1.0; // every parameter's range lies in [-1, 1]
inline constexpr double min_measurement_mm = 1.0;
inline constexpr double max_measurement_mm = 3000.0;
inline constexpr int max_layer = 9;
// Seam stiffness, fold strength and painted values.
inline constexpr double min_multiplier = 0.05;
inline constexpr double max_multiplier = 20.0;
inline constexpr double max_fold_angle_deg = 180.0;
inline constexpr double min_mm_per_texel = 0.1;
inline constexpr double max_mm_per_texel = 1000.0;
inline constexpr std::uint32_t max_map_side = 8192; // texels
inline constexpr double max_interfacing_multiplier = 1000.0;
inline constexpr double max_interfacing_g_m2 = 2000.0;
inline constexpr double max_interfacing_mm = 10.0;
inline constexpr double min_elastic_ratio = 0.3;
inline constexpr double max_elastic_ratio = 1.0;
inline constexpr double max_elastic_strength_n = 1000.0;

// The body measurements of FR-AVA-02, as project.json and .fubody files name them
// (docs/formats/measurements.md).
inline constexpr std::array<std::string_view, 15> measurement_names{
    "height",         "bust",  "underbust", "waist", "high_hip",   "hip",
    "shoulder_width", "neck",  "bicep",     "wrist", "arm_length", "back_waist_length",
    "inseam",         "thigh", "calf"};

// The arrangement points of the built-in body (FR-AVA-06, ADR 0007).
inline constexpr std::array<std::string_view, 13> arrangement_names{
    "front_bodice", "back_bodice", "side_l",    "side_r", "upper_arm_l",
    "upper_arm_r",  "forearm_l",   "forearm_r", "collar", "waist_front",
    "waist_back",   "thigh_l",     "thigh_r"};

// Supported avatar mesh formats, by the member's extension, compared ignoring case (FR-AVA-07).
inline constexpr std::array<std::string_view, 4> body_mesh_extensions{".obj", ".gltf", ".glb",
                                                                      ".fbx"};

// FR-SIM-08, FR-SIM-11.
struct Simulation {
    Quality quality = Quality::normal;
    SolverChoice solver = SolverChoice::automatic;
    SimulationOverrides overrides;

    friend bool operator==(const Simulation&, const Simulation&) = default;
};

// How the garment is set up for draping (ADR 0005).
struct Scene {
    std::vector<Placement> placements; // at most one per piece
    Body body;
    Simulation simulation;
    std::vector<Uuid> frozen; // pieces held still (FR-SIM-06)

    friend bool operator==(const Scene&, const Scene&) = default;
};

// A painted property (FR-PNT-01, ADR 0009): what a map multiplies.
enum class Channel : std::uint8_t {
    stretch_warp,
    stretch_weft,
    shear,
    bending_warp,
    bending_weft,
    density,
    thickness,
    friction, // against the body and against cloth
    damping,
    shrink,     // the rest lengths, in both directions
    pin_weight, // above 1, how firmly the cloth is held where it starts
};

// The channels as project.json, map file names and commands name them, in the enum's order.
inline constexpr std::array<std::string_view, 11> channel_names{
    "stretch_warp", "stretch_weft", "shear",   "bending_warp", "bending_weft", "density",
    "thickness",    "friction",     "damping", "shrink",       "pin_weight"};

// A map's values, row by row from the map's origin. Value v stands for the multiplier
// 20^((v - 32768) / 32767); 0 is never used (ADR 0009, property_maps.hpp).
struct Texels {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint16_t> values;

    friend bool operator==(const Texels&, const Texels&) = default;
};

// One channel painted on one piece (FR-PNT-03, D9, ADR 0009). Texel (i, j) is centred at
// origin + (i + 0.5) mm_per_texel u + (j + 0.5) mm_per_texel v, where u is the x axis turned
// anticlockwise by rotation_degrees and v is u turned a further 90 degrees, or, mirrored, back 90.
struct PropertyMap {
    Uuid piece;
    Channel channel = Channel::stretch_warp;
    Vec2 origin;
    double rotation_degrees = 0.0;
    bool mirrored = false;
    double mm_per_texel = 2.0;
    // Shared between copies of a project and never changed in place. Null only between reading
    // project.json and loading the map's image from the container.
    std::shared_ptr<const Texels> texels{};

    friend bool operator==(const PropertyMap& a, const PropertyMap& b) {
        const bool same = a.texels == b.texels ||
                          (a.texels != nullptr && b.texels != nullptr && *a.texels == *b.texels);
        return same && a.piece == b.piece && a.channel == b.channel && a.origin == b.origin &&
               a.rotation_degrees == b.rotation_degrees && a.mirrored == b.mirrored &&
               a.mm_per_texel == b.mm_per_texel;
    }
};

// What an interfacing does to the cloth it is fused or sewn to (FR-PNT-05): multipliers on its
// stiffness, and the weight and thickness it adds.
struct InterfacingValues {
    double stretch_warp = 1.0;
    double stretch_weft = 1.0;
    double shear = 1.0;
    double bending_warp = 1.0;
    double bending_weft = 1.0;
    double added_g_m2 = 0.0;
    double added_mm = 0.0;

    friend bool operator==(const InterfacingValues&, const InterfacingValues&) = default;
};

// Interfacing on a whole piece, or inside one of its closed `region` paths.
struct Interfacing {
    Uuid id;
    Uuid piece;
    std::optional<Uuid> region;
    std::string name;
    InterfacingValues values;

    friend bool operator==(const Interfacing&, const Interfacing&) = default;
};

// Where a fabric's print lies on one piece (FR-VIS-02, ADR 0011). The print starts at the piece's
// grainline (its start, or the middle of the outline's bounding box without one) and runs with
// the grain, so it follows the piece when it is moved or turned; this moves it from there.
struct Print {
    Uuid piece;
    Vec2 offset_mm;                // across the grain and along it
    double rotation_degrees = 0.0; // anticlockwise, seen on the right side
    double scale = 1.0;            // times the fabric's print width

    friend bool operator==(const Print&, const Print&) = default;
};

// Movement (FR-MOT-01 to 04, 07): what the body walks in, step after step.
// A recording brought into the project, held in its container under `file`, with the bone that
// moves each part of the body (motion::part_name() to the recording's own name). It may still lack
// some; then it cannot be played yet.
struct Recording {
    Uuid id;
    std::string name;
    std::string file;
    std::map<std::string, std::string> bones;

    friend bool operator==(const Recording&, const Recording&) = default;
};

// One step: a clip of the library by its id (motion::library()), or one of the recordings.
struct MotionStep {
    Uuid id;
    std::string clip; // empty for a recording
    std::optional<Uuid> recording{};
    double seconds = 0.0;
    double from_s = 0.0;  // recordings only: where in it to begin
    bool repeats = false; // recordings only: its last frame is its first, further on

    friend bool operator==(const MotionStep&, const MotionStep&) = default;
};

struct Movement {
    std::vector<Recording> recordings{};
    std::vector<MotionStep> steps{};
    double fade_s = 0.4; // from one step to the next
    int fps = 30;        // one of frame_rates

    friend bool operator==(const Movement&, const Movement&) = default;
};

inline constexpr std::array<int, 4> frame_rates{24, 25, 30, 60};
inline constexpr double max_fade_s = 2.0;
inline constexpr double min_step_s = 0.1;
inline constexpr double max_step_s = 600.0;
inline constexpr double max_from_s = 36'000.0;
inline constexpr std::size_t max_motion_steps = 100;
// Compared ignoring case.
inline constexpr std::array<std::string_view, 2> recording_extensions{".bvh", ".fbx"};

inline constexpr double min_print_scale = 0.01;
inline constexpr double max_print_scale = 100.0;

struct Project {
    std::vector<Piece> pieces;
    std::vector<Background> backgrounds;
    std::vector<Seam> seams;
    std::vector<ProjectFabric> fabrics;
    // Piece UUID to fabric UUID (FR-FAB-02). A piece without an entry is cut from the default
    // fabric, the calico preset (ADR 0003).
    std::map<Uuid, Uuid> assignments;
    std::vector<Pin> pins{};
    std::vector<Tack> tacks{};
    Scene scene{};
    std::vector<Elastic> elastics{};
    std::vector<PropertyMap> maps{}; // at most one per piece and channel
    std::vector<Interfacing> interfacing{};
    std::vector<Print> prints{}; // at most one per piece; none is the print as it starts
    Movement motion{};

    friend bool operator==(const Project&, const Project&) = default;
};

// Finds a node of a piece's outline; nullptr if absent.
[[nodiscard]] const Node* find_outline_node(const Piece& piece, const Uuid& id);
[[nodiscard]] Piece* find_piece(Project& project, const Uuid& id);
[[nodiscard]] const Piece* find_piece(const Project& project, const Uuid& id);

// The built-in body's parameter names (avatar::BodyModel::builtin), read once; empty if the body
// cannot be read.
[[nodiscard]] const std::vector<std::string>& body_parameter_names();
// The range of a built-in body parameter's values, its first and last anchors; nullopt for a
// name the body does not have.
[[nodiscard]] std::optional<std::pair<double, double>> body_parameter_range(std::string_view name);

// Checks a built-in body's parameters, measurements and pose (ADR 0007), as scene.body and
// .fubody files hold them. Problems are "<prefix>.error.bad_value" with a {path} under `path`.
[[nodiscard]] std::optional<Message> validate_body_shape(const Body& body, std::string_view prefix,
                                                         const std::string& path);

// Checks every rule of ADRs 0002, 0003, 0005, 0007 and 0009 and docs/formats/project.md: finite
// numbers, unique UUIDs, valid references, winding, non-degenerate outlines, names and image paths
// in valid UTF-8, seam runs, fabric values, assignments, cloth points inside their pieces, the
// scene and the body, elastics, property maps (with or without their texels) and interfacing.
// Returns the first problem found.
[[nodiscard]] std::optional<Message> validate(const Project& project);

// True when `text` is well-formed UTF-8 (no overlong forms, surrogates or code points past
// U+10FFFF), the encoding project.json requires.
[[nodiscard]] bool is_utf8(std::string_view text);

} // namespace fuail::pattern
