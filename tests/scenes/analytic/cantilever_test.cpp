// NFR-QUAL-01 (M2 criterion C1): the virtual cantilever's bending length is within 10% of the
// analytic value c = (B / (w g))^(1/3) for every preset, warp and weft, at the Fine
// setting, on the CPU solver (D22). A run at particle distance h (5, 10 or 20 mm) is in scope when
// h <= c / 1.2 in the tested direction (PRD r7); 5 mm always is. Runs out of scope are reported as
// informational, not held to 10%. Every run must come to rest.
#include "../scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

namespace {

// The six runs of a preset (warp and weft at 5, 10 and 20 mm) run side by side.
void check_preset(const char* id) {
    const fuail::fabric::Preset* preset = fuail::fabric::find_preset(id);
    REQUIRE(preset != nullptr);
    const fuail::sim::StepSettings fine =
        fuail::sim::quality_preset(fuail::pattern::Quality::fine).step;
    std::vector<std::string> names;
    std::vector<double> spacing; // particle distance, mm
    std::vector<scene::Cantilever> runs;
    for (const bool weft : {false, true}) {
        for (const double h : {5.0, 10.0, 20.0}) {
            names.push_back(std::string(id) + (weft ? " weft " : " warp ") +
                            std::to_string(static_cast<int>(h)) + " mm");
            spacing.push_back(h);
            runs.push_back(scene::make_cantilever(preset->fabric.parameters, weft, h));
        }
    }
    const std::vector<double> settled = scene::run_all_to_rest(
        runs, fine, 60.0, 1e-4, [](const scene::Cantilever& c) { return scene::tip_drop(c); });
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const scene::Cantilever& c = runs[i];
        const std::string& where = names[i];
        const double drop = scene::tip_drop(c);
        const double fitted = scene::elastica_bending_length(c.overhang_m, drop);
        const double error = fitted / c.bending_length_m - 1.0;
        const double ratio = c.bending_length_m * 1e3 / spacing[i];
        const bool in_scope = spacing[i] == 5.0 || ratio >= 1.2;
        std::printf("cantilever %-28s overhang %5.1f mm  drop %6.2f mm  c %5.2f / %5.2f mm  "
                    "c/h %4.2f  error %+6.2f%%  settled %5.1f s  %s\n",
                    where.c_str(), c.overhang_m * 1e3, drop * 1e3, fitted * 1e3,
                    c.bending_length_m * 1e3, ratio, 100.0 * error, settled[i],
                    in_scope ? "in scope" : "informational (h > c / 1.2)");
        CHECK_MESSAGE(settled[i] > 0.0, where << " did not come to rest");
        if (in_scope) {
            CHECK_MESSAGE(std::abs(error) < 0.10, where << ": bending length error " << error);
        }
    }
}

} // namespace

TEST_CASE("NFR-QUAL-01: virtual cantilever, calico") {
    check_preset("calico");
}

TEST_CASE("NFR-QUAL-01: virtual cantilever, poplin") {
    check_preset("poplin");
}

TEST_CASE("NFR-QUAL-01: virtual cantilever, denim") {
    check_preset("denim");
}

TEST_CASE("NFR-QUAL-01: virtual cantilever, wool suiting") {
    check_preset("wool_suiting");
}

TEST_CASE("NFR-QUAL-01: virtual cantilever, satin") {
    check_preset("satin");
}

TEST_CASE("NFR-QUAL-01: virtual cantilever, cotton jersey") {
    check_preset("cotton_jersey");
}

TEST_CASE("NFR-QUAL-01: virtual cantilever, linen") {
    check_preset("linen");
}

TEST_CASE("NFR-QUAL-01: virtual cantilever, wool coating") {
    check_preset("wool_coating");
}

TEST_CASE("NFR-QUAL-01: virtual cantilever, chiffon") {
    check_preset("chiffon");
}

TEST_CASE("NFR-QUAL-01: virtual cantilever, organza") {
    check_preset("organza");
}

TEST_CASE("NFR-QUAL-01: virtual cantilever, viscose lining") {
    check_preset("viscose_lining");
}

TEST_CASE("NFR-QUAL-01: virtual cantilever, scuba") {
    check_preset("scuba");
}
