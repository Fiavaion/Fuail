// The window, GPU and Dear ImGui lifetime, and the frame loop.
#pragma once

#include <fuail/core/i18n.hpp>

#include <cstdint>
#include <optional>
#include <string>

namespace fuail::app {

struct Options {
    // Interface scale on top of the monitor's content scale (NFR-UX-03).
    static constexpr double min_ui_scale = 1.0;
    static constexpr double max_ui_scale = 2.0;
    static constexpr int min_frames = 1;
    static constexpr int max_frames = 600;
    static constexpr int default_frames = 5;

    double ui_scale = 1.0;
    // Draw a few frames, switch language once, exit.
    bool smoke_test = false;
    // Draw `frames` frames, save the last as a PNG here, exit.
    std::optional<std::string> screenshot;
    int frames = default_frames;
    // Start draping on the first frame, with the Garment panel in front.
    bool play = false;
    // A project file to open at start (FR-APP-01).
    std::optional<std::string> open;
    // A fabric library folder to read at start (FR-FAB-06).
    std::optional<std::string> fabric_library;
};

enum class ExitCode : std::uint8_t {
    ok = 0,
    failed = 1,
    usage = 2,
    // No display or no usable GPU: the environment, not the program (CTest's skip code).
    unavailable = 77,
};

// Opens the window and runs until it closes (or the smoke test or screenshot is done).
// Messages go to stderr/stdout in the translator's language.
ExitCode run_application(i18n::Translator& tr, const Options& options);

} // namespace fuail::app
