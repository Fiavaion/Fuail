// Lines and cubic Béziers through the points of a traced edge (FR-IMP-03).
#pragma once

#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <span>
#include <vector>

namespace fuail::digitise {

// The nodes of a closed outline that keeps within `tolerance` mm of the points, which go round it
// about `spacing` mm apart. It turns sharply only where the points do.
[[nodiscard]] std::vector<pattern::Node> fit_outline(std::span<const pattern::Vec2> points,
                                                     double spacing, double tolerance,
                                                     UuidSource& ids);

} // namespace fuail::digitise
