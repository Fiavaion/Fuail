// Small ImGui helpers shared by the panels: wrapping text, so long Irish text is never clipped
// (NFR-UX-04), tooltips that also show for the keyboard-focused widget (NFR-UX-03), and the
// colour of problems.
#pragma once

#include <imgui.h>
#include <string>

namespace fuail::app {

// Problems: a light red on the dark theme (contrast 7:1), always with a text prefix too, so
// colour is not the only signal.
inline constexpr ImVec4 problem_colour{1.0F, 0.62F, 0.58F, 1.0F};

inline void wrapped(const std::string& line) {
    ImGui::TextWrapped("%s", line.c_str());
}

inline void heading(const std::string& title) {
    ImGui::Spacing();
    wrapped(title);
    ImGui::Separator();
}

inline void problem(const std::string& line) {
    ImGui::PushStyleColor(ImGuiCol_Text, problem_colour);
    wrapped(line);
    ImGui::PopStyleColor();
}

// A wrapped tooltip for the last widget, shown on mouse hover and when it has keyboard focus
// (ImGui's ForTooltip rule).
inline void item_tooltip(const std::string& text) {
    constexpr float width_in_lines = 28.0F;
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * width_in_lines);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

} // namespace fuail::app
