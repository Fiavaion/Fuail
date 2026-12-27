// Saving a turntable (FR-VIS-05, D18): one turn of the garment as numbered pictures, or as a video
// that FFmpeg makes of them. The pictures are drawn one a window frame, so the window stays alive
// and the run can be stopped; writing them and running FFmpeg happen on other threads.
#pragma once

#include "present.hpp"

#include <fuail/core/image.hpp>
#include <fuail/core/message.hpp>

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <optional>
#include <string>

namespace fuail::app::editor {

struct TurntableRequest {
    Turntable turn{};
    // Where the pictures go, or, for a video, its file and FFmpeg's; then the pictures are kept in
    // the system's temporary folder until it is made.
    std::string folder{};
    std::string video{};
    std::string ffmpeg{};
};

class TurntableJob {
public:
    enum class State : std::uint8_t { idle, pictures, video, done, stopped, failed };
    // The garment's picture with the view gone round it by an angle, radians.
    using Draw = std::function<std::optional<Image>(double)>;

    TurntableJob() = default;
    TurntableJob(const TurntableJob&) = delete;
    TurntableJob& operator=(const TurntableJob&) = delete;
    TurntableJob(TurntableJob&&) = delete;
    TurntableJob& operator=(TurntableJob&&) = delete;
    ~TurntableJob(); // stops, and waits for what is being written

    void start(const TurntableRequest& request);
    // Once per window frame: draws the next picture, or sees how FFmpeg is doing.
    void advance(const Draw& draw);
    // Ends the run. Pictures already saved to a folder of the user's stay there.
    void stop();

    [[nodiscard]] State state() const { return state_; }
    [[nodiscard]] bool running() const {
        return state_ == State::pictures || state_ == State::video;
    }
    [[nodiscard]] const TurntableRequest& request() const { return request_; }
    [[nodiscard]] int drawn() const { return drawn_; }
    [[nodiscard]] const Message& error() const { return error_; } // when failed

private:
    void finish(State state);
    void fail(Message error);
    [[nodiscard]] bool collect(std::size_t leave); // false when a picture was not written
    [[nodiscard]] std::string picture_path(int i) const;

    TurntableRequest request_{};
    std::string folder_{}; // of the pictures
    bool temporary_ = false;
    int drawn_ = 0;
    State state_ = State::idle;
    Message error_{};
    std::deque<std::future<bool>> writing_{};
    std::atomic<bool> stop_{false};
    std::future<Message> video_{}; // an empty message when it was made
};

} // namespace fuail::app::editor
