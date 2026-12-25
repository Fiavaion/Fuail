#include "shell.hpp"

#include "legend.hpp"
#include "widgets.hpp"

#include <fuail/core/product.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <imgui.h>
#include <imgui_internal.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fuail::app {

namespace {

// Stable ImGui identities. Labels change with the language; "###" keeps the identity, so the
// dock layout and open menus survive a language switch.
constexpr const char* dockspace_id = "###dockspace";
constexpr const char* pattern_id = "###pattern";
constexpr const char* properties_id = "###properties";
constexpr const char* garment_id = "###garment";
constexpr const char* fabric_id = "###fabric";
constexpr const char* avatar_id = "###avatar";
constexpr const char* fit_id = "###fit";
constexpr const char* walk_id = "###walk";
constexpr const char* present_id = "###present";
constexpr const char* open_dialog_id = "###open_dialog";
constexpr const char* save_dialog_id = "###save_dialog";
constexpr const char* unsaved_dialog_id = "###unsaved_dialog";

// The 3D view gets a little over a third of the window, so the body reads at full height.
constexpr float pattern_share = 0.4F;    // of the window width
constexpr float properties_share = 0.4F; // of the rest

std::string label(std::string_view text, const char* id) {
    return std::string(text) + id;
}

void build_default_layout(ImGuiID dockspace) {
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
    ImGuiID left = 0;
    ImGuiID right = 0;
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Left, pattern_share, &left, &right);
    ImGuiID middle = 0;
    ImGuiID far_right = 0;
    ImGui::DockBuilderSplitNode(right, ImGuiDir_Left, properties_share, &middle, &far_right);
    ImGui::DockBuilderDockWindow(pattern_id, left);
    ImGui::DockBuilderDockWindow(properties_id, middle);
    // The Body, Walk and Present panels share the middle column with Properties, so the 3D view and
    // its tapes stay in sight beside them.
    ImGui::DockBuilderDockWindow(avatar_id, middle);
    ImGui::DockBuilderDockWindow(fit_id, middle);
    ImGui::DockBuilderDockWindow(walk_id, middle);
    ImGui::DockBuilderDockWindow(present_id, middle);
    // The Fabric panel shares the right-hand column with the 3D view (see Shell::draw for the
    // tab order).
    ImGui::DockBuilderDockWindow(fabric_id, far_right);
    ImGui::DockBuilderDockWindow(garment_id, far_right);
    ImGui::DockBuilderFinish(dockspace);
}

} // namespace

Shell::Shell(i18n::Translator& translator) : tr_(translator) {
    editor_.set_piece_name_format(std::string(tr_.get("app.piece.default_name")));
}

void Shell::set_language(i18n::Language language) {
    tr_.set_language(language);
    editor_.set_piece_name_format(std::string(tr_.get("app.piece.default_name")));
}

std::optional<Message> Shell::open_project(const std::string& path) {
    return editor_.open(path);
}

bool Shell::may_close() {
    if (!editor_.dirty() || quit_) {
        return true;
    }
    request(Pending::quit);
    return false;
}

void Shell::draw(const render::Gpu& gpu) {
    garment_.update(editor_);
    fit_.update(editor_, garment_);
    handle_shortcuts(gpu);
    draw_menu_bar(gpu);
    const ImGuiID dockspace = ImGui::GetID(dockspace_id);
    const bool first_frame = !layout_built_;
    if (first_frame) {
        build_default_layout(dockspace);
        layout_built_ = true;
    }
    ImGui::DockSpaceOverViewport(dockspace, ImGui::GetMainViewport());
    draw_pattern_panel(gpu);
    draw_properties_panel();
    draw_avatar_panel();
    draw_fit_panel();
    draw_walk_panel(gpu);
    draw_present_panel(gpu);
    // Submitted before the garment view so its tab comes first, and brought to the front once
    // every panel exists (a new window takes the focus when it is created).
    draw_fabric_panel();
    draw_garment_panel(gpu);
    present_.update(editor_, gpu, garment_);
    if (first_frame) {
        ImGui::SetWindowFocus(properties_id);
        ImGui::SetWindowFocus(play_on_start_ ? garment_id : fabric_id);
        if (play_on_start_) {
            garment_.toggle_play(editor_, gpu);
        }
    }
    draw_dialogs(gpu);
}

