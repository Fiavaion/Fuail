// Recorded movement: the readers against another program's reading of the same files, whose bone is
// whose, and the body's feet (FR-MOT-01, FR-MOT-02, NFR-QUAL-05; M6 criteria C1 to C3).
#include "../fuzz/mutator.hpp"

#include <fuail/core/motion.hpp>
#include <fuail/core/stage.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

using namespace fuail;
using namespace fuail::motion;

namespace {

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

Clip must_read(const std::string& name) {
    Message error;
    std::optional<Clip> clip =
        read_motion(name, read_file(std::filesystem::path(FUAIL_MOTION_CORPUS_DIR) / name), error);
    REQUIRE_MESSAGE(clip, error.key);
    return std::move(*clip);
}

double distance(Vec3 a, Vec3 b) {
    return std::hypot(double{a.x} - b.x, double{a.y} - b.y, double{a.z} - b.z);
}

struct Recording {
    std::string file;
    std::size_t bones; // of the skeleton
    std::size_t frames;
    double frame_time;
    double unit; // m
};
const std::vector<Recording> recordings{
    {"100style_neutral.bvh", 23, 240, 0.016667, 0.01},
    {"cmu_07_01.bvh", 31, 317, 0.0083333, 0.0254 / 0.45}, // the CMU recordings' own unit
    {"mixamo_names.fbx", 23, 240, 1.0 / 60.0, 0.01},
};

const std::map<std::string, std::map<std::string, float>> bodies{
    {"average", {}},
    {"tall", {{"height", 0.7F}, {"weight", 0.35F}}},
    {"short", {{"height", 0.35F}, {"weight", 0.7F}}},
};

const avatar::BodyModel& body_model() {
    static const avatar::BodyModel model = [] {
        std::string error;
        std::optional<avatar::BodyModel> m = avatar::BodyModel::builtin(error);
        REQUIRE_MESSAGE(m, error);
        return std::move(*m);
    }();
    return model;
}

avatar::Shape shaped(const std::map<std::string, float>& parameters) {
    std::vector<float> values = body_model().default_values();
    for (const auto& [name, value] : parameters) {
        values[body_model().find_parameter(name).value()] = value;
    }
    return body_model().shape(values).value();
}

// The skin that a foot carries, by its strongest joint.
std::vector<std::size_t> skin_of(const char* part) {
    const avatar::BodyModel& model = body_model();
    const std::size_t joint = model.find_joint(part).value();
    std::vector<bool> in(model.joints().size(), false);
    in[joint] = true;
    for (std::size_t j = joint + 1; j < in.size(); ++j) {
        in[j] = in[static_cast<std::size_t>(model.joints()[j].parent)];
    }
    std::vector<std::size_t> out;
    for (std::size_t v = 0; v < model.vertex_count(); ++v) {
        if (in[model.skin_joints()[v * model.influences()]]) {
            out.push_back(v);
        }
    }
    return out;
}

constexpr const char* small =
    "HIERARCHY\nROOT Hips\n{\n OFFSET 0 0 0\n CHANNELS 6 Xposition "
    "Yposition Zposition Zrotation Xrotation Yrotation\n JOINT Upper Arm\n"
    " {\n  OFFSET 0 10 0\n  CHANNELS 3 Zrotation Xrotation Yrotation\n"
    "  End Site\n  {\n   OFFSET 0 5 0\n  }\n }\n}\nMOTION\nFrames: 2\n"
    "Frame Time: 0.5\n0 0 0 0 0 0 0 0 0\n1 2 3 90 0 0 0 90 0\n";

} // namespace

TEST_CASE("FR-MOT-01: a BVH file's joints, by hand") {
    Message error;
    const std::optional<Clip> clip = read_motion("small.BVH", small, error);
    REQUIRE_MESSAGE(clip, error.key);
    REQUIRE(clip->bones.size() == 2);
    CHECK(clip->bones[1].name == "Upper Arm");
    CHECK(clip->bones[1].tip.has_value());
    CHECK(clip->length() == doctest::Approx(0.5));
    // The hips turned a quarter about Z: what was up now points along -X.
    const std::vector<Placed> last = at_time(*clip, 0.5);
    CHECK(distance(last[1].at, {-9, 2, 3}) < 1e-5);
    // Half-way the turn is half done, and times outside the clip are held to its ends.
    const std::vector<Placed> middle = at_time(*clip, 0.25);
    const float s = 10.0F * std::sqrt(0.5F);
    CHECK(distance(middle[1].at, {0.5F - s, 1.0F + s, 1.5F}) < 1e-5);
    CHECK(distance(at_time(*clip, 9.0)[1].at, last[1].at) < 1e-6);
    CHECK(distance(at_time(*clip, -9.0)[1].at, {0, 10, 0}) < 1e-6);
}

