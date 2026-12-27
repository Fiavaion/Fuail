// The walk in the app, headless (M6 criteria C4, C6, C8, C10; FR-MOT-03 to 07): steps and
// recordings through the editor, a small garment taken through a short walk on a worker thread,
// stopped, gone on with, looked at frame by frame, left for the drape, and found again beside the
// saved project; and where the cameras stand.
#include "editor/camera.hpp"
#include "editor/drape.hpp"
#include "editor/editor.hpp"
#include "editor/movement.hpp"
#include "editor/usd_job.hpp"
#include "editor/walk.hpp"

#include <fuail/core/motion.hpp>
#include <fuail/core/runway.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <thread>
#include <vector>

using namespace fuail;
using namespace fuail::app::editor;

namespace {

ActiveSolver cpu_solver(const pattern::Project&, const sim::Model& model) {
    ActiveSolver out;
    out.solver = sim::make_cpu_solver();
    out.solver->build(model.mesh, model.params, model.constraints);
    return out;
}

// A square of cloth laid over the body's head, at Draft quality.
void lay_cloth(Editor& editor) {
    pattern::Piece piece;
    UuidSource ids;
    piece.id = ids.next();
    piece.name = "Cloth";
    for (const pattern::Vec2 p :
         {pattern::Vec2{0.0, 0.0}, {300.0, 0.0}, {300.0, 300.0}, {0.0, 300.0}}) {
        pattern::Node node;
        node.id = ids.next();
        node.position = p;
        piece.outline.push_back(node);
    }
    REQUIRE(editor.add_pattern({piece}));
    pattern::Placement place;
    place.piece = editor.project().pieces[0].id;
    place.position_mm = {0.0, 1868.0, 0.0};
    place.rotation_deg = {-90.0, 0.0, 0.0};
    REQUIRE(editor.place_piece(place));
    REQUIRE(editor.set_simulation(pattern::Quality::draft, pattern::SolverChoice::cpu));
}

// Window frames until `done`, or ten minutes: a guard against hanging, not a time to keep.
template <class Done>
bool until(Walk& walk, const Editor& editor, Drape& drape, const Done& done) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(10);
    while (!done()) {
        if (std::chrono::steady_clock::now() > end) {
            return false;
        }
        drape.sync(editor.project(), editor.files());
        drape.advance();
        walk.update(editor, drape, 0.0);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

double size(Vec3d v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

} // namespace

TEST_CASE("FR-MOT-04: the steps of a walk through the editor") {
    Editor editor;
    REQUIRE(editor.set_runway("graceful"));
    REQUIRE(editor.project().motion.steps.size() == 4);
    CHECK(editor.project().motion.steps[1].clip == "turn_graceful");
    CHECK_FALSE(editor.set_runway("nobody"));
    CHECK(editor.status());

    pattern::MotionStep step = editor.project().motion.steps[0];
    step.seconds = 1.5;
    REQUIRE(editor.set_step(step));
    REQUIRE(editor.add_step("walk_angry"));
    const Uuid added = editor.project().motion.steps.back().id;
    REQUIRE(editor.move_step(added, 0));
    CHECK(editor.project().motion.steps[0].id == added);
    CHECK(editor.project().motion.steps[1].seconds == 1.5);
    REQUIRE(editor.delete_step(added));
    REQUIRE(editor.set_movement(0.8, 25));
    CHECK(editor.project().motion.fps == 25);
    CHECK(editor.project().motion.steps.size() == 4);
    while (editor.can_undo()) {
        editor.undo();
    }
    CHECK(editor.project().motion == pattern::Movement{});
}

TEST_CASE("FR-MOT-01, FR-MOT-02: a recording brought into the project, with its bones") {
    const std::string corpus = FUAIL_MOTION_CORPUS_DIR;
    Editor editor;
    REQUIRE(editor.import_recording(corpus + "/cmu_07_01.bvh"));
    const pattern::Recording got = editor.project().motion.recordings.at(0);
    CHECK(got.file == "motion/cmu_07_01.bvh");
    const std::optional<RecordingFacts> facts = recording_facts(got, editor.files());
    REQUIRE(facts);
    CHECK(facts->seconds > 0.0);
    CHECK(parts_missing(got, *facts).empty()); // recognised

    std::map<std::string, std::string> fewer = got.bones;
    fewer.erase("shin_left");
    REQUIRE(editor.set_recording_bones(got.id, fewer));
    CHECK(parts_missing(editor.project().motion.recordings[0], *facts) ==
          std::vector{motion::Part::shin_left});

    // Its mapping, saved and read back.
    const std::string file = std::string(FUAIL_TEST_WORK_DIR) + "/walk_test.fubones";
    REQUIRE_FALSE(write_bones(file, got));
    Message error;
    const auto read = read_bones(file, error);
    std::filesystem::remove(file);
    REQUIRE(read);
    CHECK(*read == got.bones);
    CHECK_FALSE(read_bones(file, error));
    CHECK(error.key == "app.file.error.read");

    // Deleting it takes its steps too, and a saved project no longer holds its file.
    REQUIRE(editor.add_step(got.id, facts->seconds));
    REQUIRE(editor.delete_recording(got.id));
    CHECK(editor.project().motion.steps.empty());
    const std::string saved = std::string(FUAIL_TEST_WORK_DIR) + "/walk_recording.fuail";
    REQUIRE_FALSE(editor.save(saved));
    Editor again;
    REQUIRE_FALSE(again.open(saved));
    CHECK(again.files().empty());
    std::filesystem::remove(saved);

    // Bones named in another character set than UTF-8 (NFR-QUAL-05).
    std::ifstream in(corpus + "/cmu_07_01.bvh", std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), {}};
    for (std::size_t at = 0; (at = text.find("LeftUpLeg", at)) != std::string::npos;) {
        text.replace(at, 9, "J\xF6rg:Bein");
    }
    const std::string german = std::string(FUAIL_TEST_WORK_DIR) + "/walk_german.bvh";
    std::ofstream(german, std::ios::binary) << text;
    CHECK(editor.import_recording(german));
    std::filesystem::remove(german);
    REQUIRE(editor.project().motion.recordings.size() == 1);
    const Uuid id = editor.project().motion.recordings[0].id;
    CHECK(editor.set_recording_bones(id, {{"thigh_left", "J\u00F6rg:Bein"}}));

    CHECK_FALSE(editor.import_recording(corpus + "/no_such_file.bvh"));
    CHECK(editor.status()->key == "app.file.error.read");
}

TEST_CASE("FR-MOT-05, FR-MOT-06: a walk is simulated, stopped, gone on with, watched and kept") {
    const std::string project = std::string(FUAIL_TEST_WORK_DIR) + "/walk_test.fuail";
    const std::string cache = std::string(FUAIL_TEST_WORK_DIR) + "/walk_test.fucache";
    std::filesystem::remove(cache);
    Editor editor;
    lay_cloth(editor);
    REQUIRE(editor.add_step("walk_neutral"));
    pattern::MotionStep step = editor.project().motion.steps[0];
    step.seconds = 0.5;
    REQUIRE(editor.set_step(step));
    REQUIRE_FALSE(editor.save(project));

    Drape drape;
    {
        Walk walk;
        drape.sync(editor.project(), editor.files());
        walk.update(editor, drape, 0.0);
        CHECK_FALSE(walk.simulate(editor, drape, cpu_solver)); // not draped yet
        CHECK(walk.error()->key == "app.walk.error.not_draped");

        REQUIRE(drape.play(cpu_solver));
        REQUIRE(until(walk, editor, drape, [&] { return drape.stats()->simulated_s > 0.3; }));
        REQUIRE(walk.simulate(editor, drape, cpu_solver));
        CHECK(drape.state() == DrapeState::paused);
        const std::vector<sim::Vec3f> draped = drape.positions();
        REQUIRE(until(walk, editor, drape, [&] { return walk.recorded() >= 18; }));
        walk.stop();
        REQUIRE(until(walk, editor, drape, [&] { return !walk.working(); }));
        CHECK_FALSE(walk.error());
        const std::size_t first_part = walk.recorded();
        CHECK(first_part < walk.frames());
        CHECK(walk.viewing()); // it was shown as it went

        walk.seek(first_part);
        REQUIRE(walk.simulate_from_here(editor, drape, cpu_solver));
        REQUIRE(until(walk, editor, drape, [&] { return !walk.working(); }));
        CHECK_FALSE(walk.error());
        REQUIRE(walk.recorded() == walk.frames());
        CHECK(walk.kept());
        CHECK_FALSE(walk.stale());

        // As USD, every frame of it (FR-EXP-03); stopped at once, no file.
        const std::string usd = std::string(FUAIL_TEST_WORK_DIR) + "/walk_test.usda";
        UsdJob job;
        job.start(drape, &walk, editor.files(), true, {}, usd);
        CHECK(walk.busy()); // its frames may not be made anew under it
        CHECK_FALSE(walk.simulate(editor, drape, cpu_solver));
        CHECK(walk.error()->key == "app.walk.in_use");
        job.stop();
        CHECK_FALSE(walk.busy());
        CHECK_FALSE(std::filesystem::exists(usd));
        // Stopped over an older file, that file stays.
        std::ofstream(usd) << "older";
        job.start(drape, &walk, editor.files(), true, {}, usd);
        job.stop();
        CHECK(std::filesystem::file_size(usd) == 5);
        CHECK_FALSE(std::filesystem::exists(usd + ".partial"));
        job.start(drape, &walk, editor.files(), true, {}, usd);
        std::optional<UsdJob::Result> made;
        REQUIRE(until(walk, editor, drape, [&] { return (made = job.finished()).has_value(); }));
        CHECK_FALSE(made->error);
        CHECK(made->path == usd);
        CHECK(job.done() == doctest::Approx(1.0));
        std::ifstream in(usd, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        in.close();
        std::filesystem::remove(usd);
        CHECK(text.find("endTimeCode = " + std::to_string(walk.frames()) + "\n") !=
              std::string::npos);
        CHECK(text.find("def Mesh \"Body\"") != std::string::npos);

        // The first frame is the drape; the last is further down the room.
        walk.seek(0);
        walk.update(editor, drape, 0.0);
        REQUIRE(drape.elsewhere());
        double apart = size(walk.at());
        for (std::size_t v = 0; v < draped.size(); ++v) {
            const sim::Vec3f& a = drape.positions()[v];
            const sim::Vec3f& b = draped[v];
            apart = std::max(apart, size({a.x - b.x, a.y - b.y, a.z - b.z}));
        }
        CHECK(apart < 1e-6);
        walk.seek(walk.frames());
        walk.update(editor, drape, 0.0);
        CHECK(walk.frame() == walk.frames() - 1);
        CHECK(walk.at().z > 0.2);
        CHECK(drape.positions() != draped);

        // Played at half speed: a frame of it every other frame's time.
        walk.speed = 0.5;
        walk.seek(4);
        walk.play();
        walk.update(editor, drape, 4.0 * walk.frame_time());
        CHECK(walk.frame() == 6);
        walk.loop = false;
        walk.update(editor, drape, 100.0);
        CHECK(walk.frame() == walk.frames() - 1);
        CHECK_FALSE(walk.playing());

        // Another fabric makes the frames old; they can still be watched, and a new shape cannot.
        REQUIRE(editor.add_preset_fabric("denim", "Denim"));
        drape.sync(editor.project(), editor.files());
        walk.update(editor, drape, 0.0);
        CHECK(walk.stale());
        CHECK(walk.viewing());
        CHECK(drape.elsewhere());
        editor.undo();
        walk.leave(drape);
        CHECK(drape.positions() == draped);
        CHECK_FALSE(walk.viewing());
    }

    // Opened again, the frames are there.
    Editor again;
    REQUIRE_FALSE(again.open(project));
    Drape fresh;
    Walk walk;
    REQUIRE(until(walk, again, fresh, [&] { return walk.available(); }));
    CHECK(walk.recorded() == walk.frames());
    walk.play();
    walk.update(again, fresh, 0.0);
    CHECK(fresh.elsewhere());
    REQUIRE(again.set_simulation(pattern::Quality::normal, pattern::SolverChoice::cpu)); // remeshed
    fresh.sync(again.project(), again.files());
    walk.update(again, fresh, 0.0);
    CHECK_FALSE(walk.available());
    CHECK_FALSE(fresh.elsewhere());

    // Saved under another name, the frames go along (and are there for a share that is only for
    // reading).
    const std::string other = std::string(FUAIL_TEST_WORK_DIR) + "/walk_other.fuail";
    const std::string beside = std::string(FUAIL_TEST_WORK_DIR) + "/walk_other.fucache";
    REQUIRE_FALSE(again.save(other));
    walk.update(again, fresh, 0.0);
    CHECK(std::filesystem::exists(beside));
    CHECK(walk.recorded() == walk.frames());
    std::filesystem::permissions(beside, std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::remove);
    {
        Message error;
        CHECK(motion::FrameCache::open(beside, error));
    }
    std::filesystem::permissions(beside, std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::add);

    // A walk of a project with no file is kept only while it is open.
    again.new_project();
    fresh.sync(again.project(), again.files());
    walk.update(again, fresh, 0.0);
    CHECK(walk.recorded() == 0);
    std::filesystem::remove(project);
    std::filesystem::remove(cache);
    std::filesystem::remove(other);
    std::filesystem::remove(beside);
}

TEST_CASE("FR-MOT-07: the cameras of a walk") {
    const std::array<Vec3d, 2> ground{Vec3d{-0.2, 0.0, 0.0}, Vec3d{0.2, 0.0, 5.0}};
    const Vec3d from{0.0, 0.0, 2.0};
    const Vec3d to{0.1, 0.0, 2.4};
    OrbitCamera camera;
    camera.look_from({1.0, 2.0, 5.0}, {0.0, 1.0, 2.0});
    CHECK(size({camera.eye().x - 1.0, camera.eye().y - 2.0, camera.eye().z - 5.0}) < 1e-9);

    film(camera, WalkCamera::follow, ground, from, to, 0.1);
    CHECK(size({camera.eye().x - 1.1, camera.eye().y - 2.0, camera.eye().z - 5.4}) < 1e-9);

    // From the front and the side the whole body is in view, wherever it is on the floor.
    for (const WalkCamera how : {WalkCamera::front, WalkCamera::side}) {
        for (const double z : {0.0, 2.5, 5.0}) {
            film(camera, how, ground, from, {0.0, 0.0, z}, 0.1);
            for (const double y : {0.0, 1.85}) {
                const auto at = camera.project({0.0, y, z}, 1.0);
                REQUIRE(at);
                CHECK(std::abs((*at)[0]) < 0.1);
                CHECK(std::abs((*at)[1]) < 1.0);
            }
        }
    }
    const Vec3d side = camera.eye();
    CHECK(side.z == doctest::Approx(2.5));

    // Going round: as far from the body as before, from another side.
    film(camera, WalkCamera::orbit, ground, to, to, 1.0);
    CHECK(size({camera.eye().x - side.x, 0.0, camera.eye().z - side.z}) > 0.5);
}
