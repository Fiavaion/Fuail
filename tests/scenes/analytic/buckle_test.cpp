// D6 ("soft in compression") with FR-SEW-09 and FR-SIM-02: cloth buckles. A 300 x 300 mm calico
// sheet, warp vertical, hangs for 20 s at the Normal setting from pins at its two top corners,
// each pin 15 mm inward of where its corner starts, as a sheet is hung by hand: the 300 mm top
// edge then spans 270 mm. Real cloth sags between the pins and folds diagonally from them into a
// V; it does not shorten in its own plane. The sheet starts flat but tilted 10 degrees from the
// vertical about its top edge, so gravity has a component across it: a sheet that starts in the
// plane gravity acts in gets no force out of it.
//
// Thresholds:
// - out-of-plane offset from the vertical plane through the pins (world z = 0) at least 20 mm to
//   each side: folds, not a lean. That is nearly 60 times calico's thickness; a sheet that does
//   not buckle stays in that plane;
// - top-edge sag at least 10 mm: the edge hangs between the pins (an inextensible edge 300 mm long
//   over a 270 mm span hangs about 58 mm as a catenary, sqrt(3/8 x 300 x 30); the folds take up
//   most of the slack);
// - fastest vertex under 1 mm/s at 20 s: settled into the folds. With the earlier compression
//   ratio of 0.1 the same sheet was still moving at 8 mm/s at 10 s. With pins at 1e4 N/m it
//   settles more slowly than at 1e5: 1.15 mm/s at 10 s, 0.64 at 15 s, 0.07 at 20 s (2026-12-10).
#include "../scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>

TEST_CASE("D6, FR-SEW-09: calico pinned at its two top corners sags and folds") {
    using namespace fuail;
    constexpr double size_mm = 300.0;
    constexpr double tilt_deg = 10.0;
    UuidSource ids(59);
    pattern::Project project;
    project.pieces.push_back(scene::rectangle(ids, "Sheet", 0.0, 0.0, size_mm, size_mm));
    project.pieces[0].grainline =
        pattern::Grainline{{0.5 * size_mm, 0.0}, {0.5 * size_mm, size_mm}};
    scene::cut_all_from(ids, project, fabric::default_fabric().parameters); // calico
    // Turned about world x by the tilt, its top edge on the world x axis.
    const double tilt = tilt_deg * std::numbers::pi / 180.0;
    scene::place(project, project.pieces[0].id,
                 {0.0, -0.5 * size_mm * std::cos(tilt), -0.5 * size_mm * std::sin(tilt)},
                 {tilt_deg, 0.0, 0.0});
    for (const double u : {0.0, size_mm}) {
        pattern::Pin pin;
        pin.id = ids.next();
        pin.at = {project.pieces[0].id, {u, size_mm}};
        const double inward = u == 0.0 ? 15.0 : -15.0;
        pin.world_mm = pattern::Point3{u - 0.5 * size_mm + inward, 0.0, 0.0};
        project.pins.push_back(pin);
    }
    const sim::QualityPreset normal = sim::quality_preset(pattern::Quality::normal);
    scene::Scene s = scene::make_scene(std::move(project), normal.particle_distance_mm, 8);
    for (int f = 0; f < 600; ++f) {
        s.solver->step(1.0F / 30.0F, normal.step);
    }
    const auto x = s.positions();
    double front = 0.0; // the furthest offset to +z, m
    double back = 0.0;  // to -z
    for (const sim::Vec3f& q : x) {
        front = std::max(front, static_cast<double>(q.z));
        back = std::max(back, -static_cast<double>(q.z));
    }
    double sag = 0.0; // the top edge's lowest point below the pins, m
    for (const std::uint32_t v :
         s.vertices(0, [&](pattern::Vec2 q) { return std::abs(q.y - size_mm) < 1e-6; })) {
        sag = std::max(sag, -static_cast<double>(x[v].y));
    }
    const double fastest = s.solver->stats().max_speed_m_s;
    std::printf("pinned calico: top edge sags %.2f mm; out of plane %.2f mm to the front, %.2f mm "
                "to the back; fastest vertex at 20 s %.3f mm/s\n",
                sag * 1e3, front * 1e3, back * 1e3, fastest * 1e3);
    CHECK(sag >= 10e-3);
    CHECK(front >= 20e-3);
    CHECK(back >= 20e-3);
    CHECK(fastest < 1e-3);
}
