#include "keys.hpp"

#include "settings.hpp"

#include <algorithm>
#include <cassert>
#include <charconv>
#include <system_error>
#include <vector>

namespace fuail::app::editor {

namespace {

bool known_key(std::string_view key) {
    if (key.size() == 1) {
        return (key[0] >= 'A' && key[0] <= 'Z') || (key[0] >= '0' && key[0] <= '9');
    }
    if (key.size() < 2 || key[0] != 'F' || key[1] == '0') {
        return false;
    }
    int number = 0;
    const char* const end = key.data() + key.size();
    const auto [at, error] = std::from_chars(key.data() + 1, end, number);
    return error == std::errc{} && at == end && number >= 1 && number <= 12;
}

std::vector<Action> all_actions() {
    using enum KeyScope;
    std::vector<Action> out{
        {"new", "app.file.new", {.key = "N", .ctrl = true}},
        {"open", "app.file.open", {.key = "O", .ctrl = true}},
        {"save", "app.file.save", {.key = "S", .ctrl = true}},
        {"save_as", "app.file.save_as", {.key = "S", .ctrl = true, .shift = true}},
        {"undo", "app.edit.undo", {.key = "Z", .ctrl = true}, everywhere, 'Z'},
        {"redo", "app.edit.redo", {.key = "Y", .ctrl = true}, everywhere, 'Y'},
        {"settings", "app.settings.open", {}},
        {"first_garment", "app.first.open", {.key = "F1"}},
        {"menus", "app.keys.menus", {.key = "F10"}},
        {"play", "app.keys.play", {.key = "F5"}},
        {"reset", "app.drape.reset", {.key = "F5", .shift = true}},
        {"play_walk", "app.walk.play_menu", {.key = "F6"}}};
    char digit = '1';
    for (const LayoutInfo& layout : layouts()) {
        out.push_back({std::string("layout_") + layout.id,
                       layout.name_key,
                       {.key = std::string(1, digit++), .ctrl = true}});
    }
    for (const ToolInfo& t : tools()) {
        out.push_back({action_of(t),
                       t.name_key,
                       {.key = std::string(1, t.shortcut)},
                       outside_view,
                       t.shortcut});
    }
    out.push_back({"toggle_curve",
                   "app.edit.toggle_curve",
                   {.key = std::string(1, toggle_curve_shortcut)},
                   outside_view,
                   toggle_curve_shortcut});
    out.push_back({"unfold",
                   "app.edit.unfold",
                   {.key = std::string(1, unfold_shortcut)},
                   outside_view,
                   unfold_shortcut});
    out.push_back({"view_reset", "app.keys.view_reset", {.key = "R"}, view});
    out.push_back({"view_grab", "app.keys.view_grab", {.key = "G"}, view});
    out.push_back({"view_pin", "app.keys.view_pin", {.key = "P"}, view});
    out.push_back({"view_freeze", "app.keys.view_freeze", {.key = "F"}, view});
    out.push_back({"view_paint", "app.keys.view_paint", {.key = "B"}, view});
    return out;
}

const Action& action(std::string_view id) {
    const std::span<const Action> all = actions();
    const auto it = std::ranges::find(all, id, &Action::id);
    assert(it != all.end());
    return *it;
}

} // namespace

std::string chord_text(const Chord& chord) {
    std::string out;
    if (chord.key.empty()) {
        return out;
    }
    if (chord.ctrl) {
        out += "Ctrl+";
    }
    if (chord.alt) {
        out += "Alt+";
    }
    if (chord.shift) {
        out += "Shift+";
    }
    return out + chord.key;
}

std::optional<Chord> parse_chord(std::string_view text) {
    Chord out;
    if (text.empty()) {
        return out;
    }
    const auto take = [&text](std::string_view modifier) {
        const bool there = text.starts_with(modifier);
        if (there) {
            text.remove_prefix(modifier.size());
        }
        return there;
    };
    out.ctrl = take("Ctrl+");
    out.alt = take("Alt+");
    out.shift = take("Shift+");
    if (!known_key(text)) {
        return std::nullopt;
    }
    out.key = text;
    return out;
}

std::string action_of(const ToolInfo& tool) {
    const std::string_view key(tool.name_key); // such as "app.tool.select"
    return "tool_" + std::string(key.substr(key.rfind('.') + 1));
}

std::span<const Action> actions() {
    static const std::vector<Action> all = all_actions();
    return all;
}

const Chord& Keys::chord(std::string_view id) const {
    const auto it = changed_.find(id);
    return it != changed_.end() ? it->second : action(id).standard;
}

const Action* Keys::holder(std::string_view id, const Chord& chord) const {
    if (chord.key.empty()) {
        return nullptr;
    }
    const KeyScope scope = action(id).scope;
    for (const Action& other : actions()) {
        const bool together = other.scope == scope || other.scope == KeyScope::everywhere ||
                              scope == KeyScope::everywhere;
        if (other.id != id && together && this->chord(other.id) == chord) {
            return &other;
        }
    }
    return nullptr;
}

bool Keys::set(std::string_view id, const Chord& chord) {
    if (holder(id, chord) != nullptr) {
        return false;
    }
    if (chord == action(id).standard) {
        if (const auto it = changed_.find(id); it != changed_.end()) {
            changed_.erase(it);
        }
    } else {
        changed_.insert_or_assign(std::string(id), chord);
    }
    return true;
}

} // namespace fuail::app::editor
