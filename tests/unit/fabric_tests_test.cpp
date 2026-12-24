// The measurement wizard's arithmetic (FR-FAB-04, M4 C11; ADR 0010).
#include <fuail/core/fabric.hpp>
#include <fuail/core/fabric_tests.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <cstdio>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using namespace fuail::fabric;
using fuail::Message;

namespace {

// Every test done on a strip 50 x 200 mm, with weights that stretch each direction by about 4%.
Readings all_tests(const Parameters& p) {
    Readings r;
    r.swatch_width_mm = r.swatch_length_mm = 100.0;
    r.swatch_weight_g = 1.0;
    r.thickness_mm = 1.0;
    r.overhang_warp_mm = r.overhang_weft_mm = r.overhang_bias_mm = 1.0;
    r.strip_width_mm = 50.0;
    r.strip_length_mm = 200.0;
    const auto load = [](double stiffness) {
        return std::round(0.04 * stiffness * 0.05 / gravity_m_s2 * 1e3);
    };
    r.load_warp_g = load(p.stretch_warp_n_m);
    r.load_weft_g = load(p.stretch_weft_n_m);
    r.load_bias_g =
        load(4.0 / (1.0 / p.stretch_warp_n_m + 1.0 / p.stretch_weft_n_m + 1.0 / p.shear_n_m));
    r.hung_warp_mm = r.hung_weft_mm = r.hung_bias_mm = 1.0;
    r.slide_body_deg = r.slide_cloth_deg = 1.0;
    return expected_readings(p, r);
}

std::string error_of(const Parameters& base, const Readings& readings) {
    Message error;
    CHECK_FALSE(measure(base, readings, error).has_value());
    return error.key;
}

} // namespace

TEST_CASE("FR-FAB-04: the elastica and the 41.5 degree cantilever") {
    // Small overhangs droop as the linear beam does, by ratio³ / 8 of the overhang.
    CHECK(elastica_tip(0.2).drop == doctest::Approx(0.008 / 8.0).epsilon(1e-6));
    CHECK(elastica_tip(0.2).reach == doctest::Approx(1.0).epsilon(1e-4));
    // Peirce's own formula for the bending length at a slope t, c = l (cos(t/2) / (8 tan t))^(1/3),
    // is an approximation of the elastica good to a few per cent.
    const double t = cantilever_slope_deg * 3.14159265358979 / 180.0;
    const double peirce = 1.0 / std::cbrt(std::cos(t / 2.0) / (8.0 * std::tan(t)));
    std::printf("cantilever ratio %.4f, Peirce's formula %.4f\n", cantilever_ratio(), peirce);
    CHECK(std::abs(cantilever_ratio() / peirce - 1.0) < 0.03);
    CHECK(elastica_bending_length(1.7, 1.7 * elastica_tip(1.7).drop) ==
          doctest::Approx(1.0).epsilon(1e-6));
}

TEST_CASE("FR-FAB-04, M4 C11: readings of calico to the nearest mark on the instruments give its "
          "parameters back within 5%") {
    const Parameters calico = find_preset("calico")->fabric.parameters;
    Readings r = all_tests(calico);
    const auto to = [](std::optional<double>& value, double mark) {
        value = std::round(*value / mark) * mark;
    };
    to(r.swatch_weight_g, 0.01);
    to(r.thickness_mm, 0.01);
    for (std::optional<double>* overhang :
         {&r.overhang_warp_mm, &r.overhang_weft_mm, &r.overhang_bias_mm}) {
        to(*overhang, 0.5);
    }
    for (std::optional<double>* hung : {&r.hung_warp_mm, &r.hung_weft_mm, &r.hung_bias_mm}) {
        to(*hung, 0.5);
    }
    to(r.slide_body_deg, 0.5);
    to(r.slide_cloth_deg, 0.5);

    // From another fabric, so nothing comes out right by being left alone.
    Message error;
    Parameters base = find_preset("scuba")->fabric.parameters;
    base.strain_limit_percent = calico.strain_limit_percent;
    const std::optional<Measured> out = measure(base, r, error);
    REQUIRE_MESSAGE(out.has_value(), error.key);
    CHECK(out->keys.size() == 10);
    for (const std::string& key : out->keys) {
        double expected = 0.5 * (calico.bending_warp_un_m + calico.bending_weft_un_m);
        double got = out->parameters.bending_bias_un_m.value_or(0.0);
        for (const ParameterInfo& info : parameter_table()) {
            if (key == info.key) {
                expected = calico.*info.value;
                got = out->parameters.*info.value;
            }
        }
        std::printf("measured %-20s %9.3f, stored %9.3f: %+.2f%%\n", key.c_str(), got, expected,
                    100.0 * (got / expected - 1.0));
        CHECK_MESSAGE(std::abs(got / expected - 1.0) < 0.05, key);
    }
    // The values no test measured stay as they were.
    CHECK(out->parameters.damping == base.damping);
    CHECK(out->parameters.compression_ratio == base.compression_ratio);
}

