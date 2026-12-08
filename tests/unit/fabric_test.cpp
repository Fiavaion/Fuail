// Fabric parameters and the .fufab format (D7, FR-FAB-01, FR-FAB-06, ADR 0003).
#include <fuail/core/fabric.hpp>

#include <doctest/doctest.h>

#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <set>
#include <string>

using fuail::Message;
using namespace fuail::fabric;

namespace {

Fabric denim() {
    Fabric f;
    f.name = "Denim (12 oz twill)";
    f.parameters = {.density_g_m2 = 400,
                    .thickness_mm = 0.8,
                    .stretch_warp_n_m = 5000,
                    .stretch_weft_n_m = 4000,
                    .shear_n_m = 60,
                    .compression_ratio = 0.1,
                    .bending_warp_un_m = 120,
                    .bending_weft_un_m = 70,
                    .bending_bias_un_m = 80.5,
                    .bend_stiffening = 0.25,
                    .strain_limit_percent = 10,
                    .damping = 0.1,
                    .friction_body = 0.45,
                    .friction_cloth = 0.35,
                    .air_drag = 0.02};
    return f;
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const std::size_t at = text.find(from);
    REQUIRE(at != std::string::npos);
    return text.replace(at, from.size(), to);
}

} // namespace

TEST_CASE("D7, FR-FAB-01: every parameter has a unique key, a unit and a range") {
    std::set<std::string> keys;
    for (const ParameterInfo& p : parameter_table()) {
        CHECK(keys.insert(p.key).second);
        CHECK(p.minimum < p.maximum);
    }
    CHECK(keys.size() == 14);
    CHECK_FALSE(keys.contains(bias_key));
}

TEST_CASE("FR-FAB-06: a .fufab file round-trips to the same bytes") {
    for (Fabric f : {denim(), Fabric{}}) {
        if (f.name.empty()) { // a measured fabric with no bias value
            f = denim();
            f.parameters.bending_bias_un_m.reset();
            f.provenance = Provenance::measured;
            f.measured_on = "2026-12-08";
            f.swatch = "Swatch 4, lab stock";
        }
        REQUIRE_FALSE(validate(f, "fabric", "fabric").has_value());
        const std::string text = to_fufab(f);
        CHECK(text.find("\"schema\": 1") != std::string::npos);
        CHECK(text.back() == '\n');
        Message error;
        const std::optional<Fabric> read = from_fufab(text, error);
        REQUIRE_MESSAGE(read.has_value(), error.key);
        CHECK(*read == f);
        CHECK(to_fufab(*read) == text);
    }
}

TEST_CASE("FR-FAB-06: the .fufab reader rejects bad files with a string-table key") {
    const std::string good = to_fufab(denim());
    const auto rejects = [](const std::string& text, const std::string& key) {
        Message error;
        CHECK_FALSE(from_fufab(text, error).has_value());
        CHECK(error.key == key);
    };
    rejects("", "fabric.error.not_json");
    rejects("[]", "fabric.error.wrong_type");
    rejects("{}", "fabric.error.missing");
    rejects(replaced(good, "\"schema\": 1", "\"schema\": 2"), "fabric.error.schema");
    rejects(replaced(good, "\"schema\": 1", "\"schema\": \"1\""), "fabric.error.wrong_type");
    rejects(replaced(good, "\"damping\": 0.1", "\"damping\": 2"), "fabric.error.bad_value");
    rejects(replaced(good, "\"damping\": 0.1", "\"damping\": \"0.1\""), "fabric.error.wrong_type");
    rejects(replaced(good, "\"damping\": 0.1,", ""), "fabric.error.missing");
    rejects(replaced(good, "\"damping\": 0.1", "\"damping\": 0.1, \"colour\": 1"),
            "fabric.error.unknown_field");
    rejects(replaced(good, "\"bending_bias_un_m\": 80.5", "\"bending_bias_un_m\": 0"),
            "fabric.error.bad_value");
    rejects(replaced(good, "\"name\": \"Denim (12 oz twill)\"", "\"name\": \"\""),
            "fabric.error.bad_value");
    rejects(replaced(good, "\"status\": \"provisional\"", "\"status\": \"guessed\""),
            "fabric.error.bad_value");
    // Measured needs a date and a swatch; provisional has neither.
    rejects(replaced(good, "\"status\": \"provisional\"", "\"status\": \"measured\""),
            "fabric.error.missing");
    rejects(replaced(good, "\"status\": \"provisional\"",
                     "\"date\": \"2026-12-08\", \"status\": \"provisional\""),
            "fabric.error.unknown_field");
    rejects(replaced(good, "\"status\": \"provisional\"",
                     "\"date\": \"2026-13-08\", \"status\": \"measured\", \"swatch\": \"A\""),
            "fabric.error.bad_value");
    rejects(replaced(good, "\"status\": \"provisional\"",
                     "\"date\": \"2026-12-08\", \"status\": \"measured\", \"swatch\": \"\""),
            "fabric.error.bad_value");
}
