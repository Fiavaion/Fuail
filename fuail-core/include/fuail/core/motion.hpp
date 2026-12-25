// Recorded movement (FR-MOT-01, 02, 05): BVH and FBX files read into clips, a clip's bones matched
// to the body's, and the clip's poses put on a body of any shape with its feet on the floor.
// Formats and rules: docs/formats/motion.md.
#pragma once

#include <fuail/core/avatar.hpp>
#include <fuail/core/message.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::motion {

using avatar::Mat3;
using avatar::Vec3;

// A rotation as a unit quaternion.
struct Quat {
    double w = 1.0;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct Bone {
    std::string name;
    std::int32_t parent = -1; // always lower than this bone's own number; -1: none
    Vec3 offset;              // at rest, from the parent and in its axes, in the file's own unit
    Quat rest;                // at rest, in the parent's axes
    std::optional<Vec3> tip;  // where the bone ends, in its own axes, if nothing hangs from it
};

// Where a bone is: its head, and its axes, in the axes of the file.
struct Placed {
    Vec3 at;
    Quat turn;
};

// One recording, in the file's own unit and axes: a recording is only ever used in proportion to
// its own skeleton, so neither has to be known.
struct Clip {
    std::vector<Bone> bones;
    double frame_time = 1.0 / 30.0; // s
    // One for each bone of each frame, frame by frame, in the parent's axes.
    std::vector<Vec3> offsets;
    std::vector<Quat> turns;

    [[nodiscard]] std::size_t frames() const {
        return bones.empty() ? 0 : turns.size() / bones.size();
    }
    // From the first frame to the last, s.
    [[nodiscard]] double length() const {
        return frames() < 2 ? 0.0 : static_cast<double>(frames() - 1) * frame_time;
    }
};

// Every bone at rest, and at a time held within the clip, between frames if need be.
[[nodiscard]] std::vector<Placed> at_rest(const Clip& clip);
[[nodiscard]] std::vector<Placed> at_time(const Clip& clip, double seconds);

// Reads a .bvh or .fbx file, told apart by `name`. On failure returns nullopt and sets `error`;
// never throws.
[[nodiscard]] std::optional<Clip> read_motion(std::string_view name, std::string_view bytes,
                                              Message& error);

// --- whose bone is whose (FR-MOT-02) -------------------------------------------------------------

// The parts of a body that a recording can move.
enum class Part : std::uint8_t {
    hips,
    chest,
    neck,
    head,
    shoulder_left,
    shoulder_right,
    upper_arm_left,
    upper_arm_right,
    forearm_left,
    forearm_right,
    hand_left,
    hand_right,
    thigh_left,
    thigh_right,
    shin_left,
    shin_right,
    foot_left,
    foot_right,
    toes_left,
    toes_right,
};
inline constexpr std::size_t part_count = 20;

[[nodiscard]] std::string_view part_name(Part part); // as in a mapping file: "upper_arm_left"
[[nodiscard]] std::optional<Part> find_part(std::string_view name);
// Hips, thighs, shins, feet, upper arms and forearms; the rest follow their neighbours if unmapped.
[[nodiscard]] bool is_needed(Part part);

// The name of the recording's bone for each part.
using Mapping = std::map<Part, std::string>;

struct NamedMapping {
    std::string_view id; // "xsens", "cmu" or "mixamo"
    Mapping bones;
};
[[nodiscard]] std::span<const NamedMapping> mapping_presets();

// The preset with the most of its names in the clip, as the clip has them; nullopt when none has
// all the needed ones. A prefix that every bone has, such as "mixamorig:", does not matter.
[[nodiscard]] std::optional<Mapping> recognise(const Clip& clip);

// The parts that need a bone and have none in the clip.
[[nodiscard]] std::vector<Part> missing(const Clip& clip, const Mapping& mapping);

// A mapping file (.fubones): the text, and back. from_fubones() sets `error` on any problem.
[[nodiscard]] std::string to_fubones(const Mapping& mapping);
[[nodiscard]] std::optional<Mapping> from_fubones(std::string_view text, Message& error);

// --- on the body ---------------------------------------------------------------------------------

// The body at one moment of a clip: a rotation for each joint, as BodyModel::pose() takes, and how
// far the whole body has moved, m.
struct Stance {
    std::vector<Mat3> rotations;
    Vec3 move;
};

// The whole clip on one body.
struct BodyMotion {
    double frame_time = 1.0 / 30.0;
    std::vector<Stance> frames;
    // For each frame, whether the left and the right foot stand on the floor.
    std::vector<std::array<bool, 2>> standing;
};

// Puts a clip on a body. Limbs point the way the recording's do; the stride is scaled to the
// body's legs; a standing foot stays where it is, flat on Y = 0 as far as the recording's is. The
// body starts above the origin and faces +Z on average over the first second. On failure (a needed
// part without a bone, a skeleton with no legs to scale by) returns nullopt and sets `error`.
[[nodiscard]] std::optional<BodyMotion> retarget(const Clip& clip, const Mapping& mapping,
                                                 const avatar::BodyModel& model,
                                                 const avatar::Shape& shape, Message& error);

} // namespace fuail::motion
