// The Body panel's logic, driven as the panel drives it (FR-AVA-01 to 07, M3 criterion C18): a
// body control, measurements and the fit with each value on the body against its target, a size
// chart row, the pose, placing a piece at an arrangement point and layer, a body preset, and an
// imported body moved by its gizmo's nudges. Each change is a command that one undo reverses.
#include "editor/body.hpp"
#include "editor/editor.hpp"

#include <fuail/core/body_file.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/measure.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using namespace fuail;
using namespace fuail::app::editor;

namespace {

std::string work_file(const char* name) {
    return (std::filesystem::path(FUAIL_TEST_WORK_DIR) / name).string();
}

void write(const std::string& path, const std::string& text) {
    std::ofstream out(std::filesystem::path(path), std::ios::binary);
    out << text;
}

const MeasurementRow& row(const std::vector<MeasurementRow>& rows, std::string_view name) {
    for (const MeasurementRow& r : rows) {
        if (r.name == name) {
            return r;
        }
    }
    FAIL("no row for ", name);
    return rows.front();
}

// An editor with one rectangle piece, selected.
Editor editor_with_piece() {
    Editor e;
    e.set_piece_name_format("Piece {number}");
    e.view().set_canvas({0.0, 0.0}, {800.0, 600.0});
    e.view().reset({250.0, 250.0}, 1.0);
    REQUIRE(e.key_press(Key::letter, {}, 'R'));
    e.click({100.0, 100.0});
    REQUIRE(e.project().pieces.size() == 1);
    e.select({.kind = SelectionKind::piece, .piece = e.project().pieces[0].id, .item = {}});
    return e;
}

} // namespace

TEST_CASE("C18, FR-AVA-01: a body control sets one parameter, shown by the slider; undo") {
    Editor e;
    const std::optional<double> before = body_parameter_value(e.project().scene.body, "height");
    REQUIRE(before);
    REQUIRE(e.set_body_parameter("height", 0.8));
    CHECK(e.project().scene.body.parameters.at("height") == doctest::Approx(0.8));
    CHECK(body_parameter_value(e.project().scene.body, "height") == doctest::Approx(0.8));

    BodyMeasures measures;
    const double taller = row(measures.update(e.project().scene.body), "height").achieved_mm;
    REQUIRE(e.undo());
    CHECK(e.project().scene.body.parameters.empty());
    CHECK(body_parameter_value(e.project().scene.body, "height") == doctest::Approx(*before));
    CHECK(row(measures.update(e.project().scene.body), "height").achieved_mm < taller);

    // Out of range is refused and changes nothing.
    CHECK_FALSE(e.set_body_parameter("height", 2.0));
    CHECK(e.status());
    CHECK_FALSE(body_parameter_value(e.project().scene.body, "no-such-control"));
}

TEST_CASE("C18, FR-AVA-02: measurements are fitted; each shows its target, value and whether met") {
    Editor e;
    BodyMeasures measures;
    const std::vector<MeasurementRow>& at_start = measures.update(e.project().scene.body);
    REQUIRE(at_start.size() == pattern::measurement_names.size());
    for (const MeasurementRow& r : at_start) {
        CHECK_FALSE(r.target_mm);
        CHECK(r.met());
        CHECK(r.tape.points.size() == r.tape.normals.size());
        CHECK(r.tape.points.size() >= 2);
    }
    CHECK(row(at_start, "waist").tape.closed);
    CHECK_FALSE(row(at_start, "height").tape.closed);

    // The waist within reach; an inside leg nearly as long as the body is tall is not.
    const std::map<std::string, double> targets{
        {"waist", 700.0}, {"height", 1500.0}, {"inseam", 1400.0}};
    REQUIRE(e.fit_body(targets));
    CHECK(e.project().scene.body.measurements == targets);
    // The Avatar panel fits on a worker thread and applies the parameters found with all of them
    // held: the same body, as one step.
    const std::optional<pattern::BodyFit> found = pattern::fit_builtin_body(targets, {});
    REQUIRE(found);
    Editor applied;
    REQUIRE(applied.fit_body(targets, found->parameters));
    CHECK(applied.project().scene.body == e.project().scene.body);
    REQUIRE(applied.undo());
    CHECK(applied.project().scene.body == pattern::Body{});
    const std::vector<MeasurementRow>& fitted = measures.update(e.project().scene.body);
    const MeasurementRow& waist = row(fitted, "waist");
    REQUIRE(waist.target_mm);
    CHECK(*waist.target_mm == 700.0);
    CHECK(waist.met());
    CHECK(std::abs(*waist.difference_mm()) <= waist.tolerance_mm);
    CHECK_FALSE(row(fitted, "underbust").target_mm);
    const std::vector<Message> unmet = unmet_messages(fitted);
    REQUIRE_FALSE(unmet.empty());
    for (const Message& m : unmet) {
        CHECK((m.key == "body.fit.unmet.height" || m.key == "body.fit.unmet.inseam"));
    }
    const bool both_met = row(fitted, "inseam").met() && row(fitted, "height").met();
    CHECK_FALSE(both_met);

    REQUIRE(e.undo());
    CHECK(e.project().scene.body.measurements.empty());
    CHECK(e.project().scene.body.parameters.empty());
}

