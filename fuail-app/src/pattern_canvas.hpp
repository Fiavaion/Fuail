// The Pattern panel's canvas: draws the editor's pattern with the window draw list and turns
// ImGui mouse and keyboard input into editor events (FR-PAT-01 to 08, 12, NFR-UX-03).
#pragma once

#include "editor/editor.hpp"

#include <fuail/core/i18n.hpp>

namespace fuail::app {

// Input state that lasts across frames.
struct CanvasState {
    bool pointer_down = false; // a left press that began on the canvas
    bool panning = false;      // a left drag with Space held
};

// Draws the canvas into the current window's remaining content area, minus `reserve_height`
// pixels left for the status line below it, and feeds the editor this frame's input.
void draw_pattern_canvas(editor::Editor& editor, const i18n::Translator& tr, CanvasState& state,
                         float reserve_height);

} // namespace fuail::app