bool Shell::panels_docked_in_language(std::vector<ImGuiID>& dock_ids) const {
    dock_ids.clear();
    for (const auto [key, id] :
         {std::pair{"app.panel.pattern", pattern_id}, std::pair{"app.panel.garment", garment_id}}) {
        // "###" makes the identity the part after it, so the bare id finds the window.
        const ImGuiWindow* const window = ImGui::FindWindowByName(id);
        if (window == nullptr || window->DockId == 0 || label(tr_.get(key), id) != window->Name) {
            return false;
        }
        dock_ids.push_back(window->DockId);
    }
    return true;
}

// --- files -------------------------------------------------------------------------------------

void Shell::request(Pending action) {
    if (editor_.dirty()) {
        pending_ = action;
        open_popup_ = unsaved_dialog_id;
    } else {
        carry_out(action);
    }
}

void Shell::carry_out(Pending action) {
    pending_ = Pending::none;
    switch (action) {
    case Pending::none:
        break;
    case Pending::new_project:
        editor_.new_project();
        break;
    case Pending::open:
        begin_path_dialog(open_dialog_id);
        break;
    case Pending::quit:
        quit_ = true;
        break;
    }
}

void Shell::begin_path_dialog(const char* id) {
    path_.fill('\0');
    if (const std::optional<std::string>& path = editor_.path()) {
        std::memcpy(path_.data(), path->data(), std::min(path->size(), path_.size() - 1));
    }
    dialog_error_.clear();
    focus_path_ = true;
    open_popup_ = id;
}

void Shell::save() {
    if (!editor_.path()) {
        begin_path_dialog(save_dialog_id);
        return;
    }
    if (const std::optional<Message> error = editor_.save(*editor_.path())) {
        begin_path_dialog(save_dialog_id);
        dialog_error_ = tr_.format(*error);
    }
}

// --- menus and shortcuts -----------------------------------------------------------------------

void Shell::handle_shortcuts(const render::Gpu& gpu) {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        return;
    }
    if (!io.KeyCtrl && !io.KeyAlt) {
        garment_.global_shortcuts(editor_, gpu);
    }
    if (io.KeyCtrl && !io.KeyAlt) {
        if (ImGui::IsKeyPressed(ImGuiKey_N, false)) {
            request(Pending::new_project);
        } else if (ImGui::IsKeyPressed(ImGuiKey_O, false)) {
            request(Pending::open);
        } else if (ImGui::IsKeyPressed(ImGuiKey_S, false)) {
            if (io.KeyShift) {
                begin_path_dialog(save_dialog_id);
            } else {
                save();
            }
        }
        for (const ImGuiKey key : {ImGuiKey_Z, ImGuiKey_Y}) {
            if (ImGui::IsKeyPressed(key, true)) {
                editor_.key_press(editor::Key::letter, {.shift = io.KeyShift, .ctrl = true},
                                  key == ImGuiKey_Z ? 'Z' : 'Y');
            }
        }
        return;
    }
    if (io.KeyAlt || garment_.focused()) {
        return; // the 3D view takes its own letters
    }
    // Tool and action letters, wherever the focus is (except in a text field or the 3D view).
    for (int k = ImGuiKey_A; k <= ImGuiKey_Z; ++k) {
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(k), false)) {
            editor_.key_press(editor::Key::letter, {}, static_cast<char>('A' + (k - ImGuiKey_A)));
        }
    }
}

