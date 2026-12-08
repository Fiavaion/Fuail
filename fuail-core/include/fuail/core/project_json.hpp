// project.json, schema 3 (ADRs 0002, 0003 and 0005, D13, FR-APP-01, NFR-ENG-03). Format:
// docs/formats/project.md.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace fuail::pattern {

inline constexpr int project_schema = 3;

// The project as project.json text: sorted keys, shortest exact numbers, a final newline. The
// same project always gives the same bytes.
[[nodiscard]] std::string to_json(const Project& project);

// Reads project.json text: schema 3, schema 2 (read with no pins or tacks, seams not welded and
// the default scene) or the M1 schema 1 (read also with no seams, fabrics or assignments). On any
// problem returns nullopt and sets `error` (a string-table key with its values); never throws. The
// result always passes validate().
[[nodiscard]] std::optional<Project> from_json(std::string_view text, Message& error);

} // namespace fuail::pattern
