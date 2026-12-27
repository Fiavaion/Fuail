// File paths as UTF-8 text, the encoding of every string in Fuáil (D17). On Windows a path is
// UTF-16 underneath; passing UTF-8 through std::string constructors reads it in the ANSI code
// page instead, so paths always go through these functions, and command-line arguments (which
// often are paths) through utf8_arguments().
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace fuail {

// The path named by UTF-8 text.
[[nodiscard]] std::filesystem::path to_path(const std::string& utf8);

// The path as UTF-8 text for showing or reporting. Never throws: a name that is not valid
// Unicode (a lone UTF-16 surrogate on Windows) shows U+FFFD in place of each bad unit.
[[nodiscard]] std::string path_text(const std::filesystem::path& path);

// The program's arguments after its name, as UTF-8. Windows passes argv in the ANSI code page,
// which cannot hold every name, so there they are read from the UTF-16 command line instead and
// argc and argv are not used; elsewhere argv is already UTF-8 and is returned as it is.
[[nodiscard]] std::vector<std::string> utf8_arguments(int argc, const char* const* argv);

// The folder of the running program; empty when the system does not say.
[[nodiscard]] std::filesystem::path program_folder();

#ifdef _WIN32
// The arguments after the program name in a UTF-16 command line, split as Windows splits it, as
// UTF-8. What utf8_arguments() uses, given the process's own command line.
[[nodiscard]] std::vector<std::string> utf8_arguments(const wchar_t* command_line);
#endif

} // namespace fuail
