#include "shell.hpp"

#include "key_input.hpp"
#include "legend.hpp"
#include "widgets.hpp"

#include <fuail/core/paths.hpp>
#include <fuail/core/product.hpp>
#include <fuail/core/samples.hpp>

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

// How a layout ships: the pattern on the left, a column of panels, and the 3D view; as shares of
// the window's width, with the panel in front of the column.
struct Shape {
    editor::Layout layout;
    float pattern;
    float panels;
    const char* front;
};
// The column is wide enough for all its tabs at the normal text size, in English and in Irish.
constexpr float column = 0.30F;
constexpr std::array<Shape, 6> shapes{{
    {editor::Layout::pattern, 0.44F, column, properties_id},
    {editor::Layout::sew, 0.34F, column, properties_id},
    {editor::Layout::drape, 0.24F, column, avatar_id},
    {editor::Layout::fabric, 0.28F, column, fabric_id},
    {editor::Layout::motion, 0.20F, column, walk_id},
    {editor::Layout::present, 0.20F, column, present_id},
}};

// The panels of that column, in the order View > Panels lists them.
struct Panel {
    const char* id;
    const char* name_key;
};
constexpr std::array<Panel, 6> column_panels{{
    {properties_id, "app.panel.properties"},
    {fabric_id, "app.panel.fabric"},
    {avatar_id, "app.panel.avatar"},
    {fit_id, "app.panel.fit"},
    {walk_id, "app.panel.walk"},
    {present_id, "app.panel.present"},
}};

constexpr float narrowest_pattern_em = 18.0F;
constexpr float widest_pattern_share = 0.36F;

// Brings a docked panel's tab to the front, scrolling the strip to it.
void select_tab(const char* id) {
    const ImGuiWindow* const panel = ImGui::FindWindowByName(id);
    if (panel != nullptr && panel->DockNode != nullptr) {
        panel->DockNode->SelectedTabId = panel->TabId;
        if (panel->DockNode->TabBar != nullptr) {
            panel->DockNode->TabBar->NextSelectedTabId = panel->TabId;
        }
    }
}

const Shape& shape_of(editor::Layout layout) {
    return *std::ranges::find(shapes, layout, &Shape::layout);
}

const char* layout_name(editor::Layout layout) {
    return std::ranges::find(editor::layouts(), layout, &editor::LayoutInfo::layout)->id;
}

std::string label(std::string_view text, const char* id) {
    return std::string(text) + id;
}

} // namespace

Shell::Shell(i18n::Translator& translator) : tr_(translator) {
    editor_.set_piece_name_format(std::string(tr_.get("app.piece.default_name")));
}

void Shell::set_language(i18n::Language language) {
    settings_.language = language;
    tr_.set_language(language);
    editor_.set_piece_name_format(std::string(tr_.get("app.piece.default_name")));
}

// --- settings and layouts ----------------------------------------------------------------------

void Shell::set_up(SetUp set_up) {
    machine_ = std::move(set_up.machine);
    machine_file_ = std::move(set_up.machine_file);
    folder_ = std::move(set_up.folder);
    if (!set_up.machine_problem.empty()) {
        notice_ = std::move(set_up.machine_problem);
    }
    if (!folder_.empty()) {
        settings_ = editor::read_settings(folder_);
        const std::filesystem::path unsaved = folder_ / "unsaved";
        left_behind_ = editor::Recovery::left_behind(unsaved);
        recovery_.emplace(unsaved);
    }
    kept_ = settings_;
    if (!set_up.keep_language) {
        tr_.set_language(settings_.language.value_or(machine_.language.value_or(tr_.language())));
        editor_.set_piece_name_format(std::string(tr_.get("app.piece.default_name")));
    }
    if (!machine_.shared_library.empty()) {
        const std::filesystem::path shared = to_path(machine_.shared_library);
        fabric_.set_library(path_text(shared / shared_fabrics));
        avatar_.set_shared(path_text(shared / shared_bodies));
        walk_.set_shared(path_text(shared / shared_motion));
    }
    present_.set_ffmpeg(machine_.ffmpeg);
    editor_.unit = settings_.unit;
    editor_.snapping() = settings_.snap;
    garment_.view_settings().navigation = settings_.navigation;
}

