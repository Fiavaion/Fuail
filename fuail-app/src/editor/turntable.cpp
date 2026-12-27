#include "turntable.hpp"

#include "../screenshot.hpp"
#include "program.hpp"

#include <fuail/core/paths.hpp>
#include <fuail/core/uuid.hpp>

#include <chrono>
#include <filesystem>
#include <system_error>
#include <utility>

namespace fuail::app::editor {

namespace {

// Pictures being compressed at once; each holds its pixels.
constexpr std::size_t writers = 4;

bool ready(const auto& future) {
    return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

} // namespace

TurntableJob::~TurntableJob() {
    stop();
}

std::string TurntableJob::picture_path(int i) const {
    return path_text(to_path(folder_) / picture_name(i));
}

void TurntableJob::start(const TurntableRequest& request) {
    stop();
    request_ = request;
    drawn_ = 0;
    stop_ = false;
    error_ = {};
    std::error_code error;
    temporary_ = !request.video.empty();
    if (temporary_) {
        UuidSource ids;
        const std::filesystem::path base = std::filesystem::temp_directory_path(error);
        folder_ = path_text(base / ("fuail-turntable-" + ids.next().to_string()));
    } else {
        folder_ = request.folder;
    }
    if (!error) {
        std::filesystem::create_directories(to_path(folder_), error);
    }
    if (error) {
        fail({"app.file.error.write", {{"path", folder_}}});
        return;
    }
    if (std::filesystem::exists(to_path(picture_path(0)), error)) {
        fail({"app.present.error.folder_used", {{"path", folder_}}});
        return;
    }
    state_ = State::pictures;
}

bool TurntableJob::collect(std::size_t leave) {
    bool written = true;
    while (writing_.size() > leave || (!writing_.empty() && ready(writing_.front()))) {
        written = writing_.front().get() && written;
        writing_.pop_front();
    }
    return written;
}

void TurntableJob::advance(const Draw& draw) {
    if (state_ == State::video) {
        if (!ready(video_)) {
            return;
        }
        Message error = video_.get();
        if (error.empty()) {
            finish(State::done);
        } else {
            fail(std::move(error));
        }
        return;
    }
    if (state_ != State::pictures) {
        return;
    }
    const bool all_drawn = drawn_ == request_.turn.frames();
    if (!collect(all_drawn ? 0 : writers - 1)) {
        fail({"app.file.error.write", {{"path", folder_}}});
        return;
    }
    if (!all_drawn) {
        std::optional<Image> picture = draw(request_.turn.angle(drawn_));
        if (!picture) {
            fail({"app.present.error.draw", {}});
            return;
        }
        writing_.push_back(std::async(
            std::launch::async, [path = picture_path(drawn_), image = std::move(*picture)] {
                return write_png(path, image.width, image.height, image.rgba);
            }));
        ++drawn_;
        return;
    }
    if (request_.video.empty()) {
        finish(State::done);
        return;
    }
    state_ = State::video;
    // Made beside the pictures and moved into place whole, so that a run that fails leaves an older
    // video of the same name as it was.
    video_ = std::async(std::launch::async, [this] {
        const std::filesystem::path wanted = to_path(request_.video);
        const std::filesystem::path made =
            (to_path(folder_) / "video").replace_extension(wanted.extension());
        const ProgramResult result = run_program(
            request_.ffmpeg,
            ffmpeg_arguments(folder_, request_.turn.frames_per_second, path_text(made)), stop_);
        if (result.ok()) {
            std::error_code error;
            std::filesystem::copy_file(made, wanted,
                                       std::filesystem::copy_options::overwrite_existing, error);
            return error ? Message{"app.file.error.write", {{"path", request_.video}}} : Message{};
        }
        if (!result.started) {
            return Message{"app.present.error.ffmpeg_start", {{"path", request_.ffmpeg}}};
        }
        return Message{"app.present.error.ffmpeg", {{"detail", result.errors}}};
    });
}

void TurntableJob::stop() {
    if (running()) {
        finish(State::stopped);
    }
}

void TurntableJob::fail(Message error) {
    finish(State::failed);
    error_ = std::move(error);
}

void TurntableJob::finish(State state) {
    stop_ = true;
    if (video_.valid()) {
        video_.wait();
        video_ = {};
    }
    static_cast<void>(collect(0));
    if (temporary_ && !folder_.empty()) {
        std::error_code ignored;
        std::filesystem::remove_all(to_path(folder_), ignored);
    }
    state_ = state;
}

} // namespace fuail::app::editor
