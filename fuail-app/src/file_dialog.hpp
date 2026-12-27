// Native file dialogs behind the Browse buttons of the path fields (FR-APP-01, FR-FAB-06): the
// common item dialog on Windows, the open and save panels on macOS. Other platforms (Linux is
// built only for CI lint, D19) have none, and the Browse buttons are not shown there. The text
// fields stay either way, for the keyboard and for scripted use (NFR-UX-03). Paths are UTF-8
// (fuail/core/paths.hpp).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fuail::app {

enum class Browse : std::uint8_t { open_file, save_file, folder };

// What to ask for. Every text comes from the string table (D17).
struct FileDialog {
    Browse kind = Browse::open_file;
    std::string title;
    std::string type_name; // such as "Fabric files"; with `extension`, filters the files shown
    std::string extension; // without the dot; also added to a saved name that has none
    std::vector<std::string> more_extensions{}; // also shown by the filter, without the dot
    std::string folder{};                       // where to begin when nothing is typed yet
};

// Whether this platform has native file dialogs.
[[nodiscard]] bool can_browse();

// Shows the dialog and waits for it. `start` is the field's text: the dialog opens in the folder
// it names (or the folder of the file it names, whose name a save dialog offers). The chosen
// path, or nullopt when the dialog was cancelled or could not be shown.
[[nodiscard]] std::optional<std::string> browse(const FileDialog& dialog, const std::string& start);

} // namespace fuail::app
