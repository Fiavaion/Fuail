// project.json, schema 5 (ADRs 0002, 0003, 0005, 0007 and 0009, D13, FR-APP-01, NFR-ENG-03).
// Format: docs/formats/project.md.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace fuail::pattern {

inline constexpr int project_schema = 5;

// How far, in mm, the lowest vertex of the built-in body at its default parameters lay below the
// body's origin before schema 4 (Spike C's frame, origin near the crotch). Schema 4 puts the
// body's origin on the floor (ADR 0006), so reading an older file with the built-in body adds this
// to every body-frame y: placement positions, pin world points and body tack points (ADR 0007).
// Measured once from the v1 body (assets/avatar/body.fuavatar of 2026-12-06): the minimum y of
// BodyModel::builtin().shape(default_values()) is -0.818359 m, rounded to 0.01 mm (the v2 body's
// lift, docs/formats/avatar-runtime.md, agrees). Fixed, because it describes files already
// written, whatever body the library holds now.
inline constexpr double schema3_body_floor_mm = 818.36;

// The project as project.json text: sorted keys, shortest exact numbers, a final newline. The
// same project always gives the same bytes.
[[nodiscard]] std::string to_json(const Project& project);

// Reads project.json text: schema 5; schema 4 (read with no maps or interfacing); schema 3 (read
// also with no elastics, seams of stiffness 1 without folds, the built-in body at its defaults in
// the A pose, and body-frame y values migrated by schema3_body_floor_mm); schema 2 (read also with
// no pins or tacks, seams not welded and the default scene) or the M1 schema 1 (read also with no
// seams, fabrics or assignments). On any problem returns nullopt and sets `error` (a string-table
// key with its values); never throws. The result always passes validate(). Its property maps have
// no texels yet: those are images in the container, which read_container() loads.
[[nodiscard]] std::optional<Project> from_json(std::string_view text, Message& error);

} // namespace fuail::pattern
