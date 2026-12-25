// Outlines seen from a camera (ADR 0013). Private to fuail-core.
#pragma once

#include <fuail/core/assist.hpp>

#include <span>

namespace fuail::assist {

inline constexpr double degree = 3.14159265358979323846 / 180.0;

// Where the camera sees a place against the level of the support's top, in the plane of the
// pattern (y is -z of the place).
[[nodiscard]] pattern::Vec2 seen_at(const Place& eye, const Place& place);
// The place at height `y` that is seen there.
[[nodiscard]] Place place_at(const Place& eye, pattern::Vec2 seen, double y);

// Takes a line into an outline: in each direction it crosses, the farther of the two counts.
void reach(pattern::Vec2 a, pattern::Vec2 b, Outline& outline);
// Between the directions of an outline.
[[nodiscard]] double at(const Outline& outline, pattern::Vec2 direction);

} // namespace fuail::assist
