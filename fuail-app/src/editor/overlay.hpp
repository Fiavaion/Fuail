// The strain and pressure overlays of the 3D window (FR-VIS-03, M3 criterion C15): a value per
// cloth vertex from the fit maps (fuail/core/fit.hpp), the legend's range, and colours from a
// colour-blind-safe ramp. The value under the pointer is read out as text too, so the overlay
// never relies on colour alone. No ImGui or Dawn here, so tests/app can check it headless.
#pragma once

#include <fuail/core/sim.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace fuail::app::editor {

enum class OverlayKind : std::uint8_t { none, stretch, pressure };

// A colour of the viridis ramp (perceptually uniform, readable with every common colour vision
// deficiency and in greyscale) at t from 0 to 1, clamped: sRGB, each channel 0 to 1.
[[nodiscard]] std::array<float, 3> ramp(float t);

struct OverlayMap {
    OverlayKind kind = OverlayKind::none;
    std::vector<float> values{}; // per vertex: stretch in %, pressure in kPa
    float high = 0.0F;           // the legend's top; it starts at 0
};

// Each vertex's stretch, %: the mean of its triangles' (fit::triangle_stretch_percent) weighted
// by their rest areas.
[[nodiscard]] OverlayMap stretch_map(const sim::Model& model,
                                     std::span<const sim::Vec3f> positions);

// Each vertex's contact pressure, kPa (fit::vertex_pressure_kpa).
[[nodiscard]] OverlayMap pressure_map(const sim::Model& model,
                                      std::span<const sim::Vec3f> positions,
                                      const sim::ColliderSet& colliders,
                                      const sim::BodyDistance* body, const sim::StepSettings& step);

// The legend's top for these values: the 99th percentile, rounded up to 1, 2 or 5 times a power
// of ten, and at least `floor` (so an unstretched or untouched garment reads as low, not as
// noise spread over the whole ramp).
[[nodiscard]] float legend_top(std::span<const float> values, float floor);

// The overlay's colour at each vertex: ramp(value / high), as linear RGB for the renderer.
[[nodiscard]] std::vector<std::array<float, 3>> vertex_colours(const OverlayMap& map);

// The value at a point of the cloth, interpolated over its triangle.
[[nodiscard]] float value_at(const OverlayMap& map, const sim::SimMesh& mesh,
                             const sim::BaryPoint& at);

} // namespace fuail::app::editor
