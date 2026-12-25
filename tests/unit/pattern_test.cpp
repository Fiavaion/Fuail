// Pattern model, geometry and project.json (ADR 0002, FR-PAT-01, FR-PAT-03, FR-PAT-07,
// FR-PAT-08, FR-APP-01, NFR-ENG-03).
#include "../fuzz/mutator.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/sewing.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using fuail::Message;
using fuail::Uuid;
using fuail::UuidSource;
using namespace fuail::pattern;
using nlohmann::json;

namespace {

Node line_node(UuidSource& ids, double x, double y, double seam_allowance = 0.0) {
    Node n;
    n.id = ids.next();
    n.position = {x, y};
    n.seam_allowance = seam_allowance;
    return n;
}

// A circle of radius r from four cubics (the usual 0.5523 handle length), anticlockwise.
std::vector<Node> circle(UuidSource& ids, double r) {
    const double k = 0.5522847498307936 * r;
    const std::vector<Vec2> at{{r, 0}, {0, r}, {-r, 0}, {0, -r}};
    const std::vector<Vec2> tangent{{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
    std::vector<Node> nodes;
    for (std::size_t i = 0; i < 4; ++i) {
        Node n;
        n.id = ids.next();
        n.position = at[i];
        n.segment = SegmentKind::cubic;
        n.handle_out = at[i] + k * tangent[i];
        n.handle_in = at[(i + 1) % 4] - k * tangent[(i + 1) % 4];
        nodes.push_back(n);
    }
    return nodes;
}

// Fabrics as they were up to schema 4 (ADR 0010): one provenance each, here provisional.
void older_fabrics(json& file) {
    for (json& f : file["fabrics"]) {
        f.erase("measured");
        f["provenance"] = {{"status", "provisional"}};
    }
}

// A bodice-like piece with a dart, a notch, a grainline, a hole, an internal line and a point.
Project sample_project(std::uint64_t seed = 7) {
    UuidSource ids(seed);
    Piece p;
    p.id = ids.next();
    p.name = "Bodice front";
    p.quantity = 2;
    p.outline = {line_node(ids, 0, 0, 10),    line_node(ids, 100, 0, 10),
                 line_node(ids, 110, 80, 10), line_node(ids, 120, 0, 10),
                 line_node(ids, 220, 0, 15),  line_node(ids, 220, 300, 10),
                 line_node(ids, 0, 300, 0)};
    p.outline[5].segment = SegmentKind::cubic; // a curved neckline
    p.outline[5].handle_out = {150, 340};
    p.outline[5].handle_in = {60, 320};
    p.darts.push_back({ids.next(), p.outline[1].id, p.outline[2].id, p.outline[3].id});
    p.notches.push_back({ids.next(), p.outline[4].id, 0.5, NotchKind::v});
    p.grainline = Grainline{{110, 120}, {110, 260}};
    p.fold_edge = p.outline[6].id; // centre front, straight
    Hole hole{ids.next(), circle(ids, 5)};
    for (Node& n : hole.nodes) {
        n.position = n.position + Vec2{60, 200};
        n.handle_out = n.handle_out + Vec2{60, 200};
        n.handle_in = n.handle_in + Vec2{60, 200};
    }
    reverse_loop(hole.nodes); // holes run clockwise
    p.holes.push_back(hole);
    p.internals.push_back(
        {ids.next(), PathKind::fold, false, {line_node(ids, 30, 20), line_node(ids, 30, 280)}});
    p.points.push_back({ids.next(), {160, 150}, PointKind::drill});
    Project project;
    project.pieces.push_back(p);
    project.backgrounds.push_back(
        {ids.next(), "backgrounds/photo.png", {-10, -20}, 0.25, 1.5, 0.6, true, true});

    // A waistband sewn to the bodice's lower edge across the dart (ADR 0003), its top edge in two
    // runs that touch.
    Piece band;
    band.id = ids.next();
    band.name = "Waistband";
    band.outline = {line_node(ids, 0, -100, 10), line_node(ids, 200, -100, 10),
                    line_node(ids, 200, -60, 10), line_node(ids, 0, -60, 10)};
    project.pieces.push_back(band);
    const Uuid top = band.outline[2].id;
    project.seams.push_back(
        {ids.next(),
         {{p.id, {p.outline[0].id, 0.0}, {p.outline[3].id, 1.0}, false}},
         {{band.id, {top, 0.0}, {top, 0.5}, false}, {band.id, {top, 0.5}, {top, 1.0}, false}}});

    ProjectFabric calico;
    calico.id = ids.next();
    calico.fabric.name = "Calico";
    calico.fabric.parameters = {.density_g_m2 = 150,
                                .thickness_mm = 0.35,
                                .stretch_warp_n_m = 5000,
                                .stretch_weft_n_m = 4000,
                                .shear_n_m = 60,
                                .compression_ratio = 0.1,
                                .bending_warp_un_m = 15,
                                .bending_weft_un_m = 12,
                                .bending_bias_un_m = std::nullopt,
                                .bend_stiffening = 0,
                                .strain_limit_percent = 10,
                                .damping = 0.1,
                                .friction_body = 0.4,
                                .friction_cloth = 0.3,
                                .air_drag = 0.02};
    project.fabrics.push_back(calico);
    project.assignments[p.id] = calico.id;

    // The drape set-up (ADR 0005): a welded seam, pins (one on the band's corner), tacks to the
    // cloth and to the body, placements, a mesh body, settings and a frozen piece.
    project.seams[0].welded = true;
    project.pins.push_back({ids.next(), {p.id, {50, 150}}, Point3{0, 1200, 100}});
    project.pins.push_back({ids.next(), {band.id, {0, -100}}, std::nullopt});
    project.tacks.push_back({ids.next(), {p.id, {200, 250}}, ClothPoint{band.id, {100, -80}}});
    project.tacks.push_back({ids.next(), {p.id, {150, 280}}, BodyPoint{{0, 1300, 120}}});
    project.scene.placements.push_back({p.id, {0, 1100, 150}, {0, 0, 0}, 180.0});
    project.scene.placements.push_back({band.id, {0, 1000, 150}, {90, -12.5, 0}, std::nullopt});
    project.scene.body.source = BodySource::mesh;
    project.scene.body.file = "bodies/form.obj";
    project.scene.body.transform = BodyTransform{{10, -20, 30}, {0, 90, 0}, 1.5};
    project.scene.simulation.solver = SolverChoice::cpu;
    project.scene.simulation.overrides.particle_distance_mm = 8.0;
    project.scene.simulation.overrides.substeps = 12;
    project.scene.simulation.overrides.global_damping = 0.05;
    project.scene.frozen.push_back(band.id);

    // Construction (ADR 0007): the welded seam stiffened and folded, a fold line with a rest
    // angle, a layer, and an elastic along the band's lower edge.
    project.seams[0].stiffness = 2.5;
    project.seams[0].fold_angle_deg = -30.0;
    project.seams[0].fold_strength = 3.0;
    project.pieces[0].internals[0].fold_angle_deg = 90.0;
    project.pieces[0].internals[0].fold_strength = 4.0;
    project.scene.placements[1].layer = 2;
    project.scene.placements[1].bend = Bend{15.0, 40.0}; // FR-AVA-06
    const Uuid bottom = band.outline[0].id;
    project.elastics.push_back(
        {ids.next(), {band.id, {bottom, 0.1}, {bottom, 0.9}, false}, 0.8, 15.0});
    return project;
}

// The sample on the built-in body, shaped, measured, posed and with a piece at an arrangement
// point (FR-AVA-01, 02, 05, 06).
Project builtin_body_project() {
    Project project = sample_project();
    Body& body = project.scene.body;
    body = Body{};
    body.parameters = {{"height", 0.25}, {"weight", 0.5}};
    body.measurements = {{"waist", 720.0}, {"hip", 985.5}, {"height", 1680.0}};
    body.pose = Pose::relaxed;
    project.scene.placements[0].arrangement = "front_bodice";
    return project;
}

// The same project without anything schemas 3 and 4 added.
Project without_drape(Project project) {
    project.pins.clear();
    project.tacks.clear();
    project.scene = Scene{};
    project.elastics.clear();
    for (Seam& seam : project.seams) {
        seam.welded = false;
        seam.stiffness = 1.0;
        seam.fold_angle_deg.reset();
        seam.fold_strength.reset();
    }
    for (Piece& piece : project.pieces) {
        for (Path& path : piece.internals) {
            path.fold_angle_deg.reset();
            path.fold_strength.reset();
        }
    }
    return project;
}

} // namespace

TEST_CASE("ADR 0002: UUIDs round-trip as text and carry the version 4 bits") {
    UuidSource ids(1);
    const Uuid id = ids.next();
    const std::string text = id.to_string();
    CHECK(text.size() == 36);
    CHECK(text[14] == '4');
    CHECK(Uuid::parse(text) == id);
    std::string upper = text;
    for (char& c : upper) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    CHECK(Uuid::parse(upper) == id);
    CHECK_FALSE(Uuid::parse(text.substr(1)).has_value());
    CHECK_FALSE(Uuid::parse("0000000g-0000-4000-8000-000000000000").has_value());
    CHECK_FALSE(Uuid::parse("00000000000000004000800000000000000-").has_value());
    UuidSource same(1);
    CHECK(same.next() == id);
    CHECK(ids.next() != id);
}

TEST_CASE("FR-PAT-07: segment lengths, areas and arc-length fractions") {
    UuidSource ids(2);
    const Node a = line_node(ids, 0, 0);
    const Node b = line_node(ids, 30, 40);
    CHECK(length(segment_curve(a, b)) == doctest::Approx(50.0).epsilon(1e-12));

    const std::vector<Node> round = circle(ids, 100);
    // The four-cubic circle is within 0.03% of a true circle.
    CHECK(loop_length(round) == doctest::Approx(2 * std::numbers::pi * 100).epsilon(3e-4));
    CHECK(signed_area(round) == doctest::Approx(std::numbers::pi * 100 * 100).epsilon(3e-4));

    // Exact arc length of one cubic against a fine polyline.
    const Cubic c = loop_segment(round, 0);
    double polyline = 0;
    for (int i = 0; i < 200000; ++i) {
        const Vec2 d = point_at(c, (i + 1) / 200000.0) - point_at(c, i / 200000.0);
        polyline += std::hypot(d.x, d.y);
    }
    CHECK(length(c) == doctest::Approx(polyline).epsilon(1e-9));
    for (const double f : {0.1, 0.25, 0.5, 0.9}) {
        CHECK(length_to(c, parameter_at_fraction(c, f)) ==
              doctest::Approx(f * length(c)).epsilon(1e-9));
    }

    const Project project = sample_project();
    const Piece& piece = project.pieces[0];
    CHECK(signed_area(piece.outline) > 0);
    CHECK(signed_area(piece.holes[0].nodes) < 0);
}

TEST_CASE("FR-PAT-01: reversing a loop keeps its shape and its seam allowances in place") {
    Project project = sample_project();
    std::vector<Node> outline = project.pieces[0].outline;
    const double area = signed_area(outline);
    const double total = loop_length(outline);
    std::vector<Node> reversed = outline;
    reverse_loop(reversed);
    CHECK(signed_area(reversed) == doctest::Approx(-area).epsilon(1e-12));
    CHECK(loop_length(reversed) == doctest::Approx(total).epsilon(1e-12));
    CHECK(reversed[0].id == outline[0].id);
    // The stretch from outline[4] to outline[5] (15 mm allowance) now starts at outline[5].
    CHECK(reversed[2].id == outline[5].id);
    CHECK(reversed[2].seam_allowance == 15.0);
    reverse_loop(reversed);
    CHECK(reversed == outline);
}

TEST_CASE("FR-PAT-01: flattening stays within its tolerance") {
    UuidSource ids(3);
    const std::vector<Node> round = circle(ids, 100);
    const std::vector<Vec2> points = flatten_loop(round, 0.05);
    CHECK(points.size() > 8);
    for (std::size_t i = 0; i < points.size(); ++i) {
        const Vec2 mid = 0.5 * (points[i] + points[(i + 1) % points.size()]);
        // The chord midpoint is within tolerance of the circle (and so of the curve, which is
        // within 0.03% of it).
        CHECK(std::abs(std::hypot(mid.x, mid.y) - 100.0) < 0.05 + 0.03);
    }
}

TEST_CASE("NFR-ENG-03: project.json round-trips to the same bytes") {
    const Project project = sample_project();
    REQUIRE_FALSE(validate(project).has_value());
    const std::string text = to_json(project);
    Message error;
    const std::optional<Project> read = from_json(text, error);
    REQUIRE_MESSAGE(read.has_value(), error.key);
    CHECK(*read == project);
    CHECK(to_json(*read) == text);
    CHECK(text.find("\"schema\": 6") != std::string::npos);
    CHECK(text.back() == '\n');

    // The built-in body's shape, measurements and pose, and an arrangement point (ADR 0007).
    const Project builtin = builtin_body_project();
    REQUIRE_FALSE(validate(builtin).has_value());
    const std::string builtin_text = to_json(builtin);
    const std::optional<Project> builtin_read = from_json(builtin_text, error);
    REQUIRE_MESSAGE(builtin_read.has_value(), error.key);
    CHECK(*builtin_read == builtin);
    CHECK(to_json(*builtin_read) == builtin_text);
}

TEST_CASE("D13: names must be valid UTF-8, which project.json requires") {
    CHECK(is_utf8(""));
    CHECK(is_utf8("C\xC3\xBAl, \xE2\x80\x9C"
                  "Front\xE2\x80\x9D \xF0\x9F\xA7\xB5"));
    CHECK_FALSE(is_utf8("C\xFAl"));           // Windows-1252, not UTF-8
    CHECK_FALSE(is_utf8("\xC0\xAF"));         // overlong "/"
    CHECK_FALSE(is_utf8("\xED\xA0\x80"));     // a UTF-16 surrogate
    CHECK_FALSE(is_utf8("\xF4\x90\x80\x80")); // past U+10FFFF
    CHECK_FALSE(is_utf8("\xE2\x80"));         // cut short
    CHECK_FALSE(is_utf8("\x80"));             // a stray continuation byte
    Project project = sample_project();
    project.pieces[0].name = "C\xFAl";
    const std::optional<Message> problem = validate(project);
    REQUIRE(problem.has_value());
    CHECK(problem->key == "project.error.bad_value");
}
TEST_CASE("FR-APP-01: the project reader rejects bad files with a string-table key") {
    const std::string good = to_json(sample_project());
    const auto rejects = [](const std::string& text, const std::string& key) {
        Message error;
        const bool read = from_json(text, error).has_value();
        CHECK_FALSE(read);
        CHECK(error.key == key);
    };
    const auto replaced = [&good](const std::string& from, const std::string& to) {
        std::string text = good;
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
        return text;
    };
    rejects("", "project.error.not_json");
    rejects("{", "project.error.not_json");
    rejects("[]", "project.error.wrong_type");
    rejects(replaced("\"schema\": 6", "\"schema\": 7"), "project.error.schema");
    rejects(replaced("\"schema\": 6", "\"schema\": 7, \"later\": 1"), "project.error.schema");
    rejects(replaced("\"schema\": 6", "\"schema\": 0"), "project.error.schema");
    rejects(replaced("\"units\": \"mm\"", "\"units\": \"in\""), "project.error.bad_value");
    rejects(replaced("\"quantity\": 2", "\"quantity\": 2, \"colour\": 3"),
            "project.error.unknown_field");
    rejects(replaced("\"quantity\": 2", "\"quantity\": 0"), "project.error.bad_value");
    rejects(replaced("\"quantity\": 2", "\"quantity\": \"2\""), "project.error.wrong_type");
    rejects(replaced("\"kind\": \"v\"", "\"kind\": \"w\""), "project.error.bad_value");

    const Project sample = sample_project();
    const Piece& piece = sample.pieces[0];
    // A notch on an edge that does not exist.
    rejects(replaced("\"edge\": \"" + piece.outline[4].id.to_string(),
                     "\"edge\": \"" + Uuid{}.to_string()),
            "project.error.bad_reference");
    // The same UUID twice.
    Project duplicate = sample_project();
    duplicate.pieces[0].points[0].id = duplicate.pieces[0].outline[0].id;
    rejects(to_json(duplicate), "project.error.duplicate_id");

    Project clockwise = sample_project();
    reverse_loop(clockwise.pieces[0].outline);
    rejects(to_json(clockwise), "project.error.winding");

    Project handles = sample_project();
    handles.pieces[0].outline[0].handle_out = {1, 1}; // a line segment with a handle
    CHECK(validate(handles).has_value());

    Project dart = sample_project();
    std::swap(dart.pieces[0].darts[0].leg_a, dart.pieces[0].darts[0].leg_b);
    CHECK(validate(dart).has_value());

    Project fold = sample_project();
    fold.pieces[0].fold_edge = fold.pieces[0].outline[5].id; // a curved edge cannot be a fold
    CHECK(validate(fold).has_value());

    // Coordinates beyond 10 km would make areas overflow to NaN; refused at once.
    Project huge = sample_project();
    huge.pieces[0].outline[0].position = {1e308, -1e308};
    huge.pieces[0].outline[2].position = {-1e308, 1e308};
    rejects(to_json(huge), "project.error.bad_value");
    Project far = sample_project();
    far.pieces[0].points[0].position = {0, 1.5e7};
    rejects(to_json(far), "project.error.bad_value");

    // An open internal line has no segment after its last node.
    Project open_end = sample_project();
    REQUIRE_FALSE(open_end.pieces[0].internals.empty());
    Node& last = open_end.pieces[0].internals[0].nodes.back();
    REQUIRE_FALSE(open_end.pieces[0].internals[0].closed);
    last.segment = SegmentKind::cubic;
    last.handle_out = last.position;
    last.handle_in = last.position;
    CHECK(validate(open_end).has_value());

    // A dart needs three distinct nodes, so not on a two-node outline.
    Project lens = sample_project();
    Piece& p = lens.pieces[0];
    p.outline.resize(2);
    p.outline[0].segment = SegmentKind::cubic;
    p.outline[0].handle_out = p.outline[0].position + Vec2{0, -50};
    p.outline[0].handle_in = p.outline[1].position + Vec2{0, -50};
    p.notches.clear();
    p.fold_edge.reset();
    p.darts = {{p.darts[0].id, p.outline[0].id, p.outline[1].id, p.outline[0].id}};
    CHECK(validate(lens).has_value());
    p.darts.clear();
    lens.seams.clear();
    lens.pins.clear(); // the lens no longer holds the pins and tacks
    lens.tacks.clear();
    const std::optional<Message> lens_problem = validate(lens);
    INFO((lens_problem ? lens_problem->key : std::string("valid")));
    CHECK_FALSE(lens_problem.has_value()); // the lens itself is fine
}

TEST_CASE("NFR-QUAL-05: 10,000 mutated project files never crash the reader") {
    // M1 criterion A5 for the project reader. Whatever it accepts must be valid and round-trip.
    std::vector<std::string> seeds{to_json(sample_project(7)), to_json(sample_project(8)),
                                   to_json(builtin_body_project()), to_json(Project{})};
    fuail::fuzz::Mutator mutator(20261207);
    int accepted = 0;
    for (int i = 0; i < 10000; ++i) {
        const std::string text = mutator.next(seeds);
        Message error;
        const std::optional<Project> read = from_json(text, error);
        if (read) {
            ++accepted;
            CHECK_FALSE(validate(*read).has_value());
            Message again;
            CHECK(from_json(to_json(*read), again) == read);
        } else {
            CHECK_FALSE(error.key.empty());
        }
    }
    MESSAGE("accepted " << accepted << " of 10000 mutated files");
}

TEST_CASE("ADR 0003: a schema 1 project reads as one with no seams, fabrics or assignments") {
    Project project = without_drape(sample_project());
    project.seams.clear();
    project.fabrics.clear();
    project.assignments.clear();
    json file = json::parse(to_json(project));
    for (const char* key : {"seams", "fabrics", "assignments", "pins", "tacks", "scene", "elastics",
                            "maps", "interfacing", "prints", "motion"}) {
        file.erase(key);
    }
    file["schema"] = 1;
    Message error;
    const std::optional<Project> read = from_json(file.dump(2), error);
    REQUIRE_MESSAGE(read.has_value(), error.key);
    CHECK(*read == project);
    CHECK(to_json(*read).find("\"schema\": 6") != std::string::npos);
    // Schema 1 never had these keys, and the present schema needs them all.
    json later = file;
    later["seams"] = json::array();
    CHECK_FALSE(from_json(later.dump(), error).has_value());
    CHECK(error.key == "project.error.unknown_field");
    json missing = json::parse(to_json(project));
    missing.erase("seams");
    CHECK_FALSE(from_json(missing.dump(), error).has_value());
    CHECK(error.key == "project.error.missing");
}

TEST_CASE("ADR 0005: a schema 2 project reads with no pins or tacks, seams not welded and the "
          "default scene") {
    const Project project = without_drape(sample_project());
    json file = json::parse(to_json(project));
    for (const char* key :
         {"pins", "tacks", "scene", "elastics", "maps", "interfacing", "prints", "motion"}) {
        file.erase(key);
    }
    for (json& seam : file["seams"]) {
        seam.erase("welded");
        seam.erase("stiffness");
    }
    older_fabrics(file);
    file["schema"] = 2;
    Message error;
    const std::optional<Project> read = from_json(file.dump(2), error);
    REQUIRE_MESSAGE(read.has_value(), error.key);
    CHECK(*read == project);
    CHECK(read->scene == Scene{});
    CHECK(read->scene.body.source == BodySource::builtin);
    CHECK(read->scene.simulation.quality == Quality::normal);
    CHECK(read->scene.simulation.solver == SolverChoice::automatic);
    // It saves as schema 6, which reads back to the same bytes.
    const std::string saved = to_json(*read);
    CHECK(saved.find("\"schema\": 6") != std::string::npos);
    CHECK(saved.find("\"welded\": false") != std::string::npos);
    const std::optional<Project> again = from_json(saved, error);
    REQUIRE(again.has_value());
    CHECK(to_json(*again) == saved);

    // Each schema has only its own keys.
    json welded = file;
    welded["seams"][0]["welded"] = true;
    CHECK_FALSE(from_json(welded.dump(), error).has_value());
    CHECK(error.key == "project.error.unknown_field");
    json pins = file;
    pins["pins"] = json::array();
    CHECK_FALSE(from_json(pins.dump(), error).has_value());
    CHECK(error.key == "project.error.unknown_field");
    json unwelded = json::parse(to_json(sample_project()));
    unwelded["seams"][0].erase("welded");
    CHECK_FALSE(from_json(unwelded.dump(), error).has_value());
    CHECK(error.key == "project.error.missing");
    json no_scene = json::parse(to_json(sample_project()));
    no_scene.erase("scene");
    CHECK_FALSE(from_json(no_scene.dump(), error).has_value());
    CHECK(error.key == "project.error.missing");
}

TEST_CASE("FR-SEW-02, ADR 0003: runs cover stretches in the loop's direction, skipping darts") {
    const Project project = sample_project();
    const Piece& bodice = project.pieces[0];
    const Piece& band = project.pieces[1];
    // Bodice lower edge: segments 0 and 3; the dart legs (1 and 2) are closed, not sewn.
    const std::optional<std::vector<SegmentSpan>> lower =
        covered_spans(bodice, project.seams[0].a[0]);
    REQUIRE(lower.has_value());
    REQUIRE(lower->size() == 2);
    CHECK(((*lower)[0].segment == 0 && (*lower)[1].segment == 3));
    const std::optional<TrackSegment> outline = find_segment(bodice, bodice.outline[0].id);
    REQUIRE(outline.has_value());
    CHECK(outline->track.outline);
    CHECK(spans_length(outline->track, *lower) == doctest::Approx(200.0));

    // Past node 0 on a closed loop: from the band's top edge round to its bottom edge.
    const Uuid top = band.outline[2].id;
    const Uuid bottom = band.outline[0].id;
    const auto band_spans = [&band](EdgePoint from, EdgePoint to) {
        return covered_spans(band, SeamRun{band.id, from, to, false});
    };
    const auto wrap = band_spans({top, 0.5}, {bottom, 0.5});
    REQUIRE(wrap.has_value());
    REQUIRE(wrap->size() == 3); // half the top, the left side, half the bottom
    const std::optional<TrackSegment> band_outline = find_segment(band, top);
    REQUIRE(band_outline.has_value());
    CHECK(spans_length(band_outline->track, *wrap) == doctest::Approx(100 + 40 + 100));
    // `to` at the same place as `from` is the whole loop, however the place is named.
    const auto whole = band_spans({top, 0.25}, {top, 0.25});
    REQUIRE(whole.has_value());
    CHECK(spans_length(band_outline->track, *whole) == doctest::Approx(480.0));
    const auto whole_again = band_spans({top, 0.0}, {band.outline[1].id, 1.0});
    REQUIRE(whole_again.has_value());
    CHECK(spans_length(band_outline->track, *whole_again) == doctest::Approx(480.0));
    // Fractions out of range, and ends on different tracks.
    CHECK_FALSE(band_spans({top, 1.0}, {bottom, 0.5}).has_value());
    CHECK_FALSE(band_spans({top, 0.5}, {bottom, 0.0}).has_value());
    CHECK_FALSE(covered_spans(bodice, SeamRun{bodice.id,
                                              {bodice.outline[0].id, 0.0},
                                              {bodice.internals[0].nodes[0].id, 1.0},
                                              false})
                    .has_value());

    // An open internal line: `to` must come after `from`.
    const Uuid line = bodice.internals[0].nodes[0].id;
    CHECK(covered_spans(bodice, SeamRun{bodice.id, {line, 0.2}, {line, 0.7}, false}).has_value());
    CHECK_FALSE(
        covered_spans(bodice, SeamRun{bodice.id, {line, 0.7}, {line, 0.2}, false}).has_value());
    // Its last node starts no segment.
    CHECK_FALSE(find_segment(bodice, bodice.internals[0].nodes[1].id).has_value());
}

TEST_CASE("FR-SEW-01, FR-FAB-02, ADR 0003: seams, fabrics and assignments are validated") {
    const auto key = [](const Project& p) {
        const std::optional<Message> m = validate(p);
        return m ? m->key : std::string("valid");
    };
    REQUIRE(key(sample_project()) == "valid");
    const Uuid nobody = UuidSource(99).next();

    Project piece_ref = sample_project();
    piece_ref.seams[0].a[0].piece = nobody;
    CHECK(key(piece_ref) == "project.error.bad_reference");

    Project other_track = sample_project();
    other_track.seams[0].a[0].to.edge = other_track.pieces[0].internals[0].nodes[0].id;
    CHECK(key(other_track) == "project.error.bad_reference");

    Project fraction = sample_project();
    fraction.seams[0].a[0].from.fraction = 1.0; // `from` is in [0, 1)
    CHECK(key(fraction) == "project.error.bad_value");

    Project dart_end = sample_project(); // ending on a dart leg
    dart_end.seams[0].a[0].to = {dart_end.pieces[0].outline[1].id, 0.5};
    CHECK(key(dart_end) == "project.error.bad_value");

    Project fold = sample_project(); // the fold edge is not a cut edge
    fold.seams[0].a[0].to = {fold.pieces[0].outline[0].id, 0.5};
    fold.seams[0].a[0].from = {fold.pieces[0].outline[5].id, 0.5};
    CHECK(key(fold) == "project.error.bad_value");

    Project overlap = sample_project(); // the band's runs may touch but not overlap
    overlap.seams[0].b[1].from.fraction = 0.4;
    CHECK(key(overlap) == "project.error.bad_value");

    Project crossing = sample_project(); // a stretch sewn to itself
    crossing.seams[0].b = crossing.seams[0].a;
    CHECK(key(crossing) == "project.error.bad_value");

    Project empty_side = sample_project();
    empty_side.seams[0].b.clear();
    CHECK(key(empty_side) == "project.error.seam");

    Project tiny = sample_project();
    tiny.seams[0].a[0].to = {tiny.pieces[0].outline[0].id, 0.00001}; // 1 µm
    CHECK(key(tiny) == "project.error.seam");

    Project duplicate = sample_project();
    duplicate.seams[0].id = duplicate.pieces[0].id;
    CHECK(key(duplicate) == "project.error.duplicate_id");

    Project density = sample_project();
    density.fabrics[0].fabric.parameters.density_g_m2 = 0.0;
    CHECK(key(density) == "project.error.bad_value");

    Project unnamed = sample_project();
    unnamed.fabrics[0].fabric.name.clear();
    CHECK(key(unnamed) == "project.error.bad_value");

    Project dangling = sample_project();
    dangling.assignments[nobody] = dangling.fabrics[0].id;
    CHECK(key(dangling) == "project.error.bad_reference");
    Project no_fabric = sample_project();
    no_fabric.assignments.begin()->second = nobody;
    CHECK(key(no_fabric) == "project.error.bad_reference");
}

TEST_CASE("ADR 0005: a point is on a piece inside its outline, outside its holes, or on either") {
    const Project project = sample_project();
    const Piece& bodice = project.pieces[0];
    constexpr double tolerance = 0.01;
    CHECK(piece_contains(bodice, {50, 150}, tolerance));
    CHECK(piece_contains(bodice, {0, 0}, tolerance));         // a corner
    CHECK(piece_contains(bodice, {220, 120}, tolerance));     // on a straight edge
    CHECK(piece_contains(bodice, {220.009, 120}, tolerance)); // just off it
    CHECK_FALSE(piece_contains(bodice, {220.02, 120}, tolerance));
    CHECK_FALSE(piece_contains(bodice, {110, 40}, tolerance)); // in the dart's opening
    CHECK_FALSE(piece_contains(bodice, {60, 200}, tolerance)); // in the hole
    CHECK(piece_contains(bodice, {65, 200}, tolerance));       // on the hole's edge
    CHECK_FALSE(piece_contains(bodice, {-500, 150}, tolerance));
    // On the curved neckline, and just above it.
    const Cubic neck = loop_segment(bodice.outline, 5);
    const Vec2 on = point_at(neck, 0.4);
    CHECK(piece_contains(bodice, on, tolerance));
    CHECK_FALSE(piece_contains(bodice, on + Vec2{0, 0.05}, tolerance));
    CHECK(piece_contains(bodice, on - Vec2{0, 0.05}, tolerance));
}

TEST_CASE("ADR 0005, FR-SEW-09, FR-SIM-02: pins, tacks and the scene are validated") {
    const auto key = [](const Project& p) {
        const std::optional<Message> m = validate(p);
        return m ? m->key : std::string("valid");
    };
    const auto path = [](const Project& p) {
        const std::optional<Message> m = validate(p);
        return m && !m->args.empty() ? m->args[0].second : std::string();
    };
    REQUIRE(key(sample_project()) == "valid");
    const Uuid nobody = UuidSource(99).next();
    const double nan = std::nan("");
    const double inf = std::numeric_limits<double>::infinity();

    Project outside = sample_project();
    outside.pins[0].at.point_mm = {300, 150};
    CHECK(key(outside) == "project.error.outside_piece");
    CHECK(path(outside) == "pins[0].at.point_mm");
    Project in_hole = sample_project();
    in_hole.pins[0].at.point_mm = {60, 200};
    CHECK(key(in_hole) == "project.error.outside_piece");
    Project missing_piece = sample_project();
    missing_piece.pins[0].at.piece = nobody;
    CHECK(key(missing_piece) == "project.error.bad_reference");
    Project nan_point = sample_project();
    nan_point.pins[0].at.point_mm = {nan, 0};
    CHECK(key(nan_point) == "project.error.bad_value");
    Project far_world = sample_project();
    far_world.pins[0].world_mm = Point3{0, inf, 0};
    CHECK(key(far_world) == "project.error.bad_value");
    Project pin_id = sample_project();
    pin_id.pins[1].id = pin_id.pins[0].id;
    CHECK(key(pin_id) == "project.error.duplicate_id");

    Project tack_b = sample_project();
    tack_b.tacks[0].b = ClothPoint{tack_b.pieces[1].id, {100, 0}}; // off the band
    CHECK(key(tack_b) == "project.error.outside_piece");
    CHECK(path(tack_b) == "tacks[0].b.point_mm");
    Project tack_a = sample_project();
    tack_a.tacks[1].a.piece = nobody;
    CHECK(key(tack_a) == "project.error.bad_reference");
    Project body_point = sample_project();
    body_point.tacks[1].b = BodyPoint{{nan, 0, 0}};
    CHECK(key(body_point) == "project.error.bad_value");

    Project twice = sample_project();
    twice.scene.placements[1].piece = twice.scene.placements[0].piece;
    CHECK(key(twice) == "project.error.duplicate_entry");
    CHECK(path(twice) == "scene.placements[1].piece");
    Project unplaced = sample_project();
    unplaced.scene.placements[0].piece = nobody;
    CHECK(key(unplaced) == "project.error.bad_reference");
    Project position = sample_project();
    position.scene.placements[0].position_mm.z = inf;
    CHECK(key(position) == "project.error.bad_value");
    Project rotation = sample_project();
    rotation.scene.placements[0].rotation_deg.y = 361;
    CHECK(key(rotation) == "project.error.bad_value");
    Project rotation_nan = sample_project();
    rotation_nan.scene.placements[0].rotation_deg.x = nan;
    CHECK(key(rotation_nan) == "project.error.bad_value");
    Project wrap = sample_project();
    wrap.scene.placements[0].wrap_radius_mm = 0.0;
    CHECK(key(wrap) == "project.error.bad_value");
    wrap.scene.placements[0].wrap_radius_mm = 10'001.0;
    CHECK(key(wrap) == "project.error.bad_value");
    Project bend = sample_project(); // FR-AVA-06
    bend.scene.placements[1].bend = Bend{0.0, 0.0};
    CHECK(key(bend) == "project.error.bad_value");
    CHECK(path(bend) == "scene.placements[1].bend.radius_mm");
    bend.scene.placements[1].bend = Bend{-10'001.0, 40.0};
    CHECK(key(bend) == "project.error.bad_value");
    CHECK(path(bend) == "scene.placements[1].bend.height_mm");
    bend.scene.placements[1].bend = Bend{nan, 40.0};
    CHECK(key(bend) == "project.error.bad_value");

    for (const char* name : {"", "../form.obj", "bodies//form.obj", "C:/form.obj",
                             "bodies\\form.obj", "project.json", "bodies/\xC0\xAF.obj"}) {
        Project body = sample_project();
        body.scene.body.file = name;
        CAPTURE(name);
        CHECK(key(body) == "project.error.bad_value");
        CHECK(path(body) == "scene.body.file");
    }
    Project scale = sample_project();
    scale.scene.body.scale = 0.0;
    CHECK(key(scale) == "project.error.bad_value");
    scale.scene.body.scale = nan;
    CHECK(key(scale) == "project.error.bad_value");
    Project builtin = sample_project();
    builtin.scene.body.source = BodySource::builtin; // the built-in body names no file
    CHECK(key(builtin) == "project.error.bad_value");
    builtin.scene.body = Body{};
    CHECK(key(builtin) == "valid");
    Project unread = sample_project();
    unread.scene.body.file = "bodies/form.stl"; // not a format read as a body (FR-AVA-07)
    CHECK(key(unread) == "project.error.bad_value");
    for (const char* name : {"bodies/form.OBJ", "a.gltf", "b.glb", "c.Fbx"}) {
        Project body = sample_project();
        body.scene.body.file = name;
        CAPTURE(name);
        CHECK(key(body) == "valid");
    }

    const auto overridden = [&key](auto set) {
        Project p = sample_project();
        set(p.scene.simulation.overrides);
        return key(p);
    };
    using O = SimulationOverrides;
    CHECK(overridden([](O& o) { o.particle_distance_mm = 3.0; }) == "valid");
    CHECK(overridden([](O& o) { o.particle_distance_mm = 30.0; }) == "valid");
    CHECK(overridden([](O& o) { o.particle_distance_mm = 2.9; }) == "project.error.bad_value");
    CHECK(overridden([](O& o) { o.particle_distance_mm = 31.0; }) == "project.error.bad_value");
    CHECK(overridden([&](O& o) { o.particle_distance_mm = nan; }) == "project.error.bad_value");
    CHECK(overridden([](O& o) { o.substeps = 0; }) == "project.error.bad_value");
    CHECK(overridden([](O& o) { o.substeps = 101; }) == "project.error.bad_value");
    CHECK(overridden([](O& o) { o.iterations = 0; }) == "project.error.bad_value");
    CHECK(overridden([](O& o) { o.iterations = 1001; }) == "project.error.bad_value");
    CHECK(overridden([](O& o) { o.gravity_m_s2 = -1.0; }) == "project.error.bad_value");
    CHECK(overridden([&](O& o) { o.gravity_m_s2 = inf; }) == "project.error.bad_value");
    CHECK(overridden([](O& o) { o.air_damping = 10.0; }) == "valid");
    CHECK(overridden([](O& o) { o.air_damping = 10.5; }) == "project.error.bad_value");
    CHECK(overridden([](O& o) { o.air_damping = -0.1; }) == "project.error.bad_value");
    CHECK(overridden([](O& o) { o.global_damping = 100.0; }) == "valid");
    CHECK(overridden([](O& o) { o.global_damping = 101.0; }) == "project.error.bad_value");
    CHECK(overridden([](O& o) { o.global_damping = -0.1; }) == "project.error.bad_value");

    Project frozen = sample_project();
    frozen.scene.frozen.push_back(frozen.scene.frozen[0]);
    CHECK(key(frozen) == "project.error.duplicate_entry");
    frozen.scene.frozen = {nobody};
    CHECK(key(frozen) == "project.error.bad_reference");
}

TEST_CASE("ADR 0005: the reader rejects bad drape data with a string-table key") {
    const json good = json::parse(to_json(sample_project()));
    const auto rejects = [](const json& file, const std::string& key) {
        Message error;
        CHECK_FALSE(from_json(file.dump(), error).has_value());
        CHECK(error.key == key);
    };
    json quality = good;
    quality["scene"]["simulation"]["quality"] = "ultra";
    rejects(quality, "project.error.bad_value");
    json solver = good;
    solver["scene"]["simulation"]["solver"] = "gpu";
    rejects(solver, "project.error.bad_value");
    json source = good;
    source["scene"]["body"]["source"] = "cloud";
    rejects(source, "project.error.bad_value");
    json no_scale = good;
    no_scale["scene"]["body"].erase("scale");
    rejects(no_scale, "project.error.missing");
    json default_file = good;
    default_file["scene"]["body"] = {{"source", "default"},
                                     {"parameters", json::object()},
                                     {"pose", "a"},
                                     {"file", "bodies/form.obj"}};
    rejects(default_file, "project.error.unknown_field");
    json override_key = good;
    override_key["scene"]["simulation"]["overrides"]["wind"] = 3;
    rejects(override_key, "project.error.unknown_field");
    json fractional = good;
    fractional["scene"]["simulation"]["overrides"]["substeps"] = 2.5;
    rejects(fractional, "project.error.wrong_type");
    json low = good;
    low["scene"]["simulation"]["overrides"]["particle_distance_mm"] = 1;
    rejects(low, "project.error.bad_value");
    json body_extra = good;
    body_extra["tacks"][1]["b"]["piece"] = good["pieces"][0]["id"];
    rejects(body_extra, "project.error.unknown_field");
    json short_point = good;
    short_point["pins"][0]["world_mm"] = json::array({1, 2});
    rejects(short_point, "project.error.wrong_type");
    json pin_key = good;
    pin_key["pins"][0]["at"]["vertex"] = 3; // never a mesh vertex (D8)
    rejects(pin_key, "project.error.unknown_field");
    json off = good;
    off["pins"][0]["at"]["point_mm"] = json::array({-50, -50});
    rejects(off, "project.error.outside_piece");
    json placed_twice = good;
    placed_twice["scene"]["placements"].push_back(placed_twice["scene"]["placements"][0]);
    rejects(placed_twice, "project.error.duplicate_entry");
}

TEST_CASE("ADR 0005: a piece's own frame is centred on its outline's bounding box") {
    const Project project = sample_project();
    const Piece& bodice = project.pieces[0];
    // x from 0 to 220; y from 0 to the top of the curved neckline, above its end nodes at 300.
    double top = 0.0;
    for (const Vec2 v : flatten_loop(bodice.outline, 1e-4)) {
        top = std::max(top, v.y);
    }
    REQUIRE(top > 300.0);
    const Vec2 centre = outline_centre(bodice);
    CHECK(centre.x == doctest::Approx(110.0).epsilon(1e-12));
    CHECK(centre.y == doctest::Approx(0.5 * top).epsilon(1e-6));
    CHECK(outline_centre(project.pieces[1]) == Vec2{100, -80}); // the band
}

TEST_CASE("ADR 0005: place_point maps the piece's frame into 3D") {
    const Project project = sample_project();
    const Piece& band = project.pieces[1]; // (0,-100)-(200,-60), centred on (100,-80)
    const auto near = [](Point3 a, Point3 b) {
        return std::abs(a.x - b.x) < 1e-9 && std::abs(a.y - b.y) < 1e-9 &&
               std::abs(a.z - b.z) < 1e-9;
    };
    // No placement is the identity placement: the piece's frame at the origin, facing +Z.
    const Placement still{band.id, {}, {}, std::nullopt};
    CHECK(near(place_point(band, still, {200, -60}), {100, 20, 0}));
    CHECK(near(place_point(band, still, {100, -80}), {0, 0, 0}));
    // Moving the piece in the layout does not move it in 3D.
    Piece moved = band;
    for (Node& n : moved.outline) {
        n.position = n.position + Vec2{500, 40};
    }
    CHECK(near(place_point(moved, still, {700, -20}), {100, 20, 0}));

    // A wrap keeps lengths along x: each local x lands on the cylinder at arc length x from the
    // centre, which stays at the origin; y is untouched.
    const Placement wrapped{band.id, {}, {}, 150.0};
    CHECK(near(place_point(band, wrapped, {100, -80}), {0, 0, 0}));
    for (const double x : {-100.0, -37.5, 12.0, 100.0}) {
        const Point3 q = place_point(band, wrapped, {100 + x, -70});
        CAPTURE(x);
        CHECK(std::hypot(q.x, q.z + 150.0) == doctest::Approx(150.0).epsilon(1e-12));
        CHECK(std::abs(150.0 * std::atan2(q.x, q.z + 150.0) - x) <= 1e-9 * std::abs(x));
        CHECK(q.z < 0.0); // the sides curve back, round a body behind
        CHECK(q.y == doctest::Approx(10.0));
    }

    // A quarter turn about Y takes the right side from +Z to +X, then the translation applies.
    const Placement turned{band.id, {10, 1000, -5}, {0, 90, 0}, std::nullopt};
    CHECK(near(place_point(band, turned, {200, -80}), {10, 1000, -105}));
    CHECK(near(place_point(band, turned, {100, -60}), {10, 1020, -5}));
    // Extrinsic X then Y then Z: 90 degrees about X, then about Z, sends local +y to world +Z
    // (Z leaves it alone) and local +x to world +Y.
    const Placement both{band.id, {}, {90, 0, 90}, std::nullopt};
    CHECK(near(place_point(band, both, {100, -79}), {0, 0, 1}));
    CHECK(near(place_point(band, both, {101, -80}), {0, 1, 0}));
}

TEST_CASE("FR-AVA-06, ADR 0007: a bend turns the top of a piece back over a horizontal axis") {
    const Project project = sample_project();
    const Piece& band = project.pieces[1]; // (0,-100)-(200,-60), centred on (100,-80)
    const double h = 5.0;
    const double r = 4.0;
    const Placement bent{band.id, {}, {}, std::nullopt, Bend{h, r}};
    const Placement flat{band.id, {}, {}, std::nullopt};
    const auto at = [&](const Placement& p, double x, double y) {
        return place_point(band, p, {100 + x, -80 + y});
    };
    // Below the bend height nothing moves; the bend starts continuously at h.
    for (const double y : {-20.0, 0.0, h}) {
        CAPTURE(y);
        CHECK(at(bent, 30, y) == at(flat, 30, y));
    }
    const Point3 above = at(bent, 30, h + 1e-9);
    CHECK(std::abs(above.y - h) < 1e-8);
    CHECK(std::abs(above.z) < 1e-8);
    // A quarter turn up, the point lies R above h and R behind, towards -Z; x is untouched.
    const Point3 quarter = at(bent, 30, h + std::numbers::pi * r / 2.0);
    CHECK(quarter.x == doctest::Approx(30.0));
    CHECK(quarter.y == doctest::Approx(h + r).epsilon(1e-12));
    CHECK(quarter.z == doctest::Approx(-r).epsilon(1e-12));
    // Lengths along y are kept: each point lies on the circle about (h, -R) at arc length y - h.
    for (const double s : {0.5, 2.0, 6.0, 10.0}) {
        const Point3 q = at(bent, -12, h + s);
        CAPTURE(s);
        CHECK(std::hypot(q.y - h, q.z + r) == doctest::Approx(r).epsilon(1e-12));
        CHECK(r * std::atan2(q.y - h, q.z + r) == doctest::Approx(s).epsilon(1e-12));
    }
    // After a wrap the bend moves every x alike, so the wrapped curve keeps its shape.
    const Placement both{band.id, {}, {}, 150.0, Bend{h, r}};
    const Point3 wrapped = at(Placement{band.id, {}, {}, 150.0}, 60, h + 3.0);
    const Point3 folded = at(both, 60, h + 3.0);
    CHECK(folded.x == doctest::Approx(wrapped.x));
    CHECK(folded.z - wrapped.z == doctest::Approx(-r * (1.0 - std::cos(3.0 / r))));
}

namespace {

// The project with nothing schema 4 added: no elastics, seams of stiffness 1 without folds, fold
// lines without angles, every placement on layer 0 and no arrangement, the body unshaped.
Project schema3_content(Project project) {
    project.elastics.clear();
    for (Seam& seam : project.seams) {
        seam.stiffness = 1.0;
        seam.fold_angle_deg.reset();
        seam.fold_strength.reset();
    }
    for (Piece& piece : project.pieces) {
        for (Path& path : piece.internals) {
            path.fold_angle_deg.reset();
            path.fold_strength.reset();
        }
    }
    for (Placement& p : project.scene.placements) {
        p.layer = 0;
        p.bend.reset();
        p.arrangement.reset();
    }
    if (project.scene.body.source == BodySource::builtin) {
        project.scene.body = Body{};
    } else {
        project.scene.body.transform.reset();
    }
    return project;
}

// `project` (schema 3 content only) as a schema 3 file.
json as_schema3(const Project& project) {
    json file = json::parse(to_json(project));
    file["schema"] = 3;
    older_fabrics(file);
    for (const char* key : {"elastics", "maps", "interfacing", "prints", "motion"}) {
        file.erase(key);
    }
    for (json& seam : file["seams"]) {
        seam.erase("stiffness");
    }
    for (json& placement : file["scene"]["placements"]) {
        placement.erase("layer");
    }
    if (file["scene"]["body"]["source"] == "default") {
        file["scene"]["body"] = {{"source", "default"}};
    }
    return file;
}

} // namespace

TEST_CASE("ADR 0007: a schema 3 project on the built-in body reads with its body-frame y values "
          "raised to the floor") {
    CHECK(schema3_body_floor_mm == 818.36);
    const Project v3 = schema3_content(builtin_body_project());
    REQUIRE(v3.scene.body == Body{});
    Message error;
    const std::optional<Project> read = from_json(as_schema3(v3).dump(2), error);
    REQUIRE_MESSAGE(read.has_value(), error.key);

    // Placements, pins held in the world and tacks to the body move up by the floor depth; x and
    // z, cloth points and a pin held where it starts do not change.
    Project expected = v3;
    expected.scene.placements[0].position_mm.y = 1100 + 818.36;
    expected.scene.placements[1].position_mm.y = 1000 + 818.36;
    expected.pins[0].world_mm = Point3{0, 1200 + 818.36, 100};
    std::get<BodyPoint>(expected.tacks[1].b).body_mm = Point3{0, 1300 + 818.36, 120};
    CHECK(*read == expected);
    CHECK_FALSE(read->pins[1].world_mm.has_value());
    CHECK(read->scene.placements[0].position_mm.y == doctest::Approx(1918.36).epsilon(1e-15));

    // Saved, it is schema 6 and reads back to the same bytes, unmoved.
    const std::string saved = to_json(*read);
    CHECK(saved.find("\"schema\": 6") != std::string::npos);
    const std::optional<Project> again = from_json(saved, error);
    REQUIRE(again.has_value());
    CHECK(*again == *read);
    CHECK(to_json(*again) == saved);

    // A mesh body has its own frame, which does not move.
    const Project mesh = schema3_content(sample_project());
    const std::optional<Project> mesh_read = from_json(as_schema3(mesh).dump(), error);
    REQUIRE_MESSAGE(mesh_read.has_value(), error.key);
    CHECK(*mesh_read == mesh);

    // Each schema has only its own keys.
    const auto refused = [](json file, const std::string& key) {
        Message e;
        CHECK_FALSE(from_json(file.dump(), e).has_value());
        CHECK(e.key == key);
    };
    json elastics = as_schema3(v3);
    elastics["elastics"] = json::array();
    refused(elastics, "project.error.unknown_field");
    json stiffness = as_schema3(v3);
    stiffness["seams"][0]["stiffness"] = 1;
    refused(stiffness, "project.error.unknown_field");
    json layer = as_schema3(v3);
    layer["scene"]["placements"][0]["layer"] = 0;
    refused(layer, "project.error.unknown_field");
    json shaped = as_schema3(v3);
    shaped["scene"]["body"]["pose"] = "a";
    refused(shaped, "project.error.unknown_field");
    json fold = as_schema3(v3);
    fold["pieces"][0]["internals"][0]["fold_angle_deg"] = 10;
    refused(fold, "project.error.unknown_field");
    json transform = as_schema3(mesh);
    transform["scene"]["body"]["transform"] = {
        {"position_mm", {0, 0, 0}}, {"rotation_deg", {0, 0, 0}}, {"scale", 1}};
    refused(transform, "project.error.unknown_field");
    json no_elastics = json::parse(to_json(v3));
    no_elastics.erase("elastics");
    refused(no_elastics, "project.error.missing");
}

TEST_CASE("FR-AVA-01, FR-AVA-02, FR-AVA-05, FR-AVA-06, FR-AVA-07, FR-SEW-06, FR-SEW-07, FR-SEW-08, "
          "FR-SEW-10, ADR 0007: schema 4 data is validated") {
    const auto key = [](const Project& p) {
        const std::optional<Message> m = validate(p);
        return m ? m->key : std::string("valid");
    };
    const auto path = [](const Project& p) {
        const std::optional<Message> m = validate(p);
        return m && !m->args.empty() ? m->args[0].second : std::string();
    };
    const double nan = std::nan("");
    const double inf = std::numeric_limits<double>::infinity();
    REQUIRE(key(builtin_body_project()) == "valid");
    REQUIRE(key(sample_project()) == "valid");
    // The built-in body's parameter names come from the body itself.
    const std::vector<std::string>& names = body_parameter_names();
    CHECK(std::find(names.begin(), names.end(), "height") != names.end());

    const auto body = [&](auto set) {
        Project p = builtin_body_project();
        set(p.scene.body);
        return std::pair{key(p), path(p)};
    };
    using P = std::pair<std::string, std::string>;
    CHECK(body([](Body& b) { b.parameters["wingspan"] = 0.0; }) ==
          P{"project.error.bad_value", "scene.body.parameters.wingspan"});
    // Each parameter keeps to its own range: 0 to 1 for a macro, -1 to 1 for a modifier.
    REQUIRE(body_parameter_range("height") == std::pair{0.0, 1.0});
    REQUIRE(body_parameter_range("measure-waist-circ") == std::pair{-1.0, 1.0});
    CHECK_FALSE(body_parameter_range("wingspan").has_value());
    CHECK(body([](Body& b) { b.parameters["height"] = 1.0; }) == P{"valid", ""});
    CHECK(body([](Body& b) { b.parameters["height"] = 0.0; }) == P{"valid", ""});
    CHECK(body([](Body& b) { b.parameters["height"] = -0.01; }).first == "project.error.bad_value");
    CHECK(body([](Body& b) { b.parameters["height"] = 1.01; }).first == "project.error.bad_value");
    CHECK(body([](Body& b) { b.parameters["measure-waist-circ"] = -1.0; }) == P{"valid", ""});
    CHECK(body([](Body& b) { b.parameters["measure-waist-circ"] = -1.01; }).first ==
          "project.error.bad_value");
    CHECK(body([&](Body& b) { b.parameters["height"] = nan; }).first == "project.error.bad_value");
    CHECK(body([](Body& b) { b.measurements["chest"] = 900.0; }) ==
          P{"project.error.bad_value", "scene.body.measurements.chest"});
    CHECK(body([](Body& b) { b.measurements["calf"] = 1.0; }) == P{"valid", ""});
    CHECK(body([](Body& b) { b.measurements["calf"] = 3000.0; }) == P{"valid", ""});
    CHECK(body([](Body& b) { b.measurements["calf"] = 0.9; }).first == "project.error.bad_value");
    CHECK(body([](Body& b) { b.measurements["calf"] = 3001.0; }).first ==
          "project.error.bad_value");
    CHECK(body([&](Body& b) { b.measurements["calf"] = inf; }).first == "project.error.bad_value");
    for (const std::string_view name : measurement_names) {
        CHECK(body([&](Body& b) { b.measurements[std::string(name)] = 500.0; }).first == "valid");
    }
    CHECK(body([](Body& b) { b.transform = BodyTransform{}; }) ==
          P{"project.error.bad_value", "scene.body"});

    const auto mesh = [&](auto set) {
        Project p = sample_project();
        set(p.scene.body);
        return std::pair{key(p), path(p)};
    };
    CHECK(mesh([](Body& b) { b.parameters["height"] = 0.5; }) ==
          P{"project.error.bad_value", "scene.body"});
    CHECK(mesh([](Body& b) { b.measurements["hip"] = 900; }).first == "project.error.bad_value");
    CHECK(mesh([](Body& b) { b.pose = Pose::t; }).first == "project.error.bad_value");
    CHECK(mesh([](Body& b) { b.transform.reset(); }) == P{"valid", ""});
    CHECK(mesh([](Body& b) { b.transform->scale = 0.001; }) == P{"valid", ""});
    CHECK(mesh([](Body& b) { b.transform->scale = 1000.0; }) == P{"valid", ""});
    CHECK(mesh([](Body& b) { b.transform->scale = 0.0009; }) ==
          P{"project.error.bad_value", "scene.body.transform"});
    CHECK(mesh([](Body& b) { b.transform->scale = 1001.0; }).first == "project.error.bad_value");
    CHECK(mesh([](Body& b) { b.transform->rotation_deg.z = 361.0; }).first ==
          "project.error.bad_value");
    CHECK(mesh([&](Body& b) { b.transform->position_mm.x = inf; }).first ==
          "project.error.bad_value");

    // Arrangement points belong to the built-in body; layers run 0 to 9.
    Project pocket = builtin_body_project();
    pocket.scene.placements[0].arrangement = "pocket";
    CHECK(key(pocket) == "project.error.bad_value");
    CHECK(path(pocket) == "scene.placements[0].arrangement");
    for (const std::string_view name : arrangement_names) {
        Project p = builtin_body_project();
        p.scene.placements[0].arrangement = std::string(name);
        CHECK(key(p) == "valid");
    }
    Project on_mesh = sample_project();
    on_mesh.scene.placements[0].arrangement = "front_bodice";
    CHECK(key(on_mesh) == "project.error.bad_value");
    Project layer = sample_project();
    layer.scene.placements[0].layer = 9;
    CHECK(key(layer) == "valid");
    layer.scene.placements[0].layer = 10;
    CHECK(key(layer) == "project.error.bad_value");
    CHECK(path(layer) == "scene.placements[0].layer");
    layer.scene.placements[0].layer = -1;
    CHECK(key(layer) == "project.error.bad_value");

    // Seam stiffness and fold; a fold only on a welded seam.
    const auto seam = [&](auto set) {
        Project p = sample_project();
        set(p.seams[0]);
        return std::pair{key(p), path(p)};
    };
    CHECK(seam([](Seam& s) { s.stiffness = 0.05; }) == P{"valid", ""});
    CHECK(seam([](Seam& s) { s.stiffness = 20.0; }) == P{"valid", ""});
    CHECK(seam([](Seam& s) { s.stiffness = 0.04; }) ==
          P{"project.error.bad_value", "seams[0].stiffness"});
    CHECK(seam([](Seam& s) { s.stiffness = 21.0; }).first == "project.error.bad_value");
    CHECK(seam([&](Seam& s) { s.stiffness = nan; }).first == "project.error.bad_value");
    CHECK(seam([](Seam& s) { s.welded = false; }) ==
          P{"project.error.bad_value", "seams[0].fold_angle_deg"});
    CHECK(seam([](Seam& s) {
              s.welded = false;
              s.fold_angle_deg.reset();
          }) == P{"project.error.bad_value", "seams[0].fold_strength"});
    CHECK(seam([](Seam& s) {
              s.welded = false;
              s.fold_angle_deg.reset();
              s.fold_strength.reset();
          }) == P{"valid", ""});
    CHECK(seam([](Seam& s) { s.fold_angle_deg = 180.0; }) == P{"valid", ""});
    CHECK(seam([](Seam& s) { s.fold_angle_deg = -180.5; }).first == "project.error.bad_value");
    CHECK(seam([](Seam& s) { s.fold_strength = 0.0; }).first == "project.error.bad_value");
    CHECK(seam([](Seam& s) { s.fold_strength = 20.5; }).first == "project.error.bad_value");

    // Fold angles and strengths only on fold lines.
    const auto line = [&](auto set) {
        Project p = sample_project();
        set(p.pieces[0].internals[0]);
        return std::pair{key(p), path(p)};
    };
    CHECK(line([](Path& l) { l.kind = PathKind::mark; }) ==
          P{"project.error.bad_value", "pieces[0].internals[0].fold_angle_deg"});
    CHECK(line([](Path& l) {
              l.kind = PathKind::pleat;
              l.fold_angle_deg.reset();
          }) == P{"project.error.bad_value", "pieces[0].internals[0].fold_strength"});
    CHECK(line([](Path& l) { l.fold_angle_deg = 181.0; }).first == "project.error.bad_value");
    CHECK(line([](Path& l) { l.fold_strength = 0.01; }).first == "project.error.bad_value");
    CHECK(line([](Path& l) { l.fold_strength.reset(); }) == P{"valid", ""});

    // Elastics: ratio, strength, and a run by the seam-run rules.
    const auto elastic = [&](auto set) {
        Project p = sample_project();
        set(p, p.elastics[0]);
        return std::pair{key(p), path(p)};
    };
    using E = Elastic;
    CHECK(elastic([](Project&, E& e) { e.ratio = 0.3; }) == P{"valid", ""});
    CHECK(elastic([](Project&, E& e) { e.ratio = 1.0; }) == P{"valid", ""});
    CHECK(elastic([](Project&, E& e) { e.ratio = 0.29; }) ==
          P{"project.error.bad_value", "elastics[0].ratio"});
    CHECK(elastic([](Project&, E& e) { e.ratio = 1.01; }).first == "project.error.bad_value");
    CHECK(elastic([](Project&, E& e) { e.strength_n = 1000.0; }) == P{"valid", ""});
    CHECK(elastic([](Project&, E& e) { e.strength_n = 0.0; }) ==
          P{"project.error.bad_value", "elastics[0].strength_n"});
    CHECK(elastic([](Project&, E& e) { e.strength_n = 1000.5; }).first ==
          "project.error.bad_value");
    CHECK(elastic([&](Project&, E& e) { e.strength_n = nan; }).first == "project.error.bad_value");
    CHECK(elastic([](Project&, E& e) { e.run.piece = UuidSource(99).next(); }) ==
          P{"project.error.bad_reference", "elastics[0].run.piece"});
    CHECK(elastic([](Project& p, E& e) { e.id = p.seams[0].id; }).first ==
          "project.error.duplicate_id");
    CHECK(elastic([](Project&, E& e) { e.run.to.fraction = 0.10001; }).first ==
          "project.error.seam");         // 2 µm
    CHECK(elastic([](Project& p, E& e) { // on a dart leg
              e.run = {p.pieces[0].id,
                       {p.pieces[0].outline[1].id, 0.2},
                       {p.pieces[0].outline[1].id, 0.8},
                       false};
          })
              .first == "project.error.bad_value");
    CHECK(elastic([](Project& p, E& e) { // along the fold line, an internal path
              const Uuid line = p.pieces[0].internals[0].nodes[0].id;
              e.run = {p.pieces[0].id, {line, 0.0}, {line, 1.0}, false};
          }) == P{"valid", ""});
    CHECK(elastic([](Project& p, E& e) { // round the hole
              const std::vector<Node>& hole = p.pieces[0].holes[0].nodes;
              e.run = {p.pieces[0].id, {hole.front().id, 0.0}, {hole.back().id, 1.0}, false};
          }) == P{"valid", ""});
}

TEST_CASE("ADR 0007, NFR-QUAL-05: the reader rejects bad schema 4 values with a string-table key") {
    const json builtin = json::parse(to_json(builtin_body_project()));
    const json mesh = json::parse(to_json(sample_project()));
    const auto rejects = [](const json& file, const std::string& key) {
        Message error;
        CHECK_FALSE(from_json(file.dump(), error).has_value());
        CHECK(error.key == key);
    };
    const auto changed = [](json file, auto set) {
        set(file);
        return file;
    };
    using J = json&;
    rejects(changed(builtin, [](J f) { f["scene"]["body"]["parameters"] = 3; }),
            "project.error.wrong_type");
    rejects(changed(builtin, [](J f) { f["scene"]["body"]["parameters"]["height"] = "tall"; }),
            "project.error.wrong_type");
    rejects(changed(builtin, [](J f) { f["scene"]["body"]["parameters"]["wingspan"] = 0.1; }),
            "project.error.bad_value");
    rejects(changed(builtin, [](J f) { f["scene"]["body"]["measurements"] = json::array(); }),
            "project.error.wrong_type");
    rejects(changed(builtin, [](J f) { f["scene"]["body"]["measurements"]["waist"] = nullptr; }),
            "project.error.wrong_type");
    rejects(changed(builtin, [](J f) { f["scene"]["body"]["pose"] = "sitting"; }),
            "project.error.bad_value");
    rejects(changed(builtin, [](J f) { f["scene"]["body"]["pose"] = 1; }),
            "project.error.wrong_type");
    rejects(changed(builtin, [](J f) { f["scene"]["body"].erase("pose"); }),
            "project.error.missing");
    rejects(changed(builtin, [](J f) { f["scene"]["body"].erase("parameters"); }),
            "project.error.missing");
    rejects(changed(builtin, [](J f) { f["scene"]["body"]["scale"] = 1; }),
            "project.error.unknown_field");
    rejects(changed(builtin, [](J f) { f["scene"]["placements"][0]["arrangement"] = 3; }),
            "project.error.wrong_type");
    rejects(changed(builtin, [](J f) { f["scene"]["placements"][0]["arrangement"] = "hat"; }),
            "project.error.bad_value");
    rejects(changed(builtin, [](J f) { f["scene"]["placements"][0]["layer"] = 2.5; }),
            "project.error.wrong_type");
    rejects(changed(builtin, [](J f) { f["scene"]["placements"][0]["layer"] = "1"; }),
            "project.error.wrong_type");
    rejects(changed(builtin, [](J f) { f["scene"]["placements"][0]["layer"] = 12; }),
            "project.error.bad_value");
    // A bend (FR-AVA-06) is an object of exactly a height and a radius.
    rejects(changed(builtin, [](J f) { f["scene"]["placements"][0]["bend"] = 40; }),
            "project.error.wrong_type");
    rejects(changed(builtin, [](J f) { f["scene"]["placements"][0]["bend"] = {{"height_mm", 1}}; }),
            "project.error.missing");
    rejects(changed(builtin,
                    [](J f) {
                        f["scene"]["placements"][0]["bend"] = {
                            {"height_mm", 1}, {"radius_mm", 40}, {"angle", 3}};
                    }),
            "project.error.unknown_field");
    rejects(changed(builtin,
                    [](J f) {
                        f["scene"]["placements"][0]["bend"] = {{"height_mm", 1},
                                                               {"radius_mm", "40"}};
                    }),
            "project.error.wrong_type");
    rejects(changed(mesh, [](J f) { f["scene"]["body"]["parameters"] = json::object(); }),
            "project.error.unknown_field");
    rejects(changed(mesh, [](J f) { f["scene"]["body"]["transform"].erase("scale"); }),
            "project.error.missing");
    rejects(changed(mesh, [](J f) { f["scene"]["body"]["transform"]["skew"] = 0; }),
            "project.error.unknown_field");
    rejects(changed(mesh, [](J f) { f["scene"]["body"]["transform"]["rotation_deg"] = {1, 2}; }),
            "project.error.wrong_type");
    rejects(changed(mesh, [](J f) { f["scene"]["body"]["transform"] = "identity"; }),
            "project.error.wrong_type");
    rejects(changed(mesh, [](J f) { f["scene"]["body"]["file"] = "bodies/form.ply"; }),
            "project.error.bad_value");
    rejects(changed(mesh, [](J f) { f["seams"][0]["stiffness"] = "stiff"; }),
            "project.error.wrong_type");
    rejects(changed(mesh, [](J f) { f["seams"][0]["fold_angle_deg"] = nullptr; }),
            "project.error.wrong_type");
    rejects(changed(mesh, [](J f) { f["seams"][0]["fold_strength"] = 0; }),
            "project.error.bad_value");
    rejects(changed(mesh, [](J f) { f["pieces"][0]["internals"][0]["fold_strength"] = "4"; }),
            "project.error.wrong_type");
    rejects(changed(mesh, [](J f) { f["pieces"][0]["internals"][0]["fold"] = 4; }),
            "project.error.unknown_field");
    rejects(changed(mesh, [](J f) { f["elastics"] = json::object(); }), "project.error.wrong_type");
    rejects(changed(mesh, [](J f) { f["elastics"][0].erase("ratio"); }), "project.error.missing");
    rejects(changed(mesh, [](J f) { f["elastics"][0]["colour"] = "white"; }),
            "project.error.unknown_field");
    rejects(changed(mesh, [](J f) { f["elastics"][0]["strength_n"] = true; }),
            "project.error.wrong_type");
    rejects(changed(mesh, [](J f) { f["elastics"][0]["run"].erase("reversed"); }),
            "project.error.missing");
    rejects(changed(mesh, [](J f) { f["elastics"][0]["run"] = json::array(); }),
            "project.error.wrong_type");
    rejects(changed(mesh, [](J f) { f["elastics"][0]["ratio"] = 0.1; }), "project.error.bad_value");
    // Optional keys may be left out: stiffness 1, layer 0, strength 20 N.
    json defaults = mesh;
    defaults["seams"][0].erase("stiffness");
    defaults["scene"]["placements"][1].erase("layer");
    defaults["elastics"][0].erase("strength_n");
    Message error;
    const std::optional<Project> read = from_json(defaults.dump(), error);
    REQUIRE_MESSAGE(read.has_value(), error.key);
    CHECK(read->seams[0].stiffness == 1.0);
    CHECK(read->scene.placements[1].layer == 0);
    CHECK(read->elastics[0].strength_n == 20.0);
}
