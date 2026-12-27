// The Garment panel: the lit 3D view of the garment on the body (PRD §2, FR-VIS-01 basic), with
// play, pause and reset, the quality preset and solver (FR-SIM-08, FR-SIM-11), and grab, pin and
// freeze on the cloth (FR-SIM-06), each from the mouse, the keyboard and the Drape menu
// (NFR-UX-03), and the stretch and pressure overlays with their legend and a readout of the value
// at the aimed point (FR-VIS-03), painting on the cloth and the fabric's values as painted
// (FR-PNT-04, FR-PNT-06), and handles that move and turn an imported body (FR-AVA-07).
#pragma once

#include "cloth_look.hpp"
#include "editor/body.hpp"
#include "editor/camera.hpp"
#include "editor/drape.hpp"
#include "editor/editor.hpp"
#include "editor/keys.hpp"
#include "editor/overlay.hpp"
#include "editor/present.hpp"
#include "editor/walk.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/image.hpp>
#include <fuail/render/gpu.hpp>
#include <fuail/render/scene.hpp>
#include <fuail/render/target.hpp>
#include <fuail/sim/gpu_solver.hpp>

#include <array>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <utility>

namespace fuail::app {

// How the garment is shown (FR-VIS-04, FR-VIS-06). Not part of the project.
struct ViewSettings {
    render::Environment environment = render::Environment::studio;
    // The light turns with the view, so the side in view is lit alike from everywhere; otherwise it
    // stays where it is as the view goes round.
    bool light_follows = true;
    double light_turn_degrees = 0.0; // and is turned by this, anticlockwise from above
    render::Colour above{0.38, 0.39, 0.41, 1.0};
    render::Colour below{0.27, 0.28, 0.30, 1.0};
    editor::Navigation navigation = editor::Navigation::blender;
};

// One of a kind, so its members stay in the order they are read, not the tightest one.
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
class GarmentPanel {
public:
    // What a left click or drag on the cloth does.
    enum class MouseTool : std::uint8_t { grab, pin, freeze, paint };

    // `keys` must outlive the panel; changes to them count at once.
    explicit GarmentPanel(const editor::Keys& keys) : keys_(&keys) {}

    // Once a frame, before any panel draws: follows the project and runs a frame of the drape.
    void update(const editor::Editor& editor);
    // Draws the panel's contents into the current window and renders the 3D view.
    void draw(editor::Editor& editor, const i18n::Translator& tr, const render::Gpu& gpu);
    // The Drape menu's items, inside an open menu.
    void menu_items(editor::Editor& editor, const i18n::Translator& tr, const render::Gpu& gpu);
    // Play, reset and play the walk, wherever the focus is.
    void global_shortcuts(const editor::Editor& editor, const render::Gpu& gpu);

    void toggle_play(const editor::Editor& editor, const render::Gpu& gpu);
    void reset();

    // The walk (FR-MOT-03 to 07), shown in this view in place of the drape while it is viewed.
    [[nodiscard]] editor::Walk& walk() { return walk_; }
    [[nodiscard]] const editor::Walk& walk() const { return walk_; }
    // Simulates it, from the drape or on from the frame shown.
    void simulate_walk(const editor::Editor& editor, const render::Gpu& gpu, bool from_here);
    void toggle_walk(); // plays or pauses it
    void leave_walk() { walk_.leave(drape_); }
    [[nodiscard]] editor::WalkCamera walk_camera() const { return walk_camera_; }
    void set_walk_camera(editor::WalkCamera how) { walk_camera_ = how; }
    // Shows a frame now, for a picture of it.
    void show_walk_frame(const editor::Editor& editor, std::size_t frame);

    [[nodiscard]] ViewSettings& view_settings() { return view_; }
    // The garment as the view shows it, without marks or handles, from `camera`; as high as the
    // view is, wider or narrower at the sides. nullopt when the GPU cannot.
    [[nodiscard]] std::optional<Image> picture(const render::Gpu& gpu,
                                               const editor::OrbitCamera& camera,
                                               std::uint32_t width, std::uint32_t height,
                                               bool transparent);
    [[nodiscard]] const editor::OrbitCamera& camera() const { return camera_; }
    // Turns the view round the garment, radians, as a drag does.
    void turn_view(double yaw_rad) { camera_.orbit(yaw_rad, 0.0); }
    void pause() { drape_.pause(); }
    [[nodiscard]] const editor::Drape& drape() const { return drape_; }
    [[nodiscard]] const ClothLook& look() const { return look_; }

