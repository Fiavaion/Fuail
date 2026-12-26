// The pattern window's editing logic (FR-PAT-02 to 08, 11, 12): the document, selection, active
// tool, view and snapping. It takes abstract input (pointer events at pattern positions, key
// presses, typed values) and turns it into named edit commands run through the document, so it
// can be tested without a window. No ImGui, GLFW or Dawn here.
#pragma once

#include "view.hpp"

#include <fuail/core/alterations.hpp>
#include <fuail/core/assist.hpp>
#include <fuail/core/blocks.hpp>
#include <fuail/core/body_file.hpp>
#include <fuail/core/commands.hpp>
#include <fuail/core/construction.hpp>
#include <fuail/core/container.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/fabric_tests.hpp>
#include <fuail/core/image.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fuail::app::editor {

enum class Tool : std::uint8_t {
    select,
    rectangle,
    circle,
    polygon,
    add_point,
    dart,
    slash,
    pleat,
    notch,
    grainline,
    internal_line,
    internal_point,
    hole,
    fold,
    mirror,
    tape,
    sew,
    paint,
};

struct ToolInfo {
    Tool tool;
    const char* name_key; // string-table key of the tool's name
    char shortcut;        // upper-case letter
};

// Every tool, in menu order.
[[nodiscard]] std::span<const ToolInfo> tools();

// Shortcut letters of actions that are not tools.
inline constexpr char toggle_curve_shortcut = 'K';
inline constexpr char unfold_shortcut = 'U';

struct Modifiers {
    bool shift = false; // while pointing: no snapping
    bool ctrl = false;
};

enum class Key : std::uint8_t {
    letter, // with the letter given separately
    escape,
    enter,
    space,
    backspace,
    del,
    tab,
    left,
    right,
    up,
    down,
    zoom_in,
    zoom_out,
    fit_all,
};

enum class SelectionKind : std::uint8_t {
    none,
    piece,
    node,
    edge,
    notch,
    point,
    internal,
    hole,
    seam, // `item` is the seam; `piece` is unused
};

// What is selected. `item` is the node, the edge's start node, the notch, point, internal line,
// hole or seam; for a piece it is unused.
struct Selection {
    SelectionKind kind = SelectionKind::none;
    Uuid piece;
    Uuid item;

    friend bool operator==(const Selection&, const Selection&) = default;
};

// What a stroke of the Paint tool does (FR-PNT-04).
enum class PaintMode : std::uint8_t {
    brush,
    fill,     // the closed region clicked in, or else the whole piece
    gradient, // from one point to another, inside the same area as a fill
};

// Multipliers on the fabric's own values (FR-PNT-02).
struct PaintOptions {
    std::optional<pattern::Channel> channel{}; // nullopt: every stiffness together
    PaintMode mode = PaintMode::brush;
    fabric::BrushOperation operation = fabric::BrushOperation::set;
    double radius_mm = 30.0;
    double hardness = 0.5;
    double strength = 1.0;
    double value = 4.0;      // of the brush and the fill
    double from_value = 6.0; // of the gradient
    double to_value = 1.0;
    bool partner = true; // a stroke is repeated on the piece's linked partner
    bool mirror = false; // and across the piece's own middle, along the grain
};

struct ToolOptions {
    double rectangle_width = 400.0; // mm, for a rectangle placed with one click
    double rectangle_height = 500.0;
    double circle_radius = 100.0;
    double dart_width = 20.0; // along the edge
    // Slash and spread (FR-PAT-09), mm; more than one cut spreads the two edges evenly.
    double open_from = 40.0;
    double open_to = 0.0;
    int cuts = 1;
    // Pleats and tucks (FR-SEW-11), mm. The kind is a name the command knows.
    std::string pleat_kind = "knife";
    int pleats = 3;
    double pleat_depth = 20.0;
    double pleat_spacing = 40.0;
    bool pleats_turned = false;
    pattern::NotchKind notch_kind = pattern::NotchKind::slit;
    pattern::PathKind line_kind = pattern::PathKind::mark;
    pattern::PointKind point_kind = pattern::PointKind::drill;
    bool mirror_linked = true;
    PaintOptions paint{};
};

struct SnapOptions {
    bool points = true;
    bool edges = true;
    bool grid = false;
    bool angle = false; // from the previous point, in 15 degree steps
    double grid_mm = 10.0;