TEST_CASE("C18, FR-AVA-04: a size chart is read and a row picked fits the body to it") {
    const std::string path = work_file("sizes.csv");
    write(path, "size,waist (cm),hip (cm)\nS,66,92\nM,72,98\nL,78,104\n");
    Message error;
    const std::optional<pattern::SizeChart> chart = read_size_chart_file(path, error);
    REQUIRE(chart);
    CHECK(chart->problems.empty());
    REQUIRE(chart->rows.size() == 3);
    CHECK(chart->rows[1].name == "M");

    Editor e;
    REQUIRE(e.fit_body(chart->rows[1].measurements));
    CHECK(e.project().scene.body.measurements.at("waist") == doctest::Approx(720.0));
    CHECK(e.project().scene.body.measurements.at("hip") == doctest::Approx(980.0));
    REQUIRE(e.undo());
    CHECK(e.project().scene.body.measurements.empty());

    CHECK_FALSE(read_size_chart_file(work_file("no_such_chart.csv"), error));
    CHECK(error.key == "app.file.error.read");
}

TEST_CASE("C18, FR-AVA-05, FR-AVA-03: the pose changes, and the tapes follow the arms") {
    Editor e;
    BodyMeasures measures;
    const BodyTape a_pose = row(measures.update(e.project().scene.body), "wrist").tape;
    REQUIRE(e.set_body_pose(pattern::Pose::t));
    CHECK(e.project().scene.body.pose == pattern::Pose::t);
    const BodyTape t_pose = row(measures.update(e.project().scene.body), "wrist").tape;
    // In the T pose the wrist is raised to about shoulder height.
    CHECK(t_pose.points.front().y > a_pose.points.front().y + 0.2);
    // The length is measured on the rest pose, so it does not change.
    const double posed = row(measures.update(e.project().scene.body), "wrist").achieved_mm;
    const double rest = row(measures.update(pattern::Body{}), "wrist").achieved_mm;
    CHECK(posed == doctest::Approx(rest));
    REQUIRE(e.undo());
    CHECK(e.project().scene.body.pose == pattern::Pose::a);
}

TEST_CASE("C18, FR-AVA-06, FR-SEW-10: the selected piece is placed at an arrangement point") {
    Editor e = editor_with_piece();
    const Uuid piece = e.project().pieces[0].id;
    pattern::Placement placement{piece, {}, {}, std::nullopt};
    placement.arrangement = "back_bodice";
    placement.layer = 2;
    REQUIRE(e.place_piece(placement));
    REQUIRE(e.project().scene.placements.size() == 1);
    CHECK(e.project().scene.placements[0].arrangement == "back_bodice");
    CHECK(e.project().scene.placements[0].layer == 2);

    // Editing the offsets keeps the point and the layer.
    placement.position_mm.y = 30.0;
    REQUIRE(e.place_piece(placement));
    CHECK(e.project().scene.placements[0].arrangement == "back_bodice");
    CHECK(e.project().scene.placements[0].layer == 2);

    REQUIRE(e.undo());
    REQUIRE(e.undo());
    CHECK(e.project().scene.placements.empty());
}

