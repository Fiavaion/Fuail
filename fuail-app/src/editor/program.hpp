// Running a program the user has installed, such as FFmpeg (D18): found on PATH or named in full,
// started without a window or a shell, its error output kept. Nothing here runs a program from the
// current folder.
#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fuail::app::editor {

struct ProgramResult {
    bool started = false;
    bool stopped = false; // ended early, because `stop` was set
    int exit_code = -1;
    std::string errors; // the end of what it wrote to its error output

    [[nodiscard]] bool ok() const { return started && !stopped && exit_code == 0; }
};

// The program `name` (no extension) in the first folder on PATH that has it. Relative entries of
// PATH are skipped.
[[nodiscard]] std::optional<std::string> find_program(const std::string& name);

// Runs the program at the full path `program` and waits for it; ends it when `stop` turns true.
// Paths and arguments are UTF-8.
[[nodiscard]] ProgramResult run_program(const std::string& program,
                                        const std::vector<std::string>& arguments,
                                        const std::atomic<bool>& stop);

// This process, and whether a process with that number is still running this same program.
[[nodiscard]] std::uint64_t this_process();
[[nodiscard]] bool is_running(std::uint64_t process);

} // namespace fuail::app::editor
