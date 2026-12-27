#include "editor/overlay.hpp"

#include <fuail/core/fit.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace fuail::app::editor {

namespace {

// Viridis (matplotlib, CC0) at t = 0, 0.1, ..., 1, sRGB.
constexpr std::array<std::array<float, 3>, 11> viridis{{
    {0.267F, 0.005F, 0.329F},
    {0.282F, 0.141F, 0.458F},
    {0.254F, 0.265F, 0.530F},
    {0.207F, 0.372F, 0.553F},
    {0.164F, 0.471F, 0.558F},
    {0.128F, 0.567F, 0.551F},
    {0.135F, 0.659F, 0.518F},
    {0.267F, 0.749F, 0.441F},
    {0.478F, 0.821F, 0.318F},
    {0.741F, 0.873F, 0.150F},
    {0.993F, 0.906F, 0.144F},
}};

float to_linear(float c) {
    return c <= 0.04045F ? c / 12.92F : std::pow((c + 0.055F) / 1.055F, 2.4F);
}

} // namespace

std::array<float, 3> ramp(float t) {
    const float x = std::clamp(std::isfinite(t) ? t : 0.0F, 0.0F, 1.0F) * 10.0F;
    const auto i = std::min<std::size_t>(static_cast<std::size_t>(x), viridis.size() - 2);
    const float f = x - static_cast<float>(i);
    std::array<float, 3> out{};
    for (std::size_t c = 0; c < 3; ++c) {
        out[c] = viridis[i][c] + f * (viridis[i + 1][c] - viridis[i][c]);
    }
    return out;
}

float legend_top(std::span<const float> values, float floor) {
    std::vector<float> sorted(values.begin(), values.end());
    float top = floor;
    if (!sorted.empty()) {
        const std::size_t k = (sorted.size() - 1) * 99 / 100;
        std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(k),
                         sorted.end());
        top = std::max(top, sorted[k]);
    }
    // Up to 1, 2 or 5 times a power of ten.
    const float decade = std::pow(10.0F, std::floor(std::log10(top)));
    for (const float step : {1.0F, 2.0F, 5.0F, 10.0F}) {
        if (step * decade >= top * (1.0F - 1e-6F)) {
            return step * decade;
        }
    }
    return 10.0F * decade;
}

OverlayMap stretch_map(const sim::Model& model, std::span<const sim::Vec3f> positions) {
    const std::vector<float> per_triangle =
        fit::triangle_stretch_percent(model.mesh, model.params, positions);
    std::vector<double> sum(positions.size(), 0.0);
    std::vector<double> weight(positions.size(), 0.0);
    for (std::size_t t = 0; t < model.mesh.triangles.size(); ++t) {
        const double area = model.params.triangles[t].area;
        for (const std::uint32_t v : model.mesh.triangles[t]) {
            sum[v] += area * per_triangle[t];
            weight[v] += area;
        }
    }
    OverlayMap map{.kind = OverlayKind::stretch};
    map.values.resize(positions.size(), 0.0F);
    for (std::size_t v = 0; v < positions.size(); ++v) {
        if (weight[v] > 0.0) {
            map.values[v] = static_cast<float>(sum[v] / weight[v]);
        }
    }
    map.high = legend_top(map.values, 1.0F); // 1%: below it, cloth reads as unstretched
    return map;
}

OverlayMap pressure_map(const sim::Model& model, std::span<const sim::Vec3f> positions,
                        const sim::ColliderSet& colliders, const sim::BodyDistance* body,
                        const sim::StepSettings& step) {
    OverlayMap map{.kind = OverlayKind::pressure};
    map.values = fit::vertex_pressure_kpa(model, positions, colliders, body, step);
    map.high = legend_top(map.values, 0.01F); // 10 Pa: about seven times a light jersey's weight
    return map;
}

std::vector<std::array<float, 3>> vertex_colours(const OverlayMap& map) {
    std::vector<std::array<float, 3>> out(map.values.size());
    for (std::size_t v = 0; v < map.values.size(); ++v) {
        const std::array<float, 3> c = ramp(map.high > 0.0F ? map.values[v] / map.high : 0.0F);
        out[v] = {to_linear(c[0]), to_linear(c[1]), to_linear(c[2])};
    }
    return out;
}

float value_at(const OverlayMap& map, const sim::SimMesh& mesh, const sim::BaryPoint& at) {
    if (at.triangle >= mesh.triangles.size()) {
        return 0.0F;
    }
    float value = 0.0F;
    for (std::size_t j = 0; j < 3; ++j) {
        const std::uint32_t v = mesh.triangles[at.triangle][j];
        value += at.weights[j] * (v < map.values.size() ? map.values[v] : 0.0F);
    }
    return value;
}

} // namespace fuail::app::editor
