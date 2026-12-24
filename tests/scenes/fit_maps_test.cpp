// The strain and pressure overlays' values (FR-VIS-03, M3 criterion C15), on the CPU solver: the
// stretch map of a hanging strip reads its analytic strain within 5%, and the pressure map under a
// sheet resting on a plane reads its weight per area within 10%.
#include "scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

using namespace fuail;

double extension(const scene::Hang& hang) {
    return scene::extension(hang);
}

} // namespace

// The strip's mean strain is its extension over its length; the map's mean, weighted by the
// triangles' rest areas, must read it. (The strain itself grows towards the clamp with the strip's
// own weight; the mean is what the analytic extension fixes.)
TEST_CASE("FR-VIS-03: the stretch map of a hanging strip reads its analytic strain within 5%") {
    const fabric::Preset* calico = fabric::find_preset("calico");
    REQUIRE(calico != nullptr);
    std::vector<scene::Hang> hangs;
    hangs.push_back(scene::make_hang(calico->fabric.parameters, false, 5.0, 0.02));
    const sim::StepSettings step = sim::quality_preset(pattern::Quality::fine).step;
    const std::vector<double> settled = scene::run_all_to_rest(hangs, step, 30.0, 1e-4, extension);
    REQUIRE(settled[0] > 0.0);
    const scene::Scene& s = hangs[0].scene;
    const std::vector<float> map =
        fit::triangle_stretch_percent(s.sim.mesh, s.sim.params, s.positions());
    double weighted = 0.0;
    double area = 0.0;
    for (auto t = s.sim.mesh.piece_triangle_offset[1]; t < s.sim.mesh.piece_triangle_offset[2];
         ++t) {
        weighted += map[t] * s.sim.params.triangles[t].area;
        area += s.sim.params.triangles[t].area;
    }
    const double read = weighted / area;
    const double analytic = 100.0 * hangs[0].extension_m / hangs[0].length_m;
    std::printf("stretch map: mean %.3f%%, analytic %.3f%%\n", read, analytic);
    CHECK(std::abs(read / analytic - 1.0) < 0.05);
}

// A calico strip at rest on a level plane: the map's mean pressure, weighted by the vertices' rest
// areas, against the cloth's weight per area, rho g.
TEST_CASE("FR-VIS-03: the pressure map under a sheet resting on a plane reads its weight per area "
          "within 10%") {
    scene::Slope flat = scene::slope(0.3, 0.0);
    const sim::StepSettings step = sim::quality_preset(pattern::Quality::normal).step;
    for (int frame = 0; frame < 60; ++frame) {
        flat.scene.solver->step(1.0F / 30.0F, step);
    }
    const scene::Scene& s = flat.scene;
    const std::vector<float> map =
        fit::vertex_pressure_kpa(s.sim, s.positions(), flat.colliders, nullptr, step);
    std::vector<double> share(map.size(), 0.0);
    for (std::size_t t = 0; t < s.sim.mesh.triangles.size(); ++t) {
        for (const auto v : s.sim.mesh.triangles[t]) {
            share[v] += s.sim.params.triangles[t].area / 3.0;
        }
    }
    double weighted = 0.0;
    double area = 0.0;
    for (std::size_t v = 0; v < map.size(); ++v) {
        weighted += map[v] * share[v];
        area += share[v];
    }
    const double read = weighted / area; // kPa
    const double weight =
        1e-3 * fabric::default_fabric().parameters.density_g_m2 * 1e-3 * 9.81; // kPa
    std::printf("pressure map: mean %.5f kPa, weight per area %.5f kPa\n", read, weight);
    CHECK(std::abs(read / weight - 1.0) < 0.10);
}
