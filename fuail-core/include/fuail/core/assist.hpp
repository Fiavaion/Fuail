// Fabric from a photo (FR-AI-01, PRD 4.12.1; ADR 0013): the outline of a swatch draped over a round
// support, and the bending stiffness with which a simulated swatch drapes the same way. It all
// runs on this machine, with no model and no network (FR-AI-01a).
#pragma once

#include <fuail/core/digitise.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fuail::assist {

// --- what the student prepares -----------------------------------------------------------------

// The swatch is sim::drape_swatch_mm across, with a line this long drawn along the grain, its
// middle at the swatch's.
inline constexpr double grain_mark_mm = 100.0;

// The weight of cloth, g/m², of which a swatch weighs this much.
[[nodiscard]] double density_of_swatch(double weight_g);

// The template to cut the swatch by, one piece called `name`, to print with
// io::export_pattern_pdf().
[[nodiscard]] pattern::Project swatch_template(const std::string& name);

// The tin or jar the swatch lies on, which has a flat round top.
struct Support {
    double diameter_mm = 180.0;
    double height_mm = 120.0;

    friend bool operator==(const Support&, const Support&) = default;
};
// Limp cloth needs a wide support, so that little of it hangs down.
inline constexpr double least_support_mm = 170.0;
inline constexpr double most_support_mm = 245.0;
inline constexpr double wide_support_mm = 230.0; // what limp cloth is best measured on
inline constexpr double most_height_mm = 400.0;
// The height at which the cloth hangs clear of the table.
[[nodiscard]] double least_height_mm(double diameter_mm);

// --- the photo ---------------------------------------------------------------------------------

// Where an outline lies in each of 360 directions, a degree apart, anticlockwise from the warp:
// mm from the middle of the support.
using Outline = std::array<double, 360>;

// A place in the frame of sim::drape_project(), mm: the middle of the support's top is the origin,
// x runs along the grain and y up.
using Place = std::array<double, 3>;

struct DrapedSwatch {
    Support support;
    Place eye{};       // the camera
    Outline outline{}; // of the cloth, where the camera sees it against the level of the top
    double off_centre_mm = 0.0; // from the middle of the swatch to that of the support
    double error_mm = 0.0;      // how far a length across the outline may be out (TracedPaper)
    // Where the middle of the support appears in the picture, mm from its lower left corner, and
    // the way the warp runs there.
    pattern::Vec2 middle;
    pattern::Vec2 warp{1.0, 0.0};
};

// Where a point of the outline's level, mm from the middle of the support with x along the warp,
// appears in the picture, mm from its lower left corner.
[[nodiscard]] pattern::Vec2 on_picture(const DrapedSwatch& swatch, pattern::Vec2 point);

// Above these a new photo is asked for (FR-AI-01b).
inline constexpr double most_residual_mm = 1.0;
inline constexpr double most_off_centre_mm = 10.0;

// Finds the swatch in a flattened photo. `mark` is where the two ends of its grain mark appear,
// mm from the picture's lower left corner. On failure returns nullopt and sets `error`: an
// "assist.error.*" key for the support or the picture, or an "assist.retake.*" key that says what
// is wrong with the photo.
[[nodiscard]] std::optional<DrapedSwatch> find_swatch(const digitise::FlatPicture& picture,
                                                      const std::array<pattern::Vec2, 2>& mark,
                                                      const Support& support, Message& error);

// The outline a simulated drape shows to a camera at `eye`.
[[nodiscard]] Outline outline_from(const Place& eye, const sim::SimMesh& mesh,
                                   std::span<const sim::Vec3f> positions);

// --- the estimate ------------------------------------------------------------------------------

// A value, and the range that holds the true one 95% of the time (FR-AI-01c), µN·m.
struct Band {
    double value = 0.0;
    double low = 0.0;
    double high = 0.0;
};

struct BendingEstimate {
    Band warp;
    Band weft;
    double misfit_mm = 0.0; // root mean square, from the photo's outline to the best drape's
    // The best drape, to show beside the photo.
    Outline outline{};
    std::vector<sim::Vec3f> positions; // m
    std::vector<std::array<std::uint32_t, 3>> triangles;
};

// Called with the share done, 0 to 1, from the threads that do the work.
using Progress = std::function<void(double)>;

// The bending stiffness of cloth that drapes like the swatch. `cloth` has its weight and thickness,
// which a photo cannot show, and its stretch and shear, which this does not measure. The same
// arguments give the same result on any number of threads (0: as many as the machine has to
// spare). On failure returns nullopt and sets `error`: "assist.error.stopped" once `stop` is set,
// or an "assist.retake.*" key when the drape cannot tell the stiffness (FR-AI-01b).
[[nodiscard]] std::optional<BendingEstimate>
estimate_bending(const DrapedSwatch& swatch, const fabric::Parameters& cloth, Message& error,
                 const Progress& progress = {}, const std::atomic<bool>* stop = nullptr,
                 unsigned threads = 0);

} // namespace fuail::assist
