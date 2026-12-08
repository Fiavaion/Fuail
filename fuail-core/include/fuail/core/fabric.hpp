// Fabric parameters in physical units (D6, D7, FR-FAB-01, FR-FAB-03, FR-FAB-06; ADR 0003). A
// fabric is stored and shown in the units a student can measure; the solver converts to SI at the
// core boundary (D10). Format of a fabric file: docs/formats/fabric.md.
#pragma once

#include <fuail/core/message.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace fuail::fabric {

inline constexpr int fabric_schema = 1;

// The D6 material model's base values. Field names carry their units.
struct Parameters {
    double density_g_m2 = 0.0;      // areal density, g/m²
    double thickness_mm = 0.0;      // collision offset and render thickness
    double stretch_warp_n_m = 0.0;  // stretch stiffness along the grain, N/m
    double stretch_weft_n_m = 0.0;  // stretch stiffness across the grain, N/m
    double shear_n_m = 0.0;         // shear stiffness, N/m
    double compression_ratio = 0.0; // share of the stretch stiffness kept in compression, 0 to 1
    double bending_warp_un_m = 0.0; // bending stiffness bending along the warp, µN·m
    double bending_weft_un_m = 0.0; // bending stiffness bending along the weft, µN·m
    std::optional<double> bending_bias_un_m; // explicit bias value; else interpolated, µN·m
    double bend_stiffening = 0.0;            // angle-dependent bending stiffening, 0 to 1
    double strain_limit_percent = 0.0;       // the most the cloth may stretch, %
    double damping = 0.0;                    // internal damping, dimensionless
    double friction_body = 0.0;              // Coulomb friction against the body, µ
    double friction_cloth = 0.0;             // Coulomb friction against cloth, µ
    double air_drag = 0.0;                   // dimensionless

    friend bool operator==(const Parameters&, const Parameters&) = default;
};

// Where a fabric's values came from (FR-FAB-03): every preset starts provisional and becomes
// measured, with a date and a swatch reference, once a real swatch has been tested.
enum class Provenance : std::uint8_t { provisional, measured };

struct Fabric {
    std::string name;
    Provenance provenance = Provenance::provisional;
    std::string measured_on; // ISO 8601 date (YYYY-MM-DD); measured only
    std::string swatch;      // the swatch's reference; measured only
    Parameters parameters;

    friend bool operator==(const Fabric&, const Fabric&) = default;
};

// One required parameter: its key in files, its unit as shown, its valid range (inclusive) and
// the field that holds it.
struct ParameterInfo {
    const char* key;
    const char* unit; // "" when dimensionless
    double minimum;
    double maximum;
    double Parameters::* value;
};

// Every required parameter, in the order the fabric editor shows them. Labels and tooltips are
// "fabric.param.<key>" and "fabric.param.<key>.tip" in the string tables.
[[nodiscard]] std::span<const ParameterInfo> parameter_table();

// The optional explicit bias bending stiffness shares the bending range.
inline constexpr const char* bias_key = "bending_bias_un_m";
inline constexpr double min_bending_un_m = 0.01;
inline constexpr double max_bending_un_m = 1e5;

// Checks names (non-empty UTF-8), ranges and provenance. Returns the first problem as a
// "<prefix>.error.*" key with a {path} under `path`.
[[nodiscard]] std::optional<Message> validate(const Fabric& fabric, std::string_view prefix,
                                              const std::string& path);

// A .fufab file: sorted keys, shortest exact numbers, final newline; the same fabric always gives
// the same bytes.
[[nodiscard]] std::string to_fufab(const Fabric& fabric);

// Reads a .fufab file. On any problem returns nullopt and sets `error` to a "fabric.error.*"
// key; never throws. The result passes validate().
[[nodiscard]] std::optional<Fabric> from_fufab(std::string_view text, Message& error);

} // namespace fuail::fabric
