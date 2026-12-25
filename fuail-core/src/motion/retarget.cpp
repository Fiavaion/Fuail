// A recording on the body (FR-MOT-02). Every bone's turn away from its rest is given to the body's
// own joint, after the joint has first been turned to where the recording's bone points at rest: so
// the two skeletons may rest in any pose, with bone axes of any kind. Then the feet are put right,
// since a body with other proportions would slide on the floor or sink in it
// (docs/formats/motion.md).
#include "rotation.hpp"

#include <ranges>

namespace fuail::motion {

namespace {

constexpr double standing_height = 0.035; // m: an ankle or toe this near its lowest may stand
constexpr double standing_speed = 0.45; // m/s, along the floor and if it moves no faster than this
constexpr double sole_height = 0.008;   // m: the skin this low at rest is the sole
constexpr double reach = 0.998;         // of a straight leg: the knee never locks

struct Joints {
    std::array<std::size_t, part_count> part{}; // the first joint of each part
    std::size_t spine_count = 0;
};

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

// Over the time from `from` to `to`, a value that eases from 0 to 1.
double ease(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

class Retargeting {
public:
    Retargeting(const Clip& clip, const avatar::BodyModel& model, const avatar::Shape& shape)
        : clip_(clip), model_(model), shape_(shape) {}

    std::optional<BodyMotion> run(const Mapping& mapping, Message& error) {
        if (const std::vector<Part> none = missing(clip_, mapping); !none.empty()) {
            error = {"motion.error.unmapped", {}};
            return std::nullopt;
        }
        for (const auto& [part, name] : mapping) {
            const auto at = std::ranges::find(clip_.bones, name, &Bone::name);
            if (at != clip_.bones.end()) {
                bone_[index(part)] = static_cast<std::size_t>(at - clip_.bones.begin());
            }
        }
        if (clip_.frames() == 0 || !measure_body() || !measure_recording()) {
            error = {"motion.error.skeleton", {}};
            return std::nullopt;
        }
        const std::size_t frames = clip_.frames();
        turns_.resize(frames);
        hips_.resize(frames);
        for (std::size_t f = 0; f < frames; ++f) {
            take_pose(f);
        }
        face_forward();
        find_floor();
        plant_feet();
        return finish();
    }

private:
    using Turns = std::vector<Quat>; // of each joint, away from the rest pose, in the body's axes

    [[nodiscard]] V3 head(std::size_t joint) const { return wide(shape_.heads[joint]); }
    [[nodiscard]] std::size_t joint(Part p) const { return joints_.part[index(p)]; }

    bool measure_body() {
        for (std::size_t p = 0; p < part_count; ++p) {
            const std::optional<std::size_t> j = model_.find_joint(joint_names[p]);
            if (!j) {
                return false;
            }
            joints_.part[p] = *j;
        }
        const auto frames = model_.rest_frames(shape_);
        if (!frames) {
            return false;
        }
        for (const Mat3& m : *frames) {
            rest_.push_back(from_matrix(m));
        }
        for (const std::string_view name : {"spine05", "spine04", "spine03", "spine02"}) {
            const std::optional<std::size_t> j = model_.find_joint(name);
            if (!j) {
                return false;
            }
            spine_.push_back(*j);
        }
        for (std::size_t side = 0; side < 2; ++side) {
            const std::size_t foot = joints_.part[index(Part::foot_left) + side];
            for (std::uint32_t v = 0; v < shape_.vertices.size(); ++v) {
                if (shape_.vertices[v].y < sole_height && belongs_to(v, foot)) {
                    soles_[side].push_back(v);
                }
            }
            if (soles_[side].empty()) {
                return false;
            }
            const std::uint32_t back = *std::ranges::min_element(
                soles_[side], {}, [&](std::uint32_t v) { return shape_.vertices[v].z; });
            const V3 toes = head(joints_.part[index(Part::toes_left) + side]);
            heel_[side] = {head(foot).x, 0.0, shape_.vertices[back].z};
            ball_[side] = {toes.x, 0.0, toes.z};
            leg_[side] = {size(head(joints_.part[index(Part::shin_left) + side]) -
                               head(joints_.part[index(Part::thigh_left) + side])),
                          size(head(foot) - head(joints_.part[index(Part::shin_left) + side]))};
        }
        return true;
    }

    // Whether the joint that moves a vertex most is `joint` or hangs from it.
    [[nodiscard]] bool belongs_to(std::uint32_t vertex, std::size_t joint) const {
        auto at = static_cast<std::int32_t>(model_.skin_joints()[vertex * model_.influences()]);
        while (at >= 0) {
            if (static_cast<std::size_t>(at) == joint) {
                return true;
            }
            at = model_.joints()[static_cast<std::size_t>(at)].parent;
        }
        return false;
    }

    [[nodiscard]] V3 rest_at(Part p) const { return wide(rest_pose_[*bone_[index(p)]].at); }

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
            ours += leg_[side][0] + leg_[side][1];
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
                align_[p] = between(head(joint(*to)) - head(joint(part)),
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
            if (bone_[p]) {
                const Quat away = pose[*bone_[p]].turn * inverse(rest_pose_[*bone_[p]].turn);
                want[p] = axes_ * away * inverse(axes_) * align_[p];
            }
        }
        const Quat hips = *want[index(Part::hips)];
        const Quat chest = want[index(Part::chest)].value_or(hips);
        const Quat neck = want[index(Part::neck)].value_or(chest);
        const Quat face = want[index(Part::head)].value_or(neck);

        std::vector<std::optional<Quat>> given(model_.joints().size());
        for (std::size_t p = 0; p < part_count; ++p) {
            given[joints_.part[p]] = want[p];
        }
        // The bend from hips to chest is shared out along the spine, and that of the neck.
        for (std::size_t k = 0; k < spine_.size(); ++k) {
            given[spine_[k]] = mix(
                hips, chest, static_cast<double>(k + 1) / static_cast<double>(spine_.size() + 1));
        }
        given[joint(Part::chest)] = chest;
        given[joint(Part::neck)] = mix(chest, neck, 0.5);
        if (const auto upper = model_.find_joint("neck03")) {
            given[*upper] = mix(neck, face, 0.5);
        }
        given[joint(Part::head)] = face;
        for (std::size_t side = 0; side < 2; ++side) {
            if (const std::optional<Quat>& toes = want[index(Part::toes_left) + side]) {
                for (const char digit : {'2', '3', '4', '5'}) {
                    const std::string name =
                        std::string("toe") + digit + "-1" + (side == 0 ? ".L" : ".R");
                    if (const auto j = model_.find_joint(name)) {
                        given[*j] = toes;
                    }
                }
            }
        }
        Turns& turns = turns_[f];
        turns.resize(given.size());
        for (std::size_t j = 0; j < given.size(); ++j) {
            const std::int32_t parent = model_.joints()[j].parent;
            turns[j] = given[j]     ? *given[j]
                       : parent < 0 ? Quat{}
                                    : turns[static_cast<std::size_t>(parent)];
        }
        const V3 middle = 0.5 * (wide(pose[*bone_[index(Part::thigh_left)]].at) +
                                 wide(pose[*bone_[index(Part::thigh_right)]].at));
        hips_[f] = scale_ * (axes_ * middle);
        for (std::size_t k = 0; k < paths_.size(); ++k) {
            if (const auto& bone = bone_[index(Part::foot_left) + k]) {
                paths_[k].push_back(scale_ * (axes_ * wide(pose[*bone].at)));
            }
        }
    }

    // Turned about the vertical to face +Z over the first second, and set above the origin.
    void face_forward() {
        const auto second = std::min(
            clip_.frames(), static_cast<std::size_t>(std::lround(1.0 / clip_.frame_time)) + 1);
        V3 front;
        for (std::size_t f = 0; f < second; ++f) {
            front = front + turns_[f][joint(Part::hips)] * V3{0, 0, 1};
        }
        const Quat back = about({0, 1, 0}, -std::atan2(front.x, front.z));
        const V3 start{hips_[0].x, 0.0, hips_[0].z};
        for (std::size_t f = 0; f < clip_.frames(); ++f) {
            for (Quat& q : turns_[f]) {
                q = normalised(back * q);
            }
            hips_[f] = back * (hips_[f] - start);
        }
    }

    // Every joint's head with the middle of the hip joints at hips_[f].
    [[nodiscard]] std::vector<V3> heads(std::size_t f) const {
        const Turns& turns = turns_[f];
        std::vector<V3> at(turns.size());
        for (std::size_t j = 0; j < at.size(); ++j) {
            const std::int32_t parent = model_.joints()[j].parent;
            if (parent < 0) {
                at[j] = head(j);
                continue;
            }
            const auto p = static_cast<std::size_t>(parent);
            at[j] = at[p] + turns[p] * (head(j) - head(p));
        }
        const V3 off =
            hips_[f] - 0.5 * (at[joint(Part::thigh_left)] + at[joint(Part::thigh_right)]);
        for (V3& v : at) {
            v = v + off;
        }
        return at;
    }

    // A foot's lowest point, and two points of its sole: under the back of the heel and under the
    // ball.
    struct Sole {
        V3 lowest;
        V3 heel;
        V3 ball;
    };
    [[nodiscard]] Sole sole(std::size_t f, std::size_t side, const std::vector<V3>& at) const {
        const std::size_t foot = joints_.part[index(Part::foot_left) + side];
        const auto carried = [&](V3 rest) {
            return at[foot] + turns_[f][foot] * (rest - head(foot));
        };
        Sole out{{0, 1e9, 0}, carried(heel_[side]), carried(ball_[side])};
        const std::size_t k = model_.influences();
        for (const std::uint32_t v : soles_[side]) {
            const V3 rest = wide(shape_.vertices[v]);
            V3 p;
            for (std::size_t i = v * k; i < (v + 1) * k; ++i) {
                const std::size_t j = model_.skin_joints()[i];
                p = p + static_cast<double>(model_.skin_weights()[i]) *
                            (at[j] + turns_[f][j] * (rest - head(j)));
            }
            if (p.y < out.lowest.y) {
                out.lowest = p;
            }
        }
        return out;
    }

    // The floor is where the lower foot mostly is.
    void find_floor() {
        std::vector<double> low;
        soles_at_.resize(clip_.frames());
        for (std::size_t f = 0; f < clip_.frames(); ++f) {
            const std::vector<V3> at = heads(f);
            for (std::size_t side = 0; side < 2; ++side) {
                soles_at_[f][side] = sole(f, side, at);
            }
            low.push_back(std::min(soles_at_[f][0].lowest.y, soles_at_[f][1].lowest.y));
        }
        const auto middle = low.begin() + static_cast<std::ptrdiff_t>(low.size() / 2);
        std::ranges::nth_element(low, middle);
        const V3 down{0.0, -*middle, 0.0};
        for (std::size_t f = 0; f < clip_.frames(); ++f) {
            hips_[f] = hips_[f] + down;
            for (Sole& s : soles_at_[f]) {
                for (V3* v : {&s.lowest, &s.heel, &s.ball}) {
                    *v = *v + down;
                }
            }
        }
    }

    // Which part of a foot stands in each frame, by the recording alone: its ankle or the ball of
    // its foot is about as low as it ever is and hardly moves. On this body the foot may be longer.
    enum class On : std::uint8_t { nothing, heel, ball };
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

    void plant_feet() {
        const std::size_t frames = clip_.frames();
        standing_.assign(frames, {});
        // How far each foot has to be moved.
        std::vector<std::array<V3, 2>> shift(frames);
        for (std::size_t side = 0; side < 2; ++side) {
            const std::vector<On> on = stands(side);
            for (std::size_t f = 0; f < frames; ++f) {
                standing_[f][side] = on[f] != On::nothing;
            }
            for (std::size_t f = 0; f < frames;) {
                if (!standing_[f][side]) {
                    ++f;
                    continue;
                }
                // One step: whichever part stands stays put, and the lowest part is on the floor.
                const std::size_t from = f;
                V3 along;
                V3 total;
                for (; f < frames && standing_[f][side]; ++f) {
                    if (f > from) {
                        V3 Sole::* const point = on[f] == On::ball ? &Sole::ball : &Sole::heel;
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
            const std::vector<V3> at = heads(f);
            for (std::size_t side = 0; side < 2; ++side) {
                const V3 hip = at[joints_.part[index(Part::thigh_left) + side]];
                const V3 ankle = at[joints_.part[index(Part::foot_left) + side]] + shift[f][side];
                const double length = reach * (leg_[side][0] + leg_[side][1]);
                const double across = std::hypot(ankle.x - hip.x, ankle.z - hip.z);
                const double most = std::sqrt(std::max(0.0, length * length - across * across));
                drop[f] = std::max(drop[f], hip.y - ankle.y - most);
            }
        }
        smooth(drop);
        for (std::size_t f = 0; f < frames; ++f) {
            const std::vector<V3> was = heads(f);
            hips_[f].y -= drop[f];
            for (std::size_t side = 0; side < 2; ++side) {
                bend_leg(f, side,
                         was[joints_.part[index(Part::foot_left) + side]] + shift[f][side]);
            }
        }
    }

    // Through the air a foot's shift eases from what it was to what it will be, but never puts the
    // foot below the floor.
    void carry_between(std::vector<std::array<V3, 2>>& shift, std::size_t side) const {
        const std::size_t frames = shift.size();
        std::optional<std::size_t> before;
        for (std::size_t f = 0; f < frames;) {
            if (standing_[f][side]) {
                before = f++;
                continue;
            }
            std::size_t after = f;
            while (after < frames && !standing_[after][side]) {
                ++after;
            }
            for (; f < after; ++f) {
                V3 s;
                if (before && after < frames) {
                    const double t = ease(static_cast<double>(f - *before) /
                                          static_cast<double>(after - *before));
                    s = (1.0 - t) * shift[*before][side] + t * shift[after][side];
                } else if (before) {
                    s = shift[*before][side];
                } else if (after < frames) {
                    s = shift[after][side];
                }
                s.y = std::max(s.y, -soles_at_[f][side].lowest.y);
                shift[f][side] = s;
            }
        }
    }

    // Never less than it was, and with no jerk: the most over a tenth of a second either side, then
    // the mean over as much.
    void smooth(std::vector<double>& values) const {
        const auto span = std::max<std::ptrdiff_t>(1, std::lround(0.1 / clip_.frame_time));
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
        const std::vector<V3> at = heads(f);
        const std::size_t thigh = joints_.part[index(Part::thigh_left) + side];
        const std::size_t shin = joints_.part[index(Part::shin_left) + side];
        const std::size_t foot = joints_.part[index(Part::foot_left) + side];
        const V3 hip = at[thigh];
        const double a = leg_[side][0];
        const double b = leg_[side][1];
        const V3 wanted = ankle - hip;
        const double far = std::clamp(size(wanted), std::abs(a - b) + 1e-4, reach * (a + b));
        const V3 line = unit(wanted);
        // The knee stands out from that line in front: as it did, or as the body faces.
        V3 out = at[shin] - hip;
        out = out - dot(out, line) * line;
        const V3 ahead = turns_[f][joint(Part::hips)] * V3{0, 0, 1};
        out = unit(out + 0.02 * (ahead - dot(ahead, line) * line));
        const double on_line = (a * a - b * b + far * far) / (2.0 * far);
        const V3 knee =
            hip + on_line * line + std::sqrt(std::max(0.0, a * a - on_line * on_line)) * out;
        const Quat turn_thigh = between(at[shin] - hip, knee - hip);
        const Quat turn_shin = between(at[foot] - at[shin], hip + far * line - knee);
        for (std::size_t j = thigh; j < turns_[f].size(); ++j) {
            for (std::size_t up = j;;) {
                if (up == foot) {
                    break;
                }
                if (up == shin || up == thigh) {
                    Quat& q = turns_[f][j];
                    q = normalised((up == shin ? turn_shin : turn_thigh) * q);
                    break;
                }
                const std::int32_t parent = model_.joints()[up].parent;
                if (parent < 0) {
                    break;
                }
                up = static_cast<std::size_t>(parent);
            }
        }
    }

    [[nodiscard]] BodyMotion finish() const {
        BodyMotion out;
        out.frame_time = clip_.frame_time;
        out.standing = standing_;
        for (std::size_t f = 0; f < clip_.frames(); ++f) {
            Stance stance;
            for (std::size_t j = 0; j < turns_[f].size(); ++j) {
                const std::int32_t parent = model_.joints()[j].parent;
                const Quat above =
                    parent < 0 ? Quat{} : turns_[f][static_cast<std::size_t>(parent)];
                stance.rotations.push_back(
                    to_matrix(inverse(rest_[j]) * inverse(above) * turns_[f][j] * rest_[j]));
            }
            // pose() turns the root about its own head, where it stays.
            stance.move = narrow(heads(f)[0] - head(0));
            out.frames.push_back(std::move(stance));
        }
        return out;
    }

    const Clip& clip_;
    const avatar::BodyModel& model_;
    const avatar::Shape& shape_;

    Joints joints_;
    std::vector<std::size_t> spine_; // from the lowest up, below the chest's own
    std::vector<Quat> rest_;         // each joint's own axes at rest
    std::array<std::vector<std::uint32_t>, 2> soles_;
    std::array<V3, 2> heel_; // of the soles, at rest
    std::array<V3, 2> ball_;
    std::array<std::array<double, 2>, 2> leg_{}; // thigh and shin of each leg, m

    std::array<std::optional<std::size_t>, part_count> bone_;
    std::vector<Placed> rest_pose_;
    Quat axes_;                          // from the file's axes to the body's
    double scale_ = 1.0;                 // from the file's unit to metres on this body
    std::array<Quat, part_count> align_; // from the body's rest to the recording's

    std::vector<Turns> turns_;             // of each frame
    std::vector<V3> hips_;                 // the middle of the hip joints
    std::array<std::vector<V3>, 4> paths_; // of the recording's ankles and toes, on its scale here
    std::vector<std::array<Sole, 2>> soles_at_; // before the feet are put right
    std::vector<std::array<bool, 2>> standing_;
};

} // namespace

std::optional<BodyMotion> retarget(const Clip& clip, const Mapping& mapping,
                                   const avatar::BodyModel& model, const avatar::Shape& shape,
                                   Message& error) {
    return Retargeting(clip, model, shape).run(mapping, error);
}

} // namespace fuail::motion