TEST_CASE("FR-FAB-04: exact readings give every preset back, one test at a time or all at once") {
    for (const Preset& preset : presets()) {
        CAPTURE(preset.id);
        const Parameters& p = preset.fabric.parameters;
        Message error;
        const std::optional<Measured> out = measure(p, all_tests(p), error);
        REQUIRE_MESSAGE(out.has_value(), error.key);
        for (const ParameterInfo& info : parameter_table()) {
            CHECK_MESSAGE(out->parameters.*info.value ==
                              doctest::Approx(p.*info.value).epsilon(1e-9),
                          info.key);
        }
        // Only the cantilever along the grain: it uses the weight the fabric has.
        Readings one;
        one.overhang_warp_mm = all_tests(p).overhang_warp_mm;
        const std::optional<Measured> bent = measure(p, one, error);
        REQUIRE(bent.has_value());
        CHECK(bent->keys == std::vector<std::string>{"bending_warp_un_m"});
    }
}

TEST_CASE("FR-FAB-04: readings that cannot be right are refused with the reason") {
    const Parameters p = default_fabric().parameters;
    CHECK(error_of(p, {}) == "fabric.measure.error.nothing");
    Readings r = all_tests(p);
    r.swatch_width_mm.reset();
    CHECK(error_of(p, r) == "fabric.measure.error.incomplete");
    r = all_tests(p);
    r.strip_length_mm.reset();
    CHECK(error_of(p, r) == "fabric.measure.error.incomplete");
    r = all_tests(p);
    r.hung_weft_mm.reset();
    CHECK(error_of(p, r) == "fabric.measure.error.incomplete");
    r = all_tests(p);
    r.slide_body_deg = 80.0;
    CHECK(error_of(p, r) == "fabric.measure.error.reading");
    r.slide_body_deg = std::nan("");
    CHECK(error_of(p, r) == "fabric.measure.error.reading");
    r = all_tests(p);
    r.hung_warp_mm = 200.0;
    CHECK(error_of(p, r) == "fabric.measure.error.not_longer");
    r.hung_warp_mm = 230.0; // 15%, past calico's 10%
    CHECK(error_of(p, r) == "fabric.measure.error.past_limit");
    r = all_tests(p);
    r.load_bias_g = 20000.0;
    CHECK(error_of(p, r) == "fabric.measure.error.bias_firm");
    r = all_tests(p);
    r.swatch_weight_g = 5000.0;
    CHECK(error_of(p, r) == "fabric.measure.error.result");
}

TEST_CASE("FR-FAB-04, D17: every reading has a label in en and ga") {
    const fuail::i18n::Translator tr;
    for (const ReadingInfo& r : reading_table()) {
        CHECK(r.minimum < r.maximum);
        for (const auto language : {fuail::i18n::Language::en, fuail::i18n::Language::ga}) {
            CHECK(tr.table(language).contains(std::string("fabric.reading.").append(r.key)));
        }
    }
}
