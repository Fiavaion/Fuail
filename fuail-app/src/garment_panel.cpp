#include "garment_panel.hpp"

#include "editor/first_garment.hpp"
#include "key_input.hpp"
#include "legend.hpp"
#include "solver.hpp"
#include "widgets.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <imgui.h>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace fuail::app {

namespace {

using editor::ClothHit;
using editor::DrapeState;
using editor::Vec3d;

// The body is a light, warm grey like a dress form.
constexpr render::Colour body_colour{0.80, 0.78, 0.74, 1.0};
constexpr std::array<render::Colour, 2> floor_tones{
    {{0.34, 0.34, 0.36, 1.0}, {0.43, 0.43, 0.45, 1.0}}};
constexpr double degree = std::numbers::pi / 180.0;

// Pins and the grab: white discs ringed in black, readable on cloth, body and background alike.
constexpr ImU32 marker_fill = IM_COL32(255, 255, 255, 255);
constexpr ImU32 marker_ring = IM_COL32(0, 0, 0, 255);
// The keyboard focus frame and aim: the theme's focus colour is too dim on the grey (3:1 needed).
constexpr ImU32 focus_colour = IM_COL32(255, 214, 10, 255);

constexpr double orbit_step_rad = 0.2618; // 15 degrees a key press
constexpr double orbit_per_pixel = 0.008; // radians, per pixel at 100%
constexpr double pan_step = 0.05;         // of the view's height a key press
constexpr double zoom_step = 1.15;
constexpr double grab_step_m = 0.01; // 10 mm a key press
constexpr float min_view_lines = 12.0F;
// While draping, the pressure overlay is recomputed at most this often (s, wall time): it
// assembles the garment's forces afresh. Stretch follows every frame.
constexpr double pressure_interval_s = 0.5;
// The imported body's handles: arrow length as a share of the distance from the eye, the turning
// ring's radius as a share of that, how near the pointer must come (font heights), and degrees of
// turn for each font height of horizontal drag.
constexpr double handle_reach = 0.12;
constexpr double ring_share = 0.7;
constexpr float handle_reach_lines = 0.6F;
constexpr double turn_per_line = 8.0;
constexpr std::array<editor::BodyHandle, 4> body_handles{
    editor::BodyHandle::left_right, editor::BodyHandle::up_down, editor::BodyHandle::back_front,
    editor::BodyHandle::turn};
constexpr std::array<std::pair<editor::BodyHandle, const char*>, 4> handle_names{{
    {editor::BodyHandle::left_right, "app.drape.handle_left_right"},
    {editor::BodyHandle::up_down, "app.drape.handle_up_down"},
    {editor::BodyHandle::back_front, "app.drape.handle_back_front"},
    {editor::BodyHandle::turn, "app.drape.handle_turn"},
}};

Vec3d add(Vec3d a, Vec3d b, double s) {
    return {a.x + s * b.x, a.y + s * b.y, a.z + s * b.z};
}

double dot(Vec3d a, Vec3d b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

render::Point3f to_render(Vec3d v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

std::vector<render::Point3f> to_render(const std::vector<sim::Vec3f>& positions) {
    std::vector<render::Point3f> out(positions.size());
    std::transform(positions.begin(), positions.end(), out.begin(),
                   [](const sim::Vec3f& p) { return render::Point3f{p.x, p.y, p.z}; });
    return out;
}

std::string text(const i18n::Translator& tr, const char* key) {
    return std::string(tr.get(key));
}

std::string fixed(double value, int decimals) {
    std::array<char, 32> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%.*f", decimals, value);
    return buffer.data();
}

// Each quality and its string-table key, in menu order.
constexpr std::array<std::pair<pattern::Quality, const char*>, 3> qualities{
    {{pattern::Quality::draft, "app.drape.quality_draft"},
     {pattern::Quality::normal, "app.drape.quality_normal"},
     {pattern::Quality::fine, "app.drape.quality_fine"}}};

constexpr std::array<std::pair<pattern::SolverChoice, const char*>, 2> solvers{
    {{pattern::SolverChoice::automatic, "app.drape.solver_auto"},
     {pattern::SolverChoice::cpu, "app.drape.solver_cpu_only"}}};

constexpr std::array<std::pair<editor::OverlayKind, const char*>, 3> overlays{{
    {editor::OverlayKind::none, "app.drape.overlay_none"},
    {editor::OverlayKind::stretch, "app.drape.overlay_stretch"},
    {editor::OverlayKind::pressure, "app.drape.overlay_pressure"},
}};

constexpr std::array<std::pair<GarmentPanel::MouseTool, const char*>, 4> mouse_tools{
    {{GarmentPanel::MouseTool::grab, "app.drape.tool_grab"},
     {GarmentPanel::MouseTool::pin, "app.drape.tool_pin"},
     {GarmentPanel::MouseTool::freeze, "app.drape.tool_freeze"},
     {GarmentPanel::MouseTool::paint, "app.drape.tool_paint"}}};

// Puts the next item on the same line when `width` more fits, so controls wrap in a narrow panel
// and at 200% (NFR-UX-03).
void flow(float width) {
    // After an item the cursor is at the start of the next line, so this is the line's end.
    const float line_end = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= line_end) {
        ImGui::SameLine();
    }
}

float button_width(const std::string& label) {
    return ImGui::CalcTextSize(label.c_str(), nullptr, true).x +
           2.0F * ImGui::GetStyle().FramePadding.x;
}

} // namespace

// --- per frame ---------------------------------------------------------------------------------

void GarmentPanel::update(const editor::Editor& editor) {
    drape_.sync(editor.live(), editor.files());
    const pattern::Body& body = editor.project().scene.body;
    placed_body_ = body.source == pattern::BodySource::mesh
                       ? std::optional(body.transform.value_or(pattern::BodyTransform{}))
                       : std::nullopt;
    if (const std::optional<Message>& note = drape_.solver_note();
        note && note->key == "sim.solver.gpu_preparing" && shaders_ && shaders_->ready()) {
        drape_.renew_solver();
    }
    // The drape steps on a worker thread: this shows a finished frame and starts the next.
    drape_.advance();
    advance_walk(editor, ImGui::GetIO().DeltaTime);
    const std::optional<sim::SolverStats> stats = drape_.stats();
    const double cloth_s = stats ? stats->simulated_s : 0.0;
    if (drape_.state() != DrapeState::playing) {
        frame_rate_ = 0.0;
        rate_seconds_ = 0.0;
        rate_cloth_s_ = 0.0;
    } else {
        rate_seconds_ += ImGui::GetIO().DeltaTime;
        rate_cloth_s_ += std::max(0.0, cloth_s - last_cloth_s_);
        if (rate_seconds_ >= 1.0) {
            frame_rate_ = rate_cloth_s_ / editor::Drape::frame_s / rate_seconds_;
            rate_seconds_ = 0.0;
            rate_cloth_s_ = 0.0;
        }
    }
    last_cloth_s_ = cloth_s;
    look_.update(editor.live(), drape_.model(), editor.files(), drape_.revision());
    sync_fabric_overlay(editor);
}

void GarmentPanel::advance_walk(const editor::Editor& editor, double elapsed_s) {
    walk_.update(editor, drape_, elapsed_s);
    if (walk_.viewing()) {
        const Vec3d to = walk_.at();
        editor::film(camera_, walk_camera_, walk_.ground(), walker_at_.value_or(Vec3d{}), to,
                     walk_.playing() ? elapsed_s : 0.0);
        walker_at_ = to;
    } else if (walker_at_) { // back to the drape, at the middle of the floor
        walker_at_.reset();
        look_at_all();
    }
}

void GarmentPanel::show_walk_frame(const editor::Editor& editor, std::size_t frame) {
    walk_.seek(frame);
    advance_walk(editor, 0.0);
    if (walk_camera_ == editor::WalkCamera::orbit) { // as in the time from the frame before
        editor::film(camera_, walk_camera_, walk_.ground(), walk_.at(), walk_.at(),
                     walk_.frame_time());
    }
}

void GarmentPanel::look_at_all() {
    framed_ = false;
    body_revision_ = drape_.body_revision() - 1;
}

void GarmentPanel::moved_by_hand() {
    if (walk_camera_ == editor::WalkCamera::front || walk_camera_ == editor::WalkCamera::side) {
        walk_camera_ = editor::WalkCamera::follow;
    }
}

render::SceneView GarmentPanel::scene_view(const editor::OrbitCamera& camera, float aspect) const {
    render::SceneView view;
    view.view_projection = camera.view_projection(aspect);
    view.eye = to_render(camera.eye());
    const Vec3d forward = camera.forward();
    // The environment is set up for a viewer at +Z of the garment.
    const double round = view_.light_follows ? std::atan2(-forward.x, -forward.z) : 0.0;
    view.environment_turn = static_cast<float>(round + view_.light_turn_degrees * degree);
    view.above = view_.above;
    view.below = view_.below;
    return view;
}

std::optional<Image> GarmentPanel::picture(const render::Gpu& gpu,
                                           const editor::OrbitCamera& camera, std::uint32_t width,
                                           std::uint32_t height, bool transparent) {
    sync_renderer(gpu);
    if (!renderer_ready_ || width == 0 || height == 0) {
        return std::nullopt;
    }
    render::SceneView view =
        scene_view(camera, static_cast<float>(width) / static_cast<float>(height));
    view.transparent = transparent;
    render::RenderTarget target;
    target.resize(gpu, width, height);
    if (!target.valid()) {
        return std::nullopt;
    }
    sync_overlay(gpu);
    renderer_.draw(gpu, target, view);
    Image out{width, height, {}};
    std::string error;
    if (!render::read_rgba8(gpu, target.texture(), out.rgba, error)) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < out.rgba.size(); i += 4) {
        const unsigned alpha = transparent ? out.rgba[i + 3] : 255U;
        for (std::size_t c = 0; c < 3 && alpha != 0 && alpha != 255; ++c) {
            // The renderer's colours are multiplied by their alpha; a PNG's are not.
            out.rgba[i + c] = static_cast<std::uint8_t>(
                std::min(255U, (out.rgba[i + c] * 255U + alpha / 2U) / alpha));
        }
        out.rgba[i + 3] = static_cast<std::uint8_t>(alpha);
    }
    return out;
}