    friend bool operator==(const SnapOptions&, const SnapOptions&) = default;
};

// A tape-measure reading (FR-PAT-07).
struct TapeReading {
    Vec2 start;
    Vec2 end;
    double straight = 0.0;
    // Anticlockwise along the outline, when both ends are on the outline of the same piece.
    std::optional<double> along;
};

// A place on an outline, hole or internal line close to the pointer.
struct EdgeHit {
    Uuid piece;
    Uuid edge; // the start node of the segment
    double fraction = 0.0;
    Vec2 position;
    bool outline = true;
    Uuid owner; // the hole or internal line, when not on the outline
};

// A Bézier handle of the selected segment, shown and dragged with the select tool.
struct Handle {
    Uuid node;       // the node whose segment the handle shapes
    bool out = true; // handle_out (true) or handle_in
    Vec2 position;
    Vec2 anchor; // the node the handle is drawn from
};

// A node of the piece's outline, holes or internal lines; nullptr if absent.
[[nodiscard]] const pattern::Node* find_any_node(const pattern::Piece& piece, const Uuid& id);
// Where a notch sits.
[[nodiscard]] Vec2 notch_position(const pattern::Piece& piece, const pattern::Notch& notch);
// Whether `p` is inside the piece and not in one of its holes.
[[nodiscard]] bool inside_piece(const pattern::Piece& piece, Vec2 p);

// A seam being made with the Sew tool (FR-SEW-01 to 03): the stretches of each side so far.
struct SewDraft {
    std::vector<pattern::SeamRun> a{};
    std::vector<pattern::SeamRun> b{};
    bool on_b = false;     // stretches go to side B
    bool directed = false; // a stretch was dragged, so its sewing direction was chosen

    [[nodiscard]] bool empty() const { return a.empty() && b.empty() && !on_b; }
};

// What is being dragged with the select tool.
enum class DragKind : std::uint8_t {
    none,
    piece,
    node,
    handle_out,
    handle_in,
    notch,
    point,
    background,
};

// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
class Editor {
public:
    Editor();

    // --- document -------------------------------------------------------------------------
    // The committed project.
    [[nodiscard]] const pattern::Project& project() const { return doc_.project(); }
    // What to draw: the project with any drag in progress applied.
    [[nodiscard]] const pattern::Project& display() const;
    [[nodiscard]] bool can_undo() const { return doc_.can_undo(); }
    [[nodiscard]] bool can_redo() const { return doc_.can_redo(); }
    bool undo();
    bool redo();
    // The project differs from the one last opened or saved.
    [[nodiscard]] bool dirty() const { return doc_.project() != saved_; }
    [[nodiscard]] const std::optional<std::string>& path() const { return path_; }
    void new_project();
    std::optional<Message> open(const std::string& path);
    std::optional<Message> save(const std::string& path);
    // What save() writes.
    [[nodiscard]] pattern::ProjectFile contents() const;
    // Opens work that was never saved (FR-PAT-11), which `project` was opened from, if anything:
    // unsaved still, and Save puts it there.
    std::optional<Message> recover(const std::string& file,
                                   const std::optional<std::string>& project);
    // "Piece {number}" in the current language, for new pieces.
    void set_piece_name_format(std::string format) { piece_name_format_ = std::move(format); }

    // --- tools, options, view -------------------------------------------------------------
    [[nodiscard]] Tool tool() const { return tool_; }
    void set_tool(Tool tool);
    ToolOptions& options() { return options_; }
    [[nodiscard]] const ToolOptions& options() const { return options_; }
    SnapOptions& snapping() { return snapping_; }
    [[nodiscard]] const SnapOptions& snapping() const { return snapping_; }
    View& view() { return view_; }
    [[nodiscard]] const View& view() const { return view_; }
    Unit unit = Unit::mm;
    // The radius of a pointer target, in screen pixels (from the font size and UI scale).
    void set_hit_radius(double pixels) { hit_radius_px_ = pixels; }
    [[nodiscard]] double hit_radius_mm() const { return hit_radius_px_ / view_.scale(); }
    // Shows every piece; applied on the next call to fit_if_pending() if the canvas is unknown.
    void fit_all();
    // Fits again too when the canvas has another width and the view is still as the last fit left
    // it, so that no piece is cut off by a narrower panel.
    void fit_if_pending();

