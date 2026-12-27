// Reading and writing .fuail project files on disk for the app (D13, FR-APP-01).
#pragma once

#include <fuail/core/container.hpp>
#include <fuail/core/message.hpp>

#include <optional>
#include <span>
#include <string>

namespace fuail::app::editor {

// Reads a project file. On failure returns nullopt and sets `error` (a string-table message).
[[nodiscard]] std::optional<pattern::ProjectFile> load_project_file(const std::string& path,
                                                                    Message& error);

// Writes a project file beside the target and renames it over, so a failure never leaves a
// half-written file. Returns false and sets `error` on failure.
[[nodiscard]] bool save_project_file(const std::string& path, const pattern::ProjectFile& file,
                                     Message& error);

// A whole file's bytes; nullopt when it cannot be read.
[[nodiscard]] std::optional<std::string> read_file(const std::string& path);
// Writes a whole file; returns what went wrong, if anything.
[[nodiscard]] std::optional<Message> write_file(const std::string& path,
                                                std::span<const char> bytes);

} // namespace fuail::app::editor
