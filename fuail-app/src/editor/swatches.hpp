// Measuring a fabric in the Fabric panel (FR-FAB-04, FR-FAB-05): which virtual tests go with a
// student's readings, and running them away from the window's thread. No UI library here.
#pragma once

#include <fuail/core/fabric.hpp>
#include <fuail/core/fabric_tests.hpp>
#include <fuail/core/swatch.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace fuail::app::editor {

// A virtual test and the reading it stands beside.
struct SwatchPlan {
    sim::SwatchSetup setup{};
    const char* label_key = "";      // string-table key of the reading
    std::optional<double> read = {}; // what the student read, mm; none for the drape
};

// The tests to run: the cantilever along and across the grain always, on the bias when it was
// read, a hang test for each weight hung on a strip of known size, and the circular drape.
[[nodiscard]] std::vector<SwatchPlan> plan_swatches(const fabric::Readings& readings);

// Today, YYYY-MM-DD, by the machine's clock and time zone.
[[nodiscard]] std::string today();

// Runs a list of tests one after another on a thread of its own.
class SwatchRun {
public:
    struct Result {
        SwatchPlan plan{};
        sim::SwatchState state = sim::SwatchState::running;
        bool started = false;
        double simulated_s = 0.0;
        double reading = 0.0; // once it has ended
        // The cloth now, for drawing.
        std::vector<sim::Vec3f> positions{};
        std::vector<std::array<std::uint32_t, 3>> triangles{};
    };

    SwatchRun() = default;
    SwatchRun(const SwatchRun&) = delete;
    SwatchRun& operator=(const SwatchRun&) = delete;
    SwatchRun(SwatchRun&&) = delete;
    SwatchRun& operator=(SwatchRun&&) = delete;
    ~SwatchRun(); // stops the run

    // Stops the run in hand, if any, and starts these. The parameters must be valid.
    void start(const fabric::Parameters& fabric, const std::vector<SwatchPlan>& plans);
    void stop(); // after the frame in hand
    [[nodiscard]] bool running() const { return running_; }
    // The fabric of the last start().
    [[nodiscard]] const std::optional<fabric::Parameters>& fabric() const { return fabric_; }
    [[nodiscard]] std::vector<Result> results() const;

private:
    void work(const fabric::Parameters& fabric);

    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::optional<fabric::Parameters> fabric_;
    mutable std::mutex mutex_; // guards results_
    std::vector<Result> results_;
};

} // namespace fuail::app::editor
