// Running programs on macOS and Linux (see program.hpp).
#include "program.hpp"

#include <fuail/core/paths.hpp>

#include <algorithm>
#include <array>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <spawn.h>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ; // NOLINT(readability-redundant-declaration): POSIX leaves it to the program

namespace fuail::app::editor {

namespace {

constexpr std::size_t kept_errors = 2000; // bytes
constexpr int poll_ms = 30;

} // namespace

std::optional<std::string> find_program(const std::string& name) {
    const char* const value = std::getenv("PATH"); // NOLINT(concurrency-mt-unsafe): only read
    const std::string_view path = value != nullptr ? value : "";
    for (std::size_t from = 0; from < path.size();) {
        const std::size_t to = std::min(path.find(':', from), path.size());
        const std::filesystem::path file =
            std::filesystem::path(path.substr(from, to - from)) / name;
        from = to + 1;
        std::error_code error;
        if (file.is_absolute() && std::filesystem::is_regular_file(file, error) &&
            access(file.c_str(), X_OK) == 0) {
            return path_text(file);
        }
    }
    return std::nullopt;
}

ProgramResult run_program(const std::string& program, const std::vector<std::string>& arguments,
                          const std::atomic<bool>& stop) {
    ProgramResult result;
    if (!to_path(program).is_absolute()) {
        return result;
    }
    std::array<int, 2> ends{};
    if (pipe(ends.data()) != 0) {
        return result;
    }
    fcntl(ends[0], F_SETFD, FD_CLOEXEC);
    fcntl(ends[1], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t actions{};
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDERR_FILENO);
    std::vector<std::string> words{program};
    words.insert(words.end(), arguments.begin(), arguments.end());
    std::vector<char*> argv;
    argv.reserve(words.size() + 1);
    for (std::string& word : words) {
        argv.push_back(word.data());
    }
    argv.push_back(nullptr);
    pid_t child = 0;
    result.started =
        posix_spawn(&child, program.c_str(), &actions, nullptr, argv.data(), environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    // Its error output closes when it ends.
    while (result.started) {
        pollfd waiting{ends[0], POLLIN, 0};
        if (poll(&waiting, 1, poll_ms) > 0) {
            std::array<char, 1024> buffer{};
            const ssize_t got = read(ends[0], buffer.data(), buffer.size());
            if (got <= 0) {
                break;
            }
            result.errors.append(buffer.data(), static_cast<std::size_t>(got));
            if (result.errors.size() > kept_errors) {
                result.errors.erase(0, result.errors.size() - kept_errors);
            }
        }
        if (stop && !result.stopped) {
            result.stopped = true;
            kill(child, SIGTERM);
        }
    }
    close(ends[0]);
    if (result.started) {
        int status = 0;
        if (waitpid(child, &status, 0) == child && WIFEXITED(status)) {
            result.exit_code = WEXITSTATUS(status);
        }
    }
    return result;
}

std::uint64_t this_process() {
    return static_cast<std::uint64_t>(getpid());
}

bool is_running(std::uint64_t process) {
    return kill(static_cast<pid_t>(process), 0) == 0;
}

} // namespace fuail::app::editor