    // --- input ----------------------------------------------------------------------------
    void pointer_down(Vec2 at, Modifiers mods = {});
    void pointer_move(Vec2 at, Modifiers mods = {});
    void pointer_up(Vec2 at, Modifiers mods = {});
    // A click with the active tool: pointer_down then pointer_up at the same place.
    void click(Vec2 at, Modifiers mods = {});
    // Returns true when the key was used.
    bool key_press(Key key, Modifiers mods = {}, char letter = 0);

    // --- selection and its numeric properties ---------------------------------------------
    [[nodiscard]] const Selection& selection() const { return selection_; }
    void select(Selection s);
    [[nodiscard]] const pattern::Piece* selected_piece() const;
    // The outline edge of the selection (an edge, or an outline node's outgoing edge).
    [[nodiscard]] std::optional<Uuid> selected_edge() const;
    // The dart whose point or leg is the selected node.
    [[nodiscard]] const pattern::Dart* selected_dart() const;

    bool set_piece_name(const std::string& name);
    bool set_piece_quantity(int quantity);
    bool set_piece_seam_allowance(double mm);
    bool set_edge_seam_allowance(double mm);
    bool set_edge_length(double mm);
    bool set_node_position(Vec2 position);
    bool set_point_position(Vec2 position);
    bool set_notch_fraction(double fraction);
    bool delete_selection();
    bool toggle_curve();
    bool unfold();
    bool clear_fold();
    bool clear_grainline();
    bool unlink();

    // Adds an imported pattern's pieces, to the right of those already here, and the seams between
    // them, as one step.
    bool add_pattern(std::vector<pattern::Piece> pieces,
                     std::vector<pattern::Background> backgrounds = {},
                     std::vector<pattern::Seam> seams = {});
    // Adds a starter block for the body as it is now (FR-PAT-10), to the right of the pieces
    // already here, sewn up and placed. `kind` is the block.add command's.
    bool add_block(std::string_view kind, const pattern::BlockNames& names);
    // A sample garment (FR-APP-06) as a new project, not saved yet; `id` is one of sample_ids().
    void open_sample(std::string_view id);
    // Adds a sample garment to this project, over what is worn already, as one step. The status
    // says so when the body stands in another pose than the garment is arranged for.
    bool add_sample(std::string_view id);
    // Adds pieces traced over a picture, and the picture behind them, as one step. The pieces'
    // coordinates are from the picture's lower left corner. `name` is the file it came from.
    bool add_traced(std::vector<pattern::Piece> pieces, const std::string& name,
                    const Image& picture, double mm_per_pixel);

    // --- pictures behind the pattern (FR-IMP-07; logic in backgrounds.cpp) ----------------------
    // Adds a picture to the project, this wide, with its lower left corner at the origin. `name`
    // is the file it came from. An unlocked picture is dragged with the Select tool.
    bool add_background(const std::string& name, const Image& image, double width_mm);
    // Sets everything about the picture with b's id but which picture it is.
    bool set_background(const pattern::Background& b);
    bool delete_background(const Uuid& id);
    // Resizes the picture so that what the tape last measured is `real_mm` long.
    bool scale_background_by_tape(const pattern::Background& b, double real_mm);
    // The picture's corners in the pattern: lower left, lower right, upper right, upper left.
    [[nodiscard]] std::optional<std::array<Vec2, 4>>
    background_corners(const pattern::Background& b) const;

    // --- seams (FR-SEW-01 to 04; logic in seams.cpp) --------------------------------------------
    // With the Sew tool: a click on an edge adds all of its segment to the current side, a drag
    // along one outline, hole or line adds that stretch (dragged backwards, it is sewn backwards;
    // round a closed outline or hole, the shorter way). If every stretch was clicked, not
    // dragged, side B is sewn the way that leaves the seam untwisted when it is made. Keys: Tab
    // picks an edge, Space adds it, Enter goes on to side B and then makes the seam, Backspace
    // removes the last stretch, Escape cancels.
    [[nodiscard]] const SewDraft& sew_draft() const { return sew_; }
    // The edge picked with Tab, if any.
    [[nodiscard]] const std::optional<EdgeHit>& sew_cursor() const { return sew_cursor_; }
    // Moves an end of a stretch of the draft along its edge (a typed value): `fraction` of the
    // edge's length, in [0, 1) for the start and (0, 1] for the end.
    bool set_draft_fraction(bool side_b, std::size_t index, bool end, double fraction);
    [[nodiscard]] const pattern::Seam* selected_seam() const;
    bool reverse_seam();
    // The seam drawn nearest `at` within the pointer's reach: one of its dashed ties between the
    // sides, or, when `stretches`, one of its sewn stretches. A click selects it with the Sew
    // tool when no seam is being made (stretches and ties) and with the select tool (ties, since
    // a stretch lies on an edge, which the click selects).
    [[nodiscard]] std::optional<Uuid> seam_at(Vec2 at, bool stretches) const;