TEST_CASE("FR-MOT-01: every joint is where Blender puts it (M6 C1)") {
    for (const Recording& r : recordings) {
        CAPTURE(r.file);
        const Clip clip = must_read(r.file);
        CHECK(clip.frames() == r.frames);
        CHECK(clip.frame_time == doctest::Approx(r.frame_time).epsilon(1e-4));
        const auto expected = nlohmann::json::parse(
            read_file((std::filesystem::path(FUAIL_MOTION_CORPUS_DIR) / r.file)
                          .replace_extension(".expect.json")));
        double worst = 0.0;
        std::size_t checked = 0;
        for (const auto& [frame, joints] : expected["joints"].items()) {
            const std::vector<Placed> pose = at_time(clip, std::stod(frame) * clip.frame_time);
            CHECK(joints.size() == r.bones);
            for (const auto& [name, at] : joints.items()) {
                const auto bone = std::ranges::find(clip.bones, name, &Bone::name);
                REQUIRE_MESSAGE(bone != clip.bones.end(), name);
                worst = std::max(
                    worst, distance(pose[static_cast<std::size_t>(bone - clip.bones.begin())].at,
                                    {at[0].get<float>(), at[1].get<float>(), at[2].get<float>()}));
                ++checked;
            }
        }
        CHECK(checked == 4 * r.bones);
        CHECK(worst * r.unit < 1e-4);
    }
}

TEST_CASE("FR-MOT-01: files that are no recording are refused, with a reason") {
    const std::string good = small;
    const auto refused = [](const char* name, const std::string& bytes) {
        Message error;
        CHECK_FALSE(read_motion(name, bytes, error).has_value());
        return error.key;
    };
    CHECK(refused("a.txt", good) == "motion.error.type");
    CHECK(refused("bvh", good) == "motion.error.type");
    CHECK(refused("a.bvh", "") == "motion.error.not_bvh");
    CHECK(refused("a.bvh", good.substr(0, good.size() - 6)) == "motion.error.damaged");
    CHECK(refused("a.fbx", good) == "fbx.error.unreadable");
    std::string many = good;
    many.replace(many.find("Frames: 2"), 9, "Frames: 90000000");
    CHECK(refused("a.bvh", many) == "motion.error.too_large");
    // A figure that does not move.
    CHECK(refused("a.fbx", read_file(std::filesystem::path(FUAIL_AVATAR_CORPUS_DIR) /
                                     "static.fbx")) == "motion.error.still");
}

TEST_CASE("NFR-QUAL-05: 10,000 mutated BVH files never crash the reader (M6 C2)") {
    const std::string cmu =
        read_file(std::filesystem::path(FUAIL_MOTION_CORPUS_DIR) / "cmu_07_01.bvh");
    std::string few = cmu.substr(0, cmu.find("Frames:")) + "Frames: 2\n";
    const std::size_t rows = cmu.find("Frame Time");
    std::size_t end = rows;
    for (int line = 0; line < 3; ++line) {
        end = cmu.find('\n', end) + 1;
    }
    few += cmu.substr(rows, end - rows);
    const std::vector<std::string> seeds{small, few};
    fuzz::Mutator mutator(20261226);
    int accepted = 0;
    for (int i = 0; i < 10000; ++i) {
        Message error;
        const std::optional<Clip> clip = read_motion("x.bvh", mutator.next(seeds), error);
        if (!clip) {
            CHECK_FALSE(error.key.empty());
            continue;
        }
        ++accepted;
        for (const Placed& p : at_time(*clip, 0.3 * clip->length())) {
            CHECK(std::isfinite(p.at.x + p.at.y + p.at.z));
        }
    }
    CHECK(accepted > 200);
    MESSAGE("accepted " << accepted << " of 10000 mutated files");
}

