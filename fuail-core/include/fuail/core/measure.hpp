// Body measurements, tapes, the measurement fit and arrangement points of the built-in body
// (FR-AVA-02, FR-AVA-03, FR-AVA-06; definitions: docs/formats/measurements.md).
//
// Everything here works on a rest-pose Shape of a BodyModel. Points are metres in model axes, as
// in avatar.hpp; measurement values are millimetres (D10: the unit of project files and the UI),
// so every name ending in _mm is millimetres. Nothing here throws: a model that lacks a landmark
// or joint the definitions need gives nullopt.
#pragma once

#include <fuail/core/avatar.hpp>
#include <fuail/core/message.hpp>

#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::avatar {

// A tape measure laid on or round the body (FR-AVA-03): a polyline of surface points, closed
// for a girth. Its length is the measurement it shows.
struct Tape {
    std::vector<Vec3> points; // metres
    bool closed = false;      // the last point joins the first
    double length_mm = 0.0;
};

struct Measurement {
    std::string_view name; // one of pattern::measurement_names
    double value_mm = 0.0;
    Tape tape;
};

// The tolerance the fit aims within (milestone M3, C1): 5 mm for a length, 10 mm for a girth.
// Zero for a name that is not a measurement.
[[nodiscard]] double measurement_tolerance_mm(std::string_view name);

// Every measurement of pattern::measurement_names, in that order, for a rest-pose shape.
[[nodiscard]] std::optional<std::vector<Measurement>> measure(const BodyModel& model,
                                                              const Shape& shape);

// A custom tape between two body points (FR-AVA-03): the straight line between them, and a tape
// pulled taut over the surface from one to the other (in the plane through both that holds the
// surface's mean normal there, bridging hollows as a real tape does).
struct CustomTape {
    Tape straight;
    Tape surface;
};
[[nodiscard]] std::optional<CustomTape> custom_tape(const BodyModel& model, const Shape& shape,
                                                    Vec3 a, Vec3 b);

// One target of a fit and how close the fitted body came.
struct FitMeasurement {
    std::string name;
    double target_mm = 0.0;
    double achieved_mm = 0.0;
    double tolerance_mm = 0.0;
    bool met = false; // |achieved - target| <= tolerance
};

struct FitResult {
    std::vector<float> values;                // one per parameter, parameters() order
    std::vector<FitMeasurement> measurements; // one per target, in measurement_names order
    // One "body.fit.unmet.<measurement>" message, with {target} and {achieved} in mm, for each
    // target the fit could not meet, in measurement_names order.
    std::vector<Message> unmet;
};

// Fits the body to measurements (FR-AVA-02): from the parameters' defaults, with the parameters
// in `fixed` held at their given values (clamped to range), the others are solved by
// Levenberg-Marquardt within their anchor ranges. Deterministic. Nullopt for an unknown
// measurement or parameter name, or a model the definitions do not fit.
[[nodiscard]] std::optional<FitResult> fit(const BodyModel& model,
                                           const std::map<std::string, double>& targets_mm,
                                           const std::map<std::string, double>& fixed = {});

// An arrangement point's frame (FR-AVA-06, ADR 0007): the origin is a body surface point pushed
// out along +z by `clearance` (and for the bodice points moved up or down to the middle of their
// span); z is the outward normal there; y is up (along the limb towards the body, for a limb
// point); x = y cross z. A piece wrapped round a cylinder of `wrap_radius`
// about the frame's y axis clears the body by about the clearance.
struct ArrangementFrame {
    Vec3 origin; // metres
    Vec3 x;
    Vec3 y;
    Vec3 z;
    float clearance = 0.0F;   // metres
    float wrap_radius = 0.0F; // metres
};

// The frame of one of pattern::arrangement_names on `shape`. With `pose` (one rotation per joint,
// as BodyModel::pose takes) the frame is carried by the skinning of the body part it lies on;
// empty means the rest pose. Nullopt for an unknown name or a wrong rotation count.
[[nodiscard]] std::optional<ArrangementFrame> arrangement_frame(const BodyModel& model,
                                                                const Shape& shape,
                                                                std::string_view name,
                                                                std::span<const Mat3> pose = {});

} // namespace fuail::avatar
