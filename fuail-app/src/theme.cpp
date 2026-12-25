#include "theme.hpp"

#include <imgui.h>
#include <initializer_list>

namespace fuail::app {

namespace {

// Font size at 100% scale. Every other UI size follows from it and the scale (NFR-UX-03).
constexpr float base_font_size = 16.0F;

void dark(ImGuiStyle& style) {
    style.Colors[ImGuiCol_PopupBg].w = 1.0F; // text behind a menu must not show through it
    // Dear ImGui's own are too light under white text; these give 5.4:1 and 7:1.
    for (const ImGuiCol c : {ImGuiCol_ButtonHovered, ImGuiCol_HeaderHovered, ImGuiCol_TabHovered}) {
        style.Colors[c] = ImVec4(0.18F, 0.42F, 0.72F, 1.0F);
    }
    for (const ImGuiCol c : {ImGuiCol_ButtonActive, ImGuiCol_HeaderActive}) {
        style.Colors[c] = ImVec4(0.15F, 0.35F, 0.60F, 1.0F);
    }
    // An empty box or circle is the colour of its panel: its border, at 5:1, shows it.
    style.Colors[ImGuiCol_Border] = ImVec4(0.55F, 0.55F, 0.55F, 1.0F);
}

// White on black and on one dark blue (13:1), white lines round everything, and yellow for what is
// chosen, ticked or has the focus: no greys to tell apart.
void high_contrast(ImGuiStyle& style) {
    constexpr ImVec4 black{0.0F, 0.0F, 0.0F, 1.0F};
    constexpr ImVec4 white{1.0F, 1.0F, 1.0F, 1.0F};
    constexpr ImVec4 blue{0.0F, 0.16F, 0.45F, 1.0F};
    constexpr ImVec4 yellow{1.0F, 0.90F, 0.0F, 1.0F};
    constexpr ImVec4 disabled{0.78F, 0.78F, 0.78F, 1.0F};
    for (const ImGuiCol c :
         {ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_PopupBg, ImGuiCol_MenuBarBg,
          ImGuiCol_TitleBg, ImGuiCol_TitleBgActive, ImGuiCol_TitleBgCollapsed, ImGuiCol_FrameBg,
          ImGuiCol_Button, ImGuiCol_Tab, ImGuiCol_TabDimmed, ImGuiCol_ScrollbarBg,
          ImGuiCol_DockingEmptyBg}) {
        style.Colors[c] = black;
    }
    for (const ImGuiCol c :
         {ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_ButtonHovered,
          ImGuiCol_ButtonActive, ImGuiCol_Header, ImGuiCol_HeaderHovered, ImGuiCol_HeaderActive,
          ImGuiCol_TabHovered, ImGuiCol_TabSelected, ImGuiCol_TabDimmedSelected}) {
        style.Colors[c] = blue;
    }
    for (const ImGuiCol c : {ImGuiCol_Text, ImGuiCol_Border, ImGuiCol_Separator,
                             ImGuiCol_ScrollbarGrab, ImGuiCol_ResizeGrip}) {
        style.Colors[c] = white;
    }
    for (const ImGuiCol c :
         {ImGuiCol_CheckMark, ImGuiCol_NavCursor, ImGuiCol_TabSelectedOverline,
          ImGuiCol_SeparatorHovered, ImGuiCol_SeparatorActive, ImGuiCol_ScrollbarGrabHovered,
          ImGuiCol_ScrollbarGrabActive, ImGuiCol_ResizeGripHovered, ImGuiCol_ResizeGripActive}) {
        style.Colors[c] = yellow;
    }
    style.Colors[ImGuiCol_TextDisabled] = disabled;
    style.Colors[ImGuiCol_TextSelectedBg] = blue;
    style.DisabledAlpha = 0.7F;
    style.TabBorderSize = 1.0F;
}

} // namespace

void apply_style(editor::Theme theme, double ui_scale, float content_scale) {
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    if (theme == editor::Theme::high_contrast) {
        high_contrast(style);
    } else {
        dark(style);
    }
    // A slider's handle and a progress bar lie under their own white number: 4.8:1 with it, and at
    // least 3.8:1 with the panel.
    for (const ImGuiCol c :
         {ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive, ImGuiCol_PlotHistogram}) {
        style.Colors[c] = ImVec4(0.0F, 0.43F, 0.90F, 1.0F);
    }
    const auto scale = static_cast<float>(ui_scale);
    style.FrameBorderSize = 1.0F;
    // Buttons and fields at least 24 px tall at 100% (16 px text plus 4 px above and below).
    style.FramePadding = ImVec2(6.0F, 4.0F);
    style.FontSizeBase = base_font_size;
    style.FontScaleMain = scale;
    style.FontScaleDpi = content_scale;
    style.ScaleAllSizes(content_scale * scale);
    ImGui::GetStyle() = style;
}

} // namespace fuail::app
