// What the File menu's dialogs share: labels, a length field, radio buttons with wrapping labels,
// and a window in the middle that closes with Escape (NFR-UX-03).
#pragma once

#include "editor/view.hpp"
#include "widgets.hpp"

#include <fuail/core/i18n.hpp>

#include <algorithm>
#include <cfloat>
#include <imgui.h>
#include <string>
#include <string_view>

namespace fuail::app {

// A drawing in a dialog has the Pattern panel's paper, ink and selection colours (see
// pattern_canvas.cpp).
inline constexpr ImU32 paper_colour = IM_COL32(0xF4, 0xF1, 0xEA, 0xFF);
inline constexpr ImU32 ink_colour = IM_COL32(0x2B, 0x2B, 0x2B, 0xFF);
inline constexpr ImU32 point_colour = IM_COL32(0x0B, 0x5C, 0xAD, 0xFF);

inline std::string text(const i18n::Translator& tr, std::string_view key) {
    return std::string(tr.get(key));
}

inline std::string label(const i18n::Translator& tr, std::string_view key, const char* id) {
    return text(tr, key) + id;
}

// A length typed in the display unit; true, with millimetres in `mm`, when a new one was typed.
inline bool length_input(const i18n::Translator& tr, const char* id, const char* key,
                         editor::Unit unit, double& mm) {
    wrapped(tr.format("app.prop.with_unit",
                      {{"label", tr.get(key)}, {"unit", tr.get(editor::unit_symbol_key(unit))}}));
    double value = editor::to_unit(mm, unit);
    ImGui::SetNextItemWidth(-FLT_MIN);
    const std::string format = "%." + std::to_string(editor::unit_decimals(unit)) + "f";
    ImGui::InputDouble(id, &value, 0.0, 0.0, format.c_str());
    if (!ImGui::IsItemDeactivatedAfterEdit()) {
        return false;
    }
    mm = editor::from_unit(value, unit);
    return true;
}

template <typename E>
bool radio(const i18n::Translator& tr, const char* key, E option, E& value) {
    ImGui::PushID(key);
    bool chosen = ImGui::RadioButton("###radio", value == option);
    ImGui::SameLine();
    wrapped(text(tr, key));
    chosen = ImGui::IsItemClicked() || chosen;
    ImGui::PopID();
    if (chosen) {
        value = option;
    }
    return chosen;
}

// Opens the window of a dialog, no taller than the application's.
inline bool begin_dialog(const i18n::Translator& tr, const char* title_key, const char* id) {
    const ImVec2 room = ImGui::GetMainViewport()->WorkSize;
    const float width = std::min(36.0F * ImGui::GetFontSize(), 0.95F * room.x);
    // In the middle always, since a dialog grows once its file is read.
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_Always,
                            {0.5F, 0.5F});
    ImGui::SetNextWindowSizeConstraints({width, 0.0F}, {width, 0.95F * room.y});
    return ImGui::BeginPopupModal(label(tr, title_key, id).c_str(), nullptr,
                                  ImGuiWindowFlags_AlwaysAutoResize);
}

// The Cancel button, and Escape.
inline void end_dialog(const i18n::Translator& tr, bool done) {
    if (ImGui::Button(label(tr, "app.file.cancel", "###cancel").c_str()) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false) || done) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace fuail::app