void GarmentPanel::sync_fabric_overlay(const editor::Editor& editor) {
    const bool painting = editor.tool() == editor::Tool::paint;
    overlay_kind_ = painting ? editor::OverlayKind::fabric : chosen_kind_;
    if (overlay_kind_ != editor::OverlayKind::fabric || drape_.positions().empty()) {
        fabric_overlay_.reset();
        fabric_overlay_of_.reset();
        return;
    }
    const pattern::Channel channel = painting ? editor.painted_channel() : chosen_channel_;
    const pattern::Project& project = editor.live();
    if (fabric_overlay_ && fabric_overlay_->map.channel == channel &&
        fabric_overlay_revision_ == drape_.revision() && fabric_overlay_of_ == project) {
        return;
    }
    fabric_overlay_ =
        editor::fabric_overlay(project, drape_.meshed_pieces(), drape_.model().mesh, channel);
    fabric_overlay_of_ = project;
    fabric_overlay_revision_ = drape_.revision();
    fabric_overlay_new_ = true;
}

GarmentPanel::MouseTool GarmentPanel::mouse_tool(const editor::Editor& editor) const {
    return editor.tool() == editor::Tool::paint ? MouseTool::paint : tool_;
}

void GarmentPanel::choose_tool(editor::Editor& editor, MouseTool tool) {
    if (tool == MouseTool::paint) {
        editor.set_tool(editor::Tool::paint);
        return;
    }
    tool_ = tool;
    if (editor.tool() == editor::Tool::paint) {
        editor.set_tool(editor::Tool::select);
    }
}

void GarmentPanel::prepare_shaders(const render::Gpu& gpu) {
    if (const wgpu::Device& device = gpu.solver_device(); device && shaders_ == nullptr) {
        shaders_ = sim::compile_gpu_shaders(device);
    }
}

editor::SolverFactory GarmentPanel::solver_factory(const render::Gpu& gpu) {
    prepare_shaders(gpu);
    return [this, &gpu](const pattern::Project& project, const sim::Model& model) {
        return make_solver_for(project, model, gpu.solver_device(), shaders_.get());
    };
}

void GarmentPanel::simulate_walk(const editor::Editor& editor, const render::Gpu& gpu,
                                 bool from_here) {
    drape_.sync(editor.project(), editor.files());
    if (from_here) {
        walk_.simulate_from_here(editor, drape_, solver_factory(gpu));
    } else {
        walk_.simulate(editor, drape_, solver_factory(gpu));
    }
}

void GarmentPanel::reset() {
    leave_walk();
    drape_.reset();
}

void GarmentPanel::toggle_play(const editor::Editor& editor, const render::Gpu& gpu) {
    leave_walk();
    if (drape_.state() == DrapeState::playing) {
        drape_.pause();
        return;
    }
    drape_.sync(editor.project(), editor.files());
    drape_.play(solver_factory(gpu));
}

std::string GarmentPanel::key_name(const i18n::Translator& tr, const char* action) const {
    const std::string name = chord_name(tr, keys_->chord(action));
    return name.empty() ? text(tr, "app.settings.key_none") : name;
}

bool GarmentPanel::key(const char* action) const {
    return pressed(keys_->chord(action));
}

void GarmentPanel::global_shortcuts(const editor::Editor& editor, const render::Gpu& gpu) {
    if (key("reset")) {
        reset();
    }
    if (key("play")) {
        toggle_play(editor, gpu);
    }
    if (key("play_walk")) {
        toggle_walk();
    }
}

void GarmentPanel::toggle_walk() {
    if (walk_.playing()) {
        walk_.pause();
    } else {
        walk_.play();
    }
}

void GarmentPanel::sync_renderer(const render::Gpu& gpu) {
    if (!renderer_ready_) {
        std::string error;
        renderer_ready_ = renderer_.init(gpu, error);
        renderer_failed_ = !renderer_ready_;
        if (!renderer_ready_) {
            return;
        }
        render::Material skin;
        skin.front = body_colour;
        skin.back = body_colour;
        renderer_.set_materials(gpu, render::Layer::body, {{skin}});
        std::array<render::Material, 2> tones;
        for (std::size_t i = 0; i < tones.size(); ++i) {
            tones[i].front = tones[i].back = floor_tones[i];
            tones[i].roughness = 0.9F;
        }
        renderer_.set_materials(gpu, render::Layer::floor, tones);
        shown_environment_.reset();
        garment_revision_ = look_.revision() - 1;
        body_revision_ = drape_.body_revision() - 1;
    }
    if (shown_environment_ != view_.environment) {
        shown_environment_ = view_.environment;
        renderer_.set_environment(gpu, view_.environment);
    }
    if (body_revision_ != drape_.body_revision()) {
        body_revision_ = drape_.body_revision();
        body_walks_ = drape_.elsewhere();
        const sim::BodyMesh& body = drape_.body();
        const std::vector<render::Point3f> points = to_render(body.positions);
        render::MeshData mesh;
        mesh.positions = points;
        mesh.triangles = body.triangles;
        renderer_.set_mesh(gpu, render::Layer::body, mesh);
        if (!framed_ && !body.positions.empty()) {
            Vec3d lo{1e9, 1e9, 1e9};
            Vec3d hi{-1e9, -1e9, -1e9};
            for (const sim::Vec3f& p : body.positions) {
                lo = {std::min(lo.x, double{p.x}), std::min(lo.y, double{p.y}),
                      std::min(lo.z, double{p.z})};
                hi = {std::max(hi.x, double{p.x}), std::max(hi.y, double{p.y}),
                      std::max(hi.z, double{p.z})};
            }
            camera_.frame(lo, hi);
            framed_ = true;
        }
    } else if ((body_walks_ || drape_.elsewhere()) && !drape_.body().positions.empty()) {
        body_walks_ = drape_.elsewhere();
        renderer_.update_positions(gpu, render::Layer::body, to_render(drape_.body().positions));
    }
    sync_floor(gpu);
    if (body_drag_ && !drape_.body().positions.empty()) {
        renderer_.update_positions(
            gpu, render::Layer::body,
            to_render(
                editor::moved_body(drape_.body().positions, body_drag_->start, body_drag_->now)));
    }
    const std::vector<render::Point3f> points = to_render(drape_.positions());
    if (garment_revision_ != look_.revision()) {
        garment_revision_ = look_.revision();
        const cloth::Surface& surface = look_.surface();
        renderer_.set_mesh(gpu, render::Layer::garment,
                           {.positions = points,
                            .triangles = drape_.triangles(),
                            .parts = look_.parts(),
                            .print = surface.print,
                            .joined = surface.joined,
                            .thickness = surface.thickness,
                            .free_edges = look_.free_edges()});
        renderer_.set_materials(gpu, render::Layer::garment, look_.materials());
        overlay_drawn_ = false; // the new mesh has no colours of its own yet
    } else {
        renderer_.update_positions(gpu, render::Layer::garment, points);
    }
}

