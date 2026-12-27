// The walk in a project (FR-MOT-01 to 04, 07): its data, commands, stage and frame cache.
#include <fuail/core/commands.hpp>
#include <fuail/core/container.hpp>
#include <fuail/core/motion.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/runway.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

using namespace fuail;
using nlohmann::json;
using pattern::Document;

namespace {

void ok(Document& doc, const char* command, const json& args) {
    const std::optional<Message> failed = doc.run(command, args.dump());
    REQUIRE_MESSAGE(!failed, command, " ", failed->key);
}

std::string refused(Document& doc, const char* command, const json& args) {
    const std::optional<Message> failed = doc.run(command, args.dump());
    return failed ? failed->key : std::string();
}

std::vector<std::uint8_t> bytes_of(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// "100style_neutral.bvh" with its bones as the presets know them.
json recording_args() {
    Message error;
    const std::vector<std::uint8_t> bytes =
        bytes_of(std::filesystem::path(FUAIL_MOTION_CORPUS_DIR) / "100style_neutral.bvh");
    const std::optional<motion::Clip> clip = motion::read_motion(
        "a.bvh", {reinterpret_cast<const char*>(bytes.data()), bytes.size()}, error);
    json bones = json::object();
    const motion::Mapping known = motion::recognise(clip.value()).value();
    for (const auto& [part, bone] : known) {
        bones[std::string(motion::part_name(part))] = bone;
    }
    return {{"name", "My walk"}, {"file", "motion/walk.bvh"}, {"bones", bones}};
}

motion::Files recording_files() {
    return {{"motion/walk.bvh",
             bytes_of(std::filesystem::path(FUAIL_MOTION_CORPUS_DIR) / "100style_neutral.bvh")}};
}

struct TemporaryFile {
    std::filesystem::path path;
    explicit TemporaryFile(const char* name) : path(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove(path);
    }
    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;
    TemporaryFile(TemporaryFile&&) = delete;
    TemporaryFile& operator=(TemporaryFile&&) = delete;
    ~TemporaryFile() {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
};

// Cloth of three points beside the body. From the `sinks_at`-th step on, the first is inside the
// chest, unless the body is taken in smaller steps there.
class SinkingCloth final : public sim::ISolver {
public:
    explicit SinkingCloth(std::uint8_t sinks_at) : sinks_at_(sinks_at) {}

    void build(const sim::SimMesh& /*mesh*/, const sim::ElementParams& /*params*/,
               const sim::ConstraintSet& /*constraints*/) override {}
    void updateParams(std::span<const sim::ElementParamPatch> /*patches*/) override {}
    void updateConstraints(const sim::ConstraintSet& /*constraints*/) override {}
    void setColliders(const sim::ColliderSet& /*colliders*/) override {}
    void step(float /*dt*/, const sim::StepSettings& settings) override {
        ++state_[0];
        // At first with the body in one step, and from the next frame on in fewer than ten.
        if (state_[0] >= sinks_at_ && settings.body_steps < (state_[0] == sinks_at_ ? 2 : 10)) {
            state_[1] = 1;
        }
        body_steps.push_back(settings.body_steps);
    }
    void readPositions(std::span<sim::Vec3f> out) override {
        std::ranges::fill(out, sim::Vec3f{2.0F, 1.0F, 0.0F});
        if (state_[1] != 0) {
            out[0] = {0.0F, 1.2F, 0.0F};
        }
    }
    void writePositions(std::span<const sim::Vec3f> /*positions*/) override {}
    [[nodiscard]] std::vector<std::uint8_t> saveState() const override { return state_; }
    void restoreState(std::span<const std::uint8_t> state) override {
        state_.assign(state.begin(), state.end());
    }
    [[nodiscard]] sim::SolverStats stats() const override { return {}; }

    std::vector<int> body_steps{}; // of every step taken

private:
    std::uint8_t sinks_at_;
    std::vector<std::uint8_t> state_{0, 0}; // steps taken, sunk
};

} // namespace

TEST_CASE(
    "FR-MOT-04: a runway is walk out, turn, pose and walk back, and its steps can be changed") {
    Document doc({}, UuidSource(5));
    ok(doc, "motion.set_runway", {{"character", "graceful"}});
    const auto steps = [&doc] { return doc.project().motion.steps; };
    REQUIRE(steps().size() == 4);
    CHECK(steps()[0].clip == "walk_graceful");
    CHECK(steps()[1].clip == "turn_graceful");
    CHECK(steps()[1].seconds ==
          doctest::Approx(motion::library_clip("turn_graceful").value().length()));
    CHECK(steps()[2].clip == "stand_hands_on_hips");
    CHECK(steps()[3].clip == "walk_graceful");

    // One more, first; then to the end; shorter; and away.
    ok(doc, "motion.add_step", {{"clip", "stand_neutral"}, {"position", 0}});
    CHECK(steps()[0].clip == "stand_neutral");
    CHECK(steps()[0].seconds == 2.0);
    const std::string id = steps()[0].id.to_string();
    ok(doc, "motion.set_step", {{"step", id}, {"position", 4}, {"seconds", 1.5}});
    REQUIRE(steps().size() == 5);
    CHECK(steps()[4].clip == "stand_neutral");
    CHECK(steps()[4].seconds == 1.5);
    CHECK(refused(doc, "motion.set_step", {{"step", id}, {"position", 5}}) ==
          "command.error.bad_value");
    CHECK(refused(doc, "motion.set_step", {{"step", id}, {"repeats", true}}) ==
          "command.error.bad_value"); // the library knows which of its clips repeat
    ok(doc, "motion.delete_step", {{"step", id}});
    CHECK(steps().size() == 4);
    CHECK(refused(doc, "motion.delete_step", {{"step", id}}) == "command.error.not_found");

    ok(doc, "motion.set", {{"fps", 24}, {"fade_s", 0.25}});
    CHECK(doc.project().motion.fps == 24);
    CHECK(refused(doc, "motion.set", {{"fps", 29}}) == "project.error.bad_value");
    CHECK(refused(doc, "motion.set_runway", {{"character", "sleepy"}}) ==
          "command.error.bad_value");
    CHECK(refused(doc, "motion.add_step", json::object()) == "command.error.missing");

    while (doc.can_undo()) {
        doc.undo();
    }
    CHECK(doc.project().motion == pattern::Movement{});
}

TEST_CASE("FR-MOT-01, FR-MOT-02: a recording is kept in the project with its bones") {
    Document doc({}, UuidSource(6));
    ok(doc, "motion.import", recording_args());
    const std::string id = doc.project().motion.recordings.at(0).id.to_string();
    CHECK(refused(doc, "motion.add_step", {{"recording", id}}) == "command.error.missing");
    ok(doc, "motion.add_step", {{"recording", id}, {"seconds", 2.0}});
    ok(doc, "motion.set_step",
       {{"step", doc.project().motion.steps[0].id.to_string()}, {"from_s", 0.5}});

    // Saved with its file, and read back the same; a missing file is refused.
    Message error;
    const auto saved = pattern::write_container({doc.project(), recording_files()}, error);
    REQUIRE_MESSAGE(saved, error.key);
    const auto read = pattern::read_container(*saved, error);
    REQUIRE_MESSAGE(read, error.key);
    CHECK(read->project == doc.project());
    CHECK_FALSE(pattern::write_container({doc.project(), {}}, error));
    CHECK(error.key == "container.error.missing_file");

    // Without a needed bone it cannot be played, and the message names it.
    json bones = recording_args()["bones"];
    bones.erase("thigh_left");
    ok(doc, "motion.set_recording", {{"recording", id}, {"bones", bones}});
    CHECK_FALSE(motion::project_stage(doc.project(), recording_files(), error));
    CHECK(error.key == "motion.error.unmapped_in");
    CHECK(refused(doc, "motion.set_recording",
                  {{"recording", id}, {"bones", {{"tail", "Hips"}}}}) == "command.error.bad_value");

    // Its steps go with it.
    ok(doc, "motion.delete_recording", {{"recording", id}});
    CHECK(doc.project().motion == pattern::Movement{});
}

TEST_CASE("NFR-ENG-03: a schema 5 project reads with nothing to walk") {
    Document doc({}, UuidSource(7));
    json file = json::parse(pattern::to_json(doc.project()));
    file["schema"] = 5;
    Message error;
    CHECK_FALSE(pattern::from_json(file.dump(), error)); // schema 5 had no such key
    file.erase("motion");
    const auto read = pattern::from_json(file.dump(), error);
    REQUIRE_MESSAGE(read, error.key);
    CHECK(*read == doc.project());

    ok(doc, "motion.set_runway", {{"character", "stiff"}});
    json bad = json::parse(pattern::to_json(doc.project()));
    bad["motion"]["steps"][0]["clip"] = "walk_sleepy";
    CHECK_FALSE(pattern::from_json(bad.dump(), error));
    CHECK(error.key == "project.error.bad_reference");
}

TEST_CASE("FR-MOT-04: a recording that jumps is refused, with the place") {
    Document doc({}, UuidSource(8));
    ok(doc, "motion.import", recording_args());
    ok(doc, "motion.add_step",
       {{"recording", doc.project().motion.recordings[0].id.to_string()}, {"seconds", 1.5}});
    motion::Files files = recording_files();
    std::vector<std::uint8_t>& bytes = files.begin()->second;
    std::string text(bytes.begin(), bytes.end());
    std::size_t line = text.find('\n', text.find("Frame Time:")) + 1;
    for (int k = 0; k < 40; ++k) {
        if (k >= 30) { // some frames of it, 30 m away
            text.replace(line, text.find_first_of(" \t", line) - line, "3000");
        }
        line = text.find('\n', line) + 1;
    }
    bytes.assign(text.begin(), text.end());
    Message error;
    CHECK_FALSE(motion::project_stage(doc.project(), files, error));
    CHECK(error.key == "motion.error.jump");
}

TEST_CASE("FR-MOT-04, FR-MOT-07: a project's steps become a stage at its frame rate") {
    Document doc({}, UuidSource(8));
    Message error;
    CHECK_FALSE(motion::project_stage(doc.project(), {}, error));
    CHECK(error.key == "motion.error.no_steps");

    ok(doc, "motion.import", recording_args());
    ok(doc, "motion.add_step", {{"clip", "walk_neutral"}, {"seconds", 1.0}});
    ok(doc, "motion.add_step",
       {{"recording", doc.project().motion.recordings[0].id.to_string()}, {"seconds", 1.5}});
    ok(doc, "motion.set", {{"fps", 25}});
    const std::optional<motion::Stage> stage =
        motion::project_stage(doc.project(), recording_files(), error);
    REQUIRE_MESSAGE(stage, error.key);
    CHECK(stage->frame_time() == doctest::Approx(0.04));
    CHECK(stage->lead() >= 25);
    // It begins where the garment is draped.
    const sim::BodyMesh first = stage->body(0);
    const auto drape = sim::scene_body_mesh(doc.project().scene.body, {}, error);
    REQUIRE(drape);
    double apart = 0.0;
    for (std::size_t v = 0; v < first.positions.size(); v += 53) {
        apart = std::max(apart, std::hypot(double{first.positions[v].x} - drape->positions[v].x,
                                           double{first.positions[v].y} - drape->positions[v].y,
                                           double{first.positions[v].z} - drape->positions[v].z));
    }
    CHECK(apart < 0.002);

    // The key of a run follows what changes it, and not what it looks like.
    const std::uint64_t key = motion::run_key(doc.project(), recording_files());
    const std::uint64_t moves = motion::movement_key(doc.project(), recording_files());
    ok(doc, "background.add", {{"image", "a.png"}, {"origin", {0, 0}}, {"mm_per_pixel", 1.0}});
    CHECK(motion::run_key(doc.project(), recording_files()) == key);
    ok(doc, "piece.create_rectangle",
       {{"name", "P"}, {"origin", {0, 0}}, {"width", 10}, {"height", 10}});
    CHECK(motion::run_key(doc.project(), recording_files()) != key);
    CHECK(motion::movement_key(doc.project(), recording_files()) == moves);
    CHECK(motion::movement_key(doc.project(), {}) != moves);
}

TEST_CASE("FR-MOT-06: a cache keeps frames and states exactly, and forgets those after a restart") {
    const TemporaryFile file("fuail_cache_test.fucache");
    const std::string path = file.path.string();
    const motion::CacheInfo info{.garment = 1,
                                 .movement = 2,
                                 .made_from = 3,
                                 .vertices = 5,
                                 .frames = 40,
                                 .lead = 4,
                                 .fps = 24,
                                 .state_bytes = 7};
    const auto positions = [](std::size_t frame) {
        std::vector<sim::Vec3f> x(5);
        for (std::size_t v = 0; v < x.size(); ++v) {
            x[v] = {static_cast<float>(frame), static_cast<float>(v) / 3.0F, -0.1F};
        }
        return x;
    };
    const auto state = [](std::size_t frame) {
        return std::vector<std::uint8_t>(7, static_cast<std::uint8_t>(frame + 1));
    };
    Message error;
    {
        const auto cache = motion::FrameCache::create(path, info, error);
        REQUIRE_MESSAGE(cache, error.key);
        CHECK_FALSE(cache->append(positions(0), {})); // the first frame of a group has its state
        for (std::size_t f = 0; f < 33; ++f) {
            CHECK(cache->wants_state() == (f % 15 == 0));
            REQUIRE(cache->append(positions(f),
                                  cache->wants_state() ? state(f) : std::vector<std::uint8_t>{}));
        }
    }
    const auto cache = motion::FrameCache::open(path, error);
    REQUIRE_MESSAGE(cache, error.key);
    CHECK(cache->info() == info);
    CHECK(cache->recorded() == 33);
    std::vector<sim::Vec3f> x;
    for (const std::size_t f : {0U, 14U, 15U, 32U, 7U}) {
        REQUIRE(cache->read(f, x));
        CHECK(x == positions(f));
    }
    CHECK_FALSE(cache->read(33, x));
    CHECK(motion::FrameCache::restart_frame(29) == 15);
    CHECK(cache->state(29) == state(15));

    REQUIRE(cache->go_on_after(15, 9));
    CHECK(cache->recorded() == 16);
    CHECK(cache->info().made_from == 9);
    CHECK_FALSE(cache->read(16, x));
    REQUIRE(cache->append(positions(100), {}));
    REQUIRE(cache->read(16, x));
    CHECK(x == positions(100));

    // Damaged or cut short: an error, not a crash.
    const TemporaryFile bad("fuail_cache_bad.fucache");
    std::vector<std::uint8_t> bytes = bytes_of(file.path);
    for (const std::size_t size :
         {std::size_t{0}, std::size_t{20}, std::size_t{56}, std::size_t{400}}) {
        std::ofstream(bad.path, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(size));
        CHECK_FALSE(motion::FrameCache::open(bad.path.string(), error));
        CHECK(error.key == "motion.error.cache");
    }
    bytes[0] = 'X';
    std::ofstream(bad.path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    CHECK_FALSE(motion::FrameCache::open(bad.path.string(), error));
}

TEST_CASE(
    "FR-MOT-06: a frame in which the body goes through cloth is taken again in smaller steps") {
    Document doc(pattern::Project{}, UuidSource(11));
    ok(doc, "motion.add_step", {{"clip", "walk_neutral"}, {"seconds", 2.0}});
    Message error;
    const std::optional<motion::Stage> stage = motion::project_stage(doc.project(), {}, error);
    REQUIRE_MESSAGE(stage, error.key);
    sim::Model model;
    model.mesh.positions.resize(3);
    SinkingCloth cloth(3);
    const TemporaryFile file("fuail_sinking_test.fucache");
    const auto cache =
        motion::FrameCache::create(file.path.string(),
                                   {.vertices = 3,
                                    .frames = static_cast<std::uint32_t>(stage->frames()),
                                    .fps = 30,
                                    .state_bytes = 2},
                                   error);
    REQUIRE_MESSAGE(cache, error.key);
    motion::Run run(*stage, cloth, model, {}, *cache);
    REQUIRE(run.begin(error));
    for (int k = 0; k < 4; ++k) {
        REQUIRE(run.step(error));
    }
    // The third sank once and the fourth twice; what is kept is the last try.
    const auto [finer, finest] = motion::Carrier::finer_steps;
    CHECK(cloth.body_steps == std::vector<int>{1, 1, 1, finer, 1, finer, finest});
    CHECK(cache->recorded() == 5);
    std::vector<sim::Vec3f> x;
    for (std::size_t f = 0; f < 5; ++f) {
        REQUIRE(cache->read(f, x));
        CHECK(x[0].x == 2.0F);
    }
}