TEST_CASE("C18, FR-AVA-04: a body preset is saved and used again") {
    Editor e;
    REQUIRE(e.set_body_parameter("weight", 0.7));
    REQUIRE(e.set_body_pose(pattern::Pose::relaxed));
    const pattern::BodyPreset saved = body_preset(e.project().scene.body, "Corp á");
    CHECK(saved.parameters.size() == pattern::body_parameter_names().size());
    const std::string path = work_file("corp.fubody");
    REQUIRE_FALSE(write_body_preset(path, saved));

    Editor other;
    Message error;
    const std::optional<pattern::BodyPreset> read = read_body_preset(path, error);
    REQUIRE(read);
    CHECK(*read == saved);
    REQUIRE(other.load_body_preset(*read));
    CHECK(body_parameter_value(other.project().scene.body, "weight") == doctest::Approx(0.7));
    CHECK(other.project().scene.body.pose == pattern::Pose::relaxed);
    REQUIRE(other.undo()); // shape and pose, as one step
    CHECK(other.project().scene.body == pattern::Body{});

    CHECK(write_body_preset(work_file("no_such_folder/x.fubody"), saved));
}

TEST_CASE("C18, FR-AVA-07: an OBJ body is imported and moved by the gizmo's nudges; undo") {
    const std::string path = work_file("form.obj");
    write(path, "v 0 0 0\nv 100 0 0\nv 0 100 0\nv 0 0 100\nf 1 3 2\nf 1 2 4\nf 1 4 3\nf 2 3 4\n");
    Editor e;
    REQUIRE(e.import_body(path, 0.001));
    const pattern::Body& body = e.project().scene.body;
    CHECK(body.source == pattern::BodySource::mesh);
    CHECK(body.file == "bodies/form.obj");
    CHECK(body.scale == 0.001);
    CHECK(e.files().contains("bodies/form.obj"));
    BodyMeasures measures;
    CHECK(measures.update(body).empty()); // no tapes on an imported body

    // Two nudges, as the Right and Turn right buttons (or Space on them) make them.
    pattern::BodyTransform t;
    t.position_mm.x += 10.0;
    REQUIRE(e.set_body_transform(t));
    t.rotation_deg.y += 15.0;
    REQUIRE(e.set_body_transform(t));
    REQUIRE(e.project().scene.body.transform);
    CHECK(e.project().scene.body.transform->position_mm.x == 10.0);
    CHECK(e.project().scene.body.transform->rotation_deg.y == 15.0);

    REQUIRE(e.undo());
    CHECK(e.project().scene.body.transform->rotation_deg.y == 0.0);
    REQUIRE(e.undo());
    CHECK_FALSE(e.project().scene.body.transform);
    REQUIRE(e.undo());
    CHECK(e.project().scene.body.source == pattern::BodySource::builtin);

    // A missing file is refused with its path.
    CHECK_FALSE(e.import_body(work_file("no_such_body.obj"), 0.001));
    REQUIRE(e.status());
    CHECK(e.status()->key == "app.file.error.read");

    // The built-in body comes back from an imported one.
    REQUIRE(e.redo());
    REQUIRE(e.use_builtin_body());
    CHECK(e.project().scene.body.source == pattern::BodySource::builtin);

    // A mesh the body no longer uses is not saved, but stays for undo.
    const std::string saved = work_file("unused_body.fuail");
    REQUIRE_FALSE(e.save(saved));
    CHECK(e.files().contains("bodies/form.obj"));
    Editor reopened;
    REQUIRE_FALSE(reopened.open(saved));
    CHECK_FALSE(reopened.files().contains("bodies/form.obj"));
    REQUIRE(e.undo());
    REQUIRE_FALSE(e.save(saved));
    REQUIRE_FALSE(reopened.open(saved));
    CHECK(reopened.files().contains("bodies/form.obj"));
}

