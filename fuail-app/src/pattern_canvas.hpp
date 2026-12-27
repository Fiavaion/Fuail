// The Pattern panel's canvas: draws the editor's pattern with the window draw list and turns
// ImGui mouse and keyboard input into editor events (FR-PAT-01 to 08, 12, NFR-UX-03).
#pragma once

#include "editor/editor.hpp"
#include "editor/overlay.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/render/target.hpp>

#include <cstdint>
#include <functional>
#include <imgui.h>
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
    // The cloth marked as a finding of the fit report (FR-AI-02), by the triangles of the garment's
    // mesh, which was made from `pieces` too; nullptr for none.
    const std::vector<std::uint32_t>* marked = nullptr;
    const sim::SimMesh* mesh = nullptr;
    // Pieces as an alteration would leave them, drawn over the pattern; nullptr for none.
    const std::vector<pattern::Piece>* altered = nullptr;
};

// The pattern paper's colour, behind everything.
inline constexpr render::Colour canvas_paper{0xF4 / 255.0, 0xF1 / 255.0, 0xEA / 255.0, 1.0};
// Draws the fabrics' prints for the editor's view, on the paper; nullptr for none.
using DrawPrints = std::function<const wgpu::TextureView*()>;
// Draws the pictures laid behind the pattern, over the prints.
using DrawPictures = std::function<void(ImDrawList&)>;

// Draws the canvas into the current window's remaining content area, minus `reserve_height`
// pixels left for the status line below it, and feeds the editor this frame's input.
void draw_pattern_canvas(editor::Editor& editor, const i18n::Translator& tr, CanvasState& state,
                         const CanvasOverlay& overlay, const DrawPrints& prints,
                         const DrawPictures& pictures, float reserve_height);

} // namespace fuail::app
