// File paths as UTF-8 text, the encoding of every string in Fuáil (D17). On Windows a path is
// UTF-16 underneath; passing UTF-8 through std::string constructors reads it in the ANSI code
// page instead, so paths always go through these two functions.
#pragma once

#include <filesystem>
#include <string>

namespace fuail {

// The path named by UTF-8 text.
[[nodiscard]] std::filesystem::path to_path(const std::string& utf8);

// The path as UTF-8 text for showing or reporting. Never throws: a name that is not valid
// Unicode (a lone UTF-16 surrogate on Windows) shows U+FFFD in place of each bad unit.
[[nodiscard]] std::string path_text(const std::filesystem::path& path);

} // namespace fuail
