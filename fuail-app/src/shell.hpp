// The application's UI: menu bar, dock space, the Pattern (2D), Properties, Body, Present,
// Fabric and Garment (3D) panels, and the file dialogs.
#pragma once

#include "avatar_panel.hpp"
#include "background_pictures.hpp"
#include "editor/editor.hpp"
#include "fabric_panel.hpp"
#include "fabric_photo_dialog.hpp"
#include "fit_panel.hpp"
#include "garment_panel.hpp"
#include "pattern_canvas.hpp"
#include "pattern_dialogs.hpp"
#include "pattern_print.hpp"
#include "photo_dialogs.hpp"
#include "present_panel.hpp"
#include "properties_panel.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/render/gpu.hpp>

#include <array>
#include <cstdint>
#include <imgui.h>
#include <optional>
#include <string>
#include <vector>

namespace fuail::app {

// One of a kind, so its members stay in the order they are read, not the tightest one.
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
class Shell {
public:
    explicit Shell(i18n::Translator& translator);

    // Builds this frame's UI between ImGui::NewFrame() and ImGui::Render(), and renders the
    // garment viewport's target.
    void draw(const render::Gpu& gpu);

    // What the Language menu does; every string follows on the next frame (FR-APP-03).
    void set_language(i18n::Language language);

    // Opens a project file, as --open does. On failure returns the reason.
    std::optional<Message> open_project(const std::string& path);

    // Reads a fabric library folder, as --fabric-library does (FR-FAB-06).
    void set_fabric_library(const std::string& folder) { fabric_.set_library(folder); }

    // Starts draping on the first frame, with the Garment panel in front (--play).
    void play_on_start() { play_on_start_ = true; }

    // The window's close button: true when it may close now; otherwise asks first about unsaved
    // changes, and quit_requested() turns true if the user then confirms.
    bool may_close();
    [[nodiscard]] bool quit_requested() const { return quit_; }

    // For the smoke test (FR-APP-03): true when, as of the last frame drawn, both panels are docked
    // and their tabs carry the current language's titles. `dock_ids` receives their dock nodes,
    // so a caller can confirm that a language switch kept the layout.
    [[nodiscard]] bool panels_docked_in_language(std::vector<ImGuiID>& dock_ids) const;

private:
    // An action waiting for the user to confirm that unsaved changes may be lost.
    enum class Pending : std::uint8_t { none, new_project, open, quit };

    void draw_menu_bar(const render::Gpu& gpu);
    void handle_shortcuts(const render::Gpu& gpu);
    void draw_pattern_panel(const render::Gpu& gpu);
    void draw_properties_panel();
    void draw_fabric_panel();
    void draw_avatar_panel();
    void draw_fit_panel();
    void draw_present_panel(const render::Gpu& gpu);
    void draw_garment_panel(const render::Gpu& gpu);
    void draw_dialogs(const render::Gpu& gpu);
    void path_dialog(const char* id, const char* title_key, const char* action_key, bool saving);
    void request(Pending action);
    void carry_out(Pending action);
    void save();
    void begin_path_dialog(const char* id);

    i18n::Translator& tr_;
    editor::Editor editor_;
    CanvasState canvas_;
    PatternPrint print_;
    BackgroundPictures pictures_;
    PatternDialogs pattern_dialogs_;
    PhotoDialogs photo_dialogs_;
    FabricPhotoDialog fabric_photo_;
    PropertiesPanel properties_;
    FabricPanel fabric_;
    GarmentPanel garment_;
    AvatarPanel avatar_;
    FitPanel fit_;
    PresentPanel present_;
    bool layout_built_ = false;
    bool play_on_start_ = false;

    static constexpr std::size_t path_capacity = 1024;
    std::array<char, path_capacity> path_{};
    const char* open_popup_ = nullptr; // a popup to open on this frame
    bool focus_path_ = false;
    Pending pending_ = Pending::none;
    std::string dialog_error_;
    bool quit_ = false;
};

} // namespace fuail::app
