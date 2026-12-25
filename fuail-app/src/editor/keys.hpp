// The keyboard shortcuts and which of them the user has changed (NFR-UX-03). Arrows, Enter,
// Escape, Tab, Space, Home, Delete, + and - keep their meaning everywhere and are not among them.
#pragma once

#include "editor.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace fuail::app::editor {

struct Chord {
    std::string key; // "A" to "Z", "0" to "9" or "F1" to "F12"; empty for no shortcut
    bool ctrl = false;
    bool shift = false;
    bool alt = false;

    friend bool operator==(const Chord&, const Chord&) = default;
};

// "Ctrl+Shift+S", as settings files hold it; an empty chord is empty text.
[[nodiscard]] std::string chord_text(const Chord& chord);
[[nodiscard]] std::optional<Chord> parse_chord(std::string_view text);

// Where a shortcut works. The 3D view has letters of its own while it has the focus; the tools'
// work everywhere else.
enum class KeyScope : std::uint8_t { everywhere, outside_view, view };

struct Action {
    std::string id;       // in settings files, such as "save"
    std::string name_key; // string-table key of what it does
    Chord standard;
    KeyScope scope = KeyScope::everywhere;
    // The letter Editor::key_press() knows it by, with Ctrl where the standard chord has it.
    char editor_letter = '\0';
};

// Every action that has or can be given a shortcut, in the order they are listed.
[[nodiscard]] std::span<const Action> actions();
// The id of the one that takes up a tool.
[[nodiscard]] std::string action_of(const ToolInfo& tool);

class Keys {
public:
    // The chord of the action `id`, one of actions().
    [[nodiscard]] const Chord& chord(std::string_view id) const;
    // The action that already has `chord` where `id` works; nullptr when it is free.
    [[nodiscard]] const Action* holder(std::string_view id, const Chord& chord) const;
    // Gives the action a chord, or none. False, and nothing changes, when another has it.
    bool set(std::string_view id, const Chord& chord);
    void reset() { changed_.clear(); }

    // Only what differs from the standard, by action id.
    [[nodiscard]] const std::map<std::string, Chord, std::less<>>& changed() const {
        return changed_;
    }

    friend bool operator==(const Keys&, const Keys&) = default;

private:
    std::map<std::string, Chord, std::less<>> changed_;
};

} // namespace fuail::app::editor
