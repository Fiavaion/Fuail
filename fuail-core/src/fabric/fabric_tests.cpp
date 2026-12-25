#include <fuail/core/fabric_tests.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace fuail::fabric {

namespace {

constexpr std::array<ReadingInfo, 17> table{{
    {"swatch_width_mm", "mm", 20.0, 2000.0, &Readings::swatch_width_mm},
    {"swatch_length_mm", "mm", 20.0, 2000.0, &Readings::swatch_length_mm},
    {"swatch_weight_g", "g", 0.01, 5000.0, &Readings::swatch_weight_g},
    {"thickness_mm", "mm", 0.01, 20.0, &Readings::thickness_mm},
    {"overhang_warp_mm", "mm", 5.0, 1000.0, &Readings::overhang_warp_mm},
    {"overhang_weft_mm", "mm", 5.0, 1000.0, &Readings::overhang_weft_mm},
    {"overhang_bias_mm", "mm", 5.0, 1000.0, &Readings::overhang_bias_mm},
    {"strip_width_mm", "mm", 5.0, 500.0, &Readings::strip_width_mm},
    {"strip_length_mm", "mm", 20.0, 2000.0, &Readings::strip_length_mm},
    {"load_warp_g", "g", 0.1, 20000.0, &Readings::load_warp_g},
    {"hung_warp_mm", "mm", 20.0, 10000.0, &Readings::hung_warp_mm},
    {"load_weft_g", "g", 0.1, 20000.0, &Readings::load_weft_g},
    {"hung_weft_mm", "mm", 20.0, 10000.0, &Readings::hung_weft_mm},
    {"load_bias_g", "g", 0.1, 20000.0, &Readings::load_bias_g},
    {"hung_bias_mm", "mm", 20.0, 10000.0, &Readings::hung_bias_mm},
    {"slide_body_deg", "\xC2\xB0", 0.0, 63.0, &Readings::slide_body_deg},
    {"slide_cloth_deg", "\xC2\xB0", 0.0, 63.0, &Readings::slide_cloth_deg},
}};

constexpr double radians = std::numbers::pi / 180.0;

// Two decimals at most, without trailing zeros.
std::string shown(double value) {
    std::string out = std::to_string(std::round(value * 100.0) / 100.0);
    out.erase(out.find_last_not_of('0') + 1);
    if (out.back() == '.') {
        out.pop_back();
    }
    return out;
}

Message about(const char* key, const char* reading) {
    return Message{key, {{"reading", reading}}};
}

struct ElasticaEnd {
    double slope_rate = 0.0;
    double x = 0.0;
    double z = 0.0;
};

// theta'' = -(ratio - s) cos(theta), theta(0) = 0, theta'(0) = p, in units of c; RK4.
ElasticaEnd integrate(double ratio, double p, int steps) {
    const double h = ratio / steps;
    std::array<double, 4> y{0.0, p, 0.0, 0.0}; // theta, theta', x, z
    double s = 0.0;
    const auto rate = [ratio](double at, const std::array<double, 4>& v) {
        return std::array<double, 4>{v[1], -(ratio - at) * std::cos(v[0]), std::cos(v[0]),
                                     std::sin(v[0])};
    };
    const auto moved = [](const std::array<double, 4>& v, double by,
                          const std::array<double, 4>& k) {
        std::array<double, 4> out{};
        for (std::size_t i = 0; i < out.size(); ++i) {
            out[i] = v[i] + by * k[i];
        }
        return out;
    };
    for (int i = 0; i < steps; ++i) {
        const auto k1 = rate(s, y);
        const auto k2 = rate(s + h / 2, moved(y, h / 2, k1));
        const auto k3 = rate(s + h / 2, moved(y, h / 2, k2));
        const auto k4 = rate(s + h, moved(y, h, k3));
        for (std::size_t j = 0; j < y.size(); ++j) {
            y[j] += h / 6 * (k1[j] + 2 * k2[j] + 2 * k3[j] + k4[j]);
        }
        s += h;
    }
    return {.slope_rate = y[1], .x = y[2], .z = y[3]};
}

} // namespace

double bending_length(double rigidity_n_m, double density_kg_m2) {
    return std::cbrt(rigidity_n_m / (density_kg_m2 * gravity_m_s2));
}

ElasticaTip elastica_tip(double ratio) {
    constexpr int steps = 200;
    double lo = 0.0;
    double hi = ratio * ratio; // theta'(ratio) rises with theta'(0); linear theory gives ratio²/2
    for (int i = 0; i < 40; ++i) {
        const double mid = 0.5 * (lo + hi);
        (integrate(ratio, mid, steps).slope_rate > 0.0 ? hi : lo) = mid;
    }
    const ElasticaEnd end = integrate(ratio, 0.5 * (lo + hi), steps);
    return {.reach = end.x / ratio, .drop = end.z / ratio};
}

double elastica_bending_length(double overhang, double drop) {
    double lo = 0.05;
    double hi = 4.0;
    for (int i = 0; i < 40; ++i) {
        const double mid = std::sqrt(lo * hi);
        (elastica_tip(mid).drop * overhang < drop ? lo : hi) = mid;
    }
    return overhang / std::sqrt(lo * hi);
}

