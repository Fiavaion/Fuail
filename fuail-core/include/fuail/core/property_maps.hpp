// Painted property maps and interfacing (FR-PNT-01 to 05, FR-PNT-08, D9, ADR 0009): brushes,
// sampling, the map images of the project container, and the interfacing presets. Everything is in
// the pattern space of the painted piece, mm.
#pragma once

#include <fuail/core/fabric.hpp>
#include <fuail/core/pattern.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::fabric {

using pattern::Channel;
using pattern::PropertyMap;
using pattern::Vec2;

inline constexpr double default_mm_per_texel = 2.0;   // FR-PNT-03
inline constexpr std::uint16_t neutral_texel = 32768; // 1x
inline constexpr double map_margin_mm = 10.0;         // of a new map beyond its piece's outline

// The channels the "stiffness (all)" brush paints together (FR-PNT-01).
inline constexpr std::array<Channel, 5> stiffness_channels{
    Channel::stretch_warp, Channel::stretch_weft, Channel::shear, Channel::bending_warp,
    Channel::bending_weft};

[[nodiscard]] std::string_view channel_name(Channel channel);
[[nodiscard]] std::optional<Channel> channel_of(std::string_view name);

// A multiplier's exponent, log20(m): -1 at 0.05x, 0 at 1x, 1 at 20x; and back.
[[nodiscard]] double exponent_of(double multiplier);
[[nodiscard]] double multiplier_of(double exponent);
[[nodiscard]] std::uint16_t texel_of(double exponent); // the nearest, clamped to the range

// The project's map of one channel of one piece; nullptr where nothing is painted (1x).
[[nodiscard]] const PropertyMap* find_map(const pattern::Project& project, const Uuid& piece,
                                          Channel channel);

// Reads one map at pattern points: bilinear in the exponent between texel centres, the nearest
// edge value beyond them. The map must have texels and outlive the sampler.
class MapSampler {
public:
    explicit MapSampler(const PropertyMap& map);
    [[nodiscard]] double exponent(Vec2 p) const;
    [[nodiscard]] double multiplier(Vec2 p) const { return multiplier_of(exponent(p)); }

private:
    const pattern::Texels* texels_;
    Vec2 origin_;
    Vec2 u_; // the grid's axes, per texel
    Vec2 v_;
};

// The map with its grid moved with its piece: `at` gives where the rigid motion takes a point. The
// texels are untouched.
template <typename F>
[[nodiscard]] PropertyMap moved(const PropertyMap& map, F at);
// The same for the mirror image in the line through a and b.
[[nodiscard]] PropertyMap mirrored(const PropertyMap& map, Vec2 a, Vec2 b);
// The map of a grid whose origin and axes (points 1000 mm along each) went to these places.
[[nodiscard]] PropertyMap replaced(PropertyMap map, Vec2 origin, Vec2 along_u, Vec2 along_v);
// The points replaced() needs, before the motion: the origin and 1000 mm along each axis.
[[nodiscard]] std::array<Vec2, 3> frame_points(const PropertyMap& map);

template <typename F>
PropertyMap moved(const PropertyMap& map, F at) {
    const std::array<Vec2, 3> f = frame_points(map);
    return replaced(map, at(f[0]), at(f[1]), at(f[2]));
}

enum class BrushOperation : std::uint8_t { add, subtract, set, smooth };

struct Stroke {
    BrushOperation operation = BrushOperation::set;
    std::vector<std::vector<Vec2>> lines; // polylines; one point is a dab
    double radius_mm = 20.0;
    double hardness = 0.5; // 0 to 1: the share of the radius at full strength
    double strength = 1.0; // 0 to 1
    double value = 1.0;    // the multiplier; unused by `smooth`
};

// Each paints one channel of `piece` (which must be in `project`), making or extending its map.
// False, changing nothing, when the map would be over max_map_side texels long.
[[nodiscard]] bool paint_stroke(pattern::Project& project, const Uuid& piece, Channel channel,
                                const Stroke& stroke);
// Sets every value, or those inside a closed `region`.
[[nodiscard]] bool paint_fill(pattern::Project& project, const Uuid& piece, Channel channel,
                              double value, const pattern::Path* region);
