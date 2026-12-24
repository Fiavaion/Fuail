// The Fit panel (FR-AI-02 stage 1): what the core's fit report finds on the draped garment, the
// most important first, in garment-making words. Choosing a finding marks its place on the garment
// in the 3D view, turned to face it, and on its pattern pieces. No model is involved.
#pragma once

#include "editor/editor.hpp"
#include "editor/fit_reader.hpp"
#include "garment_panel.hpp"

#include <fuail/core/fit.hpp>
#include <fuail/core/i18n.hpp>

namespace fuail::app {

class FitPanel {
public:
    // Once a frame, whether or not the panel is in front.
    void update(const editor::Editor& editor, const GarmentPanel& garment);
    // Draws the panel's contents into the current window.
    void draw(const editor::Editor& editor, const i18n::Translator& tr, GarmentPanel& garment);
    // The panel is behind another tab this frame.
    void hidden() { shown_ = false; }
    // Marks the chosen finding over the 3D view as last drawn.
    void draw_mark(const GarmentPanel& garment) const;
    // The chosen finding, while the panel is in front and the garment has the mesh it was read on.
    [[nodiscard]] const fit::Finding* marked(const GarmentPanel& garment) const {
        return shown_ && reader_.revision() == garment.drape().revision() ? reader_.finding()
                                                                          : nullptr;
    }

private:
    void findings(const editor::Editor& editor, const i18n::Translator& tr, GarmentPanel& garment,
                  const fit::Report& report);
    static void ease(const editor::Editor& editor, const i18n::Translator& tr,
                     const fit::Report& report);

    editor::FitReader reader_;
    bool shown_ = false;
};

} // namespace fuail::app
