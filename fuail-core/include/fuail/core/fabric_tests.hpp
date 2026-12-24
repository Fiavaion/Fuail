// Fabric parameters from the tests a student can do at a table (FR-FAB-04, ADR 0010): weighing a
// cut swatch, the cantilever, the hang test and the tilt test. The virtual versions of the same
// tests, run in the simulation, are in swatch.hpp (FR-FAB-05).
#pragma once

#include <fuail/core/fabric.hpp>
#include <fuail/core/message.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fuail::fabric {

inline constexpr double gravity_m_s2 = 9.81;

// The way a strip is cut: along the grain, across it, or at 45° to it.
enum class Direction : std::uint8_t { warp, weft, bias };

// The bending length c = (B / (rho g))^(1/3) (Peirce 1930), m, from SI rigidity and areal density.
[[nodiscard]] double bending_length(double rigidity_n_m, double density_kg_m2);

// The exact inextensible elastica of a clamped horizontal strip bending under its own weight, for
// overhang / bending length `ratio` in (0, 4]: where its tip is, as fractions of the overhang.
struct ElasticaTip {
    double reach = 0.0; // horizontally from the clamp
    double drop = 0.0;  // below it
};
[[nodiscard]] ElasticaTip elastica_tip(double ratio);
// The bending length whose elastica gives this tip drop for this overhang (same units).
[[nodiscard]] double elastica_bending_length(double overhang, double drop);

// The slope of the cantilever test, degrees: the strip is slid out until the line from the edge to
// its tip has this slope (BS 3356, ASTM D1388).
inline constexpr double cantilever_slope_deg = 41.5;
// Overhang at that slope / bending length: 2.0003, which is why Peirce chose the angle.
[[nodiscard]] double cantilever_ratio();

// What the student reads off, in the units of the instruments. A test not done is left empty.
struct Readings {
    // A rectangle of cloth on the scales.
    std::optional<double> swatch_width_mm;
    std::optional<double> swatch_length_mm;
    std::optional<double> swatch_weight_g;
    std::optional<double> thickness_mm;
    // The cantilever: the overhang at which the tip reaches the 41.5° slope.
    std::optional<double> overhang_warp_mm;
    std::optional<double> overhang_weft_mm;
    std::optional<double> overhang_bias_mm;
    // The hang test: a strip this wide, this long between its clamp and its weight when flat on
    // the table, and how long it is with the weight on it.
    std::optional<double> strip_width_mm;
    std::optional<double> strip_length_mm;
    std::optional<double> load_warp_g;
    std::optional<double> hung_warp_mm;
    std::optional<double> load_weft_g;
    std::optional<double> hung_weft_mm;
    std::optional<double> load_bias_g;
    std::optional<double> hung_bias_mm;
    // The tilt test: the slope at which the cloth starts to slide.
    std::optional<double> slide_body_deg;
    std::optional<double> slide_cloth_deg;

    friend bool operator==(const Readings&, const Readings&) = default;
};

// One reading: its key in commands, its unit as shown, and the range (inclusive) a real test gives.
struct ReadingInfo {
    const char* key;
    const char* unit;
    double minimum;
    double maximum;
    std::optional<double> Readings::* value;
};

// Every reading, in the order the wizard asks for them. Labels are "fabric.reading.<key>" in the
// string tables.
[[nodiscard]] std::span<const ReadingInfo> reading_table();

// The parameters the readings give, and the keys of the ones they set.
struct Measured {
    Parameters parameters{};
    std::vector<std::string> keys{};
};

// Works out the parameters from the readings, keeping the values of `base` for every test not
// done. The cantilever needs the weight: measured here, or else that of `base`. The hang test on
// the bias gives the shear stiffness, from the stretch stiffness of both yarns (here, or `base`).
// On failure returns nullopt and sets `error`:
// - "fabric.measure.error.nothing": no reading at all;
// - "fabric.measure.error.incomplete" {reading}: a test begun and not finished, with the key of a
//   missing reading's label;
// - "fabric.measure.error.reading" {reading}, {min}, {max}, {unit}: outside its range;
// - "fabric.measure.error.not_longer" {reading}: the strip is not longer with its weight on;
// - "fabric.measure.error.past_limit" {reading}, {limit}: it stretched past the fabric's stretch
//   limit, where the cloth is no longer springy: a lighter weight is needed;
// - "fabric.measure.error.bias_firm": the bias strip stretched less than its yarns alone would;
// - "fabric.measure.error.result" {parameter}: a value no fabric has.
[[nodiscard]] std::optional<Measured> measure(const Parameters& base, const Readings& readings,
                                              Message& error);

// Whether these readings give a bending stiffness from a weight that nobody has measured: the
// result would be marked as measured and rest on a guess ("fabric.measure.error.weigh_first").
[[nodiscard]] bool needs_weighing(const Fabric& fabric, const Readings& readings);

// What the tests would read on a fabric with these parameters: the same tests as in `done`, on
// strips of the same size with the same weights.
[[nodiscard]] Readings expected_readings(const Parameters& parameters, const Readings& done);

} // namespace fuail::fabric
