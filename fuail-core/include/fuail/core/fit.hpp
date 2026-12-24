// Fit maps (FR-VIS-03; PRD §6.1 fit/): what the strain and pressure overlays show, computed from a
// drape's positions alone, so the same maps come from either solver.
#pragma once

#include <fuail/core/sim.hpp>

#include <span>
#include <vector>

namespace fuail::fit {

// Each triangle's stretch, %: 100 (sigma - 1), with sigma the largest principal stretch of the
// triangle at `positions` (world, m) against its rest shape in `params` (the cut pattern, after
// any shrink). Negative where the triangle is compressed in every direction.
[[nodiscard]] std::vector<float> triangle_stretch_percent(const sim::SimMesh& mesh,
                                                          const sim::ElementParams& params,
                                                          std::span<const sim::Vec3f> positions);

// Each vertex's contact pressure on the colliders, kPa: the part of the static support
// (sim::static_support) along the outward normal of the collider it touches, over the vertex's
// share of the cloth's rest area (a third of each triangle round it). A vertex touches a collider
// when it is within twice its contact distance of it: its thickness for planes and spheres; for
// the body mesh, its thickness or the step's minimum contact distance, whichever is larger (ADR
// 0008). The nearest collider counts. Zero where nothing is touched or the support pulls away.
// `body` holds the distances to colliders.body, built once by the caller (building it takes a
// while); null when there is no body. Read from a garment at rest; while it moves, inertia and
// damping are left out.
[[nodiscard]] std::vector<float> vertex_pressure_kpa(const sim::Model& model,
                                                     std::span<const sim::Vec3f> positions,
                                                     const sim::ColliderSet& colliders,
                                                     const sim::BodyDistance* body,
                                                     const sim::StepSettings& step);

} // namespace fuail::fit
