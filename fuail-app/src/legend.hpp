// The legend of an overlay (FR-VIS-03, FR-PNT-06): what its colours show and in which unit, and the
// ramp with the numbers at its ends, so colour is never the only signal (NFR-UX-03). Shared by the
// 2D and 3D windows.
#pragma once

#include "editor/overlay.hpp"

#include <fuail/core/i18n.hpp>

#include <string>

namespace fuail::app {

// Draws the title, the ramp and its numbers at the cursor.
void draw_legend(const editor::OverlayMap& map, const i18n::Translator& tr);
// The height draw_legend() takes at the current width.
[[nodiscard]] float legend_height(const editor::OverlayMap& map, const i18n::Translator& tr);
// "Here: 12 g/m²", with as many decimals as the legend's numbers.
[[nodiscard]] std::string legend_readout(const editor::OverlayMap& map, double value,
                                         const i18n::Translator& tr);

} // namespace fuail::app
