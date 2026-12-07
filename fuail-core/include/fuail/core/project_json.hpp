// project.json, schema 1 (ADR 0002, D13, FR-APP-01, NFR-ENG-03). Format:
// docs/formats/project.md.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace fuail::pattern {

inline constexpr int project_schema = 1;

// The project as project.json text: sorted keys, shortest exact numbers, a final newline. The
// same project always gives the same bytes.
[[nodiscard]] std::string to_json(const Project& project);

// Reads project.json text. On any problem returns nullopt and sets `error` (a string-table key
// with its values); never throws. The result always passes validate().
[[nodiscard]] std::optional<Project> from_json(std::string_view text, Message& error);

} // namespace fuail::pattern
