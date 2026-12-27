// FR-SEW-05 (M2 criterion C6): a cantilever cut in two and sewn welded droops like the uncut one,
// within 5% of its bending length; sewn without welding, the seam hinges freely. Every sewn pair
// closes to within 1 mm after settling.
#include "../scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <vector>

TEST_CASE("FR-SEW-05: a welded seam bends like uncut cloth, an unwelded one hinges freely") {
    const fuail::fabric::Parameters& calico = fuail::fabric::default_fabric().parameters;
    // Not a virtual swatch test: Normal steps, on 5 and 10 mm meshes.
    const fuail::sim::StepSettings normal =
        fuail::sim::quality_preset(fuail::pattern::Quality::normal).step;
    constexpr std::array<double, 2> spacing{5.0, 10.0};
    constexpr std::array<scene::Split, 3> splits{scene::Split::none, scene::Split::welded,
                                                 scene::Split::unwelded};
    // The six runs are independent and run side by side.
    std::vector<scene::Cantilever> runs;
    for (const double h : spacing) {
        for (const scene::Split split : splits) {
            runs.push_back(scene::make_cantilever(calico, false, h, split));
        }
    }
    const std::vector<double> settled = scene::run_all_to_rest(
        runs, normal, 60.0, 1e-4, [](const scene::Cantilever& c) { return scene::tip_drop(c); });
    for (std::size_t r = 0; r < spacing.size(); ++r) {
        const double h = spacing[r];
        double uncut = 0.0;
        double welded = 0.0;
        for (std::size_t k = 0; k < splits.size(); ++k) {
            const scene::Split split = splits[k];
            const scene::Cantilever& c = runs[r * splits.size() + k];
            CHECK(settled[r * splits.size() + k] > 0.0);
            const double gap = scene::max_pair_gap(c.scene);
            CHECK(gap < 1e-3);
            if (split == scene::Split::unwelded) {
                // The outer half hangs from the seam: its chord from the seam to the tip is
                // close to vertical.
                const double half = 0.5 * c.overhang_m * 1e3;
                const auto seam = c.scene.vertices(
                    2, [&](fuail::pattern::Vec2 q) { return std::abs(q.x - half) < 1e-6; });
                const auto x = c.scene.positions();
                double sx = 0.0;
                double sy = 0.0;
                for (const std::uint32_t v : seam) {
                    sx += x[v].x;
                    sy += x[v].y;
                }
                double tx = 0.0;
                double ty = 0.0;
                for (const std::uint32_t v : c.tip) {
                    tx += x[v].x;
                    ty += x[v].y;
                }
                const double n = static_cast<double>(seam.size());
                const double m = static_cast<double>(c.tip.size());
                const double angle =
                    std::atan2(sy / n - ty / m, tx / m - sx / n) * 180.0 / std::numbers::pi;
                std::printf("weld %4.0f mm unwelded: outer half %5.1f degrees below horizontal, "
                            "gap %.4f mm\n",
                            h, angle, gap * 1e3);
                CHECK(angle > 80.0);
            } else {
                const double fitted =
                    scene::elastica_bending_length(c.overhang_m, scene::tip_drop(c));
                (split == scene::Split::none ? uncut : welded) = fitted;
                std::printf("weld %4.0f mm %-8s: bending length %6.2f mm, gap %.4f mm\n", h,
                            split == scene::Split::none ? "uncut" : "welded", fitted * 1e3,
                            gap * 1e3);
            }
        }
        CHECK(std::abs(welded / uncut - 1.0) < 0.05);
    }
}

// sim.hpp: a welded pair that has closed stays stiff. The app updates the constraints on every
// grab, pin and freeze (fuail-app/src/editor/drape.cpp), so an update that leaves the seams as they
// were must not reopen them, even where a drag has pulled a pair further apart than
// closed_distance_m. Two identical settled welded cantilevers have their tip half dragged 0.5 mm
// away from the seam; one also gets its unchanged constraints again. Both then drape bit for bit
// alike.
TEST_CASE("FR-SEW-05, FR-SIM-06: a closed welded seam stays closed when the constraints are "
          "updated") {
    const fuail::fabric::Parameters& calico = fuail::fabric::default_fabric().parameters;
    const fuail::sim::StepSettings normal =
        fuail::sim::quality_preset(fuail::pattern::Quality::normal).step;
    std::vector<scene::Cantilever> runs;
    for (int k = 0; k < 2; ++k) {
        runs.push_back(scene::make_cantilever(calico, false, 10.0, scene::Split::welded));
    }
    scene::run_all_to_rest(runs, normal, 60.0, 1e-4,
                           [](const scene::Cantilever& c) { return scene::tip_drop(c); });
    std::vector<std::vector<fuail::sim::Vec3f>> after;
    for (std::size_t k = 0; k < runs.size(); ++k) {
        scene::Scene& s = runs[k].scene;
        std::vector<fuail::sim::Vec3f> x = s.positions();
        for (const std::uint32_t v : s.vertices(2, [](fuail::pattern::Vec2) { return true; })) {
            x[v].x += 5e-4F;
        }
        s.solver->writePositions(x);
        if (k == 1) {
            s.solver->updateConstraints(s.sim.constraints);
        }
        for (int f = 0; f < 30; ++f) {
            s.solver->step(1.0F / 30.0F, normal);
        }
        after.push_back(s.positions());
    }
    CHECK(after[0] == after[1]);
}

// sim.hpp: a welded pair written more than parted_distance_m apart is open again. The app writes
// positions when a piece is moved and after a remesh; a seam that stayed closed would snap shut
// with the stiffness of a closed one.
TEST_CASE("FR-SEW-05, FR-SIM-07: a welded seam whose piece is moved away is sewn shut again") {
    const fuail::fabric::Parameters& calico = fuail::fabric::default_fabric().parameters;
    scene::Cantilever c = scene::make_cantilever(calico, false, 10.0, scene::Split::welded);
    const scene::PartedSeam r = scene::part_seam(c.scene, *c.scene.solver);
    std::printf("parted seam, CPU: fastest vertex %.2f m/s, %.4f mm open after 2 s\n",
                r.fastest_mps, r.gap_m * 1e3);
    CHECK(r.fastest_mps < 1.0); // snapping shut in one frame is 1.5 m/s
    CHECK(r.gap_m < 1e-3);
}