TEST_CASE("FR-MOT-02: the presets are recognised, and a mapping file comes back the same") {
    const std::vector<std::string> chests{"Chest4", "Spine1", "mixamorig:Spine2"};
    for (std::size_t i = 0; i < recordings.size(); ++i) {
        CAPTURE(recordings[i].file);
        Clip clip = must_read(recordings[i].file);
        const std::optional<Mapping> mapping = recognise(clip);
        REQUIRE(mapping);
        CHECK(mapping->size() == part_count);
        CHECK(mapping->at(Part::chest) == chests[i]);
        Message error;
        CHECK(from_fubones(to_fubones(*mapping), error) == mapping);
        // Without a shin no preset fits.
        for (Bone& b : clip.bones) {
            if (b.name == mapping->at(Part::shin_left)) {
                b.name = "other";
            }
        }
        CHECK_FALSE(recognise(clip).has_value());
        CHECK(missing(clip, *mapping) == std::vector<Part>{Part::shin_left});
        CHECK_FALSE(retarget(clip, *mapping, body_model(), shaped({}), error).has_value());
        CHECK(error.key == "motion.error.unmapped");
    }
    const auto refused = [](const char* text) {
        Message error;
        CHECK_FALSE(from_fubones(text, error).has_value());
        return error.key;
    };
    CHECK(refused("{") == "motion.error.not_mapping");
    CHECK(refused(R"({"schema":1})") == "motion.error.not_mapping");
    CHECK(refused(R"({"schema":2,"bones":{}})") == "motion.error.mapping_schema");
    CHECK(refused(R"({"schema":1,"bones":{"tail":"x"}})") == "motion.error.mapping_part");
    CHECK(refused(R"({"schema":1,"bones":{"hips":3}})") == "motion.error.mapping_part");
}

