// The Body panel's logic (FR-AVA-01 to 07; ADR 0007; docs/formats/measurements.md): the string
// keys of the body's controls, measurements and arrangement points, each measurement's value on
// the body against the target the user entered, the tapes drawn on the body (FR-AVA-03), and body
// presets and size charts read from and written to files (FR-AVA-04). The edits themselves are
// the editor's body commands (editor.hpp). No ImGui or Dawn here, so tests/app can drive it.
#pragma once

#include "camera.hpp"

#include <fuail/core/body_file.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::app::editor {

// String-table keys: a body control ("app.body.param.<name>", its hyphens as underscores), a
// measurement ("app.body.measure.<name>") and an arrangement point ("app.body.point.<name>").
[[nodiscard]] std::string parameter_key(std::string_view name);
[[nodiscard]] std::string measurement_key(std::string_view name);
[[nodiscard]] std::string arrangement_key(std::string_view name);

// The five overall controls (gender, age, muscle, weight, height), as opposed to the fine
// adjustments of single measurements ("measure-*").
[[nodiscard]] bool overall_parameter(std::string_view name);

// A built-in body parameter's value: the body's own, or the parameter's default. Nullopt for a
// name the body does not have.
[[nodiscard]] std::optional<double> body_parameter_value(const pattern::Body& body,
                                                         std::string_view name);

// A tape on the body as drawn in the 3D view: points (world, m, on the posed body) and the body's
// outward normal at each, so a view can tell the side facing it from the far side.
struct BodyTape {
    std::vector<Vec3d> points{};
    std::vector<Vec3d> normals{};
    bool closed = false; // a girth: the last point joins the first
};

// One measurement of the body against the target the user entered for it, if any.
struct MeasurementRow {
    std::string_view name; // one of pattern::measurement_names
    double achieved_mm = 0.0;
    double tolerance_mm = 0.0;
    std::optional<double> target_mm{};
    BodyTape tape{};

    // Achieved less target; nullopt without a target.
    [[nodiscard]] std::optional<double> difference_mm() const;
    // Within the tolerance of its target; true without a target.
    [[nodiscard]] bool met() const;
};

// The measurements of the project's built-in body, remeasured only when the body changes (a
// measurement takes some tens of milliseconds).
class BodyMeasures {
public:
    // Every measurement of pattern::measurement_names, in that order, for `body`; empty for an
    // imported body or a built-in body that cannot be measured.
    const std::vector<MeasurementRow>& update(const pattern::Body& body);

private:
    std::optional<pattern::Body> measured_{};
    std::vector<MeasurementRow> rows_{};
};

// One "body.fit.unmet.<name>" message, with {target} and {achieved} in mm to one decimal, for each
// row whose target is not met, in row order.
[[nodiscard]] std::vector<Message> unmet_messages(const std::vector<MeasurementRow>& rows);

// The built-in body of a project as a preset with a name (every parameter, set or default).
[[nodiscard]] pattern::BodyPreset body_preset(const pattern::Body& body, const std::string& name);

// Body presets and size charts on disk (UTF-8 paths). On failure each returns nullopt, or the
// problem, as a message: "app.file.error.read" or "app.file.error.write" with {path}, or a
// "body.error.*" key from the file's contents.
[[nodiscard]] std::optional<pattern::BodyPreset> read_body_preset(const std::string& path,
                                                                  Message& error);
[[nodiscard]] std::optional<Message> write_body_preset(const std::string& path,
                                                       const pattern::BodyPreset& preset);
[[nodiscard]] std::optional<pattern::SizeChart> read_size_chart_file(const std::string& path,
                                                                     Message& error);

// The 3D view's handles on an imported body (FR-AVA-07): move it along a world axis, or turn it
// about the vertical.
enum class BodyHandle : std::uint8_t { left_right, up_down, back_front, turn };

// The placement a handle dragged by `amount` gives: mm along its axis, or degrees of turn (the
// turn kept within -180 to 180).
[[nodiscard]] pattern::BodyTransform dragged_transform(const pattern::BodyTransform& start,
                                                       BodyHandle handle, double amount);

// Where the vertices of a body placed by `from` (world, m) lie when it is placed by `to` instead:
// the preview while a handle is dragged.
[[nodiscard]] std::vector<sim::Vec3f> moved_body(std::span<const sim::Vec3f> placed,
                                                 const pattern::BodyTransform& from,
                                                 const pattern::BodyTransform& to);

} // namespace fuail::app::editor