    // --- painting and interfacing (FR-PNT-01 to 05; ADR 0009; logic in paint.cpp) ---------------
    // A stroke of the Paint tool at points of the cloth, from either window. A brush stroke is
    // shown as it is drawn and becomes one map.stroke when it ends; carried onto another piece, it
    // ends there and a new one starts. A fill is done at once. A gradient is dragged from one
    // point to the other, or takes a click for each. False when the point is on no piece.
    bool paint_down(const pattern::ClothPoint& at);
    void paint_move(const pattern::ClothPoint& at);
    void paint_up();
    [[nodiscard]] bool painting() const { return paint_.has_value(); }
    // The project a running drape follows: the committed one, with a stroke in progress applied.
    [[nodiscard]] const pattern::Project& live() const;
    // The channel the Paint tool's options show: the one painted, or the stiffness along the grain
    // for every stiffness together.
    [[nodiscard]] pattern::Channel painted_channel() const;
    // The line a mirrored stroke is reflected in: through the piece's middle along its grain.
    [[nodiscard]] static std::array<Vec2, 2> middle_line(const pattern::Piece& piece);
    // Takes the paint of the options' channel off the selected piece (map.clear).
    bool clear_paint();
    // Fuses a preset to the selected piece, or, with a closed region selected, inside that.
    bool add_interfacing(std::string_view preset);
    bool set_interfacing(const Uuid& interfacing, std::string_view key, double value);
    bool delete_interfacing(const Uuid& interfacing);

    // --- fabrics (FR-FAB-01, FR-FAB-02; docs/formats/fabric.md; logic in fabrics.cpp) ---------
    // Each adds a copy and returns its UUID, or nullopt with status() set.
    std::optional<Uuid> add_preset_fabric(std::string_view preset, const std::string& name);
    std::optional<Uuid> add_fabric(const fabric::Fabric& fabric);
    // Sets one parameter (a key of fabric_fields()). A value out of its range is refused with
    // "app.fabric.out_of_range". `now_provisional` is true when the edit turned a measured
    // value provisional (docs/formats/fabric.md).
    struct FabricEdit {
        bool done = false;
        bool now_provisional = false;
    };
    FabricEdit set_fabric_parameter(const Uuid& fabric, std::string_view key, double value);
    FabricEdit clear_fabric_bias(const Uuid& fabric);
    // Sets the values a student's readings give, marked as measured on that date and swatch.
    bool measure_fabric(const Uuid& fabric, const std::string& date, const std::string& swatch,
                        const fabric::Readings& readings);
    // Sets the bending stiffness found in a photo of the draped swatch (FR-AI-01), with the weight
    // and thickness it rests on, and keeps the photo; `name` is the file it came from.
    bool measure_by_photo(const Uuid& fabric, const std::string& date, const std::string& swatch,
                          const std::string& name, const Image& photo,
                          const assist::BendingEstimate& bending, double weight_g,
                          double thickness_mm);
    bool rename_fabric(const Uuid& fabric, const std::string& name);
    bool delete_fabric(const Uuid& fabric);
    // Cuts the selected piece from the fabric, or returns it to the default fabric.
    bool assign_fabric(const Uuid& fabric);
    bool unassign_fabric();

