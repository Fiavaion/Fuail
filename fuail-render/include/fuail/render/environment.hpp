// Lighting environments (FR-VIS-04, ADR 0011): soft lights over a gradient, computed here rather
// than photographed, so there is nothing to license or bundle. No GPU in this file.
#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace fuail::render {

struct Point3f {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
};

enum class Environment : std::uint8_t { studio, daylight, overcast, runway };
inline constexpr std::array<std::string_view, 4> environment_names{"studio", "daylight", "overcast",
                                                                   "runway"};

// The one light of an environment that casts a shadow.
struct KeyLight {
    Point3f direction{}; // unit, towards the light
    Point3f colour{};    // linear
};
[[nodiscard]] KeyLight key_light(Environment environment);

// The light arriving from a direction (unit), linear, without the key light. +Y is up and +Z
// towards the viewer the environment is set up for.
[[nodiscard]] Point3f radiance(Environment environment, Point3f direction);

// The diffuse light by the way a surface faces, as nine spherical harmonics (l, m from 0, 0 to
// 2, 2): the light a white matt surface facing n sends back is their sum over the basis at n.
[[nodiscard]] std::array<Point3f, 9> diffuse_light(Environment environment);

// Reflections by roughness: level k is the environment as a surface of roughness k / (levels - 1)
// reflects it, on a map of longitude (x, from -Z round by +X) and latitude (y, from +Y down).
struct ReflectionLevel {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<Point3f> texels;
};
inline constexpr std::uint32_t reflection_levels = 6;
[[nodiscard]] std::vector<ReflectionLevel> reflections(Environment environment);

} // namespace fuail::render