TEST_CASE("FR-MOT-02: on bodies of three shapes the feet keep to the floor (M6 C3)") {
    const std::array<std::vector<std::size_t>, 2> skin{skin_of("foot.L"), skin_of("foot.R")};
    for (const Recording& r : recordings) {
        const Clip clip = must_read(r.file);
        const Mapping mapping = recognise(clip).value();
        // When each foot stands, by the recording alone: its toes' joint is low and hardly moves.
        std::array<std::vector<bool>, 2> stands;
        std::vector<std::vector<Placed>> poses;
        for (std::size_t f = 0; f < clip.frames(); ++f) {
            poses.push_back(at_time(clip, static_cast<double>(f) * clip.frame_time));
        }
        for (std::size_t side = 0; side < 2; ++side) {
            const std::string& toes = mapping.at(side == 0 ? Part::toes_left : Part::toes_right);
            const auto bone = static_cast<std::size_t>(
                std::ranges::find(clip.bones, toes, &Bone::name) - clip.bones.begin());
            stands[side].assign(clip.frames(), false);
            double floor = 1e9;
            for (std::size_t f = 1; f < clip.frames(); ++f) {
                floor = std::min(floor, double{poses[f][bone].at.y});
            }
            for (std::size_t f = 3; f + 2 < clip.frames(); ++f) {
                stands[side][f] = (poses[f][bone].at.y - floor) * r.unit < 0.03 &&
                                  distance(poses[f - 2][bone].at, poses[f + 2][bone].at) * r.unit /
                                          (4.0 * clip.frame_time) <
                                      0.2;
            }
        }
        for (const auto& [name, parameters] : bodies) {
            CAPTURE(r.file);
            CAPTURE(name);
            const avatar::Shape shape = shaped(parameters);
            Message error;
            const std::optional<BodyMotion> motion =
                retarget(clip, mapping, body_model(), shape, error);
            REQUIRE_MESSAGE(motion, error.key);
            REQUIRE(motion->frames.size() == clip.frames());
            double highest = 0.0; // of a standing foot's sole
            double lowest = 0.0;  // of either foot, ever
            double slide = 0.0;   // of the toes of a standing foot in one frame
            double jump = 0.0;    // of any joint, m/s
            double apart = 0.0;   // the forearms' slope against the recording's, radians
            std::array<std::optional<Vec3>, 2> stood;
            std::vector<Vec3> before;
            std::size_t standing = 0;
            for (std::size_t f = 1; f < clip.frames(); ++f) { // CMU's first is a calibration pose
                const Stance& stance = motion->frames[f];
                std::optional<avatar::Posed> posed = body_model().pose(shape, stance.rotations);
                REQUIRE(posed);
                for (std::vector<Vec3>* points : {&posed->vertices, &posed->heads}) {
                    for (Vec3& p : *points) {
                        p = {p.x + stance.move.x, p.y + stance.move.y, p.z + stance.move.z};
                    }
                }
                for (std::size_t side = 0; side < 2; ++side) {
                    double low = 1e9;
                    for (const std::size_t v : skin[side]) {
                        low = std::min(low, double{posed->vertices[v].y});
                    }
                    lowest = std::min(lowest, low);
                    if (!stands[side][f]) {
                        stood[side].reset();
                        continue;
                    }
                    ++standing;
                    highest = std::max(highest, low);
                    const Vec3 ball =
                        posed->heads
                            [body_model().find_joint(side == 0 ? "toe1-1.L" : "toe1-1.R").value()];
                    if (stood[side]) {
                        slide = std::max(slide, std::hypot(double{ball.x} - stood[side]->x,
                                                           double{ball.z} - stood[side]->z));
                    }
                    stood[side] = ball;
                }
                for (const auto& [from, to, elbow, wrist] :
                     {std::tuple{Part::forearm_left, Part::hand_left, "lowerarm01.L", "wrist.L"},
                      std::tuple{Part::forearm_right, Part::hand_right, "lowerarm01.R",
                                 "wrist.R"}}) {
                    const auto placed = [&](Part part) {
                        const auto bone =
                            std::ranges::find(clip.bones, mapping.at(part), &Bone::name);
                        return poses[f][static_cast<std::size_t>(bone - clip.bones.begin())].at;
                    };
                    const auto slope = [](Vec3 a, Vec3 b) {
                        return std::asin((double{b.y} - a.y) / distance(a, b));
                    };
                    apart = std::max(
                        apart,
                        std::abs(slope(placed(from), placed(to)) -
                                 slope(posed->heads[body_model().find_joint(elbow).value()],
                                       posed->heads[body_model().find_joint(wrist).value()])));
                }
                if (!before.empty()) {
                    for (std::size_t j = 0; j < before.size(); ++j) {
                        jump =
                            std::max(jump, distance(before[j], posed->heads[j]) / clip.frame_time);
                    }
                }
                before = posed->heads;
            }
            CAPTURE(slide);
            CAPTURE(jump);
            CAPTURE(apart);
            MESSAGE(r.file << " " << name << ": standing " << standing << ", sole up to "
                           << 1000 * highest << " mm, down to " << 1000 * lowest << " mm, slide "
                           << 1000 * slide << " mm a frame, fastest " << jump
                           << " m/s, forearms up to " << apart << " radians apart");
            CHECK(standing > clip.frames() / 4);
            CHECK(highest < 0.020);
            CHECK(lowest > -0.020);
            CHECK(slide / clip.frame_time < 0.25);
            // No joint is thrown about: none is much faster than the recording's fastest.
            double theirs = 0.0;
            for (std::size_t f = 2; f < clip.frames(); ++f) {
                for (std::size_t b = 0; b < clip.bones.size(); ++b) {
                    theirs = std::max(theirs, distance(poses[f - 1][b].at, poses[f][b].at) *
                                                  r.unit / clip.frame_time);
                }
            }
            CHECK(jump < 1.7 * theirs); // the tall body, and its longer feet, go further
            // An arm that has to clear this body's trunk is swung out from it; it keeps its bend.
            CHECK(apart < 0.45);
        }
    }
}

TEST_CASE(
    "FR-MOT-03: ten characters ship, each walk repeats without a jump, and each says whose it "
    "is (M6 C5)") {
    std::map<std::string, int> walks;
    for (const LibraryClip& c : library()) {
        CAPTURE(c.id);
        CHECK_FALSE(c.style.empty());
        CHECK_FALSE(c.author.empty());
        CHECK((c.licence == "CC-BY-4.0" || c.licence == "CC0-1.0"));
        const std::optional<Clip> clip = library_clip(c.id);
        REQUIRE(clip);
        CHECK(clip->frame_time == doctest::Approx(1.0 / 30.0).epsilon(1e-4));
        const std::optional<Mapping> mapping = recognise(*clip);
        REQUIRE(mapping);
        if (c.kind == ClipKind::turn) {
            continue;
        }
        walks[c.character] += c.kind == ClipKind::walk ? 1 : 0;
        // The last frame against the first, taken as far on as the hips are; cm.
        const std::vector<Placed> first = at_time(*clip, 0.0);
        const std::vector<Placed> last = at_time(*clip, clip->length());
        const Vec3 on{last[0].at.x - first[0].at.x, 0.0F, last[0].at.z - first[0].at.z};
        CHECK(std::abs(on.x) < 0.1);
        CHECK((c.kind == ClipKind::walk) == (on.z > 30.0F));
        for (std::size_t b = 0; b < first.size(); ++b) {
            CHECK(distance(last[b].at,
                           {first[b].at.x + on.x, first[b].at.y, first[b].at.z + on.z}) < 0.1);
            const Quat p = first[b].turn;
            const Quat q = last[b].turn;
            CHECK(std::abs(p.w * q.w + p.x * q.x + p.y * q.y + p.z * q.z) >
                  std::cos(0.5 * 0.2 * 3.14159 / 180.0));
        }
    }
    for (const char* character : {"neutral", "confident", "pompous", "introverted", "hurried",
                                  "elderly", "stiff", "graceful", "elated", "angry"}) {
        CHECK(walks[character] == 1);
    }
    CHECK_FALSE(library_clip("walk_backwards").has_value());
}

