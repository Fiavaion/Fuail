// Presenting the garment (FR-VIS-05, FR-VIS-06; M4 criteria C15, C16), headless.
#include "editor/present.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using namespace fuail::app::editor;

TEST_CASE("FR-VIS-06: dragging turns, moves and zooms the view as Blender or as Maya does") {
    constexpr HeldKeys none{};
    constexpr HeldKeys shift{.shift = true};
    constexpr HeldKeys ctrl{.ctrl = true};
    constexpr HeldKeys alt{.alt = true};
    using enum MouseButton;

    CHECK(view_move(Navigation::blender, middle, none) == ViewMove::orbit);
    CHECK(view_move(Navigation::blender, middle, shift) == ViewMove::pan);
    CHECK(view_move(Navigation::blender, middle, ctrl) == ViewMove::zoom);

    CHECK(view_move(Navigation::maya, left, alt) == ViewMove::orbit);
    CHECK(view_move(Navigation::maya, middle, alt) == ViewMove::pan);
    CHECK(view_move(Navigation::maya, right, alt) == ViewMove::zoom);
    CHECK(view_move(Navigation::maya, middle, none) == ViewMove::none);

    for (const Navigation n : {Navigation::blender, Navigation::maya}) {
        CHECK(view_move(n, right, none) == ViewMove::orbit);
        // A plain left drag belongs to the tool in hand.
        CHECK(view_move(n, left, none) == ViewMove::none);
    }
    CHECK(view_move(Navigation::blender, left, alt) == ViewMove::none);
}

TEST_CASE("FR-VIS-06: dragging right or up zooms in, and back again zooms out as far") {
    CHECK(zoom_factor(1.0, 0.0) < 1.0);
    CHECK(zoom_factor(0.0, 1.0) < 1.0);
    CHECK(zoom_factor(2.0, 0.0) * zoom_factor(-2.0, 0.0) == doctest::Approx(1.0));
    CHECK(zoom_factor(0.0, 0.0) == 1.0);
}

TEST_CASE("FR-VIS-05: pictures go up to 4K, and a turntable goes round once") {
    CHECK(std::ranges::find(picture_sizes, std::pair{3840U, 2160U}) != picture_sizes.end());

    const Turntable t{.seconds = 4.0, .frames_per_second = 25};
    REQUIRE(t.frames() == 100);
    CHECK(t.angle(0) == 0.0);
    CHECK(t.angle(25) == doctest::Approx(0.5 * std::numbers::pi));
    // The step from the last picture back to the first is like any other, so it loops.
    CHECK(2.0 * std::numbers::pi - t.angle(99) == doctest::Approx(t.angle(1)));
    CHECK(Turntable{.seconds = 0.0}.frames() == 1);
}

TEST_CASE("FR-VIS-05: FFmpeg reads the pictures as they are named") {
    CHECK(picture_name(0) == "0001.png");
    CHECK(picture_name(99) == "0100.png");
    const std::vector<std::string> args = ffmpeg_arguments("C:/50% off", 25, "C:/out.mp4");
    const auto input = std::ranges::find(args, "-i");
    REQUIRE(input != args.end());
    CHECK(*(input + 1) == "C:/50%% off/%04d.png");
    CHECK(args.back() == "C:/out.mp4");
    const auto rate = std::ranges::find(args, "-framerate");
    REQUIRE(rate != args.end());
    CHECK(*(rate + 1) == "25");
}
