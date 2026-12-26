// Small ImGui helpers shared by the panels: wrapping text, so long Irish text is never clipped
// (NFR-UX-04), tooltips that also show for the keyboard-focused widget (NFR-UX-03), path fields
// with a Browse button, reading typed numbers, and the colour of problems.
#pragma once

#include "file_dialog.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <imgui.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace fuail::app {

// Problems: a light red on the dark theme (contrast 7:1), always with a text prefix too, so
// colour is not the only signal.
inline constexpr ImVec4 problem_colour{1.0F, 0.62F, 0.58F, 1.0F};

// The place of a finding of the fit report, on the garment and on its pieces: a light fill and a
// line with a dark ring, which reads on any cloth.
inline constexpr ImU32 mark_fill = IM_COL32(0xFF, 0x9A, 0x1F, 0x60);
inline constexpr ImU32 mark_line = IM_COL32(0xFF, 0x9A, 0x1F, 0xFF);
inline constexpr ImU32 mark_ring = IM_COL32(0x10, 0x10, 0x10, 0xFF);

inline void wrapped(const std::string& line) {
    ImGui::TextWrapped("%s", line.c_str());
}

// What a number field holds: beside the field, or under it where the room beside it is too narrow
// to read a word in (a narrow panel at 200%).
inline void beside(const std::string& line) {
    constexpr float least_in_lines = 8.0F;
    const float line_end = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const float room = line_end - ImGui::GetItemRectMax().x - ImGui::GetStyle().ItemSpacing.x;
    if (room >=
        std::min(ImGui::CalcTextSize(line.c_str()).x, least_in_lines * ImGui::GetFontSize())) {
        ImGui::SameLine();
    }
    wrapped(line);
}

// A label, "words###id", with its words broken into lines that fit `room`.
inline std::string in_lines(const std::string& label, float room) {
    const std::size_t id = label.find("###");
    const std::string words = label.substr(0, id);
    if (id == std::string::npos || room <= ImGui::GetFontSize() ||
        ImGui::CalcTextSize(words.c_str()).x <= room) {
        return label;
    }
    std::string lines;
    const char* at = words.c_str();
    const char* const end = at + words.size();
    while (at != end) {
        const char* const stop = std::max(
            ImGui::GetFont()->CalcWordWrapPosition(ImGui::GetFontSize(), at, end, room), at + 1);
        lines.append(at, stop);
        at = stop;
        while (at != end && *at == ' ') {
            ++at;
        }
        if (at != end) {
            lines += '\n';
        }
    }
    return lines + label.substr(id);
}

// A button whose words go on to a second line where the panel is narrower than they are. The
// label is "words###id".
inline bool wrapping_button(const std::string& label) {
    return ImGui::Button(
        in_lines(label, ImGui::GetContentRegionAvail().x - 2.0F * ImGui::GetStyle().FramePadding.x)
            .c_str());
}

// Likewise a heading that folds out what is under it. Returns whether it is open.
inline bool fold_out(const std::string& label, ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_None) {
    const float arrow = ImGui::GetFontSize() + 3.0F * ImGui::GetStyle().FramePadding.x;
    return ImGui::CollapsingHeader(
        in_lines(label, ImGui::GetContentRegionAvail().x - arrow - ImGui::GetStyle().FramePadding.x)
            .c_str(),
        flags);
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

// A checkbox with a wrapping label beside it; clicking the label toggles it too.
inline void check(const std::string& label, const char* id, bool& value) {
    ImGui::Checkbox(id, &value);
    ImGui::SameLine();
    wrapped(label);
    if (ImGui::IsItemClicked()) {
        value = !value;
    }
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

// A number typed in a field; nullopt for an empty or unreadable one.
inline std::optional<double> parse_number(const char* typed) {
    std::string_view s(typed);
    while (!s.empty() && s.front() == ' ') {
        s.remove_prefix(1);
    }
    while (!s.empty() && s.back() == ' ') {
        s.remove_suffix(1);
    }
    double value = 0.0;
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (s.empty() || error != std::errc{} || end != s.data() + s.size() || !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

// A path field filling the width, with a Browse button beside it, or under it in a narrow panel,
// where the platform has file dialogs; the field stays for typing and scripts (NFR-UX-03).
// `browse_label` is the button's text. A path chosen in the dialog replaces the field's text (if it
// fits, which every real path does). Returns what InputText returns.
inline bool path_input(const char* id, std::span<char> buffer, const std::string& browse_label,
                       const FileDialog& dialog,
                       ImGuiInputTextFlags flags = ImGuiInputTextFlags_None) {
    const bool browsing = can_browse();
    const ImGuiStyle& style = ImGui::GetStyle();
    const float button = browsing ? ImGui::CalcTextSize(browse_label.c_str()).x +
                                        2.0F * style.FramePadding.x + style.ItemSpacing.x
                                  : 0.0F;
    const float room = ImGui::GetContentRegionAvail().x - button;
    const bool beside = browsing && room >= 5.0F * ImGui::GetFontSize();
    ImGui::SetNextItemWidth(beside ? room : -FLT_MIN);
    const bool result = ImGui::InputText(id, buffer.data(), buffer.size(), flags);
    if (browsing) {
        if (beside) {
            ImGui::SameLine();
        }
        if (ImGui::Button((browse_label + id + "_browse").c_str())) {
            if (const std::optional<std::string> chosen = browse(
                    dialog, buffer.front() != '\0' ? std::string(buffer.data()) : dialog.folder);
                chosen && chosen->size() < buffer.size()) {
                std::memcpy(buffer.data(), chosen->data(), chosen->size());
                buffer[chosen->size()] = '\0';
            }
        }
    }
    return result;
}

// The path typed, with the extension it needs when it has none.
inline std::string path_with(std::span<const char> buffer, std::string_view extension) {
    std::string path(buffer.data());
    const std::size_t name = path.find_last_of("/\\") + 1; // 0 without a folder
    if (path.find('.', name) == std::string::npos) {
        path.append(".").append(extension);
    }
    return path;
}

// A colour: a swatch that opens a picker, and its red, green and blue to type, 0 to 255. True when
// it changed this frame. (ImGui's own popup would show words of its own, in English.)
inline bool colour_field(const char* id, std::array<float, 3>& colour) {
    // ImGui's flag types are plain ints, so the bitwise ORs are on signed values by design.
    // NOLINTBEGIN(bugprone-signed-bitwise)
    constexpr ImGuiColorEditFlags plain = ImGuiColorEditFlags_NoTooltip |
                                          ImGuiColorEditFlags_NoOptions |
                                          ImGuiColorEditFlags_NoDragDrop;
    ImGui::PushID(id);
    if (ImGui::ColorButton("###swatch", {colour[0], colour[1], colour[2], 1.0F}, plain)) {
        ImGui::OpenPopup("###picker");
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    bool changed = ImGui::ColorEdit3("###values", colour.data(),
                                     plain | ImGuiColorEditFlags_NoPicker |
                                         ImGuiColorEditFlags_NoSmallPreview);
    if (ImGui::BeginPopup("###picker")) {
        changed = ImGui::ColorPicker3("###wheel", colour.data(),
                                      plain | ImGuiColorEditFlags_NoSidePreview |
                                          ImGuiColorEditFlags_NoInputs) ||
                  changed;
        ImGui::EndPopup();
    }
    // NOLINTEND(bugprone-signed-bitwise)
    ImGui::PopID();
    return changed;
}

} // namespace fuail::app
