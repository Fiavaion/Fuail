// Fit maps (FR-VIS-03; PRD §6.1 fit/): what the strain and pressure overlays show, computed from a
// drape's positions alone, so the same maps come from either solver. And the fit report
// (FR-AI-02 stage 1): what those positions say about how the garment fits, in the words of
// garment making. No model is involved. Definitions and thresholds: docs/formats/fit-report.md.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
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

// A tape of the body the garment is on (avatar::Measurement), its points in the world, m.
struct BodyTape {
    std::string name; // one of pattern::measurement_names
    std::vector<sim::Vec3d> points;
    bool closed = false;
    double length_mm = 0.0;
};

// The garment against the body at one girth: how much longer round the cut cloth is there.
struct Ease {
    std::string tape;        // a measurement name
    int side = 0;            // of a limb: 1 the body's left, -1 its right; 0 for the torso
    double body_mm = 0.0;    // round the body
    double garment_mm = 0.0; // round the cloth as cut, whatever it is stretched or folded to now
    double needed_mm = 0.0;  // the least ease this fabric needs there; negative for a knit

    [[nodiscard]] double ease_mm() const { return garment_mm - body_mm; }
};

enum class FindingKind : std::uint8_t {
    tight,        // less ease at a tape than the fabric needs
    strain,       // stretched along its threads past what is comfortable to wear
    pressure,     // pressing hard on the body
    drag_lines,   // slanting folds pulled across the cloth
    extra_length, // folds lying across: more length than the body needs there
    side_seam,    // a side seam that swings to the front or back
    hem,          // a hem lower on one side
    plumb,        // the grain at the centre front or back off the vertical
    collapse,     // an edge built to stand, fallen
};

struct Finding {
    FindingKind kind = FindingKind::tight;
    double severity = 0.0; // 1 is the reporting threshold
    Message text;          // "fit.finding.*"
    // Where, as string keys: "fit.place.*", and "fit.side.*" or empty.
    std::string place;
    std::string side;
    sim::Vec3d at{}; // world, m
    // The place on the pattern nearest to `at`.
    Uuid at_piece;
    pattern::Vec2 at_mm{};
    // `tight`: the middle of the line round the body on each piece it crosses.
    std::vector<pattern::ClothPoint> round;
    // How much is wrong, mm: `tight`, what is lacking round; `extra_length`, what is spare; `hem`,
    // how much lower it hangs; `collapse`, the drop. `side_seam`, degrees, positive when it swings
    // to the front on its way down. 0 for the others.
    double amount = 0.0;
    // `plumb`: the direction on the pattern that hangs straight up here.
    pattern::Vec2 plumb{};
    std::vector<Uuid> pieces; // the pattern pieces involved; of a side seam, front first
    std::vector<std::uint32_t> triangles; // the cloth to highlight
};

struct Report {
    std::vector<Ease> ease;
    std::vector<Finding> findings; // most severe first
    // The middle of each seam that runs down a side of the body, on one of its pieces.
    std::vector<pattern::ClothPoint> side_seams;
};

// Reads the fit of a garment at rest. `tapes` are the body's (of a limb, the left one: the right
// is taken as its mirror image in x = 0); without them, as on an imported body, ease is not read
// and a place is named only by its side. The other arguments are vertex_pressure_kpa's.
[[nodiscard]] Report fit_report(const sim::Model& model, std::span<const sim::Vec3f> positions,
                                const std::vector<BodyTape>& tapes,
                                const sim::ColliderSet& colliders, const sim::BodyDistance* body,
                                const sim::StepSettings& step);

} // namespace fuail::fit