    // As of the last frame drawn: the 3D view has the keyboard focus, so letter keys are its own.
    [[nodiscard]] bool focused() const { return focused_; }
    // The panel is behind another tab this frame.
    void hidden() { focused_ = false; }

    // For overlays that other panels draw over the 3D view as last drawn (FR-AVA-03 tapes):
    // where a world point (m) appears on screen, nullopt behind the eye; the eye, world; and the
    // view's rectangle on screen (x, y, width, height).
    [[nodiscard]] std::optional<std::array<float, 2>> to_screen(editor::Vec3d p) const;
    [[nodiscard]] editor::Vec3d eye() const { return camera_.eye(); }
    [[nodiscard]] std::array<float, 4> view_rect() const {
        return {view_x_, view_y_, view_w_, view_h_};
    }

    // The channel shown over the cloth, as of the last update(): the Paint tool's while it is in
    // hand, otherwise the one chosen here; nullptr when neither. And the pieces it was read on.
    [[nodiscard]] const editor::FabricOverlay* fabric_overlay() const {
        return fabric_overlay_ ? &*fabric_overlay_ : nullptr;
    }
    [[nodiscard]] const std::vector<pattern::Piece>& overlay_pieces() const {
        return drape_.meshed_pieces();
    }

    // Picking a point of the body for another panel (FR-AVA-03): while on, a left click in the
    // view, or Enter with the view focused, takes the ray under the pointer (in the middle of the
    // view when the pointer is elsewhere) instead of doing what the mouse tool does; Escape turns
    // it off.
    void set_picking(bool on) { picking_ = on; }
    [[nodiscard]] bool picking() const { return picking_; }
    [[nodiscard]] std::optional<editor::Ray> take_pick() {
        return std::exchange(picked_, std::nullopt);
    }

private:
    // The shortcut of an action, as text and as a key press.
    [[nodiscard]] std::string key_name(const i18n::Translator& tr, const char* action) const;
    [[nodiscard]] bool key(const char* action) const;

    const editor::Keys* keys_;
    // The mouse tool in hand: painting while the editor's Paint tool is.
    [[nodiscard]] MouseTool mouse_tool(const editor::Editor& editor) const;
    void choose_tool(editor::Editor& editor, MouseTool tool);
    void sync_fabric_overlay(const editor::Editor& editor);
    void brush_ring(const editor::Editor& editor, float aspect) const;
    // Starts compiling the GPU solver's shaders, once.
    void prepare_shaders(const render::Gpu& gpu);
    [[nodiscard]] editor::SolverFactory solver_factory(const render::Gpu& gpu);
    void sync_renderer(const render::Gpu& gpu);
    void sync_floor(const render::Gpu& gpu);
    // Carries the walk on, and the camera with the body.
    void advance_walk(const editor::Editor& editor, double elapsed_s);
    void look_at_all(); // the whole body, from the front
    // The view was moved by hand: a camera that has its own place lets go of it.
    void moved_by_hand();
    // Recomputes the overlay's values when the garment, its time or the choice has changed, and
    // gives the renderer its colours.
    void sync_overlay(const render::Gpu& gpu);
    void overlay_choice(const editor::Editor& editor, const i18n::Translator& tr);
    void legend(const i18n::Translator& tr) const;
    // The handles of an imported body, shown while the drape is stopped: where they meet (world,
    // m) and the length of the arrows (m).
    [[nodiscard]] std::optional<std::pair<editor::Vec3d, double>> handles() const;
    [[nodiscard]] static std::vector<editor::Vec3d>
    handle_points(editor::BodyHandle handle, editor::Vec3d origin, double length);
    // The handle within reach of a screen point, if any.
    [[nodiscard]] std::optional<editor::BodyHandle> handle_at(float x, float y, float aspect) const;
    void drag_body(editor::Editor& editor, float aspect);
    void draw_handles(const i18n::Translator& tr, float aspect) const;
    void view_input(editor::Editor& editor, float aspect);
    void move_view(editor::ViewMove move); // by the pointer's movement this frame
    bool drag_view();                      // true while the drag is the view's
    [[nodiscard]] render::SceneView scene_view(const editor::OrbitCamera& camera,
                                               float aspect) const;
    void keys(editor::Editor& editor, const render::Gpu& gpu);
    void overlay(const editor::Editor& editor, const i18n::Translator& tr, float aspect) const;
    [[nodiscard]] std::optional<std::array<float, 2>> to_screen(editor::Vec3d p,
                                                                float aspect) const;
    void status(const editor::Editor& editor, const i18n::Translator& tr) const;
    void advanced(editor::Editor& editor, const i18n::Translator& tr) const;
    // Strengthen and Solidify for the piece selected in the pattern window (FR-SIM-06).
    void holding(const editor::Editor& editor, const i18n::Translator& tr);
    // Where the keys act: the cloth under the pointer when it is over the view, otherwise the
    // cloth in the middle of the view.
    [[nodiscard]] std::optional<editor::ClothHit> aimed() const;
    [[nodiscard]] std::optional<editor::ClothHit> under(double x, double y) const;
    static void pin(editor::Editor& editor, const editor::ClothHit& hit);
    static void toggle_freeze(editor::Editor& editor, const editor::ClothHit& hit);
    void nudge_grab(double right, double up, double forward);

