#include "settings_dialog.hpp"

#include "dialog_parts.hpp"
#include "key_input.hpp"
#include "widgets.hpp"

#include <fuail/core/credits.hpp>
#include <fuail/core/product.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <imgui.h>
#include <string>
#include <utility>

namespace fuail::app {

namespace {

constexpr const char* settings_id = "###settings";
constexpr const char* credits_id = "###credits";

} // namespace

void SettingsDialog::draw(editor::Settings& settings, const i18n::Translator& tr,
                          const MachineConfig& machine, const std::optional<std::string>& where) {
    if (std::exchange(opening_, false)) {
        ImGui::OpenPopup(settings_id);
        asking_.clear();
        clash_at_.clear();
    }
    if (!begin_dialog(tr, "app.settings.title", settings_id)) {
        return;
    }
    heading(text(tr, "app.menu.language"));
    for (const auto [language, key] : {std::pair{i18n::Language::en, "language.endonym.en"},
                                       std::pair{i18n::Language::ga, "language.endonym.ga"}}) {
        if (ImGui::RadioButton((text(tr, key) + "###" + key).c_str(), tr.language() == language)) {
            settings.language = language;
        }
    }

    heading(text(tr, "app.settings.look"));
    wrapped(text(tr, "app.settings.scale"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    const auto percent = [&tr](double scale) {
        return tr.format("app.settings.percent",
                         {{"percent", std::to_string(std::lround(100.0 * scale))}});
    };
    if (ImGui::BeginCombo("###scale", percent(settings.ui_scale).c_str())) {
        for (const double scale : {1.0, 1.25, 1.5, 1.75, 2.0}) {
            if (ImGui::Selectable(percent(scale).c_str(), scale == settings.ui_scale)) {
                settings.ui_scale = scale;
            }
        }
        ImGui::EndCombo();
    }
    wrapped(text(tr, "app.settings.theme"));
    radio(tr, "app.settings.theme_dark", editor::Theme::dark, settings.theme);
    radio(tr, "app.settings.theme_contrast", editor::Theme::high_contrast, settings.theme);

    heading(text(tr, "app.view.units"));
    radio(tr, "app.units.mm", editor::Unit::mm, settings.unit);
    radio(tr, "app.units.cm", editor::Unit::cm, settings.unit);
    radio(tr, "app.units.inch", editor::Unit::inch, settings.unit);

    heading(text(tr, "app.view.navigation"));
    radio(tr, "app.view.navigation_blender", editor::Navigation::blender, settings.navigation);
    radio(tr, "app.view.navigation_maya", editor::Navigation::maya, settings.navigation);

    keys(settings, tr);

    heading(text(tr, "app.settings.machine"));
    if (where) {
        wrapped(tr.format("app.settings.machine_file", {{"path", *where}}));
    } else {
        wrapped(text(tr, "app.settings.machine_none"));
    }
    const auto line = [&tr](const char* key, const std::string& value) {
        wrapped(
            tr.format(key, {{"value", value.empty() ? tr.get("app.settings.not_set") : value}}));
    };
    line("app.settings.shared_library", machine.shared_library);
    line("app.settings.ffmpeg", machine.ffmpeg);
    line("app.settings.ai", machine.ai ? machine.ai->model + ", " + machine.ai->url : "");

    ImGui::Spacing();
    const bool close = ImGui::Button(label(tr, "app.export.close", "###close").c_str());
    if (close || (asking_.empty() && ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        asking_.clear();
    }
    ImGui::EndPopup();
}

void SettingsDialog::keys(editor::Settings& settings, const i18n::Translator& tr) {
    ImGui::Spacing();
    if (!ImGui::CollapsingHeader(label(tr, "app.settings.keys", "###keys").c_str())) {
        asking_.clear();
        return;
    }
    wrapped(text(tr, "app.settings.keys_hint"));
    if (!asking_.empty()) {
        if (std::optional<editor::Chord> chord = chord_down()) {
            clash_at_.clear();
            if (const editor::Action* other = settings.keys.holder(asking_, *chord)) {
                clash_ = tr.format("app.settings.key_taken", {{"key", chord_name(tr, *chord)},
                                                              {"action", tr.get(other->name_key)}});
                clash_at_ = asking_;
            } else {
                settings.keys.set(asking_, *chord);
            }
            asking_.clear();
        }
    }
    for (const editor::Action& action : editor::actions()) {
        ImGui::PushID(action.id.c_str());
        wrapped(text(tr, action.name_key));
        const std::string name = chord_name(tr, settings.keys.chord(action.id));
        const bool asked = asking_ == action.id;
        const std::string shown = asked          ? text(tr, "app.settings.key_press")
                                  : name.empty() ? text(tr, "app.settings.key_none")
                                                 : name;
        if (wrapping_button(shown + "###key")) {
            asking_ = asked ? std::string() : action.id;
            clash_at_.clear();
        }
        if (!name.empty()) {
            ImGui::SameLine();
            if (ImGui::Button(label(tr, "app.settings.key_remove", "###remove").c_str())) {
                settings.keys.set(action.id, {});
                asking_.clear();
            }
        }
        if (clash_at_ == action.id) {
            problem(clash_);
        }
        ImGui::PopID();
    }
    if (wrapping_button(label(tr, "app.settings.keys_reset", "###keys_reset"))) {
        settings.keys.reset();
        asking_.clear();
        clash_at_.clear();
    }
}

void CreditsDialog::draw(const i18n::Translator& tr, bool update_notices) {
    if (std::exchange(opening_, false)) {
        ImGui::OpenPopup(credits_id);
    }
    if (!begin_dialog(tr, "app.credits.title", credits_id)) {
        return;
    }
    wrapped(tr.format("app.credits.about",
                      {{"product", product::display_name}, {"version", product::version}}));
    wrapped(tr.format("app.credits.offline", {{"product", product::display_name}}));
    const auto all = credits();
    if (update_notices) {
        wrapped(tr.format("app.credits.updates", {{"address", all.front().source}}));
    }
    ImGui::Spacing();
    wrapped(text(tr, "app.credits.made_with"));
    const Credit& chosen = all[chosen_];
    // The first is this program, which has another name on screen than in files.
    const auto name = [&all](std::size_t i) {
        return std::string(i == 0 ? product::display_name : all[i].name);
    };
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("###part", name(chosen_).c_str())) {
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (ImGui::Selectable(name(i).c_str(), i == chosen_)) {
                chosen_ = i;
            }
        }
        ImGui::EndCombo();
    }
    wrapped(tr.format(
        "app.credits.part",
        {{"version", chosen.version}, {"licence", chosen.licence}, {"source", chosen.source}}));
    // The text itself, in a box that the arrow keys scroll.
    const float height =
        std::max(8.0F * ImGui::GetFontSize(), 0.4F * ImGui::GetMainViewport()->WorkSize.y);
    if (ImGui::BeginChild("###text", {0.0F, height}, ImGuiChildFlags_Borders)) {
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetScrollY(0.0F);
        }
        ImGui::PushTextWrapPos(0.0F);
        ImGui::TextUnformatted(chosen.text.data(), chosen.text.data() + chosen.text.size());
        ImGui::PopTextWrapPos();
    }
    ImGui::EndChild();
    if (ImGui::Button(label(tr, "app.export.close", "###close").c_str()) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace fuail::app
