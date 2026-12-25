// Writing the garment as USD while the window goes on (FR-EXP-03): a walk is hundreds of frames.
// Works on its own copies, so the garment can be edited meanwhile. No ImGui or Dawn here.
#pragma once

#include "drape.hpp"
#include "walk.hpp"

#include <fuail/core/message.hpp>
#include <fuail/core/usd.hpp>

#include <atomic>
#include <future>
#include <optional>
#include <string>

namespace fuail::app::editor {

class UsdJob {
public:
    UsdJob() = default;
    UsdJob(const UsdJob&) = delete;
    UsdJob& operator=(const UsdJob&) = delete;
    UsdJob(UsdJob&&) = delete;
    UsdJob& operator=(UsdJob&&) = delete;
    ~UsdJob() { stop(); }

    // Of the garment as it is shown, or of every frame there is of the walk, at `path`.
    void start(const Drape& drape, const Walk* walk, const Files& files, bool with_body,
               const cloth::UsdOptions& options, std::string path);
    void stop(); // an unfinished file is removed
    [[nodiscard]] bool running() const { return worker_.valid(); }
    [[nodiscard]] double done() const { return done_; } // 0 to 1

    struct Result {
        std::string path{};
        std::optional<Message> error{};
    };
    // How it went, once.
    [[nodiscard]] std::optional<Result> finished();

private:
    std::future<Result> worker_{};
    std::atomic<bool> stop_{false};
    std::atomic<double> done_{0.0};
};

} // namespace fuail::app::editor