// Under a walk, metre squares of two tones: how far and how fast the body goes can be seen on them.
void GarmentPanel::sync_floor(const render::Gpu& gpu) {
    const auto wanted = walk_.viewing() ? std::optional(walk_.ground()) : std::nullopt;
    if (wanted == floor_) {
        return;
    }
    floor_ = wanted;
    if (!floor_) {
        renderer_.set_mesh(gpu, render::Layer::floor, {});
        return;
    }
    constexpr double beside_m = 0.8;
    constexpr double beyond_m = 1.2;
    const auto& [low, high] = *floor_;
    const float left = static_cast<float>(low.x - beside_m);
    const float right = static_cast<float>(high.x + beside_m);
    const float back = static_cast<float>(low.z - beyond_m);
    const auto rows = static_cast<std::uint32_t>(std::ceil(high.z + beyond_m - low.z + beyond_m));
    std::vector<render::Point3f> points;
    std::vector<std::array<std::uint32_t, 3>> triangles;
    std::vector<render::Part> parts;
    for (std::uint32_t row = 0; row < rows; ++row) {
        const float z = back + static_cast<float>(row);
        points.insert(
            points.end(),
            {{left, 0.0F, z}, {right, 0.0F, z}, {right, 0.0F, z + 1.0F}, {left, 0.0F, z + 1.0F}});
        const std::uint32_t p = 4 * row;
        parts.push_back({2 * row, 2, row % 2});
        triangles.insert(triangles.end(), {{p, p + 2, p + 1}, {p, p + 3, p + 2}});
    }
    renderer_.set_mesh(gpu, render::Layer::floor,
                       {.positions = points,
                        .triangles = triangles,
                        .parts = parts,
                        .print = {},
                        .joined = {},
                        .thickness = {},
                        .free_edges = {}});
}

// --- the panel ---------------------------------------------------------------------------------

