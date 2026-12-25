// Helpers shared by the SVG and DXF pattern importers and the SVG exporter (FR-IMP-01, FR-IMP-02,
// FR-EXP-05, NFR-QUAL-05). Millimetres, y up.
#pragma once

#include <fuail/core/pattern.hpp>

#include <cstddef>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace fuail::io::shared {

// Geometry farther than this from the origin is rejected, mm.
inline constexpr double coordinate_limit_mm = 1e6;
// The largest seam allowance read from a cut line, mm.
inline constexpr double max_seam_allowance_mm = 100.0;

// Finite and within coordinate_limit_mm on both axes.
[[nodiscard]] bool in_range(pattern::Vec2 p);

// An upper bound on the number of points pattern::flatten_loop (closed) or pattern::flatten_path
// (open) returns for these nodes, computed without flattening. Importers check it against their
// budget before they flatten.
[[nodiscard]] std::size_t flatten_bound(std::span<const pattern::Node> nodes, double tolerance,
                                        bool closed);

// Distance from a point to a closed polygon's boundary; infinity for an empty polygon.
[[nodiscard]] double distance_to_polygon(pattern::Vec2 p, std::span<const pattern::Vec2> polygon);

// The point of a closed outline nearest to `p`: the edge (segment from node `edge`), the
// arc-length fraction along it, and the distance.
struct OutlinePoint {
    std::size_t edge = 0;
    double fraction = 0.0;
    double distance = std::numeric_limits<double>::infinity();
};
[[nodiscard]] OutlinePoint nearest_on_outline(std::span<const pattern::Node> outline,
                                              pattern::Vec2 p);

// Sets each outline edge's seam allowance (FR-PAT-06) from the cut line drawn round the stitch
// line: the distance straight out from the edge's midpoint to `cut_line` (a flattened closed loop),
// or to its nearest point if it is not that way, to 0.01 mm, clamped to [0, max_seam_allowance_mm].
void seam_allowance_from_cut_line(std::vector<pattern::Node>& outline,
                                  std::span<const pattern::Vec2> cut_line);

// The names used for internal line kinds in files ("mark", "fold", "pleat", "placement",
// "region").
[[nodiscard]] std::string_view path_kind_name(pattern::PathKind kind);
[[nodiscard]] std::optional<pattern::PathKind> path_kind_from_name(std::string_view name);

} // namespace fuail::io::shared
