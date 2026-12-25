// The window, GPU and Dear ImGui lifetime, and the frame loop.
#pragma once

#include <fuail/core/i18n.hpp>

#include <cstdint>
#include <optional>
#include <string>

namespace fuail::app {

struct Options {
    static constexpr int min_frames = 1;
    static constexpr int max_frames = 600;
    static constexpr int default_frames = 5;

    // For this run only, in place of the user's own (NFR-UX-03). The language is the translator's.
    std::optional<double> ui_scale;
    bool language_given = false;
    // The user's folder for settings and unsaved work, in place of their profile. Pictures and the
    // smoke test use no folder unless one is given, so they always show the same.
    std::optional<std::string> profile;
    // The machine's configuration, in place of the one beside the program or in the machine's own
    // folder (FR-APP-04).
    std::optional<std::string> machine_config;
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
