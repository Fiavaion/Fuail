// CPU solver speed (FR-SIM-11, NFR-QUAL-03): wall time per 1/30 s frame at the Normal setting for
// meshes of about 1k, 3k, 10k and 30k vertices, at the thread count the solver picks and on one
// thread, and how the time scales with the thread count on the smaller meshes (the solver's choice
// of thread count rests on it). Benchmarks, not checks: skipped in the suite, run with
//   fuail-scene-tests -tc="*CPU solver*" --no-skip
#include "scene_support.hpp"

#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdio>
#include <numbers>
#include <optional>
#include <vector>

namespace {

using namespace fuail;

// Two square pieces of side `side_mm` sewn edge to edge and welded, hung a little apart from one
// top corner over a tilted plane: seams closing, a pin, contact and a falling sheet.
scene::Scene curtain(double side_mm, unsigned threads) {
    UuidSource ids(41);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Left", 0.0, 0.0, side_mm, side_mm));
    project.pieces.push_back(scene::rectangle(ids, "Right", side_mm, 0.0, 2 * side_mm, side_mm));
    project.seams.push_back(scene::edge_seam(ids, project.pieces[0], 1, project.pieces[1], 3));
    project.seams.back().welded = true;
    for (const pattern::Piece& p : project.pieces) {
        const pattern::Vec2 centre = 0.5 * (p.outline[0].position + p.outline[2].position);
        scene::place(project, p.id,
                     {centre.x + (centre.x < side_mm ? -5.0 : 5.0), 400.0 + centre.y, 0.0});
    }
    project.pins.push_back({ids.next(), {project.pieces[0].id, {0.0, side_mm}}, std::nullopt});
    const sim::QualityPreset normal = sim::quality_preset(pattern::Quality::normal);
    scene::Scene s = scene::make_scene(project, normal.particle_distance_mm, threads);
    sim::ColliderSet colliders;
    const double tilt = 20.0 * std::numbers::pi / 180.0;
    sim::Plane plane;
    plane.normal = {static_cast<float>(std::sin(tilt)), static_cast<float>(std::cos(tilt)), 0.0F};
    plane.offset = 0.3;
    colliders.planes.push_back(plane);
    s.solver->setColliders(colliders);
    return s;
}

// The median wall time of a frame, ms, after three frames to start the drape.
void measure(double side_mm, unsigned threads, int frames) {
    const sim::StepSettings step = sim::quality_preset(pattern::Quality::normal).step;
    scene::Scene s = curtain(side_mm, threads);
    for (int f = 0; f < 3; ++f) {
        s.solver->step(1.0F / 30.0F, step);
    }
    std::vector<double> ms;
    for (int f = 0; f < frames; ++f) {
        s.solver->step(1.0F / 30.0F, step);
        ms.push_back(s.solver->stats().last_step_ms);
    }
    std::nth_element(ms.begin(), ms.begin() + frames / 2, ms.end());
    const sim::SolverStats st = s.solver->stats();
    std::printf("bench: %6u vertices, %2u colours, %2u threads (asked %2u): %9.2f ms per Normal "
                "frame (median of %d)\n",
                st.vertices, st.colours, st.threads, threads, ms[frames / 2], frames);
}

} // namespace

TEST_CASE("FR-SIM-11: CPU solver speed at the Normal setting" * doctest::skip()) {
    for (const double side : {200.0, 350.0, 650.0, 1150.0}) {
        for (const unsigned threads : {0U, 1U}) { // 0: the solver's own choice
            measure(side, threads, side > 1000.0 ? 6 : 12);
        }
    }
}

TEST_CASE("FR-SIM-11: CPU solver thread scaling at the Normal setting" * doctest::skip()) {
    for (const double side : {60.0, 100.0, 150.0, 200.0, 350.0}) {
        for (const unsigned threads : {1U, 2U, 4U, 8U, 16U}) {
            measure(side, threads, 12);
        }
    }
}
