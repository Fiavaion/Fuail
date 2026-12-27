// What a user has chosen for themselves, kept in their own profile (FR-APP-02, FR-APP-04): the
// language, the look and size of the interface, units, navigation, shortcuts, and the layouts as
// they have arranged them. docs/formats/settings.md describes the file.
#pragma once

#include "editor.hpp"
#include "keys.hpp"
#include "present.hpp"
#include "view.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace fuail::app::editor {

enum class Theme : std::uint8_t { dark, high_contrast };

// The layouts that ship (FR-APP-02), one for each stage of the work.
enum class Layout : std::uint8_t { pattern, sew, drape, fabric, motion, present };

struct LayoutInfo {
    Layout layout;
    const char* id; // in settings files
    const char* name_key;
};

[[nodiscard]] std::span<const LayoutInfo> layouts();

inline constexpr double min_ui_scale = 1.0; // on top of the monitor's own (NFR-UX-03)
inline constexpr double max_ui_scale = 2.0;

struct Settings {
    std::optional<i18n::Language> language{}; // none chosen: the machine's, or English
    double ui_scale = min_ui_scale;
    Theme theme = Theme::dark;
    Unit unit = Unit::mm;
    Navigation navigation = Navigation::blender;
    SnapOptions snap{};
    Keys keys{};
    Layout layout = Layout::pattern;
    // Where the panels are in each layout the user has changed, by its id, in Dear ImGui's own
    // text.
    std::map<std::string, std::string> arrangements{};

    friend bool operator==(const Settings&, const Settings&) = default;
};

[[nodiscard]] std::string settings_json(const Settings& settings);
// A value that is missing or makes no sense is the standard one: settings never stop the program.
[[nodiscard]] Settings parse_settings(std::string_view json);

// The user's own folder for Fuáil; empty when the system does not name one.
[[nodiscard]] std::filesystem::path user_folder();

// settings.json in `folder`; standard settings when there is none.
[[nodiscard]] Settings read_settings(const std::filesystem::path& folder);
// Replaces it whole, and makes the folder if it is not there. Returns what went wrong, if anything.
[[nodiscard]] std::optional<Message> write_settings(const std::filesystem::path& folder,
                                                    const Settings& settings);

} // namespace fuail::app::editor
