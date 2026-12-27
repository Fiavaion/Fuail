// Saving pictures of a turn or a walk and running FFmpeg (FR-VIS-05, D18; M4 criterion C15),
// headless.
#include "editor/pictures_job.hpp"
#include "editor/program.hpp"

#include <fuail/core/paths.hpp>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <thread>
#include <vector>

using namespace fuail::app::editor;
using State = PicturesJob::State;

namespace {

constexpr Turntable half_second{.seconds = 0.5, .frames_per_second = 24};

// An empty folder with a space, a percent sign and a letter outside ASCII in its name.
std::filesystem::path work_folder(const std::string& name) {
    const std::filesystem::path folder =
        fuail::to_path(std::string(FUAIL_TEST_WORK_DIR) + "/50% casadh ó " + name);
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    return folder;
}

// A picture of a frame of the turn: no two are alike.
std::optional<fuail::Image> disc(int frame) {
    const double angle = half_second.angle(frame);
    fuail::Image image{64, 48, std::vector<std::uint8_t>(std::size_t{64} * 48 * 4, 255)};
    const double x = 32.0 + 16.0 * std::cos(angle);
    for (std::uint32_t row = 0; row < image.height; ++row) {
        for (std::uint32_t column = 0; column < image.width; ++column) {
            if (std::hypot(column - x, row - 24.0) < 8.0) {
                image.rgba[(std::size_t{row} * image.width + column) * 4] = 0;
            }
        }
    }
    return image;
}

void finish(PicturesJob& job, const PicturesJob::Draw& draw) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (job.running() && std::chrono::steady_clock::now() < until) {
        job.advance(draw);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

std::size_t files_in(const std::filesystem::path& folder) {
    return static_cast<std::size_t>(std::distance(std::filesystem::directory_iterator(folder),
                                                  std::filesystem::directory_iterator()));
}

// Gives this test a temporary folder of its own, since tests run side by side, and counts from it.
void own_temporary(const std::string& name) {
    const std::filesystem::path folder = work_folder(name);
#ifdef _WIN32
    REQUIRE(_wputenv_s(L"TMP", folder.c_str()) == 0);
#else
    REQUIRE(setenv("TMPDIR", folder.c_str(), 1) == 0);
#endif
    REQUIRE(std::filesystem::equivalent(std::filesystem::temp_directory_path(), folder));
}

std::size_t kept_temporary() {
    std::size_t n = 0;
    for (const auto& entry :
         std::filesystem::directory_iterator(std::filesystem::temp_directory_path())) {
        n += fuail::path_text(entry.path().filename()).starts_with("fuail-pictures-") ? 1 : 0;
    }
    return n;
}

} // namespace

TEST_CASE("FR-VIS-05: a turntable is saved as one numbered picture for each step of a full turn") {
    const std::filesystem::path folder = work_folder("pictures") / "new";
    PicturesJob job;
    std::vector<double> angles;
    job.start({.frames = half_second.frames(),
               .frames_per_second = 24,
               .folder = fuail::path_text(folder)});
    finish(job, [&](int frame) {
        angles.push_back(half_second.angle(frame));
        return disc(frame);
    });
    CHECK(job.state() == State::done);
    CHECK(files_in(folder) == 12);
    REQUIRE(angles.size() == 12);
    CHECK(angles.front() == 0.0);
    CHECK(angles.back() == doctest::Approx(2.0 * std::numbers::pi * 11.0 / 12.0));
    std::ifstream in(folder / "0004.png", std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                          std::istreambuf_iterator<char>());
    CHECK(fuail::io::decode_png(bytes) == disc(3));
}

TEST_CASE("FR-VIS-05: a turntable that is stopped or cannot be drawn or written says so") {
    const std::filesystem::path folder = work_folder("stopped");
    PicturesJob job;
    job.start({.frames = half_second.frames(),
               .frames_per_second = 24,
               .folder = fuail::path_text(folder)});
    job.advance(disc);
    job.advance(disc);
    job.stop();
    CHECK(job.state() == State::stopped);
    CHECK(files_in(folder) == 2);

    // Pictures already there are never overwritten.
    job.start({.frames = half_second.frames(),
               .frames_per_second = 24,
               .folder = fuail::path_text(folder)});
    CHECK(job.state() == State::failed);
    CHECK(job.error().key == "app.present.error.folder_used");
    CHECK(files_in(folder) == 2);

    job.start({.frames = half_second.frames(),
               .frames_per_second = 24,
               .folder = fuail::path_text(folder / "again")});
    finish(job, [](int) { return std::nullopt; });
    CHECK(job.state() == State::failed);
    CHECK(job.error().key == "app.present.error.draw");

    // A folder that cannot be made: its name is a file's.
    job.start({.frames = half_second.frames(),
               .frames_per_second = 24,
               .folder = fuail::path_text(folder / "0001.png")});
    finish(job, disc);
    CHECK(job.state() == State::failed);
    CHECK(job.error().key == "app.file.error.write");
}

TEST_CASE("FR-VIS-05, D18: without FFmpeg a video says so, keeps an older one and leaves nothing "
          "behind") {
    const std::filesystem::path folder = work_folder("missing");
    const std::filesystem::path video = folder / "turn.mp4";
    std::ofstream(video) << "older";
    own_temporary("missing temporary");
    PicturesJob job;
    job.start({.frames = half_second.frames(),
               .frames_per_second = 24,
               .video = fuail::path_text(video),
               .ffmpeg = fuail::path_text(folder / "ffmpeg.exe")});
    finish(job, disc);
    CHECK(job.state() == State::failed);
    CHECK(job.error().key == "app.present.error.ffmpeg_start");
    CHECK(std::filesystem::file_size(video) == 5);
    CHECK(kept_temporary() == 0);
    CHECK_FALSE(find_program("fuail-no-such-program"));
    // A relative path could name a program in the current folder.
    CHECK_FALSE(run_program("ffmpeg", {}, std::atomic<bool>{false}).started);
}

TEST_CASE("FR-VIS-05, D18: an FFmpeg on PATH makes the video, and its complaint is kept") {
    const std::optional<std::string> ffmpeg = find_program("ffmpeg");
    if (!ffmpeg) {
        MESSAGE("FFmpeg is not on PATH: not tested here");
        return;
    }
    const std::filesystem::path folder = work_folder("video");
    const std::filesystem::path video = folder / "turn.mp4";
    own_temporary("path temporary");
    PicturesJob job;
    job.start({.frames = half_second.frames(),
               .frames_per_second = 24,
               .video = fuail::path_text(video),
               .ffmpeg = *ffmpeg});
    finish(job, disc);
    CHECK(job.state() == State::done);
    REQUIRE(std::filesystem::exists(video));
    CHECK(std::filesystem::file_size(video) > 500);
    CHECK(kept_temporary() == 0);

    job.start({.frames = half_second.frames(),
               .frames_per_second = 24,
               .video = fuail::path_text(folder / "turn.nosuchformat"),
               .ffmpeg = *ffmpeg});
    finish(job, disc);
    CHECK(job.state() == State::failed);
    CHECK(job.error().key == "app.present.error.ffmpeg");
    CHECK_FALSE(job.error().args.front().second.empty());
}
