#include "recovery.hpp"

#include "program.hpp"
#include "project_file.hpp"

#include <fuail/core/paths.hpp>
#include <fuail/core/uuid.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <system_error>
#include <utility>

namespace fuail::app::editor {

namespace {

using nlohmann::json;
namespace fs = std::filesystem;

fs::path note_of(fs::path file) {
    return file.replace_extension(".json");
}

std::string local_time_text(std::int64_t seconds) {
    const auto time = static_cast<std::time_t>(seconds);
    std::tm parts{};
#ifdef _WIN32
    if (localtime_s(&parts, &time) != 0) {
        return {};
    }
#else
    if (localtime_r(&time, &parts) == nullptr) {
        return {};
    }
#endif
    std::array<char, 32> buffer{};
    return {buffer.data(), std::strftime(buffer.data(), buffer.size(), "%Y-%m-%d %H:%M", &parts)};
}

} // namespace

Recovery::Recovery(fs::path folder) {
    if (!folder.empty()) {
        file_ = std::move(folder) / (UuidSource().next().to_string() + ".fuail");
    }
}

void Recovery::finish() {
    if (writing_.valid()) {
        writing_.wait();
        writing_ = {};
        written_.emplace(); // whatever it was
    }
    if (written_) {
        discard({.file = file_, .project = {}, .when = {}});
        written_.reset();
    }
}

void Recovery::discard(const Unsaved& unsaved) {
    std::error_code ignored;
    fs::remove(unsaved.file, ignored);
    fs::remove(note_of(unsaved.file), ignored);
}

std::vector<Unsaved> Recovery::left_behind(const fs::path& folder) {
    std::vector<std::pair<std::int64_t, Unsaved>> found;
    std::error_code error;
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        const fs::path file = it->path();
        std::error_code unreadable;
        if (file.extension() != ".fuail" || !fs::is_regular_file(file, unreadable)) {
            continue;
        }
        // Its note is written before it, so one without a note is not one of these.
        const json note =
            json::parse(read_file(path_text(note_of(file))).value_or(""), nullptr, false);
        if (!note.is_object() || !note.value("process", json()).is_number_unsigned() ||
            !note.value("time", json()).is_number_integer() ||
            is_running(note["process"].get<std::uint64_t>())) {
            continue;
        }
        const auto time = note["time"].get<std::int64_t>();
        Unsaved unsaved{.file = file, .project = {}, .when = local_time_text(time)};
        if (const auto project = note.find("project");
            project != note.end() && project->is_string()) {
            unsaved.project = project->get<std::string>();
        }
        found.emplace_back(time, std::move(unsaved));
    }
    std::ranges::sort(found, std::ranges::greater(), &std::pair<std::int64_t, Unsaved>::first);
    std::vector<Unsaved> out;
    out.reserve(found.size());
    for (auto& [time, unsaved] : found) {
        out.push_back(std::move(unsaved));
    }
    return out;
}

void Recovery::take_over(const Unsaved& unsaved) {
    finish();
    file_ = unsaved.file;
    written_.emplace(); // not known here: written again, with this program's number
    waited_s_ = interval_s;
}

void Recovery::update(const Editor& editor, double elapsed_s) {
    if (file_.empty()) {
        return;
    }
    if (writing_.valid()) {
        if (writing_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return;
        }
        error_ = writing_.get();
        if (error_) {
            written_.emplace(); // tries again next time
        }
    }
    waited_s_ += elapsed_s;
    if (!editor.dirty()) {
        finish();
        waited_s_ = 0.0;
        return;
    }
    if (waited_s_ < interval_s) {
        return;
    }
    waited_s_ = 0.0;
    if (written_ == editor.project()) {
        return;
    }
    written_ = editor.project();
    json note{{"process", this_process()},
              {"time", std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count()}};
    if (editor.path()) {
        // Whole: the next start can be in another folder.
        std::error_code unknown;
        const fs::path whole = fs::absolute(to_path(*editor.path()), unknown);
        note["project"] = unknown ? *editor.path() : path_text(whole);
    }
    writing_ = std::async(
        std::launch::async, [file = file_, contents = editor.contents(),
                             text = note.dump(2, ' ', false, json::error_handler_t::replace)]() {
            std::error_code ignored;
            fs::create_directories(file.parent_path(), ignored);
            std::optional<Message> error = write_file(path_text(note_of(file)), text);
            if (Message why; !error && !save_project_file(path_text(file), contents, why)) {
                error = std::move(why);
            }
            return error;
        });
}

} // namespace fuail::app::editor