TEST_CASE(
    "C18, FR-AVA-07: a glTF body is imported with its data file, in metres, and saved with it; "
    "a damaged one changes nothing") {
    const std::filesystem::path corpus(FUAIL_AVATAR_CORPUS_DIR);
    Editor e;
    // Whatever units an OBJ file would be taken in.
    REQUIRE(e.import_body((corpus / "static.gltf").string(), 0.001));
    const pattern::Body body = e.project().scene.body;
    CHECK(body.file == "bodies/static.gltf");
    CHECK(body.scale == 1.0);
    CHECK(e.files().contains("bodies/static.bin"));
    Message error;
    CHECK(sim::scene_body_mesh(body, e.files(), error).has_value());

    const std::string saved = work_file("gltf_body.fuail");
    REQUIRE_FALSE(e.save(saved));
    Editor reopened;
    REQUIRE_FALSE(reopened.open(saved));
    CHECK(sim::scene_body_mesh(reopened.project().scene.body, reopened.files(), error).has_value());

    // Alone, without its data file, it is refused, naming the file; the body stays as it was.
    const std::filesystem::path alone = std::filesystem::path(work_file("alone")) / "static.gltf";
    std::filesystem::create_directories(alone.parent_path());
    std::filesystem::copy_file(corpus / "static.gltf", alone,
                               std::filesystem::copy_options::overwrite_existing);
    CHECK_FALSE(e.import_body(alone.string(), 0.001));
    REQUIRE(e.status());
    CHECK(e.status()->key == "gltf.error.missing_buffer");
    CHECK(e.project().scene.body == body);

    const std::string damaged = work_file("damaged.glb");
    write(damaged, "This is not a body.");
    CHECK_FALSE(e.import_body(damaged, 0.001));
    REQUIRE(e.status());
    CHECK(e.status()->key == "gltf.error.unreadable");
    CHECK(e.project().scene.body == body);
}

TEST_CASE("C18, FR-AVA-06, FR-AVA-07: a piece placed at an arrangement point starts in the same "
          "place once a body is imported") {
    for (const char* point : {"front_bodice", "side_l", "upper_arm_r", "thigh_l"}) {
        CAPTURE(point);
        Editor e = editor_with_piece();
        const Uuid piece = e.project().pieces[0].id;
        pattern::Placement placement{piece, {12.0, -30.0, 5.0}, {20.0, -35.0, 50.0}, std::nullopt};
        placement.arrangement = point;
        REQUIRE(e.place_piece(placement));
        const auto start = [&] {
            Message error;
            const auto mesh = mesh::mesh_project(e.project(), {}, error);
            REQUIRE(mesh);
            const auto model = sim::build_simulation(e.project(), *mesh, error);
            REQUIRE(model);
            std::vector<sim::Vec3d> x;
            for (const sim::Vec3f& p : model->mesh.positions) {
                const sim::Vec3d& o = model->mesh.origin;
                x.push_back({o.x + p.x, o.y + p.y, o.z + p.z});
            }
            return x;
        };
        const std::vector<sim::Vec3d> before = start();
        const std::string path = work_file("form.obj");
        write(path,
              "v 0 0 0\nv 100 0 0\nv 0 100 0\nv 0 0 100\nf 1 3 2\nf 1 2 4\nf 1 4 3\nf 2 3 4\n");
        REQUIRE(e.import_body(path, 0.001));
        CHECK_FALSE(e.project().scene.placements.at(0).arrangement);
        const std::vector<sim::Vec3d> after = start();
        REQUIRE(after.size() == before.size());
        double furthest = 0.0;
        for (std::size_t i = 0; i < after.size(); ++i) {
            furthest =
                std::max(furthest, std::hypot(after[i].x - before[i].x, after[i].y - before[i].y,
                                              after[i].z - before[i].z));
        }
        CHECK(furthest < 1e-5); // 0.01 mm
    }
}

TEST_CASE("C3, FR-AVA-03: the user's own tape between two picked points follows the body") {
    pattern::Body body;
    BodyMeasures measures;
    measures.update(body);
    // From in front, at the chest and at the waist.
    const auto from = measures.pick({{0.0, 1.3, 3.0}, {0.0, 0.0, -1.0}});
    const auto to = measures.pick({{0.0, 1.0, 3.0}, {0.0, 0.0, -1.0}});
    REQUIRE(from);
    REQUIRE(to);
    CHECK_FALSE(measures.pick({{0.0, 1.3, 3.0}, {0.0, 0.0, 1.0}})); // looking away
    CHECK(measures.at(*from)->y == doctest::Approx(1.3).epsilon(1e-6));
    CHECK(measures.at(*from)->z > 0.0); // the near side
    const std::optional<OwnTape> tape = measures.own_tape(*from, *to);
    REQUIRE(tape);
    CHECK(tape->straight_mm >= 300.0);
    CHECK(tape->straight_mm < 330.0);
    CHECK(tape->surface_mm >= tape->straight_mm - 1e-6);
    CHECK(tape->surface_mm < 1.1 * tape->straight_mm);
    CHECK_FALSE(measures.own_tape(*from, *from));

    // A taller body: the same two spots of skin, further apart.
    body.parameters["height"] = 1.0;
    measures.update(body);
    const std::optional<OwnTape> taller = measures.own_tape(*from, *to);
    REQUIRE(taller);
    CHECK(taller->straight_mm > tape->straight_mm);

    // On a posed body it is drawn where the skin is, and measures the same.
    body.pose = pattern::Pose::t;
    measures.update(body);
    const std::optional<OwnTape> posed = measures.own_tape(*from, *to);
    REQUIRE(posed);
    CHECK(posed->surface_mm == doctest::Approx(taller->surface_mm));

    body.source = pattern::BodySource::mesh;
    measures.update(body);
    CHECK_FALSE(measures.own_tape(*from, *to));
}