void Shell::draw_menu_bar(const render::Gpu& gpu) {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    const auto ctrl = [this](const char* key) {
        return tr_.format("app.key.ctrl", {{"key", key}});
    };
    if (ImGui::BeginMenu(label(tr_.get("app.menu.file"), "###file").c_str())) {
        if (ImGui::MenuItem(label(tr_.get("app.file.new"), "###new").c_str(), ctrl("N").c_str())) {
            request(Pending::new_project);
        }
        if (ImGui::MenuItem(label(tr_.get("app.file.open"), "###open").c_str(),
                            ctrl("O").c_str())) {
            request(Pending::open);
        }
        if (ImGui::MenuItem(label(tr_.get("app.file.save"), "###save").c_str(),
                            ctrl("S").c_str())) {
            save();
        }
        if (ImGui::MenuItem(label(tr_.get("app.file.save_as"), "###save_as").c_str(),
                            tr_.format("app.key.ctrl_shift", {{"key", "S"}}).c_str())) {
            begin_path_dialog(save_dialog_id);
        }
        ImGui::Separator();
        pattern_dialogs_.menu_items(editor_, tr_);
        ImGui::Separator();
        photo_dialogs_.menu_items(tr_);
        ImGui::Separator();
        if (ImGui::MenuItem(label(tr_.get("app.file.exit"), "###exit").c_str())) {
            request(Pending::quit);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(label(tr_.get("app.menu.edit"), "###edit").c_str())) {
        if (ImGui::MenuItem(label(tr_.get("app.edit.undo"), "###undo").c_str(), ctrl("Z").c_str(),
                            false, editor_.can_undo())) {
            editor_.undo();
        }
        if (ImGui::MenuItem(label(tr_.get("app.edit.redo"), "###redo").c_str(), ctrl("Y").c_str(),
                            false, editor_.can_redo())) {
            editor_.redo();
        }
        ImGui::Separator();
        const bool selected = editor_.selected_piece() != nullptr;
        if (ImGui::MenuItem(label(tr_.get("app.edit.delete"), "###delete").c_str(),
                            std::string(tr_.get("app.key.delete")).c_str(), false,
                            selected || editor_.selected_seam() != nullptr)) {
            editor_.delete_selection();
        }
        if (ImGui::MenuItem(label(tr_.get("app.edit.toggle_curve"), "###curve").c_str(),
                            std::string(1, editor::toggle_curve_shortcut).c_str(), false,
                            selected)) {
            editor_.toggle_curve();
        }
        if (ImGui::MenuItem(label(tr_.get("app.edit.unfold"), "###unfold").c_str(),
                            std::string(1, editor::unfold_shortcut).c_str(), false, selected)) {
            editor_.unfold();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(label(tr_.get("app.menu.tools"), "###tools").c_str())) {
        for (const editor::ToolInfo& t : editor::tools()) {
            const std::string id = std::string("###tool") + t.name_key;
            if (ImGui::MenuItem(label(tr_.get(t.name_key), id.c_str()).c_str(),
                                std::string(1, t.shortcut).c_str(), editor_.tool() == t.tool)) {
                editor_.set_tool(t.tool);
            }
        }
        ImGui::Separator();
        if (ImGui::BeginMenu(label(tr_.get("app.menu.blocks"), "###blocks").c_str())) {
            for (const auto [kind, key] : {std::pair{"bodice", "app.block.bodice"},
                                           std::pair{"bodice_sleeves", "app.block.bodice_sleeves"},
                                           std::pair{"skirt", "app.block.skirt"},
                                           std::pair{"trousers", "app.block.trousers"}}) {
                if (ImGui::MenuItem(
                        label(tr_.get(key), (std::string("###") + key).c_str()).c_str())) {
                    editor_.add_block(kind, {.front = std::string(tr_.get("app.block.front")),
                                             .back = std::string(tr_.get("app.block.back")),
                                             .sleeve = std::string(tr_.get("app.block.sleeve"))});
                }
            }
            ImGui::Separator();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 18.0F * ImGui::GetFontSize());
            ImGui::TextUnformatted(std::string(tr_.get("app.block.hint")).c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(label(tr_.get("app.menu.view"), "###view").c_str())) {
        if (ImGui::MenuItem(label(tr_.get("app.view.zoom_in"), "###zoom_in").c_str(),
                            std::string(tr_.get("app.key.plus")).c_str())) {
            editor_.key_press(editor::Key::zoom_in);
        }
        if (ImGui::MenuItem(label(tr_.get("app.view.zoom_out"), "###zoom_out").c_str(),
                            std::string(tr_.get("app.key.minus")).c_str())) {
            editor_.key_press(editor::Key::zoom_out);
        }
        if (ImGui::MenuItem(label(tr_.get("app.view.fit"), "###fit").c_str(),
                            std::string(tr_.get("app.key.home")).c_str())) {
            editor_.key_press(editor::Key::fit_all);
        }
        ImGui::Separator();
        if (ImGui::BeginMenu(label(tr_.get("app.view.units"), "###units").c_str())) {
            for (const auto [unit, key] : {std::pair{editor::Unit::mm, "app.units.mm"},
                                           std::pair{editor::Unit::cm, "app.units.cm"},
                                           std::pair{editor::Unit::inch, "app.units.inch"}}) {
                if (ImGui::MenuItem(label(tr_.get(key), (std::string("###") + key).c_str()).c_str(),
                                    nullptr, editor_.unit == unit)) {
                    editor_.unit = unit;
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(label(tr_.get("app.view.navigation"), "###navigation").c_str())) {
            editor::Navigation& navigation = garment_.view_settings().navigation;
            for (const auto [value, key] :
                 {std::pair{editor::Navigation::blender, "app.view.navigation_blender"},
                  std::pair{editor::Navigation::maya, "app.view.navigation_maya"}}) {
                if (ImGui::MenuItem(label(tr_.get(key), (std::string("###") + key).c_str()).c_str(),
                                    nullptr, navigation == value)) {
                    navigation = value;
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(label(tr_.get("app.view.snap"), "###snap").c_str())) {
            editor::SnapOptions& snap = editor_.snapping();
            ImGui::MenuItem(label(tr_.get("app.snap.points"), "###points").c_str(), nullptr,
                            &snap.points);
            ImGui::MenuItem(label(tr_.get("app.snap.edges"), "###edges").c_str(), nullptr,
                            &snap.edges);
            ImGui::MenuItem(label(tr_.get("app.snap.grid"), "###grid").c_str(), nullptr,
                            &snap.grid);
            ImGui::MenuItem(label(tr_.get("app.snap.angle"), "###angle").c_str(), nullptr,
                            &snap.angle);
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(label(tr_.get("app.menu.drape"), "###drape").c_str())) {
        garment_.menu_items(editor_, tr_, gpu);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(label(tr_.get("app.menu.language"), "###language").c_str())) {
        for (const auto [language, key] : {std::pair{i18n::Language::en, "language.endonym.en"},
                                           std::pair{i18n::Language::ga, "language.endonym.ga"}}) {
            const std::string item(tr_.get(key));
            if (ImGui::MenuItem(item.c_str(), nullptr, tr_.language() == language)) {
                set_language(language);
            }
        }
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

// --- panels ------------------------------------------------------------------------------------

void Shell::draw_pattern_panel(const render::Gpu& gpu) {
    // The canvas handles its own keys (Tab, arrows, Escape), so ImGui navigation stays out of
    // this window; Ctrl+Tab and the menu bar (Alt) still reach the other panels.
    // ImGui's flag type is a plain int, so the bitwise OR is on signed values by design.
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::Begin(label(tr_.get("app.panel.pattern"), pattern_id).c_str(), nullptr, flags)) {
        // The status line: what the tool wants next, any problem, and the pointer position.
        const std::string hint(tr_.get(editor_.hint()));
        std::string problem;
        if (const std::optional<Message>& status = editor_.status()) {
            problem = tr_.format("app.status.problem", {{"message", tr_.format(*status)}});
        }
        const editor::Unit unit = editor_.unit;
        std::string position =
            tr_.format("app.status.cursor", {{"x", editor::format_length(editor_.cursor().x, unit)},
                                             {"y", editor::format_length(editor_.cursor().y, unit)},
                                             {"unit", tr_.get(editor::unit_symbol_key(unit))}});
        if (editor_.dirty()) {
            position = tr_.format("app.status.unsaved", {{"status", position}});
        }
        const float wrap = ImGui::GetContentRegionAvail().x;
        const ImGuiStyle& style = ImGui::GetStyle();
        float reserve = style.ItemSpacing.y;
        for (const std::string* line :
             std::array<const std::string*, 3>{&hint, &problem, &position}) {
            if (!line->empty()) {
                reserve += ImGui::CalcTextSize(line->c_str(), nullptr, false, wrap).y +
                           style.ItemSpacing.y;
            }
        }
        const editor::FabricOverlay* overlay = garment_.fabric_overlay();
        std::string value; // where the pointer is
        if (overlay != nullptr) {
            const auto& pieces = editor_.live().pieces;
            const auto under = std::find_if(pieces.rbegin(), pieces.rend(), [&](const auto& p) {
                return editor::inside_piece(p, editor_.cursor());
            });
            value =
                under == pieces.rend()
                    ? std::string(tr_.get("app.paint.value_hint"))
                    : legend_readout(overlay->map,
                                     editor::channel_value(editor_.live(), *under,
                                                           overlay->map.channel, editor_.cursor()),
                                     tr_);
            reserve += legend_height(overlay->map, tr_) +
                       ImGui::CalcTextSize(value.c_str(), nullptr, false, wrap).y +
                       style.ItemSpacing.y;
        }
        const auto prints = [&] {
            return print_.draw(gpu, garment_.look(), garment_.drape(), editor_.display(),
                               editor_.view(), ImGui::GetIO().DisplayFramebufferScale.x,
                               canvas_paper);
        };
        const fit::Finding* finding = fit_.marked(garment_);
        draw_pattern_canvas(
            editor_, tr_, canvas_,
            {.values = overlay,
             .pieces = &garment_.overlay_pieces(),
             .marked = finding != nullptr ? &finding->triangles : nullptr,
             .mesh = &garment_.drape().model().mesh},
            prints, [&](ImDrawList& list) { pictures_.draw(gpu, editor_, list); }, reserve);
        if (overlay != nullptr) {
            draw_legend(overlay->map, tr_);
            ImGui::TextWrapped("%s", value.c_str());
        }
        ImGui::TextWrapped("%s", hint.c_str());
        if (!problem.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, problem_colour);
            ImGui::TextWrapped("%s", problem.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::TextWrapped("%s", position.c_str());
    }
    ImGui::End();
}

void Shell::draw_properties_panel() {
    if (ImGui::Begin(label(tr_.get("app.panel.properties"), properties_id).c_str())) {
        properties_.draw(editor_, tr_);
    }
    ImGui::End();
}

void Shell::draw_fabric_panel() {
    if (ImGui::Begin(label(tr_.get("app.panel.fabric"), fabric_id).c_str())) {
        fabric_.draw(editor_, tr_);
        if (const std::optional<Uuid>& wanted = fabric_.photo_of()) {
            if (const auto it = std::ranges::find(editor_.project().fabrics, *wanted,
                                                  &pattern::ProjectFabric::id);
                it != editor_.project().fabrics.end()) {
                fabric_photo_.open(*it);
            }
        }
    }
    ImGui::End();
}

void Shell::draw_avatar_panel() {
    if (ImGui::Begin(label(tr_.get("app.panel.avatar"), avatar_id).c_str())) {
        avatar_.draw(editor_, tr_);
    }
    ImGui::End();
}

void Shell::draw_fit_panel() {
    if (ImGui::Begin(label(tr_.get("app.panel.fit"), fit_id).c_str())) {
        fit_.draw(editor_, tr_, garment_);
    } else {
        fit_.hidden();
    }
    ImGui::End();
}

void Shell::draw_walk_panel(const render::Gpu& gpu) {
    if (ImGui::Begin(label(tr_.get("app.panel.walk"), walk_id).c_str())) {
        walk_.draw(editor_, tr_, gpu, garment_);
    }
    ImGui::End();
}

void Shell::draw_present_panel(const render::Gpu& gpu) {
    if (ImGui::Begin(label(tr_.get("app.panel.present"), present_id).c_str())) {
        present_.draw(editor_, tr_, gpu, garment_);
    }
    ImGui::End();
}

void Shell::draw_garment_panel(const render::Gpu& gpu) {
    // The 3D view handles its own keys, as the pattern canvas does; its buttons are also in the
    // Drape menu, so the keyboard reaches all of them. The wheel zooms the view, so it does not
    // scroll the panel.
    // ImGui's flag type is a plain int, so the bitwise OR is on signed values by design.
    // NOLINTBEGIN(bugprone-signed-bitwise)
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoScrollWithMouse;
    // NOLINTEND(bugprone-signed-bitwise)
    if (ImGui::Begin(label(tr_.get("app.panel.garment"), garment_id).c_str(), nullptr, flags)) {
        garment_.draw(editor_, tr_, gpu);
        if (fit_.marked(garment_) != nullptr) {
            fit_.draw_mark(garment_);            // alone: the tapes would cross it
        } else if (!garment_.walk().viewing()) { // the tapes lie on the standing body
            avatar_.draw_tapes(editor_, tr_, garment_);
        }
    } else {
        garment_.hidden();
    }
    ImGui::End();
}

// --- dialogs -----------------------------------------------------------------------------------

void Shell::draw_dialogs(const render::Gpu& gpu) {
    if (open_popup_ != nullptr) {
        ImGui::OpenPopup(open_popup_);
        open_popup_ = nullptr;
    }
    pattern_dialogs_.draw(editor_, tr_);
    photo_dialogs_.draw(gpu, editor_, tr_);
    fabric_photo_.draw(gpu, editor_, tr_);
    path_dialog(open_dialog_id, "app.file.open_title", "app.file.open_action", false);
    path_dialog(save_dialog_id, "app.file.save_title", "app.file.save_action", true);

    const float width = 28.0F * ImGui::GetFontSize();
    ImGui::SetNextWindowSize({width, 0.0F});
    if (ImGui::BeginPopupModal(label(tr_.get("app.file.unsaved_title"), unsaved_dialog_id).c_str(),
                               nullptr, ImGuiWindowFlags_NoResize)) {
        ImGui::TextWrapped("%s", std::string(tr_.get("app.file.unsaved_text")).c_str());
        bool close = false;
        if (ImGui::Button(label(tr_.get("app.file.save"), "###save").c_str())) {
            close = true;
            const Pending action = pending_;
            if (editor_.path() && !editor_.save(*editor_.path())) {
                carry_out(action);
            } else {
                begin_path_dialog(save_dialog_id); // then carries on with `pending_`
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(label(tr_.get("app.file.discard"), "###discard").c_str())) {
            close = true;
            carry_out(pending_);
        }
        ImGui::SameLine();
        if (ImGui::Button(label(tr_.get("app.file.cancel"), "###cancel").c_str()) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            close = true;
            pending_ = Pending::none;
        }
        if (close) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void Shell::path_dialog(const char* id, const char* title_key, const char* action_key,
                        bool saving) {
    const float width = 32.0F * ImGui::GetFontSize();
    ImGui::SetNextWindowSize({width, 0.0F});
    if (!ImGui::BeginPopupModal(label(tr_.get(title_key), id).c_str(), nullptr,
                                ImGuiWindowFlags_NoResize)) {
        return;
    }
    ImGui::TextUnformatted(std::string(tr_.get("app.file.path")).c_str());
    if (focus_path_) {
        ImGui::SetKeyboardFocusHere();
        focus_path_ = false;
    }
    const FileDialog dialog{.kind = saving ? Browse::save_file : Browse::open_file,
                            .title = std::string(tr_.get(title_key)),
                            .type_name = std::string(tr_.get("app.file.file_type")),
                            .extension = std::string(product::identifier)};
    const bool entered = path_input("###path", path_, std::string(tr_.get("app.file.browse")),
                                    dialog, ImGuiInputTextFlags_EnterReturnsTrue);
    if (!dialog_error_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, problem_colour);
        ImGui::TextWrapped("%s",
                           tr_.format("app.status.problem", {{"message", dialog_error_}}).c_str());
        ImGui::PopStyleColor();
    }
    bool close = false;
    if ((ImGui::Button(label(tr_.get(action_key), "###action").c_str()) || entered) &&
        path_.front() != '\0') {
        const std::string path(path_.data());
        const std::optional<Message> error = saving ? editor_.save(path) : editor_.open(path);
        if (error) {
            dialog_error_ = tr_.format(*error);
            focus_path_ = true;
        } else {
            close = true;
            if (saving && pending_ != Pending::none) {
                carry_out(pending_);
            }
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(label(tr_.get("app.file.cancel"), "###cancel").c_str()) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        close = true;
        pending_ = Pending::none;
    }
    if (close) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace fuail::app
