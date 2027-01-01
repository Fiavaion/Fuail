// The Body panel (FR-AVA-01 to 07, NFR-UX-01, NFR-UX-03): the built-in body's controls as
// sliders over each control's own range, the measurement table (target, the value on the body,
// and whether the fit met it) with Fit, body presets, size charts, the pose, placing the selected
// piece at an arrangement point and layer, and importing a body and placing it by numbers and
// nudges. Every change is an editor command, so Undo and Redo cover it. It also draws the tape
// measures on the body over the 3D view (FR-AVA-03).
#pragma once

#include "editor/body.hpp"
#include "editor/editor.hpp"
#include "garment_panel.hpp"

#include <fuail/core/body_file.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <future>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace fuail::app {

class AvatarPanel {
public:
    // Where the Browse buttons begin: the lab's shared folder of these files (FR-APP-04).
    void set_shared(std::string folder) { shared_ = std::move(folder); }
    // Draws the panel's contents into the current window.
    void draw(editor::Editor& editor, const i18n::Translator& tr);
    // The panel is behind another tab this frame.
    void hidden() { shown_ = false; }
    // Draws the tapes over the 3D view, inside the Garment panel's window after it has drawn: the
    // measurements' while the panel is in front, so they do not lie over the garment in the other
    // layouts, and the user's own until it is cleared.
    void draw_tapes(const editor::Editor& editor, const i18n::Translator& tr,
                    GarmentPanel& garment);

private:
    std::string shared_{};
    static constexpr std::size_t text_capacity = 1024;
    using TextBuffer = std::array<char, text_capacity>;
    static constexpr std::size_t number_capacity = 32;
    using NumberBuffer = std::array<char, number_capacity>;

    void source(editor::Editor& editor, const i18n::Translator& tr);
    void shape(editor::Editor& editor, const i18n::Translator& tr);
    void parameter(editor::Editor& editor, const i18n::Translator& tr, const std::string& name);
    void measurements(editor::Editor& editor, const i18n::Translator& tr);
    void own_tape(const editor::Editor& editor, const i18n::Translator& tr);
    void pose(editor::Editor& editor, const i18n::Translator& tr);
    void presets(editor::Editor& editor, const i18n::Translator& tr);
    void size_chart(const editor::Editor& editor, const i18n::Translator& tr);
    void arrangement(editor::Editor& editor, const i18n::Translator& tr);
    void import_section(editor::Editor& editor, const i18n::Translator& tr);
    void placement(editor::Editor& editor, const i18n::Translator& tr);
    // Fills the target fields from the body's stored targets when those change.
    void sync_targets(const editor::Editor& editor);
    // Starts a fit for the project's body on a worker thread.
    void request_fit(const editor::Editor& editor, std::map<std::string, double> measurements,
                     const char* where);
    [[nodiscard]] bool fit_button(const i18n::Translator& tr) const;
    void result(const editor::Editor& editor, bool done, const char* where);
    void show_problem(const i18n::Translator& tr, const char* where) const;

    editor::BodyMeasures measures_;
    bool shown_ = false; // the panel is in front
    bool show_tapes_ = true;
    int selected_ = -1; // the measurement whose tape is highlighted, if any
    // The user's own tape (FR-AVA-03): its ends, and which of them the Garment view is picking.
    std::array<std::optional<editor::BodyPoint>, 2> tape_ends_{};
    std::optional<std::size_t> picking_end_{};
    bool was_picking_ = false; // as the Garment view last saw it

    std::array<NumberBuffer, pattern::measurement_names.size()> targets_{};
    std::optional<std::map<std::string, double>> targets_of_; // the stored targets shown
    editor::Unit targets_unit_ = editor::Unit::mm;
    // A fit runs on a worker thread (it takes a second or two); its parameters are then applied
    // as one body.fit with all of them held, which is immediate.
    std::future<std::optional<pattern::BodyFit>> fit_job_;
    std::map<std::string, double> fit_measurements_;
    pattern::Body fit_body_{};            // the body the fit was asked for
    std::uint32_t fit_project_ = 0;       // and its project
    std::optional<pattern::Body> fitted_; // the body the last fit made

    std::string dragging_parameter_; // the slider being dragged, and its value so far
    float dragged_value_ = 0.0F;
    std::optional<pattern::BodyTransform> dragged_transform_;

    std::optional<Message> problem_;
    std::string problem_text_; // a problem found by the panel itself, already in words
    const char* problem_at_ = "";
    std::string notice_;
    const char* notice_at_ = "";

    TextBuffer preset_name_{};
    TextBuffer preset_save_path_{};
    TextBuffer preset_open_path_{};
    TextBuffer chart_path_{};
    std::optional<pattern::SizeChart> chart_;
    int chart_row_ = 0;
    TextBuffer import_path_{};
    int import_units_ = 0; // millimetres, centimetres, metres
};

} // namespace fuail::app