void Shell::follow_settings() {
    if (settings_.language && *settings_.language != tr_.language() &&
        settings_.language != kept_.language) {
        set_language(*settings_.language);
    }
    garment_.view_settings().navigation = settings_.navigation;
    settings_.snap = editor_.snapping();
    save_settings();
}

void Shell::save_settings() {
    if (folder_.empty() || settings_ == kept_) {
        return;
    }
    kept_ = settings_; // once: a full disk is not asked again on every frame
    if (std::optional<Message> error = editor::write_settings(folder_, settings_)) {
        notice_ = std::move(error);
    }
}

void Shell::keep_arrangement() {
    settings_.arrangements[layout_name(settings_.layout)] = ImGui::SaveIniSettingsToMemory();
}

void Shell::choose_layout(editor::Layout layout) {
    if (layout == settings_.layout) {
        return;
    }
    if (!layout_changed_) {
        keep_arrangement();
    }
    settings_.layout = layout;
    layout_changed_ = true;
}

void Shell::before_frame() {
    if (!layout_changed_) {
        return;
    }
    const auto kept = settings_.arrangements.find(layout_name(settings_.layout));
    layout_missing_ = kept == settings_.arrangements.end();
    if (!layout_missing_) {
        ImGui::LoadIniSettingsFromMemory(kept->second.data(), kept->second.size());
    }
    layout_changed_ = false;
}

void Shell::leave() {
    if (!layout_changed_ && !layout_missing_) {
        keep_arrangement();
    }
    save_settings();
    if (recovery_) {
        recovery_->finish();
    }
}

void Shell::build_layout(ImGuiID dockspace) const {
    const Shape& shape = shape_of(settings_.layout);
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
    ImGuiID left = 0;
    ImGuiID right = 0;
    // Large text needs a pattern panel that still has room for the pattern under its help.
    const float room =
        narrowest_pattern_em * ImGui::GetFontSize() / ImGui::GetMainViewport()->Size.x;
    const float pattern = std::max(shape.pattern, std::min(room, widest_pattern_share));
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Left, pattern, &left, &right);
    ImGuiID middle = 0;
    ImGuiID far_right = 0;
    ImGui::DockBuilderSplitNode(right, ImGuiDir_Left, shape.panels / (1.0F - pattern), &middle,
                                &far_right);
    ImGui::DockBuilderDockWindow(pattern_id, left);
    for (const Panel& panel : column_panels) {
        ImGui::DockBuilderDockWindow(panel.id, middle);
    }
    ImGui::DockBuilderDockWindow(garment_id, far_right);
    ImGui::DockBuilderFinish(dockspace);
}

std::string Shell::key_name(const char* action) const {
    return chord_name(tr_, settings_.keys.chord(action));
}

// Large text leaves some of the column's tabs behind its scroll arrows; here every panel has a
// name.
void Shell::panels_menu() const {
    if (!ImGui::BeginMenu(label(tr_.get("app.view.panels"), "###panels").c_str())) {
        return;
    }
    for (const Panel& panel : column_panels) {
        if (ImGui::MenuItem(label(tr_.get(panel.name_key), panel.id).c_str())) {
            select_tab(panel.id);
            ImGui::SetWindowFocus(panel.id);
        }
    }
    ImGui::EndMenu();
}

void Shell::layout_menu() {
    if (!ImGui::BeginMenu(label(tr_.get("app.view.layouts"), "###layouts").c_str())) {
        return;
    }
    for (const editor::LayoutInfo& info : editor::layouts()) {
        const std::string action = std::string("layout_") + info.id;
        if (ImGui::MenuItem(
                label(tr_.get(info.name_key), (std::string("###") + info.id).c_str()).c_str(),
                key_name(action.c_str()).c_str(), settings_.layout == info.layout)) {
            choose_layout(info.layout);
        }
    }
    ImGui::Separator();
    if (ImGui::MenuItem(label(tr_.get("app.view.layout_reset"), "###reset_layout").c_str())) {
        settings_.arrangements.erase(layout_name(settings_.layout));
        layout_changed_ = true;
    }
    ImGui::EndMenu();
}