TEST_CASE("FR-MOT-04: out, a turn, a pose and back, with the feet on the floor (M6 C6)") {
    const std::array<std::vector<std::size_t>, 2> skin{skin_of("foot.L"), skin_of("foot.R")};
    const Clip stand = library_clip("stand_hands_on_hips").value();
    const Mapping mapping = recognise(stand).value();
    const avatar::Shape shape = shaped({});
    for (const LibraryClip& c : library()) {
        if (c.kind != ClipKind::walk) {
            continue;
        }
        CAPTURE(c.id);
        const Clip walk = library_clip(c.id).value();
        const Clip turn = library_clip("turn_" + c.character).value();
        Timeline t;
        t.steps = {
            {.clip = &walk, .mapping = &mapping, .repeats = true, .seconds = 4.0},
            {.clip = &stand, .mapping = &mapping, .repeats = true, .seconds = 2.0},
            {.clip = &turn, .mapping = &mapping, .seconds = turn.length()},
            {.clip = &walk, .mapping = &mapping, .repeats = true, .seconds = 4.0},
        };
        Message error;
        const std::optional<BodyMotion> motion = perform(t, body_model(), shape, {}, error);
        REQUIRE_MESSAGE(motion, error.key);
        double highest = 0.0;
        double lowest = 0.0;
        double slide = 0.0; // m/s, of the slower of heel and ball of a standing foot
        double fastest = 0.0;
        std::vector<Vec3> before;
        for (std::size_t f = 0; f < motion->frames.size(); ++f) {
            const Stance& stance = motion->frames[f];
            std::optional<avatar::Posed> posed = body_model().pose(shape, stance.rotations);
            REQUIRE(posed);
            for (std::vector<Vec3>* points : {&posed->vertices, &posed->heads}) {
                for (Vec3& p : *points) {
                    p = {p.x + stance.move.x, p.y + stance.move.y, p.z + stance.move.z};
                }
            }
            for (std::size_t side = 0; side < 2; ++side) {
                double low = 1e9;
                for (const std::size_t v : skin[side]) {
                    low = std::min(low, double{posed->vertices[v].y});
                }
                lowest = std::min(lowest, low);
                if (!motion->standing[f][side]) {
                    continue;
                }
                highest = std::max(highest, low);
                if (f > 0 && motion->standing[f - 1][side]) {
                    double least = 1e9;
                    for (const std::size_t v : skin[side]) {
                        least = std::min(least, distance(posed->vertices[v], before[v]));
                    }
                    slide = std::max(slide, least / motion->frame_time);
                }
            }
            if (!before.empty()) {
                for (std::size_t v = 0; v < before.size(); ++v) {
                    fastest = std::max(fastest, distance(before[v], posed->vertices[v]) /
                                                    motion->frame_time);
                }
            }
            before = std::move(posed->vertices);
        }
        const Vec3 end = motion->frames.back().move;
        const Vec3 start = motion->frames.front().move;
        MESSAGE(c.id << ": " << motion->frames.size() << " frames, sole " << 1000 * lowest << " to "
                     << 1000 * highest << " mm, slide " << slide << " m/s, fastest " << fastest
                     << " m/s, ends " << end.x - start.x << ", " << end.z - start.z);
        CHECK(highest < 0.020);
        CHECK(lowest > -0.020);
        CHECK(slide < 0.25);
        CHECK(fastest < 9.0);
    }
}