void GarmentPanel::draw(editor::Editor& editor, const i18n::Translator& tr,
                        const render::Gpu& gpu) {
    focused_ = ImGui::IsWindowFocused();
    prepare_shaders(gpu);

    // Controls: play or pause, reset, quality, and what the mouse does on the cloth.
    const bool playing = drape_.state() == DrapeState::playing;
    const std::string play = text(tr, playing ? "app.drape.pause" : "app.drape.play") + "###play";
    if (wrapping_button(play)) {
        toggle_play(editor, gpu);
    }
    item_tooltip(tr.format("app.drape.play_tip", {{"key", key_name(tr, "play")}}));
    const std::string reset_label = text(tr, "app.drape.reset") + "###reset";
    flow(button_width(reset_label));
    ImGui::BeginDisabled(drape_.state() == DrapeState::stopped);
    if (wrapping_button(reset_label)) {
        reset();
    }
    ImGui::EndDisabled();
    item_tooltip(tr.format("app.drape.reset_tip", {{"view_key", key_name(tr, "view_reset")},
                                                   {"key", key_name(tr, "reset")}}));

    const pattern::Simulation& sim = editor.project().scene.simulation;
    const std::string quality_label = text(tr, "app.drape.quality");
    std::string current;
    float widest = 0.0F;
    for (const auto& [q, key] : qualities) {
        widest = std::max(widest, ImGui::CalcTextSize(text(tr, key).c_str()).x);
        if (q == sim.quality) {
            current = text(tr, key);
        }
    }
    const float combo = widest + ImGui::GetFrameHeight() + 2.0F * ImGui::GetStyle().FramePadding.x;
    flow(ImGui::CalcTextSize(quality_label.c_str()).x + ImGui::GetStyle().ItemSpacing.x + combo);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(quality_label.c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(combo);
    if (ImGui::BeginCombo("###quality", current.c_str())) {
        for (const auto& [q, key] : qualities) {
            if (ImGui::Selectable(text(tr, key).c_str(), q == sim.quality)) {
                editor.set_simulation(q, sim.solver);
            }
        }
        ImGui::EndCombo();
    }
    item_tooltip(text(tr, "app.drape.quality_tip"));
    overlay_choice(editor, tr);

    for (const auto& [t, key] : mouse_tools) {
        const std::string label = text(tr, key) + "###tool" + key;
        flow(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
             ImGui::CalcTextSize(label.c_str(), nullptr, true).x);
        if (ImGui::RadioButton(label.c_str(), mouse_tool(editor) == t)) {
            choose_tool(editor, t);
        }
    }
    status(editor, tr);
    holding(editor, tr);
    advanced(editor, tr);
    legend(tr);

    // The view fills the rest of the panel above one line of keyboard help.
    const std::string hint = tr.format(picking_            ? "app.body.own_tape_hint"
                                       : walk_.viewing()   ? "app.walk.hint"
                                       : drape_.grabbing() ? "app.drape.hint_grab"
                                                           : "app.drape.hint",
                                       {{"key", key_name(tr, "view_grab")}});
    const float wrap = ImGui::GetContentRegionAvail().x;
    const float reserve = ImGui::CalcTextSize(hint.c_str(), nullptr, false, wrap).y +
                          2.0F * ImGui::GetStyle().ItemSpacing.y;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImVec2 size = ImGui::GetContentRegionAvail();
    // At 200% in a short window the view keeps a usable height and the panel scrolls instead.
    size.y = std::max(size.y - reserve, min_view_lines * ImGui::GetFontSize());
    if (size.x > 1.0F && size.y > 1.0F) {
        view_x_ = origin.x;
        view_y_ = origin.y;
        view_w_ = size.x;
        view_h_ = size.y;
        const float aspect = size.x / size.y;
        // ImGui's flag type is a plain int, so the bitwise OR is on signed values by design.
        // NOLINTNEXTLINE(bugprone-signed-bitwise)
        const int buttons = ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                            ImGuiButtonFlags_MouseButtonMiddle;
        ImGui::InvisibleButton("###garment_view", size, buttons);
        // The view is where the keyboard lands when the panel takes focus. Its keys (Space, the
        // arrows) are ImGui's navigation keys too, so they act only while the view itself has
        // the focus: on a button, Space presses the button, and the arrows move between widgets.
        ImGui::SetItemDefaultFocus();
        const bool view_focused = ImGui::IsItemFocused();
        view_input(editor, aspect);
        if (view_focused && !ImGui::GetIO().WantTextInput && !ImGui::GetIO().KeyCtrl) {
            keys(editor, gpu);
        }

        const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
        const auto pixels = [](float extent) {
            return static_cast<std::uint32_t>(std::max(0.0F, std::round(extent)));
        };
        target_.resize(gpu, pixels(size.x * scale.x), pixels(size.y * scale.y));
        sync_renderer(gpu);
        if (target_.valid() && renderer_ready_) {
            sync_overlay(gpu);
            renderer_.draw(gpu, target_, scene_view(camera_, aspect));
            // The WebGPU backend takes a WGPUTextureView as the texture ID.
            const auto texture = reinterpret_cast<std::uintptr_t>(target_.view().Get());
            ImGui::GetWindowDrawList()->AddImage(ImTextureRef(static_cast<ImTextureID>(texture)),
                                                 origin, {origin.x + size.x, origin.y + size.y});
        }
        overlay(editor, tr, aspect);
    }
    ImGui::TextWrapped("%s", hint.c_str());
}

void GarmentPanel::status(const editor::Editor& editor, const i18n::Translator& tr) const {
    const DrapeState state = drape_.state();
    if (walk_.viewing()) {
        wrapped(tr.format(
            "app.walk.status",
            {{"seconds", fixed(static_cast<double>(walk_.frame()) * walk_.frame_time(), 1)},
             {"total", fixed(static_cast<double>(walk_.frames() - 1) * walk_.frame_time(), 1)}}));
    } else if (state == DrapeState::stopped) {
        wrapped(text(tr, editor::ready_key(editor.project())));
    } else {
        const std::optional<sim::SolverStats> stats = drape_.stats();
        wrapped(
            tr.format("app.drape.status",
                      {{"state", tr.get(state == DrapeState::playing ? "app.drape.state_playing"
                                                                     : "app.drape.state_paused")},
                       {"seconds", fixed(stats ? stats->simulated_s : 0.0, 1)},
                       {"rate", fixed(frame_rate_, 0)},
                       {"ms", fixed(stats ? stats->last_step_ms : 0.0, 0)},
                       {"solver", tr.get(drape_.solver_name_key())}}));
    }
    std::string frozen;
    for (const Uuid& id : editor.project().scene.frozen) {
        if (const pattern::Piece* piece = pattern::find_piece(editor.project(), id)) {
            frozen += (frozen.empty() ? "" : ", ") + piece->name;
        }
    }
    if (!frozen.empty()) {
        wrapped(tr.format("app.drape.frozen", {{"pieces", frozen}}));
    }
    std::string strong;
    std::string solid;
    for (const pattern::Piece& piece : editor.project().pieces) {
        const editor::PieceHold hold = drape_.held(piece.id);
        if (hold.strengthened) {
            strong += (strong.empty() ? "" : ", ") + piece.name;
        }
        if (hold.solid) {
            solid += (solid.empty() ? "" : ", ") + piece.name;
        }
    }
    if (!strong.empty()) {
        wrapped(tr.format("app.drape.held_strong", {{"pieces", strong}}));
    }
    if (!solid.empty()) {
        wrapped(tr.format("app.drape.held_solid", {{"pieces", solid}}));
    }
    if (const std::optional<Message>& note = drape_.solver_note()) {
        wrapped(tr.format(*note));
    }
    if (drape_.stats() && drape_.stats()->pair_overflow > 0) {
        problem(text(tr, "app.drape.contact_overflow"));
    }
    if (const std::optional<Message>& error = drape_.error()) {
        problem(tr.format("app.status.problem", {{"message", tr.format(*error)}}));
    }
    if (renderer_failed_) {
        problem(text(tr, "app.drape.no_view"));
    }
}

void GarmentPanel::holding(const editor::Editor& editor, const i18n::Translator& tr) {
    if (!fold_out(text(tr, "app.drape.hold") + "###hold")) {
        return;
    }
    const pattern::Piece* piece = editor.selected_piece();
    if (piece == nullptr) {
        wrapped(text(tr, "app.drape.hold_none"));
        return;
    }
    wrapped(tr.format("app.drape.hold_piece", {{"name", piece->name}}));
    const editor::PieceHold before = drape_.held(piece->id);
    editor::PieceHold hold = before;
    check(text(tr, "app.drape.hold_strong"), "###strengthen", hold.strengthened);
    item_tooltip(text(tr, "app.drape.hold_strong_tip"));
    ImGui::BeginDisabled(drape_.state() == DrapeState::stopped);
    bool solid = hold.solid.has_value();
    check(text(tr, "app.drape.hold_solid"), "###solidify", solid);
    ImGui::EndDisabled();
    item_tooltip(text(tr, "app.drape.hold_solid_tip"));
    if (solid) {
        double strength = hold.solid.value_or(sim::default_solidify_strength);
        wrapped(text(tr, "app.drape.hold_strength"));
        ImGui::SetNextItemWidth(-FLT_MIN);
        // ImGui's flag type is a plain int, so the bitwise OR is on signed values by design.
        // NOLINTNEXTLINE(bugprone-signed-bitwise)
        const int flags = ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp;
        ImGui::SliderScalar("###strength", ImGuiDataType_Double, &strength,
                            &sim::min_solidify_strength, &sim::max_solidify_strength, "%.0f ×",
                            flags);
        hold.solid = strength;
    } else {
        hold.solid.reset();
    }
    if (hold != before) {
        drape_.hold(piece->id, hold);
    }
}

void GarmentPanel::advanced(editor::Editor& editor, const i18n::Translator& tr) const {
    if (!fold_out(text(tr, "app.drape.advanced") + "###advanced")) {
        return;
    }
    const sim::QualityPreset& preset = drape_.preset();
    wrapped(
        tr.format("app.drape.adv_distance", {{"distance", fixed(preset.particle_distance_mm, 1)}}));
    wrapped(
        tr.format("app.drape.adv_steps", {{"substeps", std::to_string(preset.step.substeps)},
                                          {"iterations", std::to_string(preset.step.iterations)}}));
    wrapped(
        tr.format("app.drape.adv_points", {{"count", std::to_string(drape_.positions().size())}}));
    if (const std::optional<sim::SolverStats> stats = drape_.stats()) {
        wrapped(tr.format("app.drape.adv_solver", {{"solver", tr.get(drape_.solver_name_key())},
                                                   {"threads", std::to_string(stats->threads)}}));
    }
    wrapped(text(tr, "app.drape.solver_choice"));
    const pattern::Simulation& sim = editor.project().scene.simulation;
    for (const auto& [choice, key] : solvers) {
        if (ImGui::RadioButton((text(tr, key) + "###solver" + key).c_str(), sim.solver == choice)) {
            editor.set_simulation(sim.quality, choice);
        }
    }
}

void GarmentPanel::menu_items(editor::Editor& editor, const i18n::Translator& tr,
                              const render::Gpu& gpu) {
    const bool playing = drape_.state() == DrapeState::playing;
    if (ImGui::MenuItem(
            (text(tr, playing ? "app.drape.pause" : "app.drape.play") + "###play").c_str(),
            key_name(tr, "play").c_str())) {
        toggle_play(editor, gpu);
    }
    if (ImGui::MenuItem((text(tr, "app.drape.reset") + "###reset").c_str(),
                        key_name(tr, "reset").c_str(), false,
                        drape_.state() != DrapeState::stopped)) {
        reset();
    }
    ImGui::Separator();
    if (walk_.working()) {
        if (ImGui::MenuItem((text(tr, "app.walk.stop") + "###stop_walk").c_str())) {
            walk_.stop();
        }
    } else if (ImGui::MenuItem((text(tr, "app.walk.simulate") + "###simulate_walk").c_str(),
                               nullptr, false, drape_.stats().has_value())) {
        simulate_walk(editor, gpu, false);
    }
    if (ImGui::MenuItem((text(tr, "app.walk.play_menu") + "###play_walk").c_str(),
                        key_name(tr, "play_walk").c_str(), false, walk_.available())) {
        toggle_walk();
    }
    if (ImGui::MenuItem((text(tr, "app.walk.leave") + "###leave_walk").c_str(), nullptr, false,
                        walk_.viewing())) {
        leave_walk();
    }
    ImGui::Separator();
    const pattern::Simulation& sim = editor.project().scene.simulation;
    if (ImGui::BeginMenu((text(tr, "app.drape.quality") + "###quality").c_str())) {
        for (const auto& [q, key] : qualities) {
            if (ImGui::MenuItem((text(tr, key) + "###" + key).c_str(), nullptr, sim.quality == q)) {
                editor.set_simulation(q, sim.solver);
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu((text(tr, "app.drape.solver_choice") + "###solver").c_str())) {
        for (const auto& [choice, key] : solvers) {
            if (ImGui::MenuItem((text(tr, key) + "###" + key).c_str(), nullptr,
                                sim.solver == choice)) {
                editor.set_simulation(sim.quality, choice);
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu((text(tr, "app.drape.tool") + "###mouse_tool").c_str())) {
        for (const auto& [t, key] : mouse_tools) {
            if (ImGui::MenuItem((text(tr, key) + "###" + key).c_str(), nullptr,
                                mouse_tool(editor) == t)) {
                choose_tool(editor, t);
            }
        }
        ImGui::EndMenu();
    }
    ImGui::Separator();
    // At the middle of the view, as the keys act when the pointer is elsewhere.
    const std::optional<ClothHit> middle = walk_.viewing() ? std::nullopt : under(0.0, 0.0);
    if (ImGui::MenuItem(
            (text(tr, drape_.grabbing() ? "app.drape.let_go" : "app.drape.grab_middle") + "###grab")
                .c_str(),
            "G", false, drape_.grabbing() || (middle && drape_.stats()))) {
        if (drape_.grabbing()) {
            drape_.release_grab();
        } else if (middle) {
            drape_.grab(*middle);
        }
    }
    if (ImGui::MenuItem((text(tr, "app.drape.pin_middle") + "###pin").c_str(),
                        key_name(tr, "view_pin").c_str(), false, middle.has_value()) &&
        middle) {
        pin(editor, *middle);
    }
    if (ImGui::MenuItem((text(tr, "app.drape.freeze_middle") + "###freeze").c_str(),
                        key_name(tr, "view_freeze").c_str(), false, middle.has_value()) &&
        middle) {
        toggle_freeze(editor, *middle);
    }
    if (ImGui::MenuItem((text(tr, "app.drape.whole_body") + "###frame").c_str(),
                        text(tr, "app.key.home").c_str())) {
        moved_by_hand();
        look_at_all();
    }
    if (ImGui::BeginMenu((text(tr, "app.drape.keys") + "###keys").c_str())) {
        constexpr float width_in_lines = 24.0F;
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * width_in_lines);
        ImGui::TextUnformatted(
            tr.format("app.drape.keys_list", {{"reset", key_name(tr, "view_reset")},
                                              {"grab", key_name(tr, "view_grab")},
                                              {"pin", key_name(tr, "view_pin")},
                                              {"freeze", key_name(tr, "view_freeze")},
                                              {"paint", key_name(tr, "view_paint")}})
                .c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndMenu();
    }
}

// --- input -------------------------------------------------------------------------------------

std::optional<ClothHit> GarmentPanel::under(double x, double y) const {
    if (view_w_ <= 0.0F || view_h_ <= 0.0F) {
        return std::nullopt;
    }
    return drape_.pick(camera_.ray(x, y, view_w_ / view_h_));
}

std::optional<ClothHit> GarmentPanel::aimed() const {
    if (walk_.viewing()) { // to be looked at only
        return std::nullopt;
    }
    return hovered_ ? under(mouse_x_, mouse_y_) : under(0.0, 0.0);
}

void GarmentPanel::pin(editor::Editor& editor, const ClothHit& hit) {
    // Held where it is now (D8: the pattern point, never a mesh vertex).
    const pattern::Point3 world{1e3 * hit.world.x, 1e3 * hit.world.y, 1e3 * hit.world.z};
    editor.add_pin(hit.point, world);
}

void GarmentPanel::toggle_freeze(editor::Editor& editor, const ClothHit& hit) {
    const std::vector<Uuid>& frozen = editor.project().scene.frozen;
    const bool is_frozen = std::find(frozen.begin(), frozen.end(), hit.point.piece) != frozen.end();
    editor.freeze_piece(hit.point.piece, !is_frozen);
}

void GarmentPanel::nudge_grab(double right, double up, double forward) {
    if (const std::optional<Vec3d> target = drape_.grab_target()) {
        Vec3d t = add(*target, camera_.right(), right * grab_step_m);
        t = add(t, camera_.up(), up * grab_step_m);
        t = add(t, camera_.forward(), forward * grab_step_m);
        drape_.move_grab(t);
    }
}

void GarmentPanel::view_input(editor::Editor& editor, float aspect) {
    const ImGuiIO& io = ImGui::GetIO();
    hovered_ = ImGui::IsItemHovered();
    mouse_x_ = 2.0 * (io.MousePos.x - view_x_) / view_w_ - 1.0;
    mouse_y_ = 1.0 - 2.0 * (io.MousePos.y - view_y_) / view_h_;

    if (hovered_ && io.MouseWheel != 0.0F) {
        moved_by_hand();
        camera_.zoom(std::pow(1.0 / zoom_step, static_cast<double>(io.MouseWheel)));
    }
    body_hover_ = body_drag_ ? std::optional(body_drag_->handle)
                  : hovered_ ? handle_at(io.MousePos.x, io.MousePos.y, aspect)
                             : std::nullopt;
    if (!orbiting_ && !brushing_ && !body_drag_ && drag_view()) {
        return;
    }
    if (picking_ && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        picked_ = camera_.ray(mouse_x_, mouse_y_, aspect);
        return;
    }
    if (!body_drag_ && body_hover_ && placed_body_ && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        body_drag_ = BodyDrag{.handle = *body_hover_,
                              .start = *placed_body_,
                              .now = *placed_body_,
                              .mouse_x = io.MousePos.x,
                              .mouse_y = io.MousePos.y};
    }
    if (body_drag_) {
        drag_body(editor, aspect);
    } else if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        orbiting_ = true;
        if (const std::optional<ClothHit> hit =
                walk_.viewing() ? std::nullopt : under(mouse_x_, mouse_y_)) {
            switch (mouse_tool(editor)) {
            case MouseTool::grab:
                if (drape_.state() != DrapeState::stopped) {
                    drape_.grab(*hit);
                    orbiting_ = false;
                }
                break;
            case MouseTool::pin:
                pin(editor, *hit);
                orbiting_ = false;
                break;
            case MouseTool::freeze:
                toggle_freeze(editor, *hit);
                orbiting_ = false;
                break;
            case MouseTool::paint:
                editor.paint_down(hit->point);
                brushing_ = true;
                orbiting_ = false;
                break;
            }
        }
    }
    if (brushing_) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            editor.paint_up();
            brushing_ = false;
        } else if (const std::optional<ClothHit> hit = under(mouse_x_, mouse_y_)) {
            editor.paint_move(hit->point);
        }
    }
    if (drape_.grabbing() && ImGui::IsMouseDown(ImGuiMouseButton_Left) && !orbiting_) {
        // The target moves in the plane facing the view through where it is now.
        const std::optional<Vec3d> target = drape_.grab_target();
        const editor::Ray ray = camera_.ray(mouse_x_, mouse_y_, aspect);
        const Vec3d f = camera_.forward();
        const double along = dot(ray.direction, f);
        if (target && along > 1e-6) {
            const Vec3d to{target->x - ray.origin.x, target->y - ray.origin.y,
                           target->z - ray.origin.z};
            drape_.move_grab(add(ray.origin, ray.direction, dot(to, f) / along));
        }
    }
    if (!orbiting_ && drape_.grabbing() && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        drape_.release_grab();
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        orbiting_ = false;
    }
    if (ImGui::IsItemActive() && orbiting_) {
        move_view(editor::ViewMove::orbit);
    }
}

void GarmentPanel::move_view(editor::ViewMove move) {
    const ImGuiIO& io = ImGui::GetIO();
    if (move != editor::ViewMove::none && (io.MouseDelta.x != 0.0F || io.MouseDelta.y != 0.0F)) {
        moved_by_hand();
    }
    switch (move) {
    case editor::ViewMove::none:
        break;
    case editor::ViewMove::orbit:
        camera_.orbit(-io.MouseDelta.x * orbit_per_pixel, io.MouseDelta.y * orbit_per_pixel);
        break;
    case editor::ViewMove::pan:
        camera_.pan(-io.MouseDelta.x / view_h_, io.MouseDelta.y / view_h_);
        break;
    case editor::ViewMove::zoom: {
        const float line = ImGui::GetFontSize();
        camera_.zoom(editor::zoom_factor(io.MouseDelta.x / line, -io.MouseDelta.y / line));
        break;
    }
    }
}

// The view's own drags (FR-VIS-06). One that began as a move of the view stays one until the
// button is let go, whatever keys are held meanwhile.
bool GarmentPanel::drag_view() {
    const ImGuiIO& io = ImGui::GetIO();
    constexpr std::array<std::pair<ImGuiMouseButton, editor::MouseButton>, 3> buttons{
        {{ImGuiMouseButton_Left, editor::MouseButton::left},
         {ImGuiMouseButton_Middle, editor::MouseButton::middle},
         {ImGuiMouseButton_Right, editor::MouseButton::right}}};
    if (!view_drag_) {
        for (const auto& [button, name] : buttons) {
            const editor::ViewMove move =
                editor::view_move(view_.navigation, name,
                                  {.shift = io.KeyShift, .ctrl = io.KeyCtrl, .alt = io.KeyAlt});
            if (move != editor::ViewMove::none && ImGui::IsItemClicked(button)) {
                view_drag_ = {button, move};
                break;
            }
        }
    }
    if (!view_drag_) {
        return false;
    }
    if (!ImGui::IsMouseDown(view_drag_->first)) {
        view_drag_.reset();
        return false;
    }
    move_view(view_drag_->second);
    return true;
}

void GarmentPanel::keys(editor::Editor& editor, const render::Gpu& gpu) {
    const bool shift = ImGui::GetIO().KeyShift;
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
        if (walk_.viewing()) {
            toggle_walk();
        } else {
            toggle_play(editor, gpu);
        }
    }
    if (walk_.viewing()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Comma, true) && walk_.frame() > 0) {
            walk_.pause();
            walk_.seek(walk_.frame() - 1);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Period, true)) {
            walk_.pause();
            walk_.seek(walk_.frame() + 1);
        }
    }
    if (key("view_reset")) {
        reset();
    }
    if (key("view_grab")) {
        if (drape_.grabbing()) {
            drape_.release_grab();
        } else if (const std::optional<ClothHit> hit = aimed()) {
            drape_.grab(*hit);
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (!picking_) {
            leave_walk();
        }
        drape_.release_grab();
        picking_ = false;
    }
    if (picking_ && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                     ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) {
        picked_ =
            camera_.ray(hovered_ ? mouse_x_ : 0.0, hovered_ ? mouse_y_ : 0.0, view_w_ / view_h_);
    }
    if (key("view_pin")) {
        if (const std::optional<ClothHit> hit = aimed()) {
            pin(editor, *hit);
        }
    }
    if (key("view_freeze")) {
        if (const std::optional<ClothHit> hit = aimed()) {
            toggle_freeze(editor, *hit);
        }
    }
    if (key("view_paint")) {
        // Takes up the Paint tool; then paints one spot.
        if (editor.tool() != editor::Tool::paint) {
            choose_tool(editor, MouseTool::paint);
        } else if (const std::optional<ClothHit> hit = aimed()) {
            editor.paint_down(hit->point);
            editor.paint_up();
        }
    }
    const std::array<std::pair<ImGuiKey, std::array<double, 2>>, 4> arrows{
        {{ImGuiKey_LeftArrow, {-1.0, 0.0}},
         {ImGuiKey_RightArrow, {1.0, 0.0}},
         {ImGuiKey_UpArrow, {0.0, 1.0}},
         {ImGuiKey_DownArrow, {0.0, -1.0}}}};
    for (const auto& [arrow, d] : arrows) {
        if (!ImGui::IsKeyPressed(arrow, true)) {
            continue;
        }
        if (drape_.grabbing()) {
            nudge_grab(d[0], d[1], 0.0);
        } else if (moved_by_hand(); shift) {
            camera_.pan(d[0] * pan_step, d[1] * pan_step);
        } else {
            camera_.orbit(-d[0] * orbit_step_rad, -d[1] * orbit_step_rad);
        }
    }
    if (drape_.grabbing()) {
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) {
            nudge_grab(0.0, 0.0, -1.0);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) {
            nudge_grab(0.0, 0.0, 1.0);
        }
    }
    for (const ImGuiKey zoom : {ImGuiKey_Equal, ImGuiKey_KeypadAdd}) {
        if (ImGui::IsKeyPressed(zoom, true)) {
            moved_by_hand();
            camera_.zoom(1.0 / zoom_step);
        }
    }
    for (const ImGuiKey zoom : {ImGuiKey_Minus, ImGuiKey_KeypadSubtract}) {
        if (ImGui::IsKeyPressed(zoom, true)) {
            moved_by_hand();
            camera_.zoom(zoom_step);
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) {
        moved_by_hand();
        look_at_all();
    }
}