// --- the frame ---------------------------------------------------------------------------------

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
    editor_.unit = settings_.unit;
    const ImGuiID dockspace = ImGui::GetID(dockspace_id);
    const bool first_frame = !std::exchange(started_, true);
    const bool as_shipped = std::exchange(layout_missing_, false);
    if (as_shipped) {
        build_layout(dockspace);
    }
    ImGui::DockSpaceOverViewport(dockspace, ImGui::GetMainViewport());
    draw_pattern_panel(gpu);
    draw_properties_panel();
    draw_avatar_panel();
    draw_fit_panel();
    draw_walk_panel(gpu);
    draw_present_panel(gpu);
    draw_fabric_panel();
    draw_garment_panel(gpu);
    present_.update(editor_, gpu, garment_);
    if (as_shipped) {
        // Once every panel exists: a new window takes the focus when it is created.
        select_tab(shape_of(settings_.layout).front);
        ImGui::SetWindowFocus(garment_id);
    }
    if (first_frame && play_on_start_) {
        garment_.toggle_play(editor_, gpu);
    }
    if (recovery_) {
        recovery_->update(editor_, ImGui::GetIO().DeltaTime);
    }
    settings_.unit = editor_.unit; // the Properties panel can change it too
    draw_dialogs(gpu);
    follow_settings();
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
    case Pending::open_sample:
        editor_.open_sample(pending_sample_);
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
    const auto down = [this](const std::string& action, bool repeat = false) {
        return pressed(settings_.keys.chord(action), repeat);
    };
    garment_.global_shortcuts(editor_, gpu);
    if (down("new")) {
        request(Pending::new_project);
    } else if (down("open")) {
        request(Pending::open);
    } else if (down("save")) {
        save();
    } else if (down("save_as")) {
        begin_path_dialog(save_dialog_id);
    } else if (down("settings")) {
        settings_dialog_.open();
    } else if (down("first_garment")) {
        first_garment_.open();
    } else if (down("menus")) {
        open_menus_ = true;
    }
    for (const editor::LayoutInfo& info : editor::layouts()) {
        if (down(std::string("layout_") + info.id)) {
            choose_layout(info.layout);
        }
    }
    // The editor's own actions, by the letters it knows them by. Tools' shortcuts work wherever the
    // focus is, except in a text field or the 3D view, which has letters of its own.
    for (const editor::Action& action : editor::actions()) {
        const bool everywhere = action.scope == editor::KeyScope::everywhere;
        if (action.editor_letter != '\0' && (everywhere || !garment_.focused()) &&
            down(action.id, everywhere)) {
            editor_.key_press(editor::Key::letter, {.shift = false, .ctrl = action.standard.ctrl},
                              action.editor_letter);
        }
    }
    // Many programs redo with Shift added to undo.
    if (editor::Chord redo = settings_.keys.chord("undo");
        !std::exchange(redo.shift, true) && settings_.keys.holder("redo", redo) == nullptr &&
        pressed(redo, true)) {
        editor_.redo();
    }
}

void Shell::draw_sample_menus() {
    const auto list = [&](const char* key, const char* id, bool enabled, const auto& chosen) {
        if (!ImGui::BeginMenu(label(tr_.get(key), id).c_str(), enabled)) {
            return;
        }
        for (const char* sample : pattern::sample_ids()) {
            const std::string name = std::string("app.sample.") + sample;
            if (ImGui::MenuItem(label(tr_.get(name), ("###" + name).c_str()).c_str())) {
                chosen(sample);
            }
        }
        ImGui::EndMenu();
    };
    list("app.sample.open", "###open_sample", true, [&](const char* sample) {
        pending_sample_ = sample;
        request(Pending::open_sample);
    });
    list("app.sample.add", "###add_sample", !editor_.project().pieces.empty(),
         [&](const char* sample) { editor_.add_sample(sample); });
}