    editor::Drape drape_;
    editor::Walk walk_;
    editor::WalkCamera walk_camera_ = editor::WalkCamera::follow;
    std::optional<editor::Vec3d> walker_at_{}; // where the camera last saw the body, on the walk
    std::optional<std::array<editor::Vec3d, 2>> floor_{}; // that the renderer has
    editor::OrbitCamera camera_;
    ViewSettings view_;
    std::optional<std::pair<int, editor::ViewMove>> view_drag_{}; // the button, and what it does
    ClothLook look_;
    render::SceneRenderer renderer_;
    std::optional<render::Environment> shown_environment_{};
    render::RenderTarget target_;
    bool renderer_ready_ = false;
    bool renderer_failed_ = false;
    std::uint32_t garment_revision_ = 0; // of the look the renderer has
    std::uint32_t body_revision_ = 0;
    bool body_walks_ = false; // the renderer has it as in a frame of the walk
    bool framed_ = false;
    std::shared_ptr<sim::GpuShaders> shaders_{}; // compiling from the first frame
    MouseTool tool_ = MouseTool::grab;
    bool focused_ = false;
    bool hovered_ = false;
    bool orbiting_ = false;
    bool brushing_ = false; // the left button went down on the cloth with the Paint tool
    bool picking_ = false;
    std::optional<editor::Ray> picked_{};
    double frame_rate_ = 0.0;   // drape frames a second, measured over the last second
    double rate_seconds_ = 0.0; // wall time and cloth time counted towards the next measurement
    double rate_cloth_s_ = 0.0;
    double last_cloth_s_ = 0.0; // cloth time at the last window frame
    // The view's rectangle on screen, as of the last frame drawn.
    float view_x_ = 0.0F;
    float view_y_ = 0.0F;
    float view_w_ = 0.0F;
    float view_h_ = 0.0F;
    double mouse_x_ = 0.0; // the pointer, -1 to 1 across the view
    double mouse_y_ = 0.0;
    // The overlay (FR-VIS-03): the choice, its values as of the garment revision and cloth time
    // noted, and the exact body distance the pressure reads, built once per body. Pressure is
    // computed off the window's thread (it assembles the garment's forces and measures every
    // vertex against the body), on copies, and shown when it is ready.
    editor::OverlayKind chosen_kind_ = editor::OverlayKind::none;
    pattern::Channel chosen_channel_ = pattern::Channel::bending_warp;
    editor::OverlayKind overlay_kind_ = editor::OverlayKind::none; // shown: see update()
    std::optional<editor::FabricOverlay> fabric_overlay_{};
    std::optional<pattern::Project> fabric_overlay_of_{}; // the project it was read from
    std::uint32_t fabric_overlay_revision_ = 0;           // and the garment's revision
    bool fabric_overlay_new_ = false;                     // not yet given to the renderer
    editor::OverlayMap overlay_map_{};
    bool overlay_drawn_ = false; // the renderer holds per-vertex colours
    std::uint32_t overlay_revision_ = 0;
    std::uint32_t overlay_moment_ = 0;
    double overlay_wall_s_ = 0.0;
    std::shared_ptr<const sim::BodyDistance> body_distance_{};
    std::future<editor::OverlayMap> pressure_job_{};
    std::uint32_t job_revision_ = 0;
    std::uint32_t job_moment_ = 0;
    std::uint32_t distance_revision_ = 0;
    // The imported body's placement as of the last update, and a handle drag in progress: the
    // body is previewed at `now` and the placement is set once, on release (one undo).
    struct BodyDrag {
        editor::BodyHandle handle = editor::BodyHandle::left_right;
        pattern::BodyTransform start{};
        pattern::BodyTransform now{};
        double amount = 0.0; // mm, or degrees for the turn
        float mouse_x = 0.0F;
        float mouse_y = 0.0F;
    };
    std::optional<pattern::BodyTransform> placed_body_{};
    std::optional<BodyDrag> body_drag_{};
    std::optional<editor::BodyHandle> body_hover_{};
};

} // namespace fuail::app
