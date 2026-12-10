// NFR-QUAL-02 (M2 criterion C2): the virtual hang-stretch extension is within 5% of the analytic
// value for the first six presets, warp and weft. FR-SIM-09 (C8): loaded to twice the strain
// limit, no triangle stretches past the limit by more than 1 percentage point.
#include "../scene_support.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <utility>
#include <vector>

namespace {

const fuail::sim::StepSettings& fine() {
    static const fuail::sim::StepSettings step =
        fuail::sim::quality_preset(fuail::pattern::Quality::fine).step;
    return step;
}

constexpr double fine_mm = 5.0;

double extension(const scene::Hang& hang) {
    return scene::extension(hang);
}

} // namespace

TEST_CASE("NFR-QUAL-02: virtual hang-stretch extension, six presets, warp and weft") {
    std::vector<std::string> names;
    std::vector<scene::Hang> hangs;
    for (const char* id : {"calico", "poplin", "denim", "wool_suiting", "satin", "cotton_jersey"}) {
        const fuail::fabric::Preset* preset = fuail::fabric::find_preset(id);
        REQUIRE(preset != nullptr);
        for (const bool weft : {false, true}) {
            names.push_back(std::string(id) + (weft ? " weft" : " warp"));
            hangs.push_back(scene::make_hang(preset->fabric.parameters, weft, fine_mm, 0.02));
        }
    }
    const std::vector<double> settled =
        scene::run_all_to_rest(hangs, fine(), 30.0, 1e-4, extension);
    for (std::size_t i = 0; i < hangs.size(); ++i) {
        const double measured = scene::extension(hangs[i]);
        const double error = measured / hangs[i].extension_m - 1.0;
        std::printf("hang %-20s load %6.3f N  extension %6.3f / %6.3f mm  error %+6.2f%%  "
                    "settled %5.1f s\n",
                    names[i].c_str(), hangs[i].load_n, measured * 1e3, hangs[i].extension_m * 1e3,
                    100.0 * error, settled[i]);
        CHECK_MESSAGE(settled[i] > 0.0, names[i] << " did not come to rest");
        CHECK_MESSAGE(std::abs(error) < 0.05, names[i] << ": extension error " << error);
    }
}

TEST_CASE("FR-SIM-09: loaded to twice the strain limit, no triangle passes it by 1 point") {
    const std::vector<std::pair<const char*, bool>> cases{{"calico", false},
                                                          {"cotton_jersey", true}};
    std::vector<double> limits;
    std::vector<scene::Hang> hangs;
    for (const auto& [id, weft] : cases) {
        const fuail::fabric::Preset* preset = fuail::fabric::find_preset(id);
        REQUIRE(preset != nullptr);
        limits.push_back(preset->fabric.parameters.strain_limit_percent / 100.0);
        hangs.push_back(
            scene::make_hang(preset->fabric.parameters, weft, fine_mm, 2.0 * limits.back()));
    }
    const std::vector<double> settled =
        scene::run_all_to_rest(hangs, fine(), 30.0, 1e-4, extension);
    for (std::size_t i = 0; i < hangs.size(); ++i) {
        const double stretch = scene::max_principal_stretch(hangs[i].scene, 1) - 1.0;
        std::printf("strain limit %-14s limit %5.1f%%  largest stretch %6.2f%%  settled %5.1f s\n",
                    cases[i].first, 100.0 * limits[i], 100.0 * stretch, settled[i]);
        CHECK(settled[i] > 0.0);
        CHECK(stretch > limits[i] - 0.01); // the load does reach the limit
        CHECK(stretch <= limits[i] + 0.01);
    }
}