TEST_CASE("C18, D17: every control, measurement and arrangement point has its words in en and ga") {
    const i18n::Translator tr;
    std::vector<std::string> keys;
    for (const std::string& name : pattern::body_parameter_names()) {
        keys.push_back(parameter_key(name));
    }
    for (const std::string_view name : pattern::measurement_names) {
        keys.push_back(measurement_key(name));
    }
    for (const std::string_view name : pattern::arrangement_names) {
        keys.push_back(arrangement_key(name));
    }
    CHECK(keys.size() == pattern::body_parameter_names().size() + 15 + 13);
    for (const std::string& key : keys) {
        INFO(key);
        for (const i18n::Language language : {i18n::Language::en, i18n::Language::ga}) {
            CHECK(tr.table(language).contains(key));
        }
    }
}

TEST_CASE("C18, FR-AVA-07: the 3D handles move and turn an imported body; the preview is exact") {
    pattern::BodyTransform start;
    start.position_mm = {10.0, 0.0, -20.0};
    start.rotation_deg = {5.0, 170.0, -3.0};
    start.scale = 0.9;
    CHECK(dragged_transform(start, BodyHandle::left_right, 25.0).position_mm.x == 35.0);
    CHECK(dragged_transform(start, BodyHandle::up_down, -5.0).position_mm.y == -5.0);
    CHECK(dragged_transform(start, BodyHandle::back_front, 40.0).position_mm.z == 20.0);
    const pattern::BodyTransform turned = dragged_transform(start, BodyHandle::turn, 30.0);
    CHECK(turned.rotation_deg.y == doctest::Approx(-160.0)); // kept within -180 to 180
    CHECK(turned.rotation_deg.x == 5.0);
    CHECK(turned.position_mm == start.position_mm);

    // A body placed by one transform, previewed at another, lands where that one places it.
    const auto place = [](pattern::Point3 p, const pattern::BodyTransform& t) {
        const pattern::Point3 r =
            pattern::rotate_xyz({t.scale * p.x, t.scale * p.y, t.scale * p.z}, t.rotation_deg);
        return sim::Vec3f{static_cast<float>(r.x + 0.001 * t.position_mm.x),
                          static_cast<float>(r.y + 0.001 * t.position_mm.y),
                          static_cast<float>(r.z + 0.001 * t.position_mm.z)};
    };
    const std::vector<pattern::Point3> file{{0.0, 0.0, 0.0}, {0.2, 1.7, 0.1}, {-0.3, 0.9, -0.15}};
    std::vector<sim::Vec3f> placed;
    for (const pattern::Point3& p : file) {
        placed.push_back(place(p, start));
    }
    pattern::BodyTransform to = dragged_transform(turned, BodyHandle::up_down, 120.0);
    to.scale = 1.1;
    const std::vector<sim::Vec3f> moved = moved_body(placed, start, to);
    REQUIRE(moved.size() == file.size());
    for (std::size_t i = 0; i < file.size(); ++i) {
        const sim::Vec3f want = place(file[i], to);
        CHECK(moved[i].x == doctest::Approx(want.x).epsilon(1e-5));
        CHECK(moved[i].y == doctest::Approx(want.y).epsilon(1e-5));
        CHECK(moved[i].z == doctest::Approx(want.z).epsilon(1e-5));
    }
}