// Values running from `from_value` at `from` to `to_value` at `to`, constant across that line and
// beyond its ends.
[[nodiscard]] bool paint_gradient(pattern::Project& project, const Uuid& piece, Channel channel,
                                  Vec2 from, Vec2 to, double from_value, double to_value,
                                  const pattern::Path* region);
// Paints every map of `piece` again after its cloth moved: each point takes the value of the place
// `was_at` says it came from.
[[nodiscard]] bool remap(pattern::Project& project, const Uuid& piece,
                         const std::function<Vec2(Vec2)>& was_at);
// After `piece` was unfolded about the line through a and b (FR-PAT-05), gives the side of the line
// away from `inside` the mirror image of the values on its own side, on every map of the piece.
[[nodiscard]] bool unfold_maps(pattern::Project& project, const Uuid& piece, Vec2 a, Vec2 b,
                               Vec2 inside);

// Map images (D13): 16-bit greyscale PNG, the first row the one furthest from the map's origin.
[[nodiscard]] std::string map_image_name(const PropertyMap& map);
[[nodiscard]] std::vector<std::uint8_t> encode_png16(const pattern::Texels& texels);
// Any non-interlaced 16-bit greyscale PNG up to max_map_side on each side; nullopt if it is damaged
// or anything else. Values of 0 read as 1.
[[nodiscard]] std::optional<pattern::Texels> decode_png16(std::span<const std::uint8_t> bytes);

// The built-in interfacings (FR-PNT-05), all provisional. `id` is a stable key; the display name
// is the string "interfacing.preset.<id>".
struct InterfacingPreset {
    const char* id = nullptr;
    const char* name = nullptr; // written into the project, as fabric preset names are
    pattern::InterfacingValues values;
};
[[nodiscard]] std::span<const InterfacingPreset> interfacing_presets();

// One stiffness multiplier or added amount of an interfacing: its key in files and commands, its
// range (inclusive) and its field.
struct InterfacingField {
    const char* key;
    double minimum;
    double maximum;
    double pattern::InterfacingValues::* value;
};
[[nodiscard]] std::span<const InterfacingField> interfacing_fields();

// Tells whether pattern points lie inside a closed path.
class RegionTest {
public:
    explicit RegionTest(const pattern::Path& region);
    [[nodiscard]] bool contains(Vec2 p) const;

private:
    std::vector<Vec2> polygon_;
};

// The parameters of the fabric a piece is cut from: its assigned fabric's, or the default's.
[[nodiscard]] const Parameters& base_parameters(const pattern::Project& project, const Uuid& piece);

// The cloth of one piece as painted and interfaced (ADR 0009), read at pattern points. The project
// must outlive it.
class PieceSampler {
public:
    // One interfacing of the piece; without a region it covers all of it.
    struct Layer {
        const pattern::InterfacingValues* values = nullptr;
        std::optional<RegionTest> region;
        [[nodiscard]] bool covers(Vec2 p) const { return !region || region->contains(p); }
    };

    PieceSampler(const pattern::Project& project, const pattern::Piece& piece);

    [[nodiscard]] const Parameters& base() const { return *base_; }
    // nullptr where the channel is not painted.
    [[nodiscard]] const MapSampler* map(Channel channel) const;
    [[nodiscard]] const std::vector<Layer>& layers() const { return layers_; }
    [[nodiscard]] bool plain() const { return maps_.empty() && layers_.empty(); }
    // The painted multiplier alone.
    [[nodiscard]] double painted(Channel channel, Vec2 p) const;
    // The channel's value at a point, the interfacing included, in the unit of its fabric
    // parameter (friction: against the body); for shrink and pin weight, the multiplier.
    [[nodiscard]] double value(Channel channel, Vec2 p) const;

private:
    const Parameters* base_;
    std::map<Channel, MapSampler> maps_;
    std::vector<Layer> layers_;
};

// The key of a channel's parameter in parameter_table(); nullptr for shrink and pin weight, which
// are ratios.
[[nodiscard]] const char* channel_parameter(Channel channel);

} // namespace fuail::fabric
