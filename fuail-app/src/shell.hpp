// The application's UI: menu bar, dock space and the Pattern (2D) and Garment (3D) panels.
#pragma once

#include <fuail/core/i18n.hpp>
#include <fuail/render/gpu.hpp>
#include <fuail/render/target.hpp>

#include <imgui.h>
#include <vector>

namespace fuail::app {

class Shell {
public:
    explicit Shell(i18n::Translator& translator) : tr_(translator) {}

    // Builds this frame's UI between ImGui::NewFrame() and ImGui::Render(), and renders the
    // garment viewport's target.
    void draw(const render::Gpu& gpu);

    // What the Language menu does; every string follows on the next frame (FR-APP-03).
    void set_language(i18n::Language language) { tr_.set_language(language); }

    // For the smoke test (FR-APP-03): true when, as of the last frame drawn, both panels are docked
    // and their tabs carry the current language's titles. `dock_ids` receives their dock nodes,
    // so a caller can confirm that a language switch kept the layout.
    [[nodiscard]] bool panels_docked_in_language(std::vector<ImGuiID>& dock_ids) const;

private:
    void draw_menu_bar();
    void draw_pattern_panel();
    void draw_garment_panel(const render::Gpu& gpu);

    i18n::Translator& tr_;
    render::RenderTarget garment_target_;
    bool layout_built_ = false;
};

} // namespace fuail::app