// --- overlay -----------------------------------------------------------------------------------

std::optional<std::array<float, 2>> GarmentPanel::to_screen(Vec3d p, float aspect) const {
    const auto ndc = camera_.project(p, aspect);
    if (!ndc) {
        return std::nullopt;
    }
    return std::array<float, 2>{view_x_ + static_cast<float>(0.5 * ((*ndc)[0] + 1.0)) * view_w_,
                                view_y_ + static_cast<float>(0.5 * (1.0 - (*ndc)[1])) * view_h_};
}

std::optional<std::array<float, 2>> GarmentPanel::to_screen(Vec3d p) const {
    return view_h_ > 0.0F ? to_screen(p, view_w_ / view_h_) : std::nullopt;
}

// --- overlays (FR-VIS-03)
// ----------------------------------------------------------------------

void GarmentPanel::overlay_choice(const editor::Editor& editor, const i18n::Translator& tr) {
    const std::string label = text(tr, "app.drape.overlay");
    std::string current;
    float widest = 0.0F;
    for (const auto& [kind, key] : overlays) {
        widest = std::max(widest, ImGui::CalcTextSize(text(tr, key).c_str()).x);
        if (kind == overlay_kind_) {
            current = text(tr, key);
        }
    }
    // Then the fabric's own values, one entry a channel.
    const bool painting = editor.tool() == editor::Tool::paint;
    const pattern::Channel shown = painting ? editor.painted_channel() : chosen_channel_;
    for (std::size_t i = 0; i < pattern::channel_names.size(); ++i) {
        const auto channel = static_cast<pattern::Channel>(i);
        const std::string name = text(tr, editor::channel_label_key(channel));
        widest = std::max(widest, ImGui::CalcTextSize(name.c_str()).x);
        if (overlay_kind_ == editor::OverlayKind::fabric && channel == shown) {
            current = name;
        }
    }
    const float combo = widest + ImGui::GetFrameHeight() + 2.0F * ImGui::GetStyle().FramePadding.x;
    flow(ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().ItemSpacing.x + combo);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label.c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(std::min(combo, ImGui::GetContentRegionAvail().x));
    ImGui::BeginDisabled(painting); // the Paint tool shows what it paints
    if (ImGui::BeginCombo("###overlay", current.c_str())) {
        for (const auto& [kind, key] : overlays) {
            if (ImGui::Selectable(text(tr, key).c_str(), kind == overlay_kind_)) {
                chosen_kind_ = kind;
            }
        }
        ImGui::Separator();
        for (std::size_t i = 0; i < pattern::channel_names.size(); ++i) {
            const auto channel = static_cast<pattern::Channel>(i);
            if (ImGui::Selectable(text(tr, editor::channel_label_key(channel)).c_str(),
                                  overlay_kind_ == editor::OverlayKind::fabric &&
                                      channel == shown)) {
                chosen_kind_ = editor::OverlayKind::fabric;
                chosen_channel_ = channel;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    item_tooltip(text(tr, "app.drape.overlay_tip"));
}

void GarmentPanel::sync_overlay(const render::Gpu& gpu) {
    const auto show = [&](editor::OverlayMap map, std::uint32_t revision, std::uint32_t moment) {
        overlay_map_ = std::move(map);
        std::vector<render::Colour> colours;
        colours.reserve(overlay_map_.values.size());
        for (const std::array<float, 3>& c : editor::vertex_colours(overlay_map_)) {
            colours.push_back({c[0], c[1], c[2], 1.0});
        }
        renderer_.set_vertex_colours(gpu, render::Layer::garment, colours);
        overlay_drawn_ = true;
        overlay_revision_ = revision;
        overlay_moment_ = moment;
    };
    const bool job_ready =
        pressure_job_.valid() &&
        pressure_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    editor::OverlayMap finished;
    if (job_ready) {
        finished = pressure_job_.get();
    }
    if (overlay_kind_ == editor::OverlayKind::none || drape_.positions().empty()) {
        if (overlay_drawn_) {
            renderer_.set_vertex_colours(gpu, render::Layer::garment, {});
            overlay_drawn_ = false;
        }
        overlay_map_ = {};
        return;
    }
    const std::uint32_t moment = drape_.moment();
    const bool fresh = !overlay_drawn_ || overlay_map_.kind != overlay_kind_ ||
                       overlay_revision_ != drape_.revision();
    if (overlay_kind_ == editor::OverlayKind::fabric) {
        if (fabric_overlay_ && (fresh || fabric_overlay_new_)) {
            fabric_overlay_new_ = false;
            show(fabric_overlay_->map, drape_.revision(), moment);
        }
        return;
    }
    if (overlay_kind_ == editor::OverlayKind::stretch) {
        if (fresh || moment != overlay_moment_) {
            show(editor::stretch_map(drape_.model(), drape_.positions()), drape_.revision(),
                 moment);
        }
        return;
    }
    // Pressure: show a finished job that still fits the mesh, then start the next when the
    // garment has moved on and the last one is old enough.
    if (job_ready && finished.kind == editor::OverlayKind::pressure &&
        job_revision_ == drape_.revision()) {
        show(std::move(finished), job_revision_, job_moment_);
    }
    if (pressure_job_.valid()) {
        return;
    }
    bool due = fresh;
    // A walking body is another one each frame, measured with the job.
    const bool walking = drape_.elsewhere();
    if (!walking && (!body_distance_ || distance_revision_ != drape_.body_revision())) {
        const sim::BodyMesh& body = drape_.body();
        body_distance_ =
            body.positions.empty() ? nullptr : std::make_shared<const sim::BodyDistance>(body);
        distance_revision_ = drape_.body_revision();
        due = true;
    }
    const double now = ImGui::GetTime();
    if (!due && moment != overlay_moment_) {
        due = (drape_.state() != DrapeState::playing && !walk_.playing()) ||
              now - overlay_wall_s_ >= pressure_interval_s;
    }
    if (!due) {
        return;
    }
    overlay_wall_s_ = now;
    job_revision_ = drape_.revision();
    job_moment_ = moment;
    if (walking) {
        pressure_job_ =
            std::async(std::launch::async, [model = drape_.model(), positions = drape_.positions(),
                                            body = drape_.body(), step = drape_.preset().step] {
                sim::ColliderSet colliders;
                colliders.body = std::make_shared<const sim::BodyMesh>(body);
                const sim::BodyDistance distance(body);
                return editor::pressure_map(model, positions, colliders, &distance, step);
            });
        return;
    }
    const std::optional<sim::ColliderSet>& colliders = drape_.colliders();
    pressure_job_ =
        std::async(std::launch::async, [model = drape_.model(), positions = drape_.positions(),
                                        colliders = colliders ? *colliders : sim::ColliderSet{},
                                        body = body_distance_, step = drape_.preset().step] {
            return editor::pressure_map(model, positions, colliders, body.get(), step);
        });
}

// The overlay's legend, above the view so it hides none of the garment: what the colours show
// and in which unit, the ramp from 0 to its top with both numbers, and the value at the aimed
// point as text, so the overlay never relies on colour alone (NFR-UX-03).
void GarmentPanel::legend(const i18n::Translator& tr) const {
    if (overlay_kind_ == editor::OverlayKind::none ||
        overlay_map_.kind == editor::OverlayKind::none || overlay_map_.values.empty()) {
        return;
    }
    draw_legend(overlay_map_, tr);
    const std::optional<ClothHit> hit = hovered_   ? under(mouse_x_, mouse_y_)
                                        : focused_ ? under(0.0, 0.0)
                                                   : std::nullopt;
    const sim::SimMesh& mesh = drape_.model().mesh;
    if (hit && overlay_revision_ == drape_.revision() &&
        overlay_map_.values.size() == mesh.positions.size()) {
        wrapped(legend_readout(overlay_map_, editor::value_at(overlay_map_, mesh, hit->at), tr));
    } else {
        wrapped(text(tr, "app.drape.value_hint"));
    }
}

// --- the imported body's handles (FR-AVA-07) ---------------------------------------------------

std::optional<std::pair<Vec3d, double>> GarmentPanel::handles() const {
    if (!placed_body_ || drape_.state() != DrapeState::stopped || drape_.body().positions.empty()) {
        return std::nullopt;
    }
    constexpr double m_per_mm = 0.001;
    const Vec3d origin{placed_body_->position_mm.x * m_per_mm,
                       placed_body_->position_mm.y * m_per_mm,
                       placed_body_->position_mm.z * m_per_mm};
    const Vec3d eye = camera_.eye();
    const Vec3d to{origin.x - eye.x, origin.y - eye.y, origin.z - eye.z};
    // A fixed share of the distance from the eye, so the handles keep their size on screen.
    return std::pair{origin, handle_reach * std::sqrt(dot(to, to))};
}

std::vector<Vec3d> GarmentPanel::handle_points(editor::BodyHandle handle, Vec3d origin,
                                               double length) {
    switch (handle) {
    case editor::BodyHandle::left_right:
        return {origin, add(origin, {1.0, 0.0, 0.0}, length)};
    case editor::BodyHandle::up_down:
        return {origin, add(origin, {0.0, 1.0, 0.0}, length)};
    case editor::BodyHandle::back_front:
        return {origin, add(origin, {0.0, 0.0, 1.0}, length)};
    case editor::BodyHandle::turn:
        break;
    }
    constexpr int sides = 48;
    std::vector<Vec3d> ring;
    for (int k = 0; k <= sides; ++k) {
        const double a = 2.0 * std::numbers::pi * k / sides;
        ring.push_back(add(origin, {std::cos(a), 0.0, std::sin(a)}, ring_share * length));
    }
    return ring;
}

std::optional<editor::BodyHandle> GarmentPanel::handle_at(float x, float y, float aspect) const {
    const std::optional<std::pair<Vec3d, double>> at = handles();
    if (!at) {
        return std::nullopt;
    }
    std::optional<editor::BodyHandle> best;
    double nearest = handle_reach_lines * ImGui::GetFontSize();
    for (const editor::BodyHandle h : body_handles) {
        std::optional<std::array<float, 2>> previous;
        for (const Vec3d& p : handle_points(h, at->first, at->second)) {
            const std::optional<std::array<float, 2>> s = to_screen(p, aspect);
            if (s && previous) {
                // Distance from (x, y) to the segment previous-s.
                const double ax = (*previous)[0];
                const double ay = (*previous)[1];
                const double dx = (*s)[0] - ax;
                const double dy = (*s)[1] - ay;
                const double len2 = dx * dx + dy * dy;
                const double t =
                    len2 > 0.0 ? std::clamp(((x - ax) * dx + (y - ay) * dy) / len2, 0.0, 1.0) : 0.0;
                const double ex = x - (ax + t * dx);
                const double ey = y - (ay + t * dy);
                const double d = std::sqrt(ex * ex + ey * ey);
                if (d < nearest) {
                    nearest = d;
                    best = h;
                }
            }
            previous = s;
        }
    }
    return best;
}

void GarmentPanel::drag_body(editor::Editor& editor, float aspect) {
    const std::optional<std::pair<Vec3d, double>> at = handles();
    const auto finish = [&] {
        body_drag_.reset();
        body_revision_ = drape_.body_revision() - 1; // the body as built, again
    };
    if (!at || !body_drag_ || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        finish();
        return;
    }
    BodyDrag& drag = *body_drag_;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const BodyDrag done = drag;
        finish();
        if (!(done.now == done.start)) {
            editor.set_body_transform(done.now);
        }
        return;
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const double mx = mouse.x - drag.mouse_x;
    const double my = mouse.y - drag.mouse_y;
    double amount = 0.0;
    if (drag.handle == editor::BodyHandle::turn) {
        amount = mx * turn_per_line / ImGui::GetFontSize();
    } else {
        // Along the arrow as it appears on screen.
        const std::vector<Vec3d> arrow = handle_points(drag.handle, at->first, at->second);
        const std::optional<std::array<float, 2>> s0 = to_screen(arrow[0], aspect);
        const std::optional<std::array<float, 2>> s1 = to_screen(arrow[1], aspect);
        if (s0 && s1) {
            const double dx = (*s1)[0] - (*s0)[0];
            const double dy = (*s1)[1] - (*s0)[1];
            const double len2 = dx * dx + dy * dy;
            if (len2 > 1.0) {
                constexpr double mm_per_m = 1000.0;
                amount = std::round(mm_per_m * at->second * (mx * dx + my * dy) / len2);
            }
        }
    }
    drag.amount = amount;
    drag.now = editor::dragged_transform(drag.start, drag.handle, amount);
}

void GarmentPanel::draw_handles(const i18n::Translator& tr, float aspect) const {
    const std::optional<std::pair<Vec3d, double>> at = handles();
    if (!at) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float unit = ImGui::GetFontSize() / 16.0F;
    for (const editor::BodyHandle h : body_handles) {
        const bool lit = body_hover_ == h;
        const ImU32 colour = lit ? focus_colour : marker_fill;
        std::vector<ImVec2> line;
        for (const Vec3d& p : handle_points(h, at->first, at->second)) {
            if (const std::optional<std::array<float, 2>> s = to_screen(p, aspect)) {
                line.emplace_back((*s)[0], (*s)[1]);
            }
        }
        if (line.size() < 2) {
            continue;
        }
        const float wide = (lit ? 6.0F : 4.5F) * unit;
        dl->AddPolyline(line.data(), static_cast<int>(line.size()), marker_ring, wide);
        dl->AddPolyline(line.data(), static_cast<int>(line.size()), colour, wide - 2.5F * unit);
        if (h != editor::BodyHandle::turn) {
            dl->AddCircleFilled(line.back(), 5.5F * unit, marker_ring);
            dl->AddCircleFilled(line.back(), 4.0F * unit, colour);
        }
        if (!lit) {
            continue;
        }
        // What the handle does, and while dragged by how much, as text beside it.
        const auto& [handle, key] = handle_names[static_cast<std::size_t>(h)];
        std::string label = text(tr, key);
        if (body_drag_) {
            label = h == editor::BodyHandle::turn
                        ? tr.format("app.drape.handle_degrees",
                                    {{"name", label}, {"degrees", fixed(body_drag_->amount, 0)}})
                        : tr.format("app.drape.handle_mm",
                                    {{"name", label}, {"mm", fixed(body_drag_->amount, 0)}});
        }
        const ImVec2 size = ImGui::CalcTextSize(label.c_str());
        const ImVec2 tip(line.back().x + 8.0F * unit, line.back().y - 0.5F * size.y);
        const float pad = 3.0F * unit;
        dl->AddRectFilled({tip.x - pad, tip.y - pad}, {tip.x + size.x + pad, tip.y + size.y + pad},
                          IM_COL32(0, 0, 0, 215));
        dl->AddText(tip, IM_COL32(255, 255, 255, 255), label.c_str());
    }
}

// The brush where it would paint: a circle of its radius lying on the cloth.
void GarmentPanel::brush_ring(const editor::Editor& editor, float aspect) const {
    const editor::PaintOptions& paint = editor.options().paint;
    if (editor.tool() != editor::Tool::paint || paint.mode != editor::PaintMode::brush ||
        !(hovered_ || focused_)) {
        return;
    }
    const std::optional<ClothHit> hit = aimed();
    if (!hit) {
        return;
    }
    const std::array<std::uint32_t, 3>& t = drape_.triangles()[hit->at.triangle];
    const auto corner = [&](std::size_t i) {
        const sim::Vec3f& p = drape_.positions()[t[i]];
        return Vec3d{p.x, p.y, p.z};
    };
    const Vec3d e1 = add(corner(1), corner(0), -1.0);
    const Vec3d e2 = add(corner(2), corner(0), -1.0);
    const double l1 = std::sqrt(dot(e1, e1));
    if (!(l1 > 0.0)) {
        return;
    }
    const Vec3d u = add({}, e1, 1.0 / l1);
    const Vec3d across = add(e2, u, -dot(e2, u));
    const double l2 = std::sqrt(dot(across, across));
    if (!(l2 > 0.0)) {
        return;
    }
    const Vec3d v = add({}, across, 1.0 / l2);
    constexpr double m_per_mm = 0.001;
    constexpr int sides = 48;
    const double r = paint.radius_mm * m_per_mm;
    std::vector<ImVec2> ring;
    for (int k = 0; k <= sides; ++k) {
        const double a = 2.0 * std::numbers::pi * k / sides;
        const Vec3d p = add(add(hit->world, u, r * std::cos(a)), v, r * std::sin(a));
        if (const std::optional<std::array<float, 2>> s = to_screen(p, aspect)) {
            ring.emplace_back((*s)[0], (*s)[1]);
        }
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float unit = ImGui::GetFontSize() / 16.0F;
    dl->AddPolyline(ring.data(), static_cast<int>(ring.size()), marker_ring, 3.5F * unit);
    dl->AddPolyline(ring.data(), static_cast<int>(ring.size()), marker_fill, 1.5F * unit);
}

void GarmentPanel::overlay(const editor::Editor& editor, const i18n::Translator& tr,
                           float aspect) const {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 lo(view_x_, view_y_);
    const ImVec2 hi(view_x_ + view_w_, view_y_ + view_h_);
    dl->PushClipRect(lo, hi, true);
    const float unit = ImGui::GetFontSize() / 16.0F;
    const auto screen = [&](Vec3d p) -> std::optional<ImVec2> {
        const std::optional<std::array<float, 2>> at = to_screen(p, aspect);
        return at ? std::optional<ImVec2>(ImVec2((*at)[0], (*at)[1])) : std::nullopt;
    };
    const auto marker = [&](ImVec2 at, float radius) {
        dl->AddCircleFilled(at, radius + 1.5F * unit, marker_ring);
        dl->AddCircleFilled(at, radius, marker_fill);
    };
    for (const Vec3d& p : drape_.pin_points()) {
        if (const auto at = screen(p)) {
            marker(*at, 4.0F * unit);
        }
    }
    draw_handles(tr, aspect);
    brush_ring(editor, aspect);
    if (const std::optional<sim::BaryPoint> grabbed = drape_.grabbed()) {
        const auto from = screen(drape_.point(*grabbed));
        const std::optional<Vec3d> target = drape_.grab_target();
        const auto to = target ? screen(*target) : std::nullopt;
        if (from && to) {
            dl->AddLine(*from, *to, marker_ring, 3.5F * unit);
            dl->AddLine(*from, *to, marker_fill, 1.5F * unit);
            marker(*to, 5.0F * unit);
        }
    }
    if (drape_.positions().empty() && drape_.state() == DrapeState::stopped) {
        const std::string empty = text(tr, "app.drape.empty");
        const float margin = ImGui::GetFontSize();
        const float wrap = std::max(view_w_ - 2.0F * margin, margin);
        const ImVec2 size = ImGui::CalcTextSize(empty.c_str(), nullptr, false, wrap);
        const ImVec2 at(std::floor(view_x_ + 0.5F * (view_w_ - size.x)), view_y_ + margin);
        dl->AddRectFilled({at.x - 0.5F * margin, at.y - 0.25F * margin},
                          {at.x + size.x + 0.5F * margin, at.y + size.y + 0.25F * margin},
                          IM_COL32(0, 0, 0, 200));
        dl->AddText(nullptr, 0.0F, at, IM_COL32(255, 255, 255, 255), empty.c_str(), nullptr, wrap);
    }
    if (focused_) {
        // The keyboard aim at the middle of the view, and the focus frame (3:1 or more).
        const ImVec2 c(view_x_ + 0.5F * view_w_, view_y_ + 0.5F * view_h_);
        const float arm = 8.0F * unit;
        for (const auto [thickness, colour] :
             {std::pair{4.0F * unit, marker_ring}, std::pair{2.0F * unit, focus_colour}}) {
            dl->AddLine({c.x - arm, c.y}, {c.x + arm, c.y}, colour, thickness);
            dl->AddLine({c.x, c.y - arm}, {c.x, c.y + arm}, colour, thickness);
        }
        const float w = 2.0F * unit;
        dl->AddRect({lo.x + 0.5F * w, lo.y + 0.5F * w}, {hi.x - 0.5F * w, hi.y - 0.5F * w},
                    focus_colour, 0.0F, w);
    }
    dl->PopClipRect();
}

} // namespace fuail::app
