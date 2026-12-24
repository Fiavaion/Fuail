// The overlays of the 3D window: stretch and pressure (FR-VIS-03, M3 criterion C15), a value per
// cloth vertex from the fit maps (fuail/core/fit.hpp), and the fabric's own values as painted and
// interfaced (FR-PNT-06), which the 2D window shows too. Each has its legend's range, and colours
// from a colour-blind-safe ramp. The value under the pointer is read out as text too, so the
// overlay never relies on colour alone. No ImGui or Dawn here, so tests/app can check it headless.
#pragma once

#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace fuail::app::editor {

enum class OverlayKind : std::uint8_t { none, stretch, pressure, fabric };

// A colour of the viridis ramp (perceptually uniform, readable with every common colour vision
// deficiency and in greyscale) at t from 0 to 1, clamped: sRGB, each channel 0 to 1.
[[nodiscard]] std::array<float, 3> ramp(float t);

struct OverlayMap {
    OverlayKind kind = OverlayKind::none;
    // Per vertex: stretch in %, pressure in kPa, or the channel in its own unit (channel_unit).
    std::vector<float> values{};
    float low = 0.0F; // the legend's ends
    float high = 0.0F;
    bool logarithmic = false; // the ramp runs evenly in ratios, not differences (FR-PNT-02)
    pattern::Channel channel = pattern::Channel::bending_warp; // of a fabric overlay
};

// Where a value falls on the overlay's ramp, 0 to 1.
[[nodiscard]] float ramp_position(const OverlayMap& map, float value);

// Each vertex's stretch, %: the mean of its triangles' (fit::triangle_stretch_percent) weighted
// by their rest areas.
[[nodiscard]] OverlayMap stretch_map(const sim::Model& model,
                                     std::span<const sim::Vec3f> positions);

// Each vertex's contact pressure, kPa (fit::vertex_pressure_kpa).
[[nodiscard]] OverlayMap pressure_map(const sim::Model& model,
                                      std::span<const sim::Vec3f> positions,
                                      const sim::ColliderSet& colliders,
                                      const sim::BodyDistance* body, const sim::StepSettings& step);

// The string-table key of a channel's name, and its unit as shown ("" for a plain number). Shrink
// is shown in % of the size cut, pin weight as a multiple.
[[nodiscard]] const char* channel_label_key(pattern::Channel channel);
[[nodiscard]] const char* channel_unit(pattern::Channel channel);
// A channel's value at a point of a piece, in that unit.
[[nodiscard]] double channel_value(const pattern::Project& project, const pattern::Piece& piece,
                                   pattern::Channel channel, pattern::Vec2 at);

// One channel over the whole garment (FR-PNT-06), for both windows.
struct FabricOverlay {
    OverlayMap map{}; // per vertex of the simulation mesh, for the 3D window
    // For the 2D window: the mesh's triangles each split in four, in pattern space, mm.
    std::vector<pattern::Vec2> points{};
    std::vector<float> values{};
    std::vector<std::array<std::uint32_t, 3>> triangles{};
    std::vector<std::uint32_t> piece_triangle_offset{}; // one per piece, and the end
};
// `mesh` was made from `pieces`; a piece the project no longer has keeps out of it.
[[nodiscard]] FabricOverlay fabric_overlay(const pattern::Project& project,
                                           const std::vector<pattern::Piece>& pieces,
                                           const sim::SimMesh& mesh, pattern::Channel channel);

// The legend's top for these values: the 99th percentile, rounded up to 1, 2 or 5 times a power
// of ten, and at least `floor` (so an unstretched or untouched garment reads as low, not as
// noise spread over the whole ramp).
[[nodiscard]] float legend_top(std::span<const float> values, float floor);

// The overlay's colour at each vertex: ramp(ramp_position()), as linear RGB for the renderer.
[[nodiscard]] std::vector<std::array<float, 3>> vertex_colours(const OverlayMap& map);

// The value at a point of the cloth, interpolated over its triangle.
[[nodiscard]] float value_at(const OverlayMap& map, const sim::SimMesh& mesh,
                             const sim::BaryPoint& at);

} // namespace fuail::app::editor
