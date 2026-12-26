// A recording on the body (FR-MOT-02). Every bone's turn away from its rest is given to the body's
// own joint, after the joint has first been turned to where the recording's bone points at rest: so
// the two skeletons may rest in any pose, with bone axes of any kind. Then the feet are put right,
// since a body with other proportions would slide on the floor or sink in it
// (docs/formats/motion.md). Several recordings may follow one another: they are faded into each
// other before that, so one step is planted once whatever it is made of.
#include "rotation.hpp"

#include <format>
#include <iterator>
#include <limits>
#include <ranges>
#include <utility>

namespace fuail::motion {

namespace {

constexpr double standing_height = 0.035; // m: an ankle or toe this near its lowest may stand
constexpr double standing_speed = 0.45; // m/s, along the floor and if it moves no faster than this
constexpr double sole_height = 0.008;   // m: the skin this low at rest is the sole
constexpr double shortest_lead = 1.0;   // s, from the drape pose to the first frame
constexpr double lead_speed = 0.8;  // m/s, on average, of what moves most: at its fastest 1.5 times
constexpr double fastest = 20.0;    // m/s: a sprinter's foot; faster is a fault in the recording
constexpr double set_off = 1.0;     // s that a body at rest takes to reach the first clip's pace
constexpr double step_speed = 0.6;  // m/s: no foot is carried sideways to its place faster
constexpr double step_lift = 0.15;  // of how far it is carried
constexpr double knee_ahead = 0.02; // m: how far out a knee has to be to choose its own way
constexpr double straight_within = 0.2; // radians: a course this near square to the first is square
constexpr double arm_clearance = 0.015; // m between an arm and the trunk or a leg: room for cloth,
constexpr double arm_opening = 0.15;    // but near the armpit only this much of the way below it
constexpr double armpit = 0.06;         // m below the shoulder: above it, arm and trunk are one
constexpr double shortest_lever = 0.05; // m below the joint an arm swings about
constexpr double widest_arm = 0.45; // radians from hanging down: nothing is in an arm's way there
constexpr double reach = 0.998;     // of a straight leg: the knee never locks

constexpr std::array<std::string_view, part_count> joint_names{
    "root",         "spine01",      "neck01",       "head",         "clavicle.L",
    "clavicle.R",   "upperarm01.L", "upperarm01.R", "lowerarm01.L", "lowerarm01.R",
    "wrist.L",      "wrist.R",      "upperleg01.L", "upperleg01.R", "lowerleg01.L",
    "lowerleg01.R", "foot.L",       "foot.R",       "toe1-1.L",     "toe1-1.R"};

constexpr std::size_t index(Part p) {
    return static_cast<std::size_t>(p);
}

// Which bone a part points along: from its own head to that of this part.
std::optional<Part> points_to(Part p) {
    switch (p) {
    case Part::upper_arm_left:
        return Part::forearm_left;
    case Part::upper_arm_right:
        return Part::forearm_right;
    case Part::forearm_left:
        return Part::hand_left;
    case Part::forearm_right:
        return Part::hand_right;
    case Part::thigh_left:
        return Part::shin_left;
    case Part::thigh_right:
        return Part::shin_right;
    case Part::shin_left:
        return Part::foot_left;
    case Part::shin_right:
        return Part::foot_right;
    default:
        return std::nullopt;
    }
}

// The file's axis nearest to a direction.
V3 nearest_axis(V3 v) {
    const double x = std::abs(v.x);
    const double y = std::abs(v.y);
    const double z = std::abs(v.z);
    if (x >= y && x >= z) {
        return {std::copysign(1.0, v.x), 0, 0};
    }
    return y >= z ? V3{0, std::copysign(1.0, v.y), 0} : V3{0, 0, std::copysign(1.0, v.z)};
}

// How far the joint that moves most goes from one pose to another.
double furthest(const std::vector<V3>& was, const std::vector<V3>& is) {
    double most = 0.0;
    for (std::size_t j = 0; j < was.size(); ++j) {
        most = std::max(most, size(is[j] - was[j]));
    }
    return most;
}

// Over the time from `from` to `to`, a value that eases from 0 to 1.
double ease(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

using Turns = std::vector<Quat>; // of each joint, away from the rest pose, in the body's axes

// Which part of a foot stands.
enum class On : std::uint8_t { nothing, heel, ball };

struct Pose {
    Turns turns;
    V3 hips; // the middle of the hip joints
    std::array<On, 2> on{};
};

// Part of the way from one pose to another; a foot stands as in the nearer one.
Pose mixed(const Pose& a, const Pose& b, double t) {
    Pose out;
    out.turns.reserve(a.turns.size());
    for (std::size_t j = 0; j < a.turns.size(); ++j) {
        out.turns.push_back(mix(a.turns[j], b.turns[j], t));
    }
    out.hips = (1.0 - t) * a.hips + t * b.hips;
    out.on = t < 0.5 ? a.on : b.on;
    return out;
}

void move(Pose& pose, Quat turn, V3 along) {
    for (Quat& q : pose.turns) {
        q = normalised(turn * q);
    }
    pose.hips = turn * pose.hips + along;
}

// A foot's lowest point, and two points of its sole: under the back of the heel and under the ball.
struct Sole {
    V3 lowest;
    V3 heel;
    V3 ball;
};

// What there is to know of the body.
class Rig {
public:
    Rig(const avatar::BodyModel& body_model, const avatar::Shape& body_shape)
        : model(body_model), shape(body_shape) {}

    [[nodiscard]] V3 head(std::size_t joint) const { return wide(shape.heads[joint]); }
    [[nodiscard]] std::size_t joint(Part p) const { return part[index(p)]; }
    [[nodiscard]] std::size_t joint(Part left, std::size_t side) const {
        return part[index(left) + side];
    }

    [[nodiscard]] bool measure() {
        for (std::size_t p = 0; p < part_count; ++p) {
            const std::optional<std::size_t> j = model.find_joint(joint_names[p]);
            if (!j) {
                return false;
            }
            part[p] = *j;
        }
        const auto frames = model.rest_frames(shape);
        if (!frames) {
            return false;
        }
        for (const Mat3& m : *frames) {
            rest.push_back(from_matrix(m));
        }
        for (const std::string_view name : {"spine05", "spine04", "spine03", "spine02"}) {
            const std::optional<std::size_t> j = model.find_joint(name);
            if (!j) {
                return false;
            }
            spine.push_back(*j);
        }
        for (std::uint32_t v = 0; v < shape.vertices.size(); ++v) {
            const std::size_t side = belongs_to(v, joint(Part::upper_arm_left)) ? 0 : 1;
            if (belongs_to(v, joint(Part::upper_arm_left, side))) {
                arms[side][belongs_to(v, joint(Part::forearm_left, side)) ? 1 : 0].push_back(v);
            } else if (!belongs_to(v, joint(Part::neck))) {
                trunk.push_back(v);
            }
        }
        for (std::size_t side = 0; side < 2; ++side) {
            const std::size_t foot = joint(Part::foot_left, side);
            for (std::uint32_t v = 0; v < shape.vertices.size(); ++v) {
                if (shape.vertices[v].y < sole_height && belongs_to(v, foot)) {
                    soles[side].push_back(v);
                }
            }
            if (soles[side].empty()) {
                return false;
            }
            const std::uint32_t back = *std::ranges::min_element(
                soles[side], {}, [&](std::uint32_t v) { return shape.vertices[v].z; });
            const V3 toes = head(joint(Part::toes_left, side));
            heel[side] = {head(foot).x, 0.0, shape.vertices[back].z};
            ball[side] = {toes.x, 0.0, toes.z};
            leg[side] = {
                size(head(joint(Part::shin_left, side)) - head(joint(Part::thigh_left, side))),
                size(head(foot) - head(joint(Part::shin_left, side)))};
        }
        return true;
    }

    // Whether the joint that moves a vertex most is `joint` or hangs from it.
    [[nodiscard]] bool belongs_to(std::uint32_t vertex, std::size_t joint) const {
        return under(model.skin_joints()[vertex * model.influences()], joint);
    }

    // Whether a joint is `joint` or hangs from it.
    [[nodiscard]] bool under(std::size_t j, std::size_t joint) const {
        auto at = static_cast<std::int32_t>(j);
        while (at >= 0) {
            if (static_cast<std::size_t>(at) == joint) {
                return true;
            }
            at = model.joints()[static_cast<std::size_t>(at)].parent;
        }
        return false;
    }

    // Every joint's head with the middle of the hip joints at pose.hips.
    [[nodiscard]] std::vector<V3> heads(const Pose& pose) const {
        const Turns& turns = pose.turns;
        std::vector<V3> at(turns.size());
        for (std::size_t j = 0; j < at.size(); ++j) {
            const std::int32_t parent = model.joints()[j].parent;
            if (parent < 0) {
                at[j] = head(j);
                continue;
            }
            const auto p = static_cast<std::size_t>(parent);
            at[j] = at[p] + turns[p] * (head(j) - head(p));
        }
        const V3 off =
            pose.hips - 0.5 * (at[joint(Part::thigh_left)] + at[joint(Part::thigh_right)]);
        for (V3& v : at) {
            v = v + off;
        }
        return at;
    }

    // Where a vertex of the skin is, `at` being the pose's heads().
    [[nodiscard]] V3 skin(const Pose& pose, std::uint32_t v, const std::vector<V3>& at) const {
        const std::size_t k = model.influences();
        const V3 rests = wide(shape.vertices[v]);
        V3 p;
        for (std::size_t i = v * k; i < (v + 1) * k; ++i) {
            const std::size_t j = model.skin_joints()[i];
            p = p + static_cast<double>(model.skin_weights()[i]) *
                        (at[j] + pose.turns[j] * (rests - head(j)));
        }
        return p;
    }

    [[nodiscard]] Sole sole(const Pose& pose, std::size_t side, const std::vector<V3>& at) const {
        const std::size_t foot = joint(Part::foot_left, side);
        const auto carried = [&](V3 point) {
            return at[foot] + pose.turns[foot] * (point - head(foot));
        };
        Sole out{{0, 1e9, 0}, carried(heel[side]), carried(ball[side])};
        for (const std::uint32_t v : soles[side]) {
            const V3 p = skin(pose, v, at);
            if (p.y < out.lowest.y) {
                out.lowest = p;
            }
        }
        return out;
    }

    const avatar::BodyModel& model;
    const avatar::Shape& shape;
    std::array<std::size_t, part_count> part{}; // the first joint of each part
    std::vector<std::size_t> spine;             // from the lowest up, below the chest's own
    std::vector<Quat> rest;                     // each joint's own axes at rest
    std::array<std::vector<std::uint32_t>, 2> soles;
    // The skin of each upper arm, and of each forearm with its hand.
    std::array<std::array<std::vector<std::uint32_t>, 2>, 2> arms;
    std::vector<std::uint32_t> trunk; // the skin of all else below the neck
    std::array<V3, 2> heel;           // of the soles, at rest
    std::array<V3, 2> ball;
    std::array<std::array<double, 2>, 2> leg{}; // thigh and shin of each leg, m
};

// One recording as poses of this body, its floor at Y = 0, before its feet are put right.
class Track {
public:
    Track(const Rig& rig, const Clip& clip) : rig_(rig), clip_(clip) {}

    bool take(const Mapping& mapping, Message& error) {
        if (const std::vector<Part> none = missing(clip_, mapping); !none.empty()) {
            error = {"motion.error.unmapped", {}};
            return false;
        }
        for (const auto& [part, name] : mapping) {
            const auto at = std::ranges::find(clip_.bones, name, &Bone::name);
            if (at != clip_.bones.end()) {
                bone_[index(part)] = static_cast<std::size_t>(at - clip_.bones.begin());
            }
        }
        if (clip_.frames() == 0 || !measure_recording()) {
            error = {"motion.error.skeleton", {}};
            return false;
        }
        for (std::size_t f = 0; f < clip_.frames(); ++f) {
            take_pose(f);
        }
        drop_first_stance();
        find_floor();
        for (std::size_t side = 0; side < 2; ++side) {
            const std::vector<On> on = stands(side);
            for (std::size_t f = 0; f < on.size(); ++f) {
                poses_[f].on[side] = on[f];
            }
        }
        return true;
    }

    [[nodiscard]] double length() const { return clip_.length(); }

    // The pose at a time held within the recording, or, if it repeats, as far on as it gets by
    // then.
    [[nodiscard]] Pose at(double seconds, bool repeats) const {
        V3 along;
        if (repeats && length() > 0.0) {
            const double rounds = std::floor(seconds / length());
            seconds -= rounds * length();
            along = rounds * (poses_.back().hips - poses_.front().hips);
            along.y = 0.0;
        }
        const double frame =
            std::clamp(seconds / clip_.frame_time, 0.0, static_cast<double>(poses_.size() - 1));
        const auto low = static_cast<std::size_t>(frame);
        const std::size_t high = std::min(low + 1, poses_.size() - 1);
        Pose out = mixed(poses_[low], poses_[high], frame - static_cast<double>(low));
        out.hips = out.hips + along;
        return out;
    }

private:
    // CMU's files, and others, begin with one frame of a standing pose (a T) that is no part of the
    // movement: the body is then taken as the next frame has it.
    void drop_first_stance() {
        if (poses_.size() > 1 &&
            furthest(rig_.heads(poses_[0]), rig_.heads(poses_[1])) > fastest * clip_.frame_time) {
            poses_[0] = poses_[1];
            for (std::vector<V3>& path : paths_) {
                path[0] = path[1];
            }
        }
    }

    // A bone every recording has: one without it was refused.
    [[nodiscard]] std::size_t bone(Part p) const { return bone_[index(p)].value_or(0); }
    [[nodiscard]] V3 rest_at(Part p) const { return wide(rest_pose_[bone(p)].at); }

    bool measure_recording() {
        rest_pose_ = at_rest(clip_);
        const V3 hips = 0.5 * (rest_at(Part::thigh_left) + rest_at(Part::thigh_right));
        const V3 arms = 0.5 * (rest_at(Part::upper_arm_left) + rest_at(Part::upper_arm_right));
        const V3 up = nearest_axis(arms - hips);
        const V3 left = nearest_axis(rest_at(Part::thigh_left) - rest_at(Part::thigh_right));
        if (std::abs(dot(up, left)) > 0.5) {
            return false;
        }
        axes_ = inverse(from_axes(left, up, cross(left, up)));
        double theirs = 0.0;
        double ours = 0.0;
        for (std::size_t side = 0; side < 2; ++side) {
            const auto part = [side](Part p) { return static_cast<Part>(index(p) + side); };
            const V3 knee = rest_at(part(Part::shin_left));
            theirs += size(knee - rest_at(part(Part::thigh_left))) +
                      size(rest_at(part(Part::foot_left)) - knee);
            ours += rig_.leg[side][0] + rig_.leg[side][1];
        }
        if (!(theirs > 1e-6)) {
            return false;
        }
        scale_ = ours / theirs;
        for (std::size_t p = 0; p < part_count; ++p) {
            const auto part = static_cast<Part>(p);
            if (!bone_[p]) {
                continue;
            }
            if (const std::optional<Part> to = points_to(part); to && bone_[index(*to)]) {
                align_[p] = between(rig_.head(rig_.joint(*to)) - rig_.head(rig_.joint(part)),
                                    axes_ * (rest_at(*to) - rest_at(part)));
            }
        }
        for (std::size_t side = 0; side < 2; ++side) { // hands go on as the forearms do
            align_[index(Part::hand_left) + side] = align_[index(Part::forearm_left) + side];
        }
        return true;
    }

    void take_pose(std::size_t f) {
        const std::vector<Placed> pose = at_time(clip_, static_cast<double>(f) * clip_.frame_time);
        std::array<std::optional<Quat>, part_count> want;
        for (std::size_t p = 0; p < part_count; ++p) {
            if (const auto& bone = bone_[p]) {
                const Quat away = pose[*bone].turn * inverse(rest_pose_[*bone].turn);
                want[p] = axes_ * away * inverse(axes_) * align_[p];
            }
        }
        const Quat hips = want[index(Part::hips)].value_or(Quat{});
        const Quat chest = want[index(Part::chest)].value_or(hips);
        const Quat neck = want[index(Part::neck)].value_or(chest);
        const Quat face = want[index(Part::head)].value_or(neck);

        std::vector<std::optional<Quat>> given(rig_.model.joints().size());
        for (std::size_t p = 0; p < part_count; ++p) {
            given[rig_.part[p]] = want[p];
        }
        // The bend from hips to chest is shared out along the spine, and that of the neck.
        for (std::size_t k = 0; k < rig_.spine.size(); ++k) {
            given[rig_.spine[k]] =
                mix(hips, chest,
                    static_cast<double>(k + 1) / static_cast<double>(rig_.spine.size() + 1));
        }
        given[rig_.joint(Part::chest)] = chest;
        given[rig_.joint(Part::neck)] = mix(chest, neck, 0.5);
        if (const auto upper = rig_.model.find_joint("neck03")) {
            given[*upper] = mix(neck, face, 0.5);
        }
        given[rig_.joint(Part::head)] = face;
        for (std::size_t side = 0; side < 2; ++side) {
            if (const std::optional<Quat>& toes = want[index(Part::toes_left) + side]) {
                for (const char digit : {'2', '3', '4', '5'}) {
                    const std::string name =
                        std::string("toe") + digit + "-1" + (side == 0 ? ".L" : ".R");
                    if (const auto j = rig_.model.find_joint(name)) {
                        given[*j] = toes;
                    }
                }
            }
        }
        Pose out;
        Turns& turns = out.turns;
        turns.resize(given.size());
        for (std::size_t j = 0; j < given.size(); ++j) {
            const std::int32_t parent = rig_.model.joints()[j].parent;
            turns[j] =
                given[j].value_or(parent < 0 ? Quat{} : turns[static_cast<std::size_t>(parent)]);
        }
        const V3 middle =
            0.5 * (wide(pose[bone(Part::thigh_left)].at) + wide(pose[bone(Part::thigh_right)].at));
        out.hips = scale_ * (axes_ * middle);
        poses_.push_back(std::move(out));
        for (std::size_t k = 0; k < paths_.size(); ++k) {
            if (const auto& bone = bone_[index(Part::foot_left) + k]) {
                paths_[k].push_back(scale_ * (axes_ * wide(pose[*bone].at)));
            }
        }
    }

    // The floor is where the lower foot mostly is.
    void find_floor() {
        std::vector<double> low;
        for (const Pose& pose : poses_) {
            const std::vector<V3> at = rig_.heads(pose);
            low.push_back(
                std::min(rig_.sole(pose, 0, at).lowest.y, rig_.sole(pose, 1, at).lowest.y));
        }
        const auto middle = low.begin() + static_cast<std::ptrdiff_t>(low.size() / 2);
        std::ranges::nth_element(low, middle);
        for (Pose& pose : poses_) {
            pose.hips.y -= *middle;
        }
    }

    // Where a foot stands in each frame, by the recording alone: its ankle or the ball of
    // its foot is about as low as it ever is and hardly moves. On this body the foot may be longer.
    [[nodiscard]] std::vector<On> stands(std::size_t side) const {
        const std::size_t frames = clip_.frames();
        std::vector<On> out(frames, On::nothing);
        for (const auto& [part, on] :
             {std::pair{Part::foot_left, On::heel}, std::pair{Part::toes_left, On::ball}}) {
            const std::vector<V3>& path = paths_[index(part) - index(Part::foot_left) + side];
            if (path.empty()) {
                continue;
            }
            std::vector<double> heights;
            heights.reserve(path.size());
            for (const V3& p : path) {
                heights.push_back(p.y);
            }
            const auto low = heights.begin() + static_cast<std::ptrdiff_t>(frames / 20);
            std::ranges::nth_element(heights, low);
            const auto span = std::max<std::size_t>(
                1, static_cast<std::size_t>(std::lround(0.02 / clip_.frame_time)));
            for (std::size_t f = 0; f < frames; ++f) {
                const std::size_t from = f < span ? 0 : f - span;
                const std::size_t to = std::min(f + span, frames - 1);
                const V3 d = path[to] - path[from];
                const double time =
                    static_cast<double>(std::max<std::size_t>(1, to - from)) * clip_.frame_time;
                if (path[f].y < *low + standing_height &&
                    std::hypot(d.x, d.z) / time < standing_speed) {
                    out[f] = on;
                }
            }
        }
        return out;
    }

    const Rig& rig_;
    const Clip& clip_;
    std::array<std::optional<std::size_t>, part_count> bone_;
    std::vector<Placed> rest_pose_;
    Quat axes_;                            // from the file's axes to the body's
    double scale_ = 1.0;                   // from the file's unit to metres on this body
    std::array<Quat, part_count> align_;   // from the body's rest to the recording's
    std::array<std::vector<V3>, 4> paths_; // of the recording's ankles and toes, on its scale here
    std::vector<Pose> poses_;
};

// How far the body without its arms and head comes one way, seen from there: by height and by
// distance along the floor across that way.
class Outline {
public:
    // With `hanging`, no less at any height than above it.
    Outline(const Rig& rig, const Pose& pose, const std::vector<V3>& at, V3 across, V3 way,
            bool hanging)
        : across_(across), way_(way), hips_(pose.hips),
          corner_(pose.hips - V3{0.0, 0.8, 0.0} - 0.5 * cell * wide * across),
          most_(up * wide, -1.0) {
        constexpr int around = 1; // cells a vertex stands for, either way
        for (const std::uint32_t v : rig.trunk) {
            const V3 p = rig.skin(pose, v, at);
            const auto [y, z] = place(p);
            for (std::ptrdiff_t j = y - around; j <= y + around; ++j) {
                for (std::ptrdiff_t k = z - around; k <= z + around; ++k) {
                    if (inside(j, k)) {
                        double& most = most_[index(j, k)];
                        most = std::max(most, far(p));
                    }
                }
            }
        }
        for (std::size_t i = up * wide - wide; hanging && i-- > 0;) {
            most_[i] = std::max(most_[i], most_[i + wide]);
        }
    }

    // How far that way a point is, in m from the hips.
    [[nodiscard]] double far(V3 p) const { return dot(p - hips_, way_); }

    // How far the body comes where a point is; -1 where there is none of it.
    [[nodiscard]] double at(V3 p) const {
        const auto [y, z] = place(p);
        return inside(y, z) ? most_[index(y, z)] : -1.0;
    }

private:
    static constexpr double cell = 0.01;   // m
    static constexpr std::size_t up = 160; // cells, from below the knees to above the shoulders
    static constexpr std::size_t wide = 140;

    [[nodiscard]] std::pair<std::ptrdiff_t, std::ptrdiff_t> place(V3 p) const {
        const V3 d = p - corner_;
        return {static_cast<std::ptrdiff_t>(std::floor(d.y / cell)),
                static_cast<std::ptrdiff_t>(std::floor(dot(d, across_) / cell))};
    }
    [[nodiscard]] static bool inside(std::ptrdiff_t y, std::ptrdiff_t z) {
        return y >= 0 && z >= 0 && y < std::ptrdiff_t{up} && z < std::ptrdiff_t{wide};
    }
    [[nodiscard]] static std::size_t index(std::ptrdiff_t y, std::ptrdiff_t z) {
        return static_cast<std::size_t>(y) * wide + static_cast<std::size_t>(z);
    }

    V3 across_;
    V3 way_;
    V3 hips_;
    V3 corner_;
    std::vector<double> most_;
};

// A pose for each frame of what is to be played, put on its feet.
class Performance {
public:
    Performance(const Rig& rig, std::vector<Pose> poses, double frame_time)
        : rig_(rig), poses_(std::move(poses)), frame_time_(frame_time) {
        const V3 start{poses_[0].hips.x, 0.0, poses_[0].hips.z};
        for (Pose& pose : poses_) {
            pose.hips = pose.hips - start;
        }
        soles_at_.reserve(poses_.size());
        for (const Pose& pose : poses_) {
            const std::vector<V3> at = rig_.heads(pose);
            soles_at_.push_back({rig_.sole(pose, 0, at), rig_.sole(pose, 1, at)});
        }
        plant_feet();
        clear_arms();
    }

    // From the pose the garment was draped in to the first frame, as quickly as `fastest` allows.
    void lead_in(std::span<const Mat3> rotations) {
        Pose from;
        from.turns.resize(rig_.rest.size());
        for (std::size_t j = 0; j < from.turns.size(); ++j) {
            const std::int32_t parent = rig_.model.joints()[j].parent;
            const Quat above = parent < 0 ? Quat{} : from.turns[static_cast<std::size_t>(parent)];
            from.turns[j] = normalised(above * rig_.rest[j] * from_matrix(rotations[j]) *
                                       inverse(rig_.rest[j]));
        }
        // pose() leaves the root's head where it is.
        const std::vector<V3> loose = rig_.heads(from);
        from.hips = rig_.head(0) - loose[0];
        const std::vector<V3> was = rig_.heads(from);
        const std::vector<V3> is = rig_.heads(poses_.front());
        const double seconds = std::max(shortest_lead, furthest(was, is) / lead_speed);
        lead_ = static_cast<std::size_t>(std::ceil(seconds / frame_time_));
        std::vector<Pose> lead;
        double low_at_first = 0.0;
        for (std::size_t f = 0; f < lead_; ++f) {
            const double t = ease(static_cast<double>(f) / static_cast<double>(lead_));
            Pose pose = mixed(from, poses_.front(), t);
            // Bent legs would leave the floor or sink in it. The drape pose may be a few
            // millimetres off it itself.
            const std::vector<V3> at = rig_.heads(pose);
            const double low =
                std::min(rig_.sole(pose, 0, at).lowest.y, rig_.sole(pose, 1, at).lowest.y);
            if (f == 0) {
                low_at_first = low;
            }
            pose.hips.y += (1.0 - t) * low_at_first - low;
            lead.push_back(std::move(pose));
        }
        poses_.insert(poses_.begin(), std::make_move_iterator(lead.begin()),
                      std::make_move_iterator(lead.end()));
    }

    // The first frame in which some joint is further from where it was than a person can move it,
    // as where a recording has a fault. Contact would need thousands of steps to follow it.
    [[nodiscard]] std::optional<std::size_t> jump() const {
        std::vector<V3> was = rig_.heads(poses_.front());
        for (std::size_t f = 1; f < poses_.size(); ++f) {
            std::vector<V3> is = rig_.heads(poses_[f]);
            if (furthest(was, is) > fastest * frame_time_) {
                return f;
            }
            was = std::move(is);
        }
        return std::nullopt;
    }

    [[nodiscard]] BodyMotion finish() const {
        BodyMotion out;
        out.frame_time = frame_time_;
        out.lead = lead_;
        for (const Pose& pose : poses_) {
            const Turns& turns = pose.turns;
            Stance stance;
            stance.rotations.reserve(turns.size());
            for (std::size_t j = 0; j < turns.size(); ++j) {
                const std::int32_t parent = rig_.model.joints()[j].parent;
                const Quat above = parent < 0 ? Quat{} : turns[static_cast<std::size_t>(parent)];
                stance.rotations.push_back(
                    to_matrix(inverse(rig_.rest[j]) * inverse(above) * turns[j] * rig_.rest[j]));
            }
            // pose() turns the root about its own head, where it stays.
            stance.move = narrow(rig_.heads(pose)[0] - rig_.head(0));
            out.frames.push_back(std::move(stance));
            out.standing.push_back({pose.on[0] != On::nothing, pose.on[1] != On::nothing});
        }
        return out;
    }

private:
    [[nodiscard]] bool stands(std::size_t f, std::size_t side) const {
        return poses_[f].on[side] != On::nothing;
    }

    void plant_feet() {
        const std::size_t frames = poses_.size();
        // How far each foot has to be moved.
        std::vector<std::array<V3, 2>> shift(frames);
        for (std::size_t side = 0; side < 2; ++side) {
            for (std::size_t f = 0; f < frames;) {
                if (!stands(f, side)) {
                    ++f;
                    continue;
                }
                // One step: whichever part stands stays put, and the lowest part is on the floor.
                const std::size_t from = f;
                V3 along;
                V3 total;
                for (; f < frames && stands(f, side); ++f) {
                    if (f > from) {
                        V3 Sole::* const point =
                            poses_[f].on[side] == On::ball ? &Sole::ball : &Sole::heel;
                        const V3 moved = soles_at_[f][side].*point - soles_at_[f - 1][side].*point;
                        along = along - V3{moved.x, 0.0, moved.z};
                    }
                    shift[f][side] = along;
                    shift[f][side].y = -soles_at_[f][side].lowest.y;
                    total = total + along;
                }
                // Half the slide is taken up at each end of the step.
                const V3 mean = (1.0 / static_cast<double>(f - from)) * total;
                for (std::size_t g = from; g < f; ++g) {
                    shift[g][side] = shift[g][side] - mean;
                }
            }
            carry_between(shift, side);
        }
        // Where a foot is now out of reach, the hips come down.
        std::vector<double> drop(frames, 0.0);
        for (std::size_t f = 0; f < frames; ++f) {
            const std::vector<V3> at = rig_.heads(poses_[f]);
            for (std::size_t side = 0; side < 2; ++side) {
                const V3 hip = at[rig_.joint(Part::thigh_left, side)];
                const V3 ankle = at[rig_.joint(Part::foot_left, side)] + shift[f][side];
                const double length = reach * (rig_.leg[side][0] + rig_.leg[side][1]);
                const double across = std::hypot(ankle.x - hip.x, ankle.z - hip.z);
                const double most = std::sqrt(std::max(0.0, length * length - across * across));
                drop[f] = std::max(drop[f], hip.y - ankle.y - most);
            }
        }
        smooth(drop, 0.1);
        for (std::size_t f = 0; f < frames; ++f) {
            const std::vector<V3> was = rig_.heads(poses_[f]);
            poses_[f].hips.y -= drop[f];
            for (std::size_t side = 0; side < 2; ++side) {
                bend_leg(f, side, was[rig_.joint(Part::foot_left, side)] + shift[f][side]);
            }
        }
    }

    // Through the air a foot's shift eases from what it was to what it will be, but never puts the
    // foot below the floor. Where one recording gives way to another the foot may have far to go
    // and no time: it then leaves sooner, lands later and is lifted on the way.
    void carry_between(std::vector<std::array<V3, 2>>& shift, std::size_t side) {
        const std::size_t frames = shift.size();
        std::optional<std::size_t> before;
        for (std::size_t f = 0; f < frames;) {
            if (stands(f, side)) {
                before = f++;
                continue;
            }
            std::size_t after = f;
            while (after < frames && !stands(after, side)) {
                ++after;
            }
            if (!before || after == frames) {
                for (; f < after; ++f) {
                    set_down(shift, f, side,
                             before           ? shift[*before][side]
                             : after < frames ? shift[after][side]
                                              : V3{});
                }
                continue;
            }
            const V3 way = shift[after][side] - shift[*before][side];
            const double far = std::hypot(way.x, way.z);
            const auto wanted = static_cast<std::size_t>(std::ceil(far / step_speed / frame_time_));
            std::size_t from = *before;
            while (after - from < wanted) {
                const bool sooner = from > 1 && stands(from - 1, side) && stands(from - 2, side);
                const bool later =
                    after + 2 < frames && stands(after + 1, side) && stands(after + 2, side);
                if (!sooner && !later) {
                    break;
                }
                if (sooner) {
                    poses_[from--].on[side] = On::nothing;
                }
                if (later) {
                    poses_[after++].on[side] = On::nothing;
                }
            }
            const V3 start = shift[from][side];
            const V3 end = shift[after][side];
            for (f = from + 1; f < after; ++f) {
                const double t = static_cast<double>(f - from) / static_cast<double>(after - from);
                V3 s = (1.0 - ease(t)) * start + ease(t) * end;
                s.y = std::max(s.y, -soles_at_[f][side].lowest.y) +
                      step_lift * far * 4.0 * t * (1.0 - t);
                shift[f][side] = s;
            }
        }
    }

    // Moves a foot by `by`, or less far down if that would put it below the floor.
    void set_down(std::vector<std::array<V3, 2>>& shift, std::size_t f, std::size_t side,
                  V3 by) const {
        by.y = std::max(by.y, -soles_at_[f][side].lowest.y);
        shift[f][side] = by;
    }

    // A recording's arms may pass through this body's trunk and thighs, or leave no room for cloth
    // between. The upper arm is then swung out from the shoulder until it clears them, the forearm
    // still hanging as it was; then the forearm from the elbow, if it has to be; and then the
    // whole arm, where neither was enough. A hand held up before the trunk is brought forward.
    void clear_arms() {
        for (std::size_t side = 0; side < 2; ++side) {
            const std::size_t arm = rig_.joint(Part::upper_arm_left, side);
            const std::size_t forearm = rig_.joint(Part::forearm_left, side);
            const std::size_t hand = rig_.joint(Part::hand_left, side);
            const std::array<std::vector<std::uint32_t>, 2>& skin = rig_.arms[side];
            swing_out(side, arm, forearm, true, skin[0]);
            swing_out(side, forearm, hand, false, skin[1]);
            std::vector<std::uint32_t> whole = skin[0];
            whole.insert(whole.end(), skin[1].begin(), skin[1].end());
            swing_out(side, arm, forearm, false, whole);
            bring_forward(forearm, hand, skin[1]);
        }
    }

    // Turns a forearm and its hand forwards from the elbow until what is held up before the trunk,
    // where swing_out() does not reach, leaves room for the cloth there.
    void bring_forward(std::size_t forearm, std::size_t hand,
                       const std::vector<std::uint32_t>& skin) {
        std::vector<double> turn(poses_.size());
        for (std::size_t f = 0; f < poses_.size(); ++f) {
            turn[f] = turn_to_clear(poses_[f], forearm, hand, skin);
        }
        smooth(turn, 0.25);
        for (std::size_t f = 0; f < poses_.size(); ++f) {
            Pose& pose = poses_[f];
            const std::vector<V3> at = rig_.heads(pose);
            const Quat forwards = about(forward_axis(pose, at[hand] - at[forearm]), turn[f]);
            for (std::size_t j = forearm; j < pose.turns.size(); ++j) {
                if (rig_.under(j, forearm)) {
                    pose.turns[j] = normalised(forwards * pose.turns[j]);
                }
            }
        }
    }

    // What a limb turns about to point more the way the chest faces.
    [[nodiscard]] V3 forward_axis(const Pose& pose, V3 limb) const {
        const V3 axis = cross(limb, ahead(pose));
        return size(axis) > 1e-3 ? unit(axis) : V3{0, 1, 0};
    }

    // The angle, radians, for bring_forward(): how far forward the trunk comes, by height and
    // distance to the side, and below its fullest part as far as there, for cloth hangs from it.
    [[nodiscard]] double turn_to_clear(const Pose& pose, std::size_t forearm, std::size_t hand,
                                       const std::vector<std::uint32_t>& on_arm) const {
        const std::vector<V3> at = rig_.heads(pose);
        const V3 front = ahead(pose);
        const V3 middle = at[rig_.joint(Part::chest)];
        const V3 pivot = at[forearm];
        std::vector<V3> skin;
        for (const std::uint32_t v : on_arm) {
            const V3 p = rig_.skin(pose, v, at);
            if (pivot.y - p.y < shortest_lever && dot(p - middle, front) > 0.0) {
                skin.push_back(p - pivot);
            }
        }
        if (skin.empty()) {
            return 0.0;
        }
        const Outline outline(rig_, pose, at, {front.z, 0.0, -front.x}, front, true);
        const V3 limb = at[hand] - pivot;
        const V3 axis = forward_axis(pose, limb);
        double angle = 0.0;
        for (int round = 0; round < 8; ++round) {
            const Quat forwards = about(axis, angle);
            double more = 0.0;
            for (const V3& s : skin) {
                const V3 p = forwards * s;
                const double lever = dot(cross(axis, p), front);
                if (lever > shortest_lever) {
                    more = std::max(
                        more,
                        (outline.at(pivot + p) + arm_clearance - outline.far(pivot + p)) / lever);
                }
            }
            angle += more;
            if (more < 1e-3) {
                break;
            }
        }
        // Pointing straight ahead it is as clear as it can be.
        return std::min(angle, std::acos(std::clamp(dot(unit(limb), front), -1.0, 1.0)));
    }

    // Swings `joint` and what hangs from it outwards until `skin` clears the body, or until the
    // limb, which reaches from there to `end`, is out far enough anyway. What hangs from `end` may
    // keep its own directions.
    void swing_out(std::size_t side, std::size_t joint, std::size_t end, bool keep,
                   const std::vector<std::uint32_t>& skin) {
        std::vector<double> out(poses_.size());
        for (std::size_t f = 0; f < poses_.size(); ++f) {
            out[f] = swing_to_clear(poses_[f], side, joint, end, skin);
        }
        smooth(out, 0.25);
        std::vector<bool> in(rig_.model.joints().size(), false);
        for (std::size_t j = joint; j < in.size(); ++j) {
            const std::int32_t parent = rig_.model.joints()[j].parent;
            in[j] = j == joint ||
                    (!(keep && j == end) && parent >= 0 && in[static_cast<std::size_t>(parent)]);
        }
        for (std::size_t f = 0; f < poses_.size(); ++f) {
            const Quat swing = about(ahead(poses_[f]), side == 0 ? out[f] : -out[f]);
            for (std::size_t j = joint; j < in.size(); ++j) {
                if (in[j]) {
                    poses_[f].turns[j] = normalised(swing * poses_[f].turns[j]);
                }
            }
        }
    }

    // The way the chest faces, along the floor.
    [[nodiscard]] V3 ahead(const Pose& pose) const {
        const V3 way = pose.turns[rig_.joint(Part::chest)] * V3{0, 0, 1};
        return unit({way.x, 0.0, way.z});
    }

    // The angle, radians, by which an arm has to swing out about a joint for `on_arm`, some of its
    // skin, to pass the body's outline seen from that side: how far out the trunk and the legs
    // come, by height and depth.
    [[nodiscard]] double swing_to_clear(const Pose& pose, std::size_t side, std::size_t joint,
                                        std::size_t end,
                                        const std::vector<std::uint32_t>& on_arm) const {
        const std::vector<V3> at = rig_.heads(pose);
        const V3 front = ahead(pose);
        const V3 outward = side == 0 ? V3{front.z, 0.0, -front.x} : V3{-front.z, 0.0, front.x};
        const Outline outline(rig_, pose, at, front, outward, false);
        const V3 pivot = at[joint];
        const V3 limb = at[end] - pivot;
        const double most_swing = widest_arm - std::atan2(dot(limb, outward), -limb.y);
        const double pit = at[rig_.joint(Part::upper_arm_left, side)].y - armpit;
        std::vector<V3> skin;
        skin.reserve(on_arm.size());
        for (const std::uint32_t v : on_arm) {
            skin.push_back(rig_.skin(pose, v, at) - pivot);
        }
        double angle = 0.0;
        for (int round = 0; round < 8; ++round) {
            const Quat swing = about(front, side == 0 ? angle : -angle);
            double more = 0.0;
            for (const V3& s : skin) {
                const V3 p = swing * s;
                if (pivot.y + p.y > pit || -p.y < shortest_lever) {
                    continue;
                }
                const double room = std::min(arm_clearance, arm_opening * (pit - pivot.y - p.y));
                more =
                    std::max(more, (outline.at(pivot + p) + room - outline.far(pivot + p)) / -p.y);
            }
            angle += more;
            if (more < 1e-3 || angle > most_swing) {
                break;
            }
        }
        return std::clamp(most_swing, 0.0, angle);
    }

    // Never less than it was, and with no jerk: the most over a time either side, then the mean
    // over as much.
    void smooth(std::vector<double>& values, double seconds) const {
        const auto span = std::max<std::ptrdiff_t>(1, std::lround(seconds / frame_time_));
        const auto count = std::ssize(values);
        const auto window = [&](const std::vector<double>& from, auto combine) {
            std::vector<double> out(from.size());
            for (std::ptrdiff_t f = 0; f < count; ++f) {
                const std::ptrdiff_t low = std::max<std::ptrdiff_t>(0, f - span);
                const std::ptrdiff_t high = std::min(count - 1, f + span);
                out[static_cast<std::size_t>(f)] = combine(std::span(from).subspan(
                    static_cast<std::size_t>(low), static_cast<std::size_t>(high - low + 1)));
            }
            return out;
        };
        const std::vector<double> most =
            window(values, [](std::span<const double> v) { return std::ranges::max(v); });
        values = window(most, [](std::span<const double> v) {
            double sum = 0.0;
            for (const double x : v) {
                sum += x;
            }
            return sum / static_cast<double>(v.size());
        });
    }

    // Turns thigh and shin so that the ankle is at `ankle`, the knee bending the way it did. The
    // foot keeps its own turn.
    void bend_leg(std::size_t f, std::size_t side, V3 ankle) {
        const std::vector<V3> at = rig_.heads(poses_[f]);
        const std::size_t thigh = rig_.joint(Part::thigh_left, side);
        const std::size_t shin = rig_.joint(Part::shin_left, side);
        const std::size_t foot = rig_.joint(Part::foot_left, side);
        const V3 hip = at[thigh];
        const double a = rig_.leg[side][0];
        const double b = rig_.leg[side][1];
        const V3 wanted = ankle - hip;
        const double far = std::clamp(size(wanted), std::abs(a - b) + 1e-4, reach * (a + b));
        const V3 line = unit(wanted);
        // The knee stands out from that line as it did from the old one, or, the straighter the leg
        // was, the way the body faces.
        const V3 old_line = unit(at[foot] - hip);
        const V3 was = at[shin] - hip;
        const V3 bent = between(old_line, line) * (was - dot(was, old_line) * old_line);
        const V3 ahead = poses_[f].turns[rig_.joint(Part::hips)] * V3{0, 0, 1};
        const V3 out = unit(bent + knee_ahead * (ahead - dot(ahead, line) * line));
        const double on_line = (a * a - b * b + far * far) / (2.0 * far);
        const V3 knee =
            hip + on_line * line + std::sqrt(std::max(0.0, a * a - on_line * on_line)) * out;
        const Quat turn_thigh = between(at[shin] - hip, knee - hip);
        const Quat turn_shin = between(at[foot] - at[shin], hip + far * line - knee);
        for (std::size_t j = thigh; j < poses_[f].turns.size(); ++j) {
            for (std::size_t up = j;;) {
                if (up == foot) {
                    break;
                }
                if (up == shin || up == thigh) {
                    Quat& q = poses_[f].turns[j];
                    q = normalised((up == shin ? turn_shin : turn_thigh) * q);
                    break;
                }
                const std::int32_t parent = rig_.model.joints()[up].parent;
                if (parent < 0) {
                    break;
                }
                up = static_cast<std::size_t>(parent);
            }
        }
    }

    const Rig& rig_;
    std::vector<Pose> poses_;
    double frame_time_;
    std::size_t lead_ = 0;
    std::vector<std::array<Sole, 2>> soles_at_; // before the feet are put right
};

// Where a step of the timeline is played.
struct Laid {
    double start = 0.0; // s into the performance
    double from = 0.0;  // s into its recording
    double end = 0.0;   // s into the performance
    Quat turn;          // of its recording about the vertical, and then how far it is moved
    V3 along;
};

class Sequence {
public:
    Sequence(const Rig& rig, const Timeline& timeline, const std::vector<Track>& tracks)
        : rig_(rig), timeline_(timeline), tracks_(tracks) {}

    // `from_rest`: the first clip starts still and gathers pace, as a walk does.
    [[nodiscard]] std::vector<Pose> play(bool from_rest) {
        laid_.resize(timeline_.steps.size());
        for (std::size_t i = 0; i < laid_.size(); ++i) {
            const Step& step = timeline_.steps[i];
            Laid& laid = laid_[i];
            laid.from = step.from;
            if (i > 0) {
                follow(i);
            } else { // towards +Z over its first second
                laid.turn = about({0, 1, 0}, -course(0, step.from + 0.5));
            }
            laid.end = laid.start + played(step);
        }
        const double late = from_rest ? 0.5 * set_off : 0.0;
        const auto count = static_cast<std::size_t>(std::floor(
                               (laid_.back().end + late) / timeline_.frame_time + 1e-6)) +
                           1;
        std::vector<Pose> out;
        out.reserve(count);
        std::size_t i = 0;
        for (std::size_t f = 0; f < count; ++f) {
            double t = static_cast<double>(f) * timeline_.frame_time;
            if (from_rest) { // the pace is ease() of the time, and this what it adds up to
                const double u = std::min(1.0, t / set_off);
                t = std::max(t - late, set_off * u * u * u * (1.0 - 0.5 * u));
            }
            while (i + 1 < laid_.size() && t >= laid_[i].end) {
                ++i;
            }
            Pose pose = at(i, t);
            if (i + 1 < laid_.size() && t > laid_[i + 1].start) {
                const double over = laid_[i].end - laid_[i + 1].start;
                pose = mixed(pose, at(i + 1, t), ease((t - laid_[i + 1].start) / over));
            }
            out.push_back(std::move(pose));
        }
        return out;
    }

private:
    // How long a step lasts: a recording that does not repeat has an end.
    [[nodiscard]] double played(const Step& step) const {
        const std::size_t i = static_cast<std::size_t>(&step - timeline_.steps.data());
        return step.repeats ? step.seconds
                            : std::clamp(tracks_[i].length() - step.from, 0.0, step.seconds);
    }

    [[nodiscard]] Pose in_clip(std::size_t i, double seconds) const {
        return tracks_[i].at(seconds, timeline_.steps[i].repeats);
    }

    [[nodiscard]] Pose at(std::size_t i, double t) const {
        const Laid& laid = laid_[i];
        Pose pose = in_clip(i, laid.from + t - laid.start);
        move(pose, laid.turn, laid.along);
        return pose;
    }

    // Which way the body goes at a time in a step's recording: as it faces over half a second
    // either side, radians about Y from +Z.
    [[nodiscard]] double course(std::size_t i, double seconds) const {
        V3 front;
        for (int k = -5; k <= 5; ++k) {
            const Pose pose = in_clip(i, seconds + 0.1 * k);
            front = front + pose.turns[rig_.joint(Part::hips)] * V3{0, 0, 1};
        }
        return std::atan2(front.x, front.z);
    }

    // How unlike two moments are, each against its own course.
    [[nodiscard]] double unlike(std::size_t i, double a, std::size_t j, double b) const {
        const Quat back_a = about({0, 1, 0}, -course(i, a));
        const Quat back_b = about({0, 1, 0}, -course(j, b));
        double sum = 0.0;
        for (const double off : {-0.1, 0.0, 0.1}) {
            const Pose x = in_clip(i, a + off);
            const Pose y = in_clip(j, b + off);
            for (const Part p :
                 {Part::hips, Part::chest, Part::upper_arm_left, Part::upper_arm_right,
                  Part::thigh_left, Part::thigh_right, Part::shin_left, Part::shin_right}) {
                const Quat q =
                    inverse(back_a * x.turns[rig_.joint(p)]) * (back_b * y.turns[rig_.joint(p)]);
                sum += 1.0 - q.w * q.w; // the square of half the angle between them, or nearly
            }
        }
        return sum;
    }

    // Lays a step after the one before it: from where in its strides the bodies are most alike, and
    // so that they are in one place, on one course, half-way through the fade.
    void follow(std::size_t i) {
        const Step& step = timeline_.steps[i];
        const Step& last = timeline_.steps[i - 1];
        Laid& laid = laid_[i];
        Laid& before = laid_[i - 1];
        const double fade = std::max(
            timeline_.frame_time,
            std::min({timeline_.fade, 0.5 * played(step), 0.5 * (before.end - before.start)}));
        double middle = before.from + before.end - before.start - 0.5 * fade; // in its recording
        const auto likest = [&](std::size_t repeating, const auto& cost) {
            const double round = tracks_[repeating].length();
            const auto places = std::max<std::size_t>(1, static_cast<std::size_t>(60.0 * round));
            double best = 0.0;
            double least = std::numeric_limits<double>::max();
            for (std::size_t k = 0; k < places; ++k) {
                const double off = round * static_cast<double>(k) / static_cast<double>(places);
                if (const double c = cost(off); c < least) {
                    least = c;
                    best = off;
                }
            }
            return best;
        };
        if (step.repeats) {
            laid.from =
                likest(i, [&](double off) { return unlike(i - 1, middle, i, off + 0.5 * fade); });
        } else if (last.repeats) { // it goes on until the new one fits
            const double more = likest(i - 1, [&](double off) {
                return unlike(i - 1, middle + off, i, laid.from + 0.5 * fade);
            });
            middle += more;
            before.end += more;
        }
        laid.start = before.end - fade;
        const double theirs = laid.from + 0.5 * fade;
        double turn = course(i - 1, middle) + 2.0 * std::atan2(before.turn.y, before.turn.w);
        // A walk that is meant to go straight back does.
        const double quarter = std::numbers::pi / 2.0;
        if (const double square = quarter * std::round(turn / quarter);
            std::abs(turn - square) < straight_within) {
            turn = square;
        }
        laid.turn = about({0, 1, 0}, turn - course(i, theirs));
        const Pose old = at(i - 1, before.end - 0.5 * fade);
        laid.along = old.hips - laid.turn * in_clip(i, theirs).hips;
        laid.along.y = 0.0;
    }

    const Rig& rig_;
    const Timeline& timeline_;
    const std::vector<Track>& tracks_;
    std::vector<Laid> laid_;
};

} // namespace

std::optional<BodyMotion> perform(const Timeline& timeline, const avatar::BodyModel& model,
                                  const avatar::Shape& shape, std::span<const Mat3> drape_pose,
                                  Message& error) {
    Rig rig(model, shape);
    if (timeline.steps.empty() || !rig.measure() ||
        (!drape_pose.empty() && drape_pose.size() != model.joints().size())) {
        error = {"motion.error.skeleton", {}};
        return std::nullopt;
    }
    std::vector<Track> tracks;
    tracks.reserve(timeline.steps.size());
    for (const Step& step : timeline.steps) {
        // A clip that comes back, as the walk out and the walk back, is worked out once.
        const auto same = std::ranges::find_if(timeline.steps, [&](const Step& s) {
            return s.clip == step.clip && s.mapping == step.mapping;
        });
        const auto first = static_cast<std::size_t>(same - timeline.steps.begin());
        if (first < tracks.size()) {
            tracks.push_back(tracks[first]);
            continue;
        }
        tracks.emplace_back(rig, *step.clip);
        if (!tracks.back().take(*step.mapping, error)) {
            return std::nullopt;
        }
    }
    Performance performance(rig, Sequence(rig, timeline, tracks).play(!drape_pose.empty()),
                            timeline.frame_time);
    if (!drape_pose.empty()) {
        performance.lead_in(drape_pose);
    }
    if (const std::optional<std::size_t> at = performance.jump()) {
        error = {
            "motion.error.jump",
            {{"seconds", std::format("{:.1f}", static_cast<double>(*at) * timeline.frame_time)}}};
        return std::nullopt;
    }
    return performance.finish();
}

std::optional<BodyMotion> retarget(const Clip& clip, const Mapping& mapping,
                                   const avatar::BodyModel& model, const avatar::Shape& shape,
                                   Message& error) {
    Timeline whole;
    whole.steps.push_back({.clip = &clip, .mapping = &mapping, .seconds = clip.length()});
    whole.frame_time = clip.frame_time;
    return perform(whole, model, shape, {}, error);
}

} // namespace fuail::motion
