// FR-SEW-05 (M2 criterion C6): a cantilever cut in two and sewn welded droops like the uncut one,
// within 5% of its bending length; sewn without welding, the seam hinges freely. Every sewn pair
// closes to within 1 mm after settling.
#include "../scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstdio>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.

TEST_CASE("FR-SEW-05: a welded seam bends like uncut cloth, an unwelded one hinges freely") {
    const fuail::fabric::Parameters& calico = fuail::fabric::default_fabric().parameters;
    const fuail::sim::StepSettings fine =
        fuail::sim::quality_preset(fuail::sim::Quality::fine).step;
    for (const double h : {5.0, 10.0}) {
        double uncut = 0.0;
        double welded = 0.0;
        for (const scene::Split split :
             {scene::Split::none, scene::Split::welded, scene::Split::unwelded}) {
            scene::Cantilever c = scene::make_cantilever(calico, false, h, split);
            const double settled =
                scene::run_to_rest(c.scene, fine, 60.0, 1e-4, [&] { return scene::tip_drop(c); });
            CHECK(settled > 0.0);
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