    // --- how the cloth looks (FR-FAB-07, FR-VIS-02; ADR 0011) --------------------------------
    // One number (a key of fabric::appearance_numbers()) or colour ("front", "back", "sheen").
    bool set_look(const Uuid& fabric, std::string_view key, double value);
    bool set_look(const Uuid& fabric, std::string_view key, const fabric::Rgb& colour);
    // Adds a picture to the project container as "images/<name>.png" and makes it the fabric's
    // `slot`: "texture" (the print) or "normal_map". `name` is the file it came from.
    bool add_fabric_image(const Uuid& fabric, std::string_view slot, const std::string& name,
                          const Image& image);
    bool remove_fabric_image(const Uuid& fabric, std::string_view slot);
    // Where the print lies on the selected piece (print.set), or back where it starts
    // (print.reset).
    bool set_print(const pattern::Print& print);
    bool reset_print(const Uuid& piece);

    // --- draping (ADR 0005; FR-SIM-06, FR-SIM-08, FR-SIM-11) ---------------------------------
    // The container's other entries, such as a body mesh (scene.body).
    [[nodiscard]] const std::map<std::string, std::vector<std::uint8_t>>& files() const {
        return files_;
    }
    // Where placement.piece starts in 3D (piece.place).
    bool place_piece(const pattern::Placement& placement);
    // Holds a piece still while draping, or lets it go (piece.freeze).
    bool freeze_piece(const Uuid& piece, bool frozen);
    // Pins a cloth point, to `world_mm` when given, otherwise where it starts (pin.add).
    bool add_pin(const pattern::ClothPoint& at, const std::optional<pattern::Point3>& world_mm);
    // The quality preset and the solver, keeping the advanced overrides (scene.set_simulation).
    bool set_simulation(pattern::Quality quality, pattern::SolverChoice solver);

    // --- the body (FR-AVA-01 to 07; ADR 0007; logic in body.cpp) -----------------------------
    // Each is one undoable command.
    bool set_body_parameter(const std::string& name, double value); // body.set_parameters
    // body.fit; `parameters` held at their values (all of them: a fit found beforehand, applied
    // at once).
    bool fit_body(const std::map<std::string, double>& measurements_mm,
                  const std::map<std::string, double>& parameters = {});
    bool set_body_pose(pattern::Pose pose); // body.set_pose
    // Counts the projects started or opened, so work begun for one is not given to another.
    [[nodiscard]] std::uint32_t project_number() const { return project_number_; }

    // Drapes on the built-in body again, as it was before the import.
    bool use_builtin_body();
    // The preset's shape and measurements (body.fit holding every parameter), then its pose.
    bool load_body_preset(const pattern::BodyPreset& preset);
    // Adds the file to the project container as "bodies/<name>" and drapes on it (body.import);
    // `obj_scale` takes an OBJ file's units to metres; glTF and FBX files declare theirs. A glTF
    // file's own data files come with it. A file that cannot be read or holds no usable mesh
    // changes nothing and sets status().
    bool import_body(const std::string& path, double obj_scale);
    bool set_body_transform(const pattern::BodyTransform& transform); // body.set_transform

    // --- the fit (FR-AI-02) ------------------------------------------------------------------
    // Makes an alteration worked out for this pattern, as one step.
    bool alter(const fit::Alteration& alteration);

    // --- the walk (FR-MOT-01 to 04; docs/formats/motion.md; logic in movement.cpp) -----------
    // Each is one undoable command. In place of the steps there are: walk out, turn, pose, walk
    // back, in one of the library's characters.
    bool set_runway(std::string_view character);
    bool add_step(std::string_view clip); // of the library, by its id
    bool add_step(const Uuid& recording, double seconds);
    bool set_step(const pattern::MotionStep& step); // its times, by its id
    bool move_step(const Uuid& step, std::size_t to);
    bool delete_step(const Uuid& step);
    bool set_movement(double fade_s, int fps);
    // Adds a BVH or FBX file to the project container as "motion/<name>", its bones matched to the
    // body's when the names are known ones.
    bool import_recording(const std::string& path);
    bool set_recording_bones(const Uuid& recording,
                             const std::map<std::string, std::string>& bones);
    bool delete_recording(const Uuid& recording); // with the steps that play it

