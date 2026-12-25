// The shortcuts of editor/keys.hpp against the keyboard as Dear ImGui reports it, and as text.
#pragma once

#include "editor/keys.hpp"

#include <fuail/core/i18n.hpp>

#include <optional>
#include <string>

namespace fuail::app {

// Whether the chord went down in this frame, with no other modifiers held.
[[nodiscard]] bool pressed(const editor::Chord& chord, bool repeat = false);

// The chord that went down in this frame, of those a shortcut can have.
[[nodiscard]] std::optional<editor::Chord> chord_down();

// "Ctrl+S" in the current language; empty for no shortcut.
[[nodiscard]] std::string chord_name(const i18n::Translator& tr, const editor::Chord& chord);

} // namespace fuail::app
