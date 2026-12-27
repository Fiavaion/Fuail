#include "first_garment_window.hpp"

#include "dialog_parts.hpp"
#include "widgets.hpp"

#include <algorithm>
#include <cstddef>
#include <imgui.h>
#include <string>
#include <utility>

namespace fuail::app {

void FirstGarmentWindow::draw(const i18n::Translator& tr, const editor::Keys& keys,
                              const pattern::Project& project, const editor::Progress& progress) {
    if (!shown_) {
        return;
    }
    const ImGuiViewport& screen = *ImGui::GetMainViewport();
    const float margin = ImGui::GetFontSize();
    const float width = std::min(24.0F * ImGui::GetFontSize(), 0.45F * screen.WorkSize.x);
    ImGui::SetNextWindowSizeConstraints({width, 0.0F}, {width, 0.8F * screen.WorkSize.y});
    // Over the pattern paper, off the line under it that says what a tool wants next.
    ImGui::SetNextWindowPos({screen.WorkPos.x + 2.0F * margin, screen.WorkPos.y + 4.0F * margin},
                            ImGuiCond_Appearing);
    if (std::exchange(focus_, false)) {
        ImGui::SetNextWindowFocus();
    }
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking |
                                       ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_AlwaysAutoResize;
    if (ImGui::Begin(label(tr, "app.first.title", "###first_garment").c_str(), &shown_, flags)) {
        const std::string play_key = editor::chord_text(keys.chord("play"));
        const std::string save_key = editor::chord_text(keys.chord("save"));
        const auto step_text = [&](const char* text_key) {
            return tr.format(text_key, {{"file", tr.get("app.menu.file")},
                                        {"photo", tr.get("app.photo.menu")},
                                        {"import", tr.get("app.import.menu")},
                                        {"tools", tr.get("app.menu.tools")},
                                        {"blocks", tr.get("app.menu.blocks")},
                                        {"samples", tr.get("app.sample.open")},
                                        {"sew", tr.get("app.tool.sew")},
                                        {"body", tr.get("app.panel.avatar")},
                                        {"fabric", tr.get("app.panel.fabric")},
                                        {"garment", tr.get("app.panel.garment")},
                                        {"fit", tr.get("app.panel.fit")},
                                        {"play", tr.get("app.drape.play")},
                                        {"save", tr.get("app.file.save")},
                                        {"play_key", play_key},
                                        {"save_key", save_key}});
        };
        const auto steps = editor::first_garment_steps();
        const std::size_t next = editor::next_step(project, progress);
        wrapped(text(tr, next == steps.size() ? "app.first.all_done" : "app.first.intro"));
        for (std::size_t i = 0; i < steps.size(); ++i) {
            const bool done = steps[i].done(project, progress);
            const char* state = done        ? "app.first.done"
                                : i == next ? "app.first.next"
                                            : "app.first.later";
            const std::string heading = tr.format(
                state, {{"number", std::to_string(i + 1)}, {"step", tr.get(steps[i].title_key)}});
            // The next step stands open, and hands over when it is done; any other can be opened.
            ImGui::SetNextItemOpen(i == next, next != open_ ? ImGuiCond_Always : ImGuiCond_Once);
            const std::string id = "###step" + std::to_string(i);
            if (fold_out(heading + id)) {
                wrapped(step_text(steps[i].text_key));
            }
        }
        open_ = next;
        ImGui::Spacing();
        if (ImGui::Button(label(tr, "app.export.close", "###close").c_str()) ||
            (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
             ImGui::IsKeyPressed(ImGuiKey_Escape, false))) {
            shown_ = false;
        }
    }
    ImGui::End();
}

} // namespace fuail::app
