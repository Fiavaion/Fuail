// The Fit panel (FR-AI-02 stage 1): what the core's fit report finds on the draped garment, the
// most important first, in garment-making words. Choosing a finding marks its place on the garment
// in the 3D view, turned to face it, and on its pattern pieces. No model is involved in that. Below
// it the fit tutor (stage 2), where the machine config names a language model: what the findings
// mean together, and alterations to look at on the pattern and make.
#pragma once

#include "editor/editor.hpp"
#include "editor/fit_reader.hpp"
#include "editor/tutor.hpp"
#include "garment_panel.hpp"

#include <fuail/core/fit.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/machine_config.hpp>
#include <fuail/core/pattern.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace fuail::app {

class FitPanel {
public:
    // Once a frame, whether or not the panel is in front.
    void update(const editor::Editor& editor, const GarmentPanel& garment);
    // Draws the panel's contents into the current window.
    void draw(editor::Editor& editor, const i18n::Translator& tr, GarmentPanel& garment,
              const std::optional<AiEndpoint>& ai);
    // The panel is behind another tab this frame.
    void hidden() { shown_ = false; }
    // Marks the chosen finding over the 3D view as last drawn.
    void draw_mark(const GarmentPanel& garment) const;
    // The chosen finding, while the panel is in front and the garment has the mesh it was read on.
    [[nodiscard]] const fit::Finding* marked(const GarmentPanel& garment) const {
        return shown_ && reader_.revision() == garment.drape().revision() ? reader_.finding()
                                                                          : nullptr;
    }
    // Whether there is a reading of the garment as it hangs.
    [[nodiscard]] bool has_read(const GarmentPanel& garment) const {
        return reader_.report() != nullptr && reader_.revision() == garment.drape().revision();
    }
    // The pieces as the alteration looked at would leave them, while the panel is in front;
    // nullptr when there is none.
    [[nodiscard]] const std::vector<pattern::Piece>* altered(const editor::Editor& editor) const {
        return shown_ && !tutor_.altered().empty() && tutor_.fits(editor.project())
                   ? &tutor_.altered()
                   : nullptr;
    }

private:
    void findings(const editor::Editor& editor, const i18n::Translator& tr, GarmentPanel& garment,
                  const fit::Report& report);
    void tutor(editor::Editor& editor, const i18n::Translator& tr, const AiEndpoint& ai);
    void answer(editor::Editor& editor, const i18n::Translator& tr, const AiEndpoint& ai);
    static void ease(const editor::Editor& editor, const i18n::Translator& tr,
                     const fit::Report& report);

    editor::FitReader reader_;
    editor::Tutor tutor_;
    std::array<char, 1024> thoughts_{};    // what the student typed; kept here only
    std::optional<std::uint32_t> project_; // Editor::project_number() of what the tutor was asked
    std::optional<std::uint32_t> project_; // Editor::project_number() of what the tutor was asked
    bool shown_ = false;
};

} // namespace fuail::app