TEST_CASE("FR-MOT-02, FR-MOT-03: a hand held up before the trunk leaves room for cloth there, and "
          "below the fullest part as much as there (M6 C7)") {
    std::vector<bool> off_trunk(body_model().vertex_count(), false);
    for (const char* part : {"upperarm01.L", "upperarm01.R", "neck01"}) {
        for (const std::size_t v : skin_of(part)) {
            off_trunk[v] = true;
        }
    }
    const std::array<std::vector<std::size_t>, 2> hands{skin_of("wrist.L"), skin_of("wrist.R")};
    const auto joint = [](const char* name) { return body_model().find_joint(name).value(); };
    const avatar::Shape shape = shaped({});
    std::size_t held_up = 0; // hand and frame
    for (const LibraryClip& c : library()) {
        if (c.kind != ClipKind::walk) {
            continue;
        }
        CAPTURE(c.id);
        const Clip walk = library_clip(c.id).value();
        Message error;
        const std::optional<BodyMotion> motion =
            retarget(walk, recognise(walk).value(), body_model(), shape, error);
        REQUIRE(motion);
        double least = 1.0; // m
        for (std::size_t f = 0; f < motion->frames.size(); f += 3) {
            const std::optional<avatar::Posed> posed =
                body_model().pose(shape, motion->frames[f].rotations);
            REQUIRE(posed);
            const Vec3 left = posed->heads[joint("upperarm01.L")];
            const Vec3 right = posed->heads[joint("upperarm01.R")];
            const double wide = std::hypot(double{left.x} - right.x, double{left.z} - right.z);
            const double ax = (double{left.x} - right.x) / wide; // to the left, along the floor
            const double az = (double{left.z} - right.z) / wide;
            const auto across = [&](Vec3 p) { return ax * p.x + az * p.z; };
            const auto ahead = [&](Vec3 p) { return ax * p.z - az * p.x; };
            for (std::size_t side = 0; side < 2; ++side) {
                const Vec3 elbow = posed->heads[joint(side == 0 ? "lowerarm01.L" : "lowerarm01.R")];
                const Vec3 wrist = posed->heads[joint(side == 0 ? "wrist.L" : "wrist.R")];
                if (wrist.y < elbow.y) {
                    continue;
                }
                bool before = false;
                for (const std::size_t h : hands[side]) {
                    const Vec3 hand = posed->vertices[h];
                    for (std::size_t v = 0; v < off_trunk.size(); ++v) {
                        const Vec3 p = posed->vertices[v];
                        if (!off_trunk[v] && p.y > hand.y - 0.005F &&
                            std::abs(across(p) - across(hand)) < 0.005) {
                            least = std::min(least, ahead(hand) - ahead(p));
                            before = true;
                        }
                    }
                }
                held_up += before ? 1 : 0;
            }
        }
        MESSAGE(c.id << ": a hand held up is " << 1000 * least << " mm before the trunk");
        CHECK(least > 0.010);
    }
    CHECK(held_up > 0);
}

