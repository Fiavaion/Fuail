#include "editor/overlay.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/property_maps.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string_view>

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

// Up (or down) to 1, 2 or 5 times a power of ten; `x` is above 0.
float round_number(float x, bool up) {
    const float decade = std::pow(10.0F, std::floor(std::log10(x)));
    constexpr std::array<float, 4> steps{1.0F, 2.0F, 5.0F, 10.0F};
    if (up) {
        for (const float step : steps) {
            if (step * decade >= x * (1.0F - 1e-6F)) {
                return step * decade;
            }
        }
        return 10.0F * decade;
    }
    float best = decade;
    for (const float step : steps) {
        if (step * decade <= x * (1.0F + 1e-6F)) {
            best = step * decade;
        }
    }
    return best;
}

// What channel_unit() shows for one unit of PieceSampler::value().
double shown_scale(pattern::Channel channel) {
    constexpr double percent = 100.0;
    return channel == pattern::Channel::shrink ? percent : 1.0;
}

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
    return round_number(top, true);
}

float ramp_position(const OverlayMap& map, float value) {
    if (!(map.high > map.low)) {
        return 0.0F;
    }
    if (map.logarithmic) {
        return value > 0.0F ? std::log(value / map.low) / std::log(map.high / map.low) : 0.0F;
    }
    return (value - map.low) / (map.high - map.low);
}

const char* channel_label_key(pattern::Channel channel) {
    switch (channel) {
    case pattern::Channel::stretch_warp:
        return "fabric.param.stretch_warp_n_m";
    case pattern::Channel::stretch_weft:
        return "fabric.param.stretch_weft_n_m";
    case pattern::Channel::shear:
        return "fabric.param.shear_n_m";
    case pattern::Channel::bending_warp:
        return "fabric.param.bending_warp_un_m";
    case pattern::Channel::bending_weft:
        return "fabric.param.bending_weft_un_m";
    case pattern::Channel::density:
        return "fabric.param.density_g_m2";
    case pattern::Channel::thickness:
        return "fabric.param.thickness_mm";
    case pattern::Channel::friction:
        return "fabric.param.friction_body";
    case pattern::Channel::damping:
        return "fabric.param.damping";
    case pattern::Channel::shrink:
        return "app.paint.channel_shrink";
    case pattern::Channel::pin_weight:
        break;
    }
    return "app.paint.channel_pin_weight";
}

const char* channel_unit(pattern::Channel channel) {
    if (channel == pattern::Channel::shrink) {
        return "%";
    }
    const char* key = fabric::channel_parameter(channel);
    if (key == nullptr) {
        return "\xC3\x97"; // a multiplication sign: a multiple
    }
    for (const fabric::ParameterInfo& p : fabric::parameter_table()) {
        if (std::string_view(p.key) == key) {
            return p.unit;
        }
    }
    return "";
}

double channel_value(const pattern::Project& project, const pattern::Piece& piece,
                     pattern::Channel channel, pattern::Vec2 at) {
    return shown_scale(channel) * fabric::PieceSampler(project, piece).value(channel, at);
}

FabricOverlay fabric_overlay(const pattern::Project& project,
                             const std::vector<pattern::Piece>& pieces, const sim::SimMesh& mesh,
                             pattern::Channel channel) {
    using pattern::Vec2;
    FabricOverlay out;
    out.map.kind = OverlayKind::fabric;
    out.map.channel = channel;
    out.map.values.assign(mesh.positions.size(), 0.0F);
    const double scale = shown_scale(channel);
    float least = 0.0F;
    float most = 0.0F;
    const auto count = [&](float v) {
        least = out.values.empty() ? v : std::min(least, v);
        most = out.values.empty() ? v : std::max(most, v);
        out.values.push_back(v);
    };
    for (std::size_t p = 0; p < mesh.pieces.size() && p < pieces.size(); ++p) {
        out.piece_triangle_offset.push_back(static_cast<std::uint32_t>(out.triangles.size()));
        const pattern::Piece* piece = pattern::find_piece(project, mesh.pieces[p]);
        if (piece == nullptr) {
            continue;
        }
        const fabric::PieceSampler cloth(project, *piece);
        const std::uint32_t first = mesh.piece_vertex_offset[p];
        const std::uint32_t end = mesh.piece_vertex_offset[p + 1];
        // Values change at once at the edge of an interfacing, where several triangles share a
        // vertex, so an interfaced piece takes each triangle's corners from just inside it.
        const bool sharp = !cloth.layers().empty();
        const auto add = [&](Vec2 at, Vec2 inside) {
            constexpr double nudge = 0.02;
            const Vec2 from = sharp ? at + nudge * (inside - at) : at;
            out.points.push_back(at);
            count(static_cast<float>(scale * cloth.value(channel, from)));
            return static_cast<std::uint32_t>(out.points.size() - 1);
        };
        const auto base = static_cast<std::uint32_t>(out.points.size());
        if (!sharp) {
            for (std::uint32_t v = first; v < end; ++v) {
                add(mesh.pattern_mm[v], {});
                out.map.values[v] = out.values.back();
            }
        }
        std::vector<std::uint32_t> shares(end - first, 0);
        for (std::uint32_t t = mesh.piece_triangle_offset[p]; t < mesh.piece_triangle_offset[p + 1];
             ++t) {
            const std::array<std::uint32_t, 3>& tri = mesh.triangles[t];
            const std::array<Vec2, 3> q{mesh.pattern_mm[tri[0]], mesh.pattern_mm[tri[1]],
                                        mesh.pattern_mm[tri[2]]};
            const Vec2 centre = (1.0 / 3.0) * (q[0] + q[1] + q[2]);
            std::array<std::uint32_t, 3> corner{};
            std::array<std::uint32_t, 3> middle{}; // of the edge from corner i to the next
            for (std::size_t i = 0; i < 3; ++i) {
                if (sharp) {
                    corner[i] = add(q[i], centre);
                    out.map.values[tri[i]] += out.values.back();
                    ++shares[tri[i] - first];
                } else {
                    corner[i] = base + tri[i] - first;
                }
                middle[i] = add(0.5 * (q[i] + q[(i + 1) % 3]), centre);
            }
            out.triangles.push_back({corner[0], middle[0], middle[2]});
            out.triangles.push_back({corner[1], middle[1], middle[0]});
            out.triangles.push_back({corner[2], middle[2], middle[1]});
            out.triangles.push_back(middle);
        }
        for (std::uint32_t v = first; v < end; ++v) {
            if (shares[v - first] > 0) {
                out.map.values[v] /= static_cast<float>(shares[v - first]);
            }
        }
    }
    out.piece_triangle_offset.push_back(static_cast<std::uint32_t>(out.triangles.size()));
    if (least > 0.0F) {
        // Unpainted cloth lies in the middle of a range, not at its end.
        const bool even = most <= least * 1.001F;
        out.map.logarithmic = true;
        out.map.low = round_number(even ? 0.5F * least : least, false);
        out.map.high = round_number(even ? 2.0F * most : most, true);
    } else {
        out.map.high = most > 0.0F ? round_number(most, true) : 1.0F;
    }
    return out;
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
        const std::array<float, 3> c = ramp(ramp_position(map, map.values[v]));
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
