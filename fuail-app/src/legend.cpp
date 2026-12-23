#include "legend.hpp"

#include "widgets.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <imgui.h>

namespace fuail::app {

namespace {

constexpr float bar_lines = 10.0F; // the ramp's length, in font heights
constexpr float bar_share = 0.8F;  // and its thickness

// Enough decimals for a value read against an end of the legend.
int decimals(float end) {
    return end >= 10.0F ? 0 : end >= 1.0F ? 1 : end >= 0.1F ? 2 : 3;
}

std::string fixed(double value, int places) {
    std::array<char, 32> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%.*f", places, value);
    return buffer.data();
}

std::string title(const editor::OverlayMap& map, const i18n::Translator& tr) {
    switch (map.kind) {
    case editor::OverlayKind::stretch:
        return std::string(tr.get("app.drape.legend_stretch"));
    case editor::OverlayKind::pressure:
        return std::string(tr.get("app.drape.legend_pressure"));
    case editor::OverlayKind::fabric:
    case editor::OverlayKind::none:
        break;
    }
    const std::string name(tr.get(editor::channel_label_key(map.channel)));
    const std::string unit = editor::channel_unit(map.channel);
    return unit.empty() ? name : tr.format("app.prop.with_unit", {{"label", name}, {"unit", unit}});
}

} // namespace

void draw_legend(const editor::OverlayMap& map, const i18n::Translator& tr) {
    wrapped(title(map, tr));
    const float font = ImGui::GetFontSize();
    const float bar_w = std::min(bar_lines * font, ImGui::GetContentRegionAvail().x);
    const float bar_h = bar_share * font;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    constexpr int steps = 32;
    const auto colour = [](float t) {
        const std::array<float, 3> c = editor::ramp(t);
        return ImGui::ColorConvertFloat4ToU32({c[0], c[1], c[2], 1.0F});
    };
    for (int i = 0; i < steps; ++i) {
        const float t0 = static_cast<float>(i) / steps;
        const float t1 = static_cast<float>(i + 1) / steps;
        dl->AddRectFilledMultiColor({at.x + t0 * bar_w, at.y}, {at.x + t1 * bar_w, at.y + bar_h},
                                    colour(t0), colour(t1), colour(t1), colour(t0));
    }
    dl->AddRect(at, {at.x + bar_w, at.y + bar_h}, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::Dummy({bar_w, bar_h});
    // A legend from 0 shows both ends alike; one between two ratios, each with its own decimals.
    const std::string low = fixed(map.low, decimals(map.low > 0.0F ? map.low : map.high));
    const std::string high = fixed(map.high, decimals(map.high));
    const ImVec2 numbers = ImGui::GetCursorScreenPos();
    dl->AddText(numbers, ImGui::GetColorU32(ImGuiCol_Text), low.c_str());
    dl->AddText({numbers.x + bar_w - ImGui::CalcTextSize(high.c_str()).x, numbers.y},
                ImGui::GetColorU32(ImGuiCol_Text), high.c_str());
    ImGui::Dummy({bar_w, ImGui::GetTextLineHeight()});
}

float legend_height(const editor::OverlayMap& map, const i18n::Translator& tr) {
    const float wrap = ImGui::GetContentRegionAvail().x;
    return ImGui::CalcTextSize(title(map, tr).c_str(), nullptr, false, wrap).y +
           bar_share * ImGui::GetFontSize() + ImGui::GetTextLineHeight() +
           3.0F * ImGui::GetStyle().ItemSpacing.y;
}

std::string legend_readout(const editor::OverlayMap& map, double value,
                           const i18n::Translator& tr) {
    const float end = map.logarithmic ? std::min(map.high, static_cast<float>(value)) : map.high;
    const std::string number = fixed(value, decimals(end));
    switch (map.kind) {
    case editor::OverlayKind::stretch:
        return tr.format("app.drape.value_stretch", {{"value", number}});
    case editor::OverlayKind::pressure:
        return tr.format("app.drape.value_pressure", {{"value", number}});
    case editor::OverlayKind::fabric:
    case editor::OverlayKind::none:
        break;
    }
    return tr.format("app.paint.value",
                     {{"value", number}, {"unit", editor::channel_unit(map.channel)}});
}

} // namespace fuail::app
