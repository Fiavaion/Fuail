// The application's UI: menu bar, dock space, the Pattern (2D), Properties, Body, Fit, Walk,
// Present, Fabric and Garment (3D) panels, and the file dialogs.
#pragma once

#include "avatar_panel.hpp"
#include "background_pictures.hpp"
#include "editor/editor.hpp"
#include "editor/recovery.hpp"
#include "editor/settings.hpp"
#include "fabric_panel.hpp"
#include "fabric_photo_dialog.hpp"
#include "first_garment_window.hpp"
#include "fit_panel.hpp"
#include "garment_panel.hpp"
#include "pattern_canvas.hpp"
#include "pattern_dialogs.hpp"
#include "pattern_print.hpp"
#include "photo_dialogs.hpp"
#include "present_panel.hpp"
#include "properties_panel.hpp"
#include "settings_dialog.hpp"
#include "walk_panel.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/machine_config.hpp>
#include <fuail/core/message.hpp>
#include <fuail/render/gpu.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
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

    // What the machine and the user have set (FR-APP-04), before the first frame.
    struct SetUp {
        MachineConfig machine{};
        std::optional<std::string> machine_file{};
        Message machine_problem{};
        std::filesystem::path folder{}; // the user's own; empty: nothing is read or kept
        bool keep_language = false;     // the one the translator has was asked for
    };
    void set_up(SetUp set_up);
    [[nodiscard]] const editor::Settings& settings() const { return settings_; }
    // Before ImGui::NewFrame(): puts the panels where the chosen layout has them.
    void before_frame();
    // The program ends as it should: keeps the settings, and gives up what was kept in case.
    void leave();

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
    enum class Pending : std::uint8_t { none, new_project, open, open_sample, quit };

    void draw_menu_bar(const render::Gpu& gpu);
    void handle_shortcuts(const render::Gpu& gpu);
    void draw_pattern_panel(const render::Gpu& gpu);
    void draw_properties_panel();
    void draw_fabric_panel();
    void draw_avatar_panel();
    void draw_fit_panel();
    void draw_walk_panel(const render::Gpu& gpu);
    void draw_present_panel(const render::Gpu& gpu);
    void draw_garment_panel(const render::Gpu& gpu);
    void draw_dialogs(const render::Gpu& gpu);
    void path_dialog(const char* id, const char* title_key, const char* action_key, bool saving);
    void request(Pending action);
    void carry_out(Pending action);
    void draw_sample_menus();
    void save();
    void begin_path_dialog(const char* id);
    void choose_layout(editor::Layout layout);
    void build_layout(ImGuiID dockspace) const; // the chosen one, as it ships
    void keep_arrangement();                    // where the panels are now, as the chosen layout's
    void layout_menu();
    void panels_menu() const;
    void follow_settings(); // what the rest of the program takes from them
    void save_settings();
    void recovery_dialog();
    [[nodiscard]] std::string key_name(const char* action) const;

    i18n::Translator& tr_;
    MachineConfig machine_;
    std::optional<std::string> machine_file_;
    std::filesystem::path folder_;
    editor::Settings settings_; // before the panels that read its shortcuts
    editor::Settings kept_;     // as in the user's folder
    std::optional<editor::Recovery> recovery_;
    std::vector<editor::Unsaved> left_behind_;
    std::string recovery_problem_;
    std::optional<Message> notice_; // about the machine's file, the settings or unsaved work
    SettingsDialog settings_dialog_;
    CreditsDialog credits_;
    FirstGarmentWindow first_garment_;
    editor::Editor editor_;
    CanvasState canvas_;
    PatternPrint print_;
    BackgroundPictures pictures_;
    PatternDialogs pattern_dialogs_;
    PhotoDialogs photo_dialogs_;
    FabricPhotoDialog fabric_photo_;
    PropertiesPanel properties_;
    FabricPanel fabric_;
    GarmentPanel garment_{settings_.keys};
    AvatarPanel avatar_;
    FitPanel fit_;
    WalkPanel walk_;
    PresentPanel present_;
    bool layout_changed_ = true;  // the panels are not yet where the chosen layout has them
    bool layout_missing_ = false; // and there is no arrangement of the user's for it
    bool started_ = false;
    bool play_on_start_ = false;

    static constexpr std::size_t path_capacity = 1024;
    std::array<char, path_capacity> path_{};
    const char* open_popup_ = nullptr; // a popup to open on this frame
    bool focus_path_ = false;
    Pending pending_ = Pending::none;
    std::string pending_sample_; // for Pending::open_sample
    bool open_menus_ = false;    // asked for by its shortcut, for the next menu bar drawn
    std::string dialog_error_;
    bool quit_ = false;
};

} // namespace fuail::app