double cantilever_ratio() {
    static const double ratio = [] {
        const double slope = std::tan(cantilever_slope_deg * radians);
        double lo = 0.5;
        double hi = 4.0;
        for (int i = 0; i < 40; ++i) {
            const double mid = 0.5 * (lo + hi);
            const ElasticaTip tip = elastica_tip(mid);
            (tip.drop < slope * tip.reach ? lo : hi) = mid;
        }
        return 0.5 * (lo + hi);
    }();
    return ratio;
}

std::span<const ReadingInfo> reading_table() {
    return table;
}

namespace {

// Readings that belong together: once one of them is there, the others are needed.
using Test = std::vector<std::optional<double> Readings::*>;

const char* key_of(std::optional<double> Readings::* value) {
    return std::find_if(table.begin(), table.end(),
                        [&](const ReadingInfo& r) { return r.value == value; })
        ->key;
}

struct Strip {
    double width_m = 0.0;
    double length_m = 0.0;
};
// The average pull along a hung strip, N per m of width: the weight, and half the strip's own.
double pull(const Strip& strip, double load_g, double density_g_m2) {
    return gravity_m_s2 * 1e-3 * (load_g / strip.width_m + 0.5 * density_g_m2 * strip.length_m);
}

} // namespace

bool needs_weighing(const Fabric& fabric, const Readings& r) {
    return (r.overhang_warp_mm || r.overhang_weft_mm || r.overhang_bias_mm) && !r.swatch_weight_g &&
           !fabric.measured.contains("density_g_m2");
}

std::optional<Measured> measure(const Parameters& base, const Readings& r, Message& error) {
    const auto fail = [&](Message message) {
        error = std::move(message);
        return std::nullopt;
    };
    bool any = false;
    for (const ReadingInfo& info : table) {
        const std::optional<double>& value = r.*info.value;
        any = any || value.has_value();
        if (value && !(*value >= info.minimum && *value <= info.maximum)) { // NaN fails too
            return fail({"fabric.measure.error.reading",
                         {{"reading", info.key},
                          {"min", shown(info.minimum)},
                          {"max", shown(info.maximum)},
                          {"unit", info.unit}}});
        }
    }
    if (!any) {
        return fail({"fabric.measure.error.nothing", {}});
    }
    const bool hangs = r.load_warp_g || r.hung_warp_mm || r.load_weft_g || r.hung_weft_mm ||
                       r.load_bias_g || r.hung_bias_mm;
    // Each test's readings belong together; the strip's size serves every hang test.
    const std::array<Test, 5> tests{
        {{&Readings::swatch_width_mm, &Readings::swatch_length_mm, &Readings::swatch_weight_g},
         {&Readings::load_warp_g, &Readings::hung_warp_mm},
         {&Readings::load_weft_g, &Readings::hung_weft_mm},
         {&Readings::load_bias_g, &Readings::hung_bias_mm},
         {&Readings::strip_width_mm, &Readings::strip_length_mm}}};
    for (const Test& test : tests) {
        const bool begun =
            std::any_of(test.begin(), test.end(),
                        [&](std::optional<double> Readings::* v) { return (r.*v).has_value(); }) ||
            (hangs && &test == &tests.back());
        for (const auto value : test) {
            if (begun && !(r.*value)) {
                return fail(about("fabric.measure.error.incomplete", key_of(value)));
            }
        }
    }

    Measured out{.parameters = base};
    Parameters& p = out.parameters;
    const auto set = [&](double Parameters::* value, double to) {
        p.*value = to;
        const std::span<const ParameterInfo> parameters = parameter_table();
        out.keys.emplace_back(
            std::find_if(parameters.begin(), parameters.end(), [&](const ParameterInfo& info) {
                return info.value == value;
            })->key);
    };
    if (r.swatch_weight_g && r.swatch_width_mm && r.swatch_length_mm) {
        set(&Parameters::density_g_m2,
            *r.swatch_weight_g / (*r.swatch_width_mm * *r.swatch_length_mm * 1e-6));
    }
    if (r.thickness_mm) {
        set(&Parameters::thickness_mm, *r.thickness_mm);
    }
    // B = rho g c³, µN·m.
    const auto rigidity = [&](double overhang_mm) {
        const double c = overhang_mm * 1e-3 / cantilever_ratio();
        return p.density_g_m2 * 1e-3 * gravity_m_s2 * c * c * c * 1e6;
    };
    if (r.overhang_warp_mm) {
        set(&Parameters::bending_warp_un_m, rigidity(*r.overhang_warp_mm));
    }
    if (r.overhang_weft_mm) {
        set(&Parameters::bending_weft_un_m, rigidity(*r.overhang_weft_mm));
    }
    if (r.overhang_bias_mm) {
        p.bending_bias_un_m = rigidity(*r.overhang_bias_mm);
        out.keys.emplace_back(bias_key);
    }
    if (hangs && r.strip_width_mm && r.strip_length_mm) {
        const Strip strip{.width_m = *r.strip_width_mm * 1e-3,
                          .length_m = *r.strip_length_mm * 1e-3};
        // Stretch per N/m of pull; nullopt with `error` set when it cannot be used.
        const auto compliance =
            [&](std::optional<double> Readings::* load,
                std::optional<double> Readings::* hung) -> std::optional<double> {
            const double strain = *(r.*hung) / *r.strip_length_mm - 1.0;
            if (strain <= 0.0) {
                return fail(about("fabric.measure.error.not_longer", key_of(hung)));
            }
            if (strain * 100.0 > p.strain_limit_percent) {
                Message past = about("fabric.measure.error.past_limit", key_of(hung));
                past.args.emplace_back("limit", shown(p.strain_limit_percent));
                return fail(std::move(past));
            }
            return strain / pull(strip, *(r.*load), p.density_g_m2);
        };
        if (r.load_warp_g) {
            const auto c = compliance(&Readings::load_warp_g, &Readings::hung_warp_mm);
            if (!c) {
                return std::nullopt;
            }
            set(&Parameters::stretch_warp_n_m, 1.0 / *c);
        }
        if (r.load_weft_g) {
            const auto c = compliance(&Readings::load_weft_g, &Readings::hung_weft_mm);
            if (!c) {
                return std::nullopt;
            }
            set(&Parameters::stretch_weft_n_m, 1.0 / *c);
        }
        if (r.load_bias_g) {
            const auto c = compliance(&Readings::load_bias_g, &Readings::hung_bias_mm);
            if (!c) {
                return std::nullopt;
            }
            // A strip at 45° stretches by a quarter of what each yarn and the shear give.
            const double shear = 4.0 * *c - 1.0 / p.stretch_warp_n_m - 1.0 / p.stretch_weft_n_m;
            if (shear <= 0.0) {
                return fail({"fabric.measure.error.bias_firm", {}});
            }
            set(&Parameters::shear_n_m, 1.0 / shear);
        }
    }
    if (r.slide_body_deg) {
        set(&Parameters::friction_body, std::tan(*r.slide_body_deg * radians));
    }
    if (r.slide_cloth_deg) {
        set(&Parameters::friction_cloth, std::tan(*r.slide_cloth_deg * radians));
    }
    for (const ParameterInfo& info : parameter_table()) {
        const double v = p.*info.value;
        if (!(v >= info.minimum && v <= info.maximum)) {
            return fail({"fabric.measure.error.result", {{"parameter", info.key}}});
        }
    }
    if (p.bending_bias_un_m &&
        !(*p.bending_bias_un_m >= min_bending_un_m && *p.bending_bias_un_m <= max_bending_un_m)) {
        return fail({"fabric.measure.error.result", {{"parameter", bias_key}}});
    }
    return out;
}