void Shell::draw_menu_bar(const render::Gpu& gpu) {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    if (std::exchange(open_menus_, false)) {
        ImGui::OpenPopup("###file"); // the arrow keys go on to the others
    }
    if (ImGui::BeginMenu(label(tr_.get("app.menu.file"), "###file").c_str())) {
        if (ImGui::MenuItem(label(tr_.get("app.file.new"), "###new").c_str(),
                            key_name("new").c_str())) {
            request(Pending::new_project);
        }
        if (ImGui::MenuItem(label(tr_.get("app.file.open"), "###open").c_str(),
                            key_name("open").c_str())) {
            request(Pending::open);
        }
        draw_sample_menus();
        if (ImGui::MenuItem(label(tr_.get("app.file.save"), "###save").c_str(),
                            key_name("save").c_str())) {
            save();
        }
        if (ImGui::MenuItem(label(tr_.get("app.file.save_as"), "###save_as").c_str(),
                            key_name("save_as").c_str())) {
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
        if (ImGui::MenuItem(label(tr_.get("app.edit.undo"), "###undo").c_str(),
                            key_name("undo").c_str(), false, editor_.can_undo())) {
            editor_.undo();
        }
        if (ImGui::MenuItem(label(tr_.get("app.edit.redo"), "###redo").c_str(),
                            key_name("redo").c_str(), false, editor_.can_redo())) {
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
                            key_name("toggle_curve").c_str(), false, selected)) {
            editor_.toggle_curve();
        }
        if (ImGui::MenuItem(label(tr_.get("app.edit.unfold"), "###unfold").c_str(),
                            key_name("unfold").c_str(), false, selected)) {
            editor_.unfold();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(label(tr_.get("app.menu.tools"), "###tools").c_str())) {
        for (const editor::ToolInfo& t : editor::tools()) {
            const std::string id = std::string("###tool") + t.name_key;
            if (ImGui::MenuItem(label(tr_.get(t.name_key), id.c_str()).c_str(),
                                key_name(editor::action_of(t).c_str()).c_str(),
                                editor_.tool() == t.tool)) {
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
        panels_menu();
        layout_menu();
        if (ImGui::BeginMenu(label(tr_.get("app.view.units"), "###units").c_str())) {
            for (const auto [unit, key] : {std::pair{editor::Unit::mm, "app.units.mm"},
                                           std::pair{editor::Unit::cm, "app.units.cm"},
                                           std::pair{editor::Unit::inch, "app.units.inch"}}) {
                if (ImGui::MenuItem(label(tr_.get(key), (std::string("###") + key).c_str()).c_str(),
                                    nullptr, settings_.unit == unit)) {
                    settings_.unit = unit;
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(label(tr_.get("app.view.navigation"), "###navigation").c_str())) {
            for (const auto [value, key] :
                 {std::pair{editor::Navigation::blender, "app.view.navigation_blender"},
                  std::pair{editor::Navigation::maya, "app.view.navigation_maya"}}) {
                if (ImGui::MenuItem(label(tr_.get(key), (std::string("###") + key).c_str()).c_str(),
                                    nullptr, settings_.navigation == value)) {
                    settings_.navigation = value;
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
        ImGui::Separator();
        if (ImGui::MenuItem(label(tr_.get("app.settings.open"), "###settings").c_str(),
                            key_name("settings").c_str())) {
            settings_dialog_.open();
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
    if (ImGui::BeginMenu(label(tr_.get("app.menu.help"), "###help").c_str())) {
        if (ImGui::MenuItem(label(tr_.get("app.first.open"), "###first_garment").c_str(),
                            key_name("first_garment").c_str())) {
            first_garment_.open();
        }
        if (ImGui::MenuItem(label(tr_.get("app.credits.open"), "###credits").c_str())) {
            credits_.open();
        }
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

// --- panels ------------------------------------------------------------------------------------

void Shell::draw_pattern_panel(const render::Gpu& gpu) {
    // The canvas handles its own keys (Tab, arrows, Escape), so ImGui navigation stays out of
    // this window; Ctrl+Tab still reaches the other panels and F10 the menus.
    // ImGui's flag type is a plain int, so the bitwise OR is on signed values by design.
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::Begin(label(tr_.get("app.panel.pattern"), pattern_id).c_str(), nullptr, flags)) {
        // The status line: what the tool wants next, any problem, and the pointer position.
        const std::string hint(tr_.get(editor_.hint()));
        std::string problem;
        bool note = false;
        if (const std::optional<Message>& status = editor_.status() ? editor_.status()
                                                   : recovery_ && recovery_->error()
                                                       ? recovery_->error()
                                                       : notice_) {
            note = status->key.starts_with("app.note.");
            // Only an edit was asked for and refused; the others say what went wrong themselves.
            problem = note || !editor_.status()
                          ? tr_.format(*status)
                          : tr_.format("app.status.problem", {{"message", tr_.format(*status)}});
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
             .mesh = &garment_.drape().model().mesh,
             .altered = fit_.altered(editor_)},
            prints, [&](ImDrawList& list) { pictures_.draw(gpu, editor_, list); }, reserve);
        if (overlay != nullptr) {
            draw_legend(overlay->map, tr_);
            ImGui::TextWrapped("%s", value.c_str());
        }
        ImGui::TextWrapped("%s", hint.c_str());
        if (!problem.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text,
                                  note ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : problem_colour);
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
    } else {
        avatar_.hidden();
    }
    ImGui::End();
}

void Shell::draw_fit_panel() {
    if (ImGui::Begin(label(tr_.get("app.panel.fit"), fit_id).c_str())) {
        fit_.draw(editor_, tr_, garment_, machine_.ai);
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
    first_garment_.draw(tr_, settings_.keys, editor_.project(),
                        {.draped = garment_.drape().state() != editor::DrapeState::stopped,
                         .fit_read = fit_.has_read(garment_),
                         .saved = editor_.path().has_value() && !editor_.dirty()});
    pattern_dialogs_.draw(editor_, tr_);
    photo_dialogs_.draw(gpu, editor_, tr_);
    fabric_photo_.draw(gpu, editor_, tr_);
    settings_dialog_.draw(settings_, tr_, machine_, machine_file_);
    credits_.draw(tr_, machine_.update_notices);
    recovery_dialog();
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

void Shell::recovery_dialog() {
    constexpr const char* id = "###recovery";
    if (!left_behind_.empty() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        ImGui::OpenPopup(id);
    }
    const float width = 28.0F * ImGui::GetFontSize();
    ImGui::SetNextWindowSize({width, 0.0F});
    if (!ImGui::BeginPopupModal(label(tr_.get("app.recovery.title"), id).c_str(), nullptr,
                                ImGuiWindowFlags_NoResize)) {
        return;
    }
    const editor::Unsaved& work = left_behind_.front();
    wrapped(
        tr_.format("app.recovery.text",
                   {{"product", product::display_name},
                    {"when", work.when},
                    {"project", work.project ? *work.project : tr_.get("app.recovery.untitled")}}));
    if (left_behind_.size() > 1) {
        wrapped(
            tr_.format("app.recovery.more", {{"count", std::to_string(left_behind_.size() - 1)}}));
    }
    if (!recovery_problem_.empty()) {
        problem(recovery_problem_);
    }
    bool done = false;
    const bool open = wrapping_button(label(tr_.get("app.recovery.open"), "###open"));
    if (ImGui::IsWindowAppearing()) {
        // Nobody has touched a key yet, so Dear ImGui would not show where Enter goes.
        ImGui::SetItemDefaultFocus();
        ImGui::SetNavCursorVisible(true);
    }
    if (open) {
        if (const std::optional<Message> error =
                editor_.recover(path_text(work.file), work.project)) {
            recovery_problem_ = tr_.format("app.status.problem", {{"message", tr_.format(*error)}});
        } else {
            // It is this program's to keep now; the others stay for the next time.
            if (recovery_) {
                recovery_->take_over(work);
            }
            left_behind_.clear();
            done = true;
        }
    }
    if (!done && wrapping_button(label(tr_.get("app.recovery.discard"), "###discard"))) {
        editor::Recovery::discard(work);
        left_behind_.erase(left_behind_.begin());
        recovery_problem_.clear();
        done = true;
    }
    if (!done && (wrapping_button(label(tr_.get("app.recovery.later"), "###later")) ||
                  ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
        left_behind_.clear();
        done = true;
    }
    if (done) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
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
