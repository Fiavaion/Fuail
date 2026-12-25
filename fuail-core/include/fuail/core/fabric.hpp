// Fabric parameters in physical units (D6, D7, FR-FAB-01, FR-FAB-03, FR-FAB-06; ADR 0003). A
// fabric is stored and shown in the units a student can measure; the solver converts to SI at the
// core boundary (D10). Format of a fabric file: docs/formats/fabric.md.
#pragma once

#include <fuail/core/message.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::fabric {

inline constexpr int fabric_schema = 2;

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

// How a value was found from a photo of the draped swatch (FR-AI-01, ADR 0013).
struct PhotoEvidence {
    std::string image;      // a file of the project; empty in a .fufab file
    double misfit_mm = 0.0; // how far the simulated drape's outline lies from the photo's
    double low = 0.0;       // the range that holds the true value 95% of the time, in the
    double high = 0.0;      // parameter's unit

    friend bool operator==(const PhotoEvidence&, const PhotoEvidence&) = default;
};

// The test a measured value came from.
struct Measurement {
    std::string date;                     // ISO 8601 (YYYY-MM-DD)
    std::string swatch;                   // the swatch's reference
    std::optional<PhotoEvidence> photo{}; // for a value estimated from a photo

    friend bool operator==(const Measurement&, const Measurement&) = default;
};

// A colour as a screen shows it (sRGB), each part 0 to 1.
using Rgb = std::array<double, 3>;

// How a fabric looks (FR-FAB-07, FR-VIS-02; ADR 0011). The images are files of the project: a
// .fufab file has none.
struct Appearance {
    Rgb front{0.45, 0.58, 0.74};   // the right side, or the tint of its texture
    Rgb back{0.60, 0.68, 0.78};    // the wrong side
    Rgb sheen{0.0, 0.0, 0.0};      // the glow of fibres at grazing angles; black is none
    double sheen_roughness = 0.5;  // 0 to 1
    double roughness = 0.8;        // 0 (a mirror) to 1
    double opacity = 1.0;          // 0.05 to 1
    std::string texture;           // the print: an image, empty for none
    std::string normal_map;        // likewise; the same size on the cloth as the print
    double print_width_mm = 200.0; // how wide the image is on the cloth, across the grain
    friend bool operator==(const Appearance&, const Appearance&) = default;
};

// One number of an appearance: its key in files and its range (inclusive).
struct AppearanceNumber {
    const char* key;
    double minimum;
    double maximum;
    double Appearance::* value;
};
[[nodiscard]] std::span<const AppearanceNumber> appearance_numbers();

struct Fabric {
    std::string name;
    // Where each value came from (FR-FAB-03), by parameter key: a value listed here was measured
    // on a real swatch; any other is provisional, as all of a preset's are at first.
    std::map<std::string, Measurement, std::less<>> measured;
    Parameters parameters;
    Appearance appearance{};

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

// The files of the project a fabric refers to: its print, its normal map, and the photos it was
// measured in.
[[nodiscard]] std::vector<std::string> images_of(const Fabric& fabric);

// Checks names (non-empty UTF-8), ranges and measurements. Returns the first problem as a
// "<prefix>.error.*" key with a {path} under `path`.
[[nodiscard]] std::optional<Message> validate(const Fabric& fabric, std::string_view prefix,
                                              const std::string& path);

// A .fufab file: sorted keys, shortest exact numbers, final newline; the same fabric always gives
// the same bytes.
[[nodiscard]] std::string to_fufab(const Fabric& fabric);

// Reads a .fufab file. On any problem returns nullopt and sets `error` to a "fabric.error.*"
// key; never throws. The result passes validate().
[[nodiscard]] std::optional<Fabric> from_fufab(std::string_view text, Message& error);

// A built-in fabric (FR-FAB-03), compiled in so it loads from a read-only install. `id` is a
// stable key; the display name is the string "fabric.preset.<id>".
struct Preset {
    const char* id = nullptr;
    Fabric fabric;
};

// The presets in the order of PRD §4.5.1, every one provisional.
[[nodiscard]] std::span<const Preset> presets();
// The preset with this id; nullptr if there is none.
[[nodiscard]] const Preset* find_preset(std::string_view id);

// What a piece with no fabric assigned is cut from: the calico preset (ADR 0003).
inline constexpr const char* default_preset_id = "calico";
[[nodiscard]] const Fabric& default_fabric();

// A .fufab file larger than this is refused unread; a real one is about 1 KiB.
inline constexpr std::uintmax_t max_fufab_bytes = std::uintmax_t{1} << 20U; // 1 MiB

// Reads one .fufab file. On a problem returns nullopt and sets `error`: a "fabric.library.error.*"
// key with the file's {path} when it cannot be read or is too large, else the "fabric.error.*"
// key from from_fufab(). Only reads, so it works on a read-only share (NFR-PLAT-05).
[[nodiscard]] std::optional<Fabric> read_fufab(const std::filesystem::path& file, Message& error);

// One .fufab file of a library folder: its fabric, or why it could not be used.
struct LibraryEntry {
    std::filesystem::path path;
    std::optional<Fabric> fabric;
    Message error; // set when fabric is absent
};

// The .fufab files directly inside `folder` (FR-FAB-06): not recursive, other files ignored,
// sorted by file name. A file that cannot be used is listed with its error, never fatal. When the
// folder itself cannot be listed returns nullopt and sets `error` to a "fabric.library.error.*"
// key with its {path}. Only reads (NFR-PLAT-05).
[[nodiscard]] std::optional<std::vector<LibraryEntry>>
read_library(const std::filesystem::path& folder, Message& error);

} // namespace fuail::fabric