TEST_CASE("FR-MOT-05: from the drape pose to the first frame no joint moves faster than 1.5 m/s "
          "against the hips, and the feet keep to the floor (M6 C7)") {
    const avatar::BodyModel& model = body_model();
    const Clip clip = must_read("100style_neutral.bvh");
    const Mapping mapping = recognise(clip).value();
    const std::size_t hips = model.find_joint("root").value();
    for (const auto& [name, parameters] : bodies) {
        CAPTURE(name);
        const avatar::Shape shape = shaped(parameters);
        for (const std::string pose : {"a", "t", "relaxed"}) {
            CAPTURE(pose);
            const std::vector<Mat3> drape = model.pose_rotations(pose).value();
            Timeline t;
            t.steps = {{.clip = &clip, .mapping = &mapping, .seconds = 1.0}};
            Message error;
            const std::optional<BodyMotion> with = perform(t, model, shape, drape, error);
            const std::optional<BodyMotion> without = perform(t, model, shape, {}, error);
            REQUIRE(with);
            REQUIRE(without);
            CHECK(without->lead == 0);
            REQUIRE(with->lead >= 30);
            // It sets off from rest: half a second later than it would at full pace.
            REQUIRE(with->frames.size() == with->lead + without->frames.size() + 15);
            // It starts in the very pose the garment was draped in.
            CHECK(distance(with->frames[0].move, {}) < 1e-5);
            const std::vector<Vec3> start = model.pose(shape, drape)->heads;
            const std::vector<Vec3> first = model.pose(shape, with->frames[0].rotations)->heads;
            double apart = 0.0;
            for (std::size_t j = 0; j < start.size(); ++j) {
                apart = std::max(apart, distance(start[j], first[j]));
            }
            CHECK(apart < 1e-4);
            double fastest = 0.0;
            double floor = 0.0;
            std::vector<Vec3> before;
            for (std::size_t f = 0; f <= with->lead; ++f) {
                const Stance& s = with->frames[f];
                const avatar::Posed posed = model.pose(shape, s.rotations).value();
                float low = 1e9F;
                for (const Vec3& v : posed.vertices) {
                    low = std::min(low, v.y + s.move.y);
                }
                floor = std::max(floor, std::abs(double{low}));
                std::vector<Vec3> now = posed.heads;
                for (Vec3& v : now) {
                    v = {v.x - posed.heads[hips].x, v.y - posed.heads[hips].y,
                         v.z - posed.heads[hips].z};
                }
                for (std::size_t j = 0; j < before.size(); ++j) {
                    fastest = std::max(fastest, distance(before[j], now[j]) / with->frame_time);
                }
                before = std::move(now);
            }
            CHECK(fastest < 1.5);
            CHECK(floor < 0.008); // the poses themselves are up to 7.4 mm off it
            // No jerk where the walk begins: the body never gains more than 0.4 g over a fifth of
            // a second.
            double most = 0.0;
            for (std::size_t f = 6; f + 6 < with->frames.size(); ++f) {
                const Vec3 a = with->frames[f - 6].move;
                const Vec3 b = with->frames[f].move;
                const Vec3 c = with->frames[f + 6].move;
                most = std::max(
                    most, std::hypot(double{a.x} - 2.0 * b.x + c.x, double{a.z} - 2.0 * b.z + c.z) /
                              0.04);
            }
            CHECK(most < 4.0);
        }
    }
}

TEST_CASE("FR-MOT-06: a body in axes that travel with it, and what those axes add to gravity") {
    const Clip clip = must_read("100style_neutral.bvh");
    const Mapping mapping = recognise(clip).value();
    const avatar::Shape shape = shaped({});
    Timeline t;
    t.steps = {{.clip = &clip, .mapping = &mapping, .seconds = 3.0}};
    Message error;
    const BodyMotion motion =
        perform(t, body_model(), shape, body_model().pose_rotations("a").value(), error).value();
    const Stage stage(body_model(), shape, motion);
    REQUIRE(stage.frames() == motion.frames.size());
    CHECK(stage.lead() == motion.lead);

    // Put back where the axes stand, the body is where the motion has it; in them it goes nowhere.
    const std::size_t root = body_model().find_joint("root").value();
    for (const std::size_t f : {std::size_t{0}, stage.lead(), stage.frames() - 1}) {
        const Stance& s = motion.frames[f];
        const avatar::Posed posed = body_model().pose(shape, s.rotations).value();
        const sim::BodyMesh body = stage.body(f);
        const Vec3 from = stage.origin(f);
        double apart = 0.0;
        for (std::size_t v = 0; v < posed.vertices.size(); v += 97) {
            const Vec3 world{posed.vertices[v].x + s.move.x, posed.vertices[v].y + s.move.y,
                             posed.vertices[v].z + s.move.z};
            const sim::Vec3f p = body.positions[v];
            apart = std::max(apart, distance(world, {p.x + from.x, p.y, p.z + from.z}));
        }
        CHECK(apart < 1e-5);
        CHECK(std::hypot(posed.heads[root].x + s.move.x - from.x,
                         posed.heads[root].z + s.move.z - from.z) < 0.25);
    }
    CHECK(distance(stage.origin(stage.frames() - 1), {}) > 1.0);

    // A thing left lying on the floor, which only that pull moves, stays where it is on the floor.
    double x = -double{stage.origin(0).x};
    double z = -double{stage.origin(0).z};
    double vx = 0.0;
    double vz = 0.0;
    double strayed = 0.0;
    const double h = stage.frame_time();
    for (std::size_t f = 1; f < stage.frames(); ++f) {
        vx += h * stage.pull(f).x;
        vz += h * stage.pull(f).z;
        x += h * vx;
        z += h * vz;
        strayed = std::max(strayed, std::hypot(x + stage.origin(f).x, z + stage.origin(f).z));
    }
    CHECK(strayed < 1e-3);
}
