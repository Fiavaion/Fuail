// The Walk panel (FR-MOT-01 to 07): what the body walks, simulating the garment on it, and looking
// at the frames. The walk is shown in the Garment panel's 3D view.
#pragma once

#include "editor/editor.hpp"
#include "editor/movement.hpp"
#include "garment_panel.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/render/gpu.hpp>

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace fuail::app {

class WalkPanel {
public:
    // Where the Browse buttons begin: the lab's shared folder of these files (FR-APP-04).
    void set_shared(std::string folder) { shared_ = std::move(folder); }
    // Draws the panel's contents into the current window.
    void draw(editor::Editor& editor, const i18n::Translator& tr, const render::Gpu& gpu,
              GarmentPanel& garment);

private:
    std::string shared_{};
    static constexpr std::size_t text_capacity = 1024;
    using TextBuffer = std::array<char, text_capacity>;

    void runway(editor::Editor& editor, const i18n::Translator& tr);
    void steps(editor::Editor& editor, const i18n::Translator& tr);
    void step(editor::Editor& editor, const i18n::Translator& tr, std::size_t i);
    void add_step(editor::Editor& editor, const i18n::Translator& tr);
    void simulate(const editor::Editor& editor, const i18n::Translator& tr, const render::Gpu& gpu,
                  GarmentPanel& garment);
    static void watch(const i18n::Translator& tr, GarmentPanel& garment);
    void recordings(editor::Editor& editor, const i18n::Translator& tr);
    void bones(editor::Editor& editor, const i18n::Translator& tr,
               const pattern::Recording& recording, const editor::RecordingFacts& facts);
    [[nodiscard]] const editor::RecordingFacts* facts(const editor::Editor& editor,
                                                      const pattern::Recording& recording);
    // Keeps how an edit went, shown beside `where`.
    void result(const editor::Editor& editor, bool done, const char* where);
    void show_problem(const i18n::Translator& tr, const char* where) const;

    std::string character_ = "neutral";
    // What the Add button adds: a clip of the library, or a recording.
    std::string clip_ = "walk_neutral";
    std::optional<Uuid> recording_{};
    std::optional<Uuid> show_recording_{}; // the one to scroll to, just imported
    TextBuffer import_path_{};
    TextBuffer bones_path_{};
    std::optional<Uuid> bones_of_{}; // the recording whose bone file was last loaded or saved
    std::string bones_saved_;        // the file written, until something else is done
    std::map<std::string, std::optional<editor::RecordingFacts>> facts_{}; // by its file
    std::uint32_t facts_project_ = 0;

    std::optional<Message> problem_{};
    const char* problem_at_ = "";
};

} // namespace fuail::app