Readings expected_readings(const Parameters& p, const Readings& done) {
    Readings out = done;
    if (done.swatch_weight_g && done.swatch_width_mm && done.swatch_length_mm) {
        out.swatch_weight_g =
            p.density_g_m2 * *done.swatch_width_mm * *done.swatch_length_mm * 1e-6;
    }
    if (done.thickness_mm) {
        out.thickness_mm = p.thickness_mm;
    }
    const auto overhang = [&](double rigidity_un_m) {
        return cantilever_ratio() * bending_length(rigidity_un_m * 1e-6, p.density_g_m2 * 1e-3) *
               1e3;
    };
    if (done.overhang_warp_mm) {
        out.overhang_warp_mm = overhang(p.bending_warp_un_m);
    }
    if (done.overhang_weft_mm) {
        out.overhang_weft_mm = overhang(p.bending_weft_un_m);
    }
    if (done.overhang_bias_mm) {
        out.overhang_bias_mm = overhang(
            p.bending_bias_un_m.value_or(0.5 * (p.bending_warp_un_m + p.bending_weft_un_m)));
    }
    const auto hung = [&](double load_g, double compliance) {
        const Strip strip{.width_m = *done.strip_width_mm * 1e-3,
                          .length_m = *done.strip_length_mm * 1e-3};
        return *done.strip_length_mm * (1.0 + compliance * pull(strip, load_g, p.density_g_m2));
    };
    if (done.load_warp_g) {
        out.hung_warp_mm = hung(*done.load_warp_g, 1.0 / p.stretch_warp_n_m);
    }
    if (done.load_weft_g) {
        out.hung_weft_mm = hung(*done.load_weft_g, 1.0 / p.stretch_weft_n_m);
    }
    if (done.load_bias_g) {
        out.hung_bias_mm =
            hung(*done.load_bias_g,
                 0.25 * (1.0 / p.stretch_warp_n_m + 1.0 / p.stretch_weft_n_m + 1.0 / p.shear_n_m));
    }
    if (done.slide_body_deg) {
        out.slide_body_deg = std::atan(p.friction_body) / radians;
    }
    if (done.slide_cloth_deg) {
        out.slide_cloth_deg = std::atan(p.friction_cloth) / radians;
    }
    return out;
}

} // namespace fuail::fabric
