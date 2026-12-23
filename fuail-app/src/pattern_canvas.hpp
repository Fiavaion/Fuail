// The Pattern panel's canvas: draws the editor's pattern with the window draw list and turns
// ImGui mouse and keyboard input into editor events (FR-PAT-01 to 08, 12, NFR-UX-03).
#pragma once

#include "editor/editor.hpp"
#include "editor/overlay.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/pattern.hpp>

#include <vector>

namespace fuail::app {

// Input state that lasts across frames.
struct CanvasState {
    bool pointer_down = false; // a left press that began on the canvas
    bool panning = false;      // a left drag with Space held
};

// The fabric's values shown over the pieces (FR-PNT-06): nullptr for none; and the pieces they
// were read on. A piece changed since, as while it is dragged, is drawn without them.
struct CanvasOverlay {
    const editor::FabricOverlay* values = nullptr;
    const std::vector<pattern::Piece>* pieces = nullptr;
};

// Draws the canvas into the current window's remaining content area, minus `reserve_height`
// pixels left for the status line below it, and feeds the editor this frame's input.
void draw_pattern_canvas(editor::Editor& editor, const i18n::Translator& tr, CanvasState& state,
                         const CanvasOverlay& overlay, float reserve_height);

} // namespace fuail::app
