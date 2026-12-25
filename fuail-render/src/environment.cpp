#include <fuail/render/environment.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <vector>

namespace fuail::render {

namespace {

constexpr float pi = std::numbers::pi_v<float>;

Point3f operator+(Point3f a, Point3f b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Point3f operator*(float s, Point3f a) {
    return {s * a.x, s * a.y, s * a.z};
}
float dot(Point3f a, Point3f b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Point3f cross(Point3f a, Point3f b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Point3f unit(Point3f a) {
    return (1.0F / std::sqrt(dot(a, a))) * a;
}

// A round soft light: full within `cosine` of its direction, gone `soft` further out.
struct Lamp {
    Point3f direction;
    float cosine = 1.0F;
    float soft = 0.0F;
    Point3f colour;
};

struct Preset {
    Point3f above;
    Point3f level;
    Point3f below;
    std::array<Lamp, 3> lamps;
    KeyLight key;
};

// As set up; exposed() gives them their brightness.
const std::array<Preset, 4>& presets() {
    static const std::array<Preset, 4> all{{
        // A photographer's studio: a large soft box to the left, a strip to the right, one above.
        {{0.34F, 0.34F, 0.35F},
         {0.27F, 0.27F, 0.28F},
         {0.14F, 0.137F, 0.134F},
         {{{unit({-0.7F, 0.45F, 0.6F}), 0.90F, 0.10F, {2.0F, 1.96F, 1.9F}},
           {unit({0.95F, 0.1F, 0.25F}), 0.96F, 0.05F, {1.7F, 1.75F, 1.85F}},
           {unit({0.0F, 1.0F, -0.2F}), 0.90F, 0.10F, {1.4F, 1.4F, 1.4F}}}},
         {unit({-0.45F, 0.65F, 0.65F}), {1.35F, 1.32F, 1.27F}}},
        // Sun high to the right, blue sky, light coming back off the ground.
        {{0.34F, 0.52F, 0.88F},
         {0.66F, 0.76F, 0.88F},
         {0.30F, 0.27F, 0.22F},
         {{{unit({0.5F, 0.7F, 0.5F}), 0.97F, 0.03F, {4.0F, 3.7F, 3.1F}},
           {unit({-0.5F, 0.4F, -0.7F}), 0.75F, 0.25F, {0.3F, 0.35F, 0.42F}},
           {unit({0.0F, 0.1F, -1.0F}), 0.85F, 0.15F, {0.2F, 0.2F, 0.2F}}}},
         {unit({0.5F, 0.7F, 0.5F}), {2.1F, 1.98F, 1.75F}}},
        // A white sky: light from everywhere above and hardly a shadow.
        {{1.05F, 1.08F, 1.12F},
         {0.72F, 0.74F, 0.77F},
         {0.28F, 0.27F, 0.26F},
         {{{unit({0.0F, 1.0F, 0.2F}), 0.7F, 0.3F, {0.5F, 0.5F, 0.5F}},
           {unit({-1.0F, 0.3F, 0.4F}), 0.8F, 0.2F, {0.15F, 0.15F, 0.15F}},
           {unit({1.0F, 0.3F, 0.4F}), 0.8F, 0.2F, {0.15F, 0.15F, 0.15F}}}},
         {unit({-0.2F, 0.95F, 0.35F}), {0.4F, 0.4F, 0.41F}}},
        // Spotlights over a dark hall: a hard warm key from in front, a cool rim from behind.
        {{0.10F, 0.10F, 0.13F},
         {0.12F, 0.12F, 0.15F},
         {0.14F, 0.135F, 0.13F},
         {{{unit({0.6F, 0.6F, -0.6F}), 0.95F, 0.05F, {3.6F, 4.0F, 4.8F}},
           {unit({-0.7F, 0.5F, -0.5F}), 0.95F, 0.05F, {3.6F, 4.0F, 4.8F}},
           {unit({0.0F, 0.8F, 0.6F}), 0.95F, 0.05F, {4.0F, 3.8F, 3.4F}}}},
         {unit({0.1F, 0.75F, 0.65F}), {2.7F, 2.55F, 2.25F}}},
    }};
    return all;
}

Point3f light_from(const Preset& p, Point3f direction) {
    const float up = direction.y;
    const float t = std::sqrt(std::abs(up));
    Point3f light = (1.0F - t) * p.level + t * (up > 0.0F ? p.above : p.below);
    for (const Lamp& lamp : p.lamps) {
        const float s = std::clamp(
            (dot(direction, lamp.direction) - lamp.cosine) / lamp.soft + 1.0F, 0.0F, 1.0F);
        light = light + s * s * (3.0F - 2.0F * s) * lamp.colour;
    }
    return light;
}

// The real spherical harmonics up to l = 2.
std::array<float, 9> basis(Point3f n) {
    return {0.282095F,
            0.488603F * n.y,
            0.488603F * n.z,
            0.488603F * n.x,
            1.092548F * n.x * n.y,
            1.092548F * n.y * n.z,
            0.315392F * (3.0F * n.z * n.z - 1.0F),
            1.092548F * n.x * n.z,
            0.546274F * (n.x * n.x - n.y * n.y)};
}

Point3f direction_of(float u, float v) {
    const float around = 2.0F * pi * u;
    const float down = pi * v;
    return {std::sin(down) * std::sin(around), std::cos(down), -std::sin(down) * std::cos(around)};
}

// The light a white matt surface sends back as harmonics, before exposure.
std::array<Point3f, 9> harmonics(const Preset& p) {
    constexpr int across = 96;
    constexpr int down = 48;
    std::array<Point3f, 9> out{};
    for (int j = 0; j < down; ++j) {
        const float v = (static_cast<float>(j) + 0.5F) / down;
        const float share = 2.0F * pi / across * pi / down * std::sin(pi * v);
        for (int i = 0; i < across; ++i) {
            const Point3f d = direction_of((static_cast<float>(i) + 0.5F) / across, v);
            const Point3f light = share * light_from(p, d);
            const std::array<float, 9> y = basis(d);
            for (std::size_t k = 0; k < 9; ++k) {
                out[k] = out[k] + y[k] * light;
            }
        }
    }
    // Spread over the cosine lobe of a matt surface, and divided by pi.
    constexpr std::array<float, 9> lobe{1.0F,  2.0F / 3.0F, 2.0F / 3.0F, 2.0F / 3.0F, 0.25F,
                                        0.25F, 0.25F,       0.25F,       0.25F};
    for (std::size_t k = 0; k < 9; ++k) {
        out[k] = lobe[k] * out[k];
    }
    return out;
}

// What every light of an environment is multiplied by, so that white cloth facing the viewer
// comes out just under white (0.85, linear) in each of them.
float exposure(Environment environment) {
    static const std::array<float, 4> all = [] {
        std::array<float, 4> out{};
        for (std::size_t e = 0; e < out.size(); ++e) {
            const Preset& p = presets()[e];
            const std::array<Point3f, 9> h = harmonics(p);
            const std::array<float, 9> y = basis({0.0F, 0.0F, 1.0F});
            float sum = p.key.direction.z * p.key.colour.y;
            for (std::size_t k = 0; k < 9; ++k) {
                sum += y[k] * h[k].y;
            }
            out[e] = 0.85F / sum;
        }
        return out;
    }();
    return all.at(static_cast<std::size_t>(environment));
}

const Preset& preset(Environment environment) {
    return presets().at(static_cast<std::size_t>(environment));
}

} // namespace

KeyLight key_light(Environment environment) {
    const KeyLight& key = preset(environment).key;
    return {key.direction, exposure(environment) * key.colour};
}

Point3f radiance(Environment environment, Point3f direction) {
    return exposure(environment) * light_from(preset(environment), direction);
}

std::array<Point3f, 9> diffuse_light(Environment environment) {
    std::array<Point3f, 9> out = harmonics(preset(environment));
    for (Point3f& c : out) {
        c = exposure(environment) * c;
    }
    return out;
}

std::vector<ReflectionLevel> reflections(Environment environment) {
    constexpr std::uint32_t samples = 128;
    std::vector<ReflectionLevel> levels(reflection_levels);
    for (std::uint32_t k = 0; k < reflection_levels; ++k) {
        ReflectionLevel& level = levels[k];
        level.width = 128U >> k;
        level.height = 64U >> k;
        level.texels.resize(std::size_t{level.width} * level.height);
        const float roughness = static_cast<float>(k) / (reflection_levels - 1);
        const float a2 = roughness * roughness * roughness * roughness;
        for (std::uint32_t j = 0; j < level.height; ++j) {
            for (std::uint32_t i = 0; i < level.width; ++i) {
                const Point3f n =
                    direction_of((static_cast<float>(i) + 0.5F) / static_cast<float>(level.width),
                                 (static_cast<float>(j) + 0.5F) / static_cast<float>(level.height));
                Point3f& texel = level.texels[std::size_t{j} * level.width + i];
                if (k == 0) {
                    texel = radiance(environment, n);
                    continue;
                }
                const Point3f side = unit(cross(std::abs(n.y) < 0.9F ? Point3f{0.0F, 1.0F, 0.0F}
                                                                     : Point3f{1.0F, 0.0F, 0.0F},
                                                n));
                const Point3f other = cross(n, side);
                Point3f sum{};
                float weight = 0.0F;
                for (std::uint32_t s = 0; s < samples; ++s) {
                    // Evenly spread points (golden ratio round, stratified out) of the GGX lobe.
                    const float x = (static_cast<float>(s) + 0.5F) / samples;
                    const float round =
                        2.0F * pi * std::fmod(static_cast<float>(s) * 0.618034F, 1.0F);
                    const float cosine = std::sqrt((1.0F - x) / (1.0F + (a2 - 1.0F) * x));
                    const float sine = std::sqrt(std::max(0.0F, 1.0F - cosine * cosine));
                    const Point3f half =
                        sine * std::cos(round) * side + sine * std::sin(round) * other + cosine * n;
                    const Point3f l = 2.0F * dot(n, half) * half + -1.0F * n;
                    const float w = dot(n, l);
                    if (w > 0.0F) {
                        sum = sum + w * radiance(environment, l);
                        weight += w;
                    }
                }
                texel = (1.0F / weight) * sum;
            }
        }
    }
    return levels;
}

} // namespace fuail::render
