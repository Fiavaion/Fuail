// The interface's colours and sizes (NFR-UX-03).
#pragma once

#include "editor/settings.hpp"

namespace fuail::app {

// Sets Dear ImGui's style. `content_scale` is the monitor's own scale.
void apply_style(editor::Theme theme, double ui_scale, float content_scale);

} // namespace fuail::app
