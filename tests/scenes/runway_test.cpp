// The start of a runway walk on the CPU solver (D22). It takes this solver minutes for every second
// walked, so the whole runway in every style is walked on the GPU (gpu_runway_test.cpp).
#include "runway_scene.hpp"

#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

TEST_CASE("FR-MOT-05, FR-MOT-06: a dress sets off down the runway (M6 C7)") {
    scene::walk_in("neutral", fuail::sim::make_cpu_solver({.threads = 4}), 1.5);
}
