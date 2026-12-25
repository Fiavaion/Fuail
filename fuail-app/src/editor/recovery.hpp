// Autosave with recovery (FR-PAT-11): work that has not been saved is written to the user's own
// folder every minute, away from their project file, and taken away once it is saved or given up.
// What is still there when the program starts was left by one that ended without warning.
#pragma once

#include "editor.hpp"

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>

#include <filesystem>
#include <future>
#include <optional>
#include <string>
#include <vector>

namespace fuail::app::editor {

struct Unsaved {
    std::filesystem::path file;         // a project file
    std::optional<std::string> project; // the file it was opened from or last saved to
    std::string when;                   // "2026-12-25 08:50", local time
};

class Recovery {
public:
    static constexpr double interval_s = 60.0;

    // An empty folder: nothing is kept.
    explicit Recovery(const std::filesystem::path& folder = {});
    ~Recovery() = default; // leaves its file: only finish() knows that all is well
    Recovery(const Recovery&) = delete;
    Recovery& operator=(const Recovery&) = delete;
    Recovery(Recovery&&) = delete;
    Recovery& operator=(Recovery&&) = delete;

    // Work left behind, newest first. Not that of programs still running.
    [[nodiscard]] static std::vector<Unsaved> left_behind(const std::filesystem::path& folder);
    static void discard(const Unsaved& unsaved);

    // Work that has been opened again is this one's to keep, or to take away once it is saved.
    void take_over(const Unsaved& unsaved);

    // Once per window frame. Writes on another thread.
    void update(const Editor& editor, double elapsed_s);
    // Why the last write failed, if it did.
    [[nodiscard]] const std::optional<Message>& error() const { return error_; }

    // The program ends as it should: takes its file away.
    void finish();

private:
    std::filesystem::path file_{};
    double waited_s_ = 0.0;
    std::optional<pattern::Project> written_{}; // as it is in file_
    std::future<std::optional<Message>> writing_{};
    std::optional<Message> error_{};
};

} // namespace fuail::app::editor
