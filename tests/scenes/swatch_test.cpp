// The virtual swatch tests (FR-FAB-05, M4 C12; ADR 0010), as the app runs them.
#include <fuail/core/fabric.hpp>
#include <fuail/core/fabric_tests.hpp>
#include <fuail/core/swatch.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <thread>
#include <vector>

using namespace fuail;
using fabric::Direction;

namespace {

// Runs each test to its end, side by side.
void run(std::vector<sim::SwatchTest>& tests) {
    std::vector<std::thread> threads;
    for (sim::SwatchTest& test : tests) {
        threads.emplace_back([&test] {
            while (test.state() == sim::SwatchState::running) {
                test.step();
            }
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
}

constexpr const char* names[] = {"warp", "weft", "bias"};

} // namespace

TEST_CASE("FR-FAB-05, M4 C12: a measured fabric's virtual cantilever and hang tests read what the "
          "student read (NFR-QUAL-01, NFR-QUAL-02)") {
    // The readings of a calico swatch, to the nearest mark on the instruments.
    fabric::Readings r;
    r.swatch_width_mm = r.swatch_length_mm = 100.0;
    r.swatch_weight_g = 1.52;
    r.overhang_warp_mm = 42.5;
    r.overhang_weft_mm = 39.0;
    r.strip_width_mm = 50.0;
    r.strip_length_mm = 200.0;
    r.load_warp_g = 1000.0;
    r.hung_warp_mm = 208.0;
    r.load_weft_g = 1000.0;
    r.hung_weft_mm = 210.0;
    r.load_bias_g = 50.0;
    r.hung_bias_mm = 208.5;
    Message error;
    const std::optional<fabric::Measured> measured =
        fabric::measure(fabric::default_fabric().parameters, r, error);
    REQUIRE_MESSAGE(measured.has_value(), error.key);

    std::vector<sim::SwatchTest> tests;
    std::vector<double> read;
    for (const Direction d : {Direction::warp, Direction::weft}) {
        tests.emplace_back(measured->parameters,
                           sim::SwatchSetup{.kind = sim::SwatchKind::cantilever, .direction = d});
    }
    read = {*r.overhang_warp_mm, *r.overhang_weft_mm};
    const auto hang = [&](Direction d, double load, double hung) {
        tests.emplace_back(measured->parameters, sim::SwatchSetup{.kind = sim::SwatchKind::hang,
                                                                  .direction = d,
                                                                  .strip_width_mm = 50.0,
                                                                  .strip_length_mm = 200.0,
                                                                  .load_g = load});
        read.push_back(hung);
    };
    hang(Direction::warp, *r.load_warp_g, *r.hung_warp_mm);
    hang(Direction::weft, *r.load_weft_g, *r.hung_weft_mm);
    hang(Direction::bias, *r.load_bias_g, *r.hung_bias_mm);
    run(tests);
    for (std::size_t i = 0; i < tests.size(); ++i) {
        const bool strip = i >= 2;
        // The hang test's error is that of the stretch, not of the whole length.
        const double from = strip ? *r.strip_length_mm : 0.0;
        const double virtual_reading = tests[i].reading();
        const double off = (virtual_reading - from) / (read[i] - from) - 1.0;
        std::printf("virtual %-10s %s: %7.2f mm, read %7.2f mm (%+.1f%%), %.1f s\n",
                    strip ? "hang" : "cantilever", names[strip ? i - 2 : i], virtual_reading,
                    read[i], 100.0 * off, tests[i].simulated_s());
        CHECK(tests[i].state() == sim::SwatchState::settled);
        // The bias strip narrows between its clamp and its weight, which the formula leaves out:
        // no NFR holds it to a figure.
        CHECK(std::abs(off) < (!strip ? 0.10 : i < 4 ? 0.05 : 0.15));
    }
}

TEST_CASE("FR-FAB-05, M4 C12: the circular drape covers more the stiffer the cloth is for its "
          "weight") {
    std::vector<sim::SwatchTest> tests;
    std::vector<std::string> ids;
    for (const char* id : {"satin", "calico", "linen", "organza"}) { // softest first
        ids.emplace_back(id);
        tests.emplace_back(fabric::find_preset(id)->fabric.parameters,
                           sim::SwatchSetup{.kind = sim::SwatchKind::drape});
    }
    // Before a step the swatch lies flat, and its shadow covers the whole ring.
    CHECK(tests[0].reading() == doctest::Approx(100.0).epsilon(0.005));
    run(tests);
    std::vector<double> coefficient;
    for (std::size_t i = 0; i < tests.size(); ++i) {
        const fabric::Parameters& p = fabric::find_preset(ids[i])->fabric.parameters;
        const double c =
            fabric::bending_length(0.5e-6 * (p.bending_warp_un_m + p.bending_weft_un_m),
                                   p.density_g_m2 * 1e-3) *
            1e3;
        coefficient.push_back(tests[i].reading());
        std::printf("drape %-15s bending length %5.1f mm: coefficient %5.1f%%, %4.1f s, %s\n",
                    ids[i].c_str(), c, coefficient.back(), tests[i].simulated_s(),
                    tests[i].state() == sim::SwatchState::settled ? "settled" : "still moving");
        CHECK(tests[i].state() == sim::SwatchState::settled);
        CHECK(coefficient.back() > 10.0);
        CHECK(coefficient.back() < 95.0);
    }
    CHECK(std::is_sorted(coefficient.begin(), coefficient.end()));
}
