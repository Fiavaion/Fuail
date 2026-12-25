// The runway in each of the library's walks (M6 criteria C7 and C9), on the GPU solver, which is
// the one the app walks garments with. "SKIP:" as in gpu_parity_test.cpp.
#include "gpu_support.hpp"
#include "runway_scene.hpp"

#include <fuail/sim/gpu_solver.hpp>

#include <doctest/doctest.h>

#include <string>

namespace {

void walk_in(const std::string& character) {
    if (scene::device() == nullptr || scene::software_skip()) {
        return;
    }
    scene::walk_in(character, fuail::sim::make_gpu_solver(*scene::device()));
}

} // namespace

TEST_CASE("FR-MOT-03, FR-MOT-05: a dress on the runway, neutral (M6 C7, C9)") {
    walk_in("neutral");
}

TEST_CASE("FR-MOT-03, FR-MOT-05: a dress on the runway, confident (M6 C7, C9)") {
    walk_in("confident");
}

TEST_CASE("FR-MOT-03, FR-MOT-05: a dress on the runway, pompous (M6 C7, C9)") {
    walk_in("pompous");
}

TEST_CASE("FR-MOT-03, FR-MOT-05: a dress on the runway, introverted (M6 C7, C9)") {
    walk_in("introverted");
}

TEST_CASE("FR-MOT-03, FR-MOT-05: a dress on the runway, hurried (M6 C7, C9)") {
    walk_in("hurried");
}

TEST_CASE("FR-MOT-03, FR-MOT-05: a dress on the runway, elderly (M6 C7, C9)") {
    walk_in("elderly");
}

TEST_CASE("FR-MOT-03, FR-MOT-05: a dress on the runway, stiff (M6 C7, C9)") {
    walk_in("stiff");
}

TEST_CASE("FR-MOT-03, FR-MOT-05: a dress on the runway, graceful (M6 C7, C9)") {
    walk_in("graceful");
}

TEST_CASE("FR-MOT-03, FR-MOT-05: a dress on the runway, elated (M6 C7, C9)") {
    walk_in("elated");
}

TEST_CASE("FR-MOT-03, FR-MOT-05: a dress on the runway, angry (M6 C7, C9)") {
    walk_in("angry");
}
