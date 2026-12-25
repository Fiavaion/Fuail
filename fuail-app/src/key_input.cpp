#include "key_input.hpp"

#include <imgui.h>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace fuail::app {

namespace {

ImGuiKey imgui_key(std::string_view key) {
    if (key.empty()) {
        return ImGuiKey_None;
    }
    if (key.size() == 1) {
        return static_cast<ImGuiKey>(key[0] >= 'A' ? ImGuiKey_A + (key[0] - 'A')
                                                   : ImGuiKey_0 + (key[0] - '0'));
    }
    int number = 0;
    for (const char digit : key.substr(1)) {
        number = 10 * number + (digit - '0');
    }
    return static_cast<ImGuiKey>(ImGuiKey_F1 + number - 1);
}

} // namespace

bool pressed(const editor::Chord& chord, bool repeat) {
    const ImGuiIO& io = ImGui::GetIO();
    const ImGuiKey key = imgui_key(chord.key);
    return key != ImGuiKey_None && io.KeyCtrl == chord.ctrl && io.KeyShift == chord.shift &&
           io.KeyAlt == chord.alt && ImGui::IsKeyPressed(key, repeat);
}

std::optional<editor::Chord> chord_down() {
    const ImGuiIO& io = ImGui::GetIO();
    const auto found = [&io](std::string key) {
        return editor::Chord{std::move(key), io.KeyCtrl, io.KeyShift, io.KeyAlt};
    };
    for (const auto& [first, last, name] :
         {std::tuple{ImGuiKey_A, ImGuiKey_Z, 'A'}, std::tuple{ImGuiKey_0, ImGuiKey_9, '0'}}) {
        for (int k = first; k <= last; ++k) {
            if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(k), false)) {
                return found(std::string(1, static_cast<char>(name + (k - first))));
            }
        }
    }
    for (int k = ImGuiKey_F1; k <= ImGuiKey_F12; ++k) {
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(k), false)) {
            return found("F" + std::to_string(k - ImGuiKey_F1 + 1));
        }
    }
    return std::nullopt;
}

std::string chord_name(const i18n::Translator& tr, const editor::Chord& chord) {
    std::string out = chord.key;
    if (out.empty()) {
        return out;
    }
    if (chord.shift) {
        out = tr.format("app.key.shift", {{"key", out}});
    }
    if (chord.alt) {
        out = tr.format("app.key.alt", {{"key", out}});
    }
    if (chord.ctrl) {
        out = tr.format("app.key.ctrl", {{"key", out}});
    }
    return out;
}

} // namespace fuail::app
