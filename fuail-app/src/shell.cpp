#include "shell.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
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
constexpr const char* garment_id = "###garment";
constexpr const char* language_menu_id = "###language";

// Pattern paper and the ink drawn on it: contrast about 13:1 (WCAG AA needs 4.5:1).
constexpr ImU32 paper_colour = IM_COL32(0xF4, 0xF1, 0xEA, 0xFF);
constexpr ImU32 ink_colour = IM_COL32(0x2B, 0x2B, 0x2B, 0xFF);
// The empty 3D viewport's background: a neutral grey.
constexpr render::Colour garment_background{0.32, 0.33, 0.35, 1.0};

std::string label(std::string_view text, const char* id) {
    return std::string(text) + id;
}

void build_default_layout(ImGuiID dockspace) {
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
    ImGuiID left = 0;
    ImGuiID right = 0;
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Left, 0.5F, &left, &right);
    ImGui::DockBuilderDockWindow(pattern_id, left);
    ImGui::DockBuilderDockWindow(garment_id, right);
    ImGui::DockBuilderFinish(dockspace);
}

} // namespace

void Shell::draw(const render::Gpu& gpu) {
    draw_menu_bar();
    const ImGuiID dockspace = ImGui::GetID(dockspace_id);
    if (!layout_built_) {
        build_default_layout(dockspace);
        layout_built_ = true;
    }
    ImGui::DockSpaceOverViewport(dockspace, ImGui::GetMainViewport());
    draw_pattern_panel();
    draw_garment_panel(gpu);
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

void Shell::draw_menu_bar() {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    if (ImGui::BeginMenu(label(tr_.get("app.menu.language"), language_menu_id).c_str())) {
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

void Shell::draw_pattern_panel() {
    if (ImGui::Begin(label(tr_.get("app.panel.pattern"), pattern_id).c_str())) {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 size = ImGui::GetContentRegionAvail();
        if (size.x > 0.0F && size.y > 0.0F) {
            ImDrawList* const draw_list = ImGui::GetWindowDrawList();
            const ImVec2 end(origin.x + size.x, origin.y + size.y);
            draw_list->AddRectFilled(origin, end, paper_colour);

            const std::string hint(tr_.get("app.pattern.empty"));
            const float margin = ImGui::GetFontSize();
            const float wrap_width = std::max(size.x - 2.0F * margin, margin);
            const ImVec2 text = ImGui::CalcTextSize(hint.c_str(), nullptr, false, wrap_width);
            const ImVec2 at(std::floor(origin.x + (size.x - text.x) * 0.5F),
                            std::floor(origin.y + (size.y - text.y) * 0.5F));
            draw_list->AddText(nullptr, 0.0F, at, ink_colour, hint.c_str(), nullptr, wrap_width);
            ImGui::Dummy(size);
        }
    }
    ImGui::End();
}

void Shell::draw_garment_panel(const render::Gpu& gpu) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
    if (ImGui::Begin(label(tr_.get("app.panel.garment"), garment_id).c_str())) {
        const ImVec2 size = ImGui::GetContentRegionAvail();
        const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
        const auto pixels = [](float extent) {
            return static_cast<std::uint32_t>(std::max(0.0F, std::round(extent)));
        };
        garment_target_.resize(gpu, pixels(size.x * scale.x), pixels(size.y * scale.y));
        if (garment_target_.valid()) {
            render::clear(gpu, garment_target_.view(), garment_background);
            // The WebGPU backend takes a WGPUTextureView as the texture ID.
            const auto view = reinterpret_cast<std::uintptr_t>(garment_target_.view().Get());
            ImGui::Image(ImTextureRef(static_cast<ImTextureID>(view)), size);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

} // namespace fuail::app