    // --- feedback -------------------------------------------------------------------------
    // The last refusal or failure, cleared by the next successful edit or tool change. A key that
    // begins with "app.note." tells of something to know about an edit that was made.
    [[nodiscard]] const std::optional<Message>& status() const { return status_; }
    // The string-table key of what the active tool wants next.
    [[nodiscard]] const char* hint() const;
    // Where the pointer would snap to, for the marker.
    [[nodiscard]] const std::optional<pattern::Snap>& snap_marker() const { return snap_; }
    // The pointer (or keyboard cursor) position, snapped.
    [[nodiscard]] Vec2 cursor() const { return cursor_; }
    [[nodiscard]] bool keyboard_cursor() const { return keyboard_cursor_; }
    // Points placed so far by a multi-click tool, and the edge chosen for a dart, slash or pleat.
    [[nodiscard]] const std::vector<Vec2>& pending_points() const { return points_; }
    [[nodiscard]] const std::optional<EdgeHit>& pending_edge() const { return pending_edge_; }
    [[nodiscard]] const std::optional<TapeReading>& tape() const { return tape_; }
    [[nodiscard]] DragKind dragging() const { return drag_.moved ? drag_.kind : DragKind::none; }
    // The handles of the selected segment (and, for a node, of the segment ending there).
    [[nodiscard]] std::vector<Handle> handles() const;

private:
    struct Drag {
        DragKind kind = DragKind::none;
        Selection target;
        Uuid node; // for handles: the node whose segment it is; for a background: its id
        Vec2 start;
        Vec2 current;
        bool moved = false;
    };

    // A stroke of the Paint tool in progress.
    struct Paint {
        Uuid piece;
        std::vector<Vec2> points; // for a gradient, its two ends
        bool moved = false;
    };

    bool run(std::string_view name, const std::string& args_json);
    // Pictures kept only to look at are made no larger than this a side.
    static constexpr std::uint32_t most_kept_side = 2048;
    // Puts a picture in the container as "images/<name>.png", numbered when another picture has
    // the name: its entry, and whether it is new.
    std::pair<std::string, bool> keep_image(const std::string& name, const Image& image);
    [[nodiscard]] std::string stroke_args(const Paint& paint) const;
    bool paint_gradient(const Uuid& piece, Vec2 from, Vec2 to);
    void sew_click(Vec2 press, Vec2 release, bool dragged);
    bool sew_enter();
    void sew_cycle(bool backwards);
    FabricEdit edit_fabric(const Uuid& fabric, std::string_view key, std::string_view name,
                           const std::string& args_json);
    void after_change();
    void cancel_tool();
    [[nodiscard]] Vec2 snapped(Vec2 at, Modifiers mods, std::optional<Vec2> from);
    [[nodiscard]] std::optional<EdgeHit> edge_at(Vec2 at, bool outline_only) const;
    [[nodiscard]] const pattern::Piece* piece_at(Vec2 at) const;
    [[nodiscard]] Selection hit_test(Vec2 at, Drag& drag) const;
    // The Slash and Pleat tools' second click: a cut from `from` to `to`.
    void draft(const EdgeHit& from, const EdgeHit& to);
    void tool_click(Vec2 raw, Vec2 press, Modifiers mods);
    void finish_path();
    [[nodiscard]] std::optional<std::string> drag_command(std::string& name) const;
    void update_preview();
    void cycle(bool backwards);
    void nudge(Vec2 d);
    [[nodiscard]] std::string new_piece_name() const;

    pattern::Document doc_;
    std::map<std::string, std::vector<std::uint8_t>> files_; // other container entries
    pattern::Project saved_;
    std::optional<std::string> path_;
    std::uint32_t project_number_ = 0;
    UuidSource ids_;
    std::string piece_name_format_ = "{number}";

    Tool tool_ = Tool::select;
    ToolOptions options_;
    SnapOptions snapping_;
    View view_;
    double hit_radius_px_ = 12.0;
    bool fit_pending_ = false;
    struct Fitted {
        double width;
        double scale;
        Vec2 centre;
    };
    std::optional<Fitted> fitted_;

    Selection selection_;
    Drag drag_;
    std::optional<pattern::Project> preview_;
    std::optional<Paint> paint_;
    std::optional<Vec2> press_; // where a drawing tool's pointer went down
    std::vector<Vec2> points_;
    Uuid target_piece_; // the piece a multi-click tool works on
    std::optional<EdgeHit> pending_edge_;
    std::optional<TapeReading> tape_;
    std::optional<Message> status_;
    std::optional<pattern::Snap> snap_;
    SewDraft sew_;
    std::optional<EdgeHit> sew_cursor_;
    Vec2 cursor_;
    bool keyboard_cursor_ = false;
};

} // namespace fuail::app::editor
