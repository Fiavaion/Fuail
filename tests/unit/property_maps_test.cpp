// Painted property maps and interfacing (FR-PNT-01 to 05, FR-PNT-08; ADR 0009, M4 criteria C3 to
// C7).
#include <fuail/core/commands.hpp>
#include <fuail/core/construction.hpp>
#include <fuail/core/container.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using namespace fuail;
using namespace fuail::pattern;
using nlohmann::json;

namespace {

const std::string piece_text = "a0000000-0000-4000-8000-000000000001";
const Uuid piece_id = *Uuid::parse(piece_text);

void ok(Document& doc, const std::string& name, const json& args) {
    const std::optional<Message> error = doc.run(name, args.dump());
    INFO(name << " " << args.dump() << " -> " << (error ? error->key : std::string("ok")));
    REQUIRE_FALSE(error.has_value());
}

std::string refused(Document& doc, const std::string& name, const json& args) {
    const std::optional<Message> error = doc.run(name, args.dump());
    return error ? error->key : std::string();
}

// A 200 x 300 mm rectangle with its lower left corner at (0, 0), its grain up the page.
Document rectangle() {
    Document doc(Project{}, UuidSource(9));
    ok(doc, "piece.create_polygon",
       {{"id", piece_text},
        {"name", "Front"},
        {"points", json::parse("[[0,0],[200,0],[200,300],[0,300]]")}});
    ok(doc, "grainline.set", {{"piece", piece_text}, {"start", {100, 50}}, {"end", {100, 250}}});
    return doc;
}

double value_at(const Project& project, const Uuid& piece, Channel channel, Vec2 p) {
    const PropertyMap* map = fabric::find_map(project, piece, channel);
    return map == nullptr ? 1.0 : fabric::MapSampler(*map).multiplier(p);
}

double value_at(const Document& doc, Channel channel, Vec2 p) {
    return value_at(doc.project(), piece_id, channel, p);
}

json stroke(const char* channel, const char* operation, const json& points, double value) {
    return {{"piece", piece_text}, {"channel", channel}, {"operation", operation},
            {"points", points},    {"radius_mm", 40},    {"hardness", 0.5},
            {"strength", 1.0},     {"value", value}};
}

sim::Model build(const Project& project, double particle_distance_mm) {
    Message error;
    const auto mesh =
        mesh::mesh_project(project, {.particle_distance_mm = particle_distance_mm}, error);
    REQUIRE_MESSAGE(mesh.has_value(), error.key);
    auto model = sim::build_simulation(project, *mesh, error);
    REQUIRE_MESSAGE(model.has_value(), error.key);
    return std::move(*model);
}

Vec2 centroid(const sim::SimMesh& m, std::size_t t) {
    const auto& v = m.triangles[t];
    return (1.0 / 3.0) * (m.pattern_mm[v[0]] + m.pattern_mm[v[1]] + m.pattern_mm[v[2]]);
}

double total_mass(const sim::Model& m) {
    double mass = 0.0;
    for (const sim::VertexParams& v : m.params.vertices) {
        mass += v.mass;
    }
    return mass;
}

} // namespace

TEST_CASE("FR-PNT-02, FR-PNT-03: a texel holds 0.05x to 20x on a logarithmic scale, 1x exactly") {
    CHECK(fabric::texel_of(0.0) == fabric::neutral_texel);
    CHECK(fabric::multiplier_of(0.0) == 1.0);
    CHECK(fabric::texel_of(fabric::exponent_of(20.0)) == 65535);
    CHECK(fabric::texel_of(fabric::exponent_of(0.05)) == 1);
    CHECK(fabric::texel_of(5.0) == 65535);
    for (const double m : {0.05, 0.3, 0.999, 1.0, 1.001, 6.0, 20.0}) {
        const double e = (fabric::texel_of(fabric::exponent_of(m)) - 32768.0) / 32767.0;
        CHECK(fabric::multiplier_of(e) == doctest::Approx(m).epsilon(1e-4));
    }
}

TEST_CASE("FR-PNT-04: brush operations follow their definitions") {
    Document doc = rectangle();
    ok(doc, "map.stroke", stroke("density", "set", json::parse("[[100,150]]"), 4.0));
    const PropertyMap* map = fabric::find_map(doc.project(), piece_id, Channel::density);
    REQUIRE(map != nullptr);
    CHECK(map->mm_per_texel == 2.0);
    CHECK(value_at(doc, Channel::density, {100, 150}) == doctest::Approx(4.0).epsilon(1e-3));
    CHECK(value_at(doc, Channel::density, {118, 150}) == doctest::Approx(4.0).epsilon(1e-3));
    // Three quarters out: half way down the smoothstep, so half the exponent.
    CHECK(value_at(doc, Channel::density, {130, 150}) == doctest::Approx(2.0).epsilon(0.01));
    CHECK(value_at(doc, Channel::density, {142, 150}) == 1.0);

    ok(doc, "map.stroke", stroke("density", "add", json::parse("[[100,150]]"), 2.0));
    CHECK(value_at(doc, Channel::density, {100, 150}) == doctest::Approx(8.0).epsilon(1e-3));
    ok(doc, "map.stroke", stroke("density", "subtract", json::parse("[[100,150]]"), 4.0));
    CHECK(value_at(doc, Channel::density, {100, 150}) == doctest::Approx(2.0).epsilon(1e-3));
    ok(doc, "map.stroke", stroke("density", "add", json::parse("[[100,150]]"), 20.0));
    CHECK(value_at(doc, Channel::density, {100, 150}) == doctest::Approx(20.0).epsilon(1e-3));

    // Smoothing flattens an edge without changing a level stretch.
    ok(doc, "map.gradient",
       {{"piece", piece_text},
        {"channel", "shear"},
        {"from", {99.9, 0}},
        {"to", {100.1, 0}},
        {"from_value", 1.0},
        {"to_value", 10.0}});
    const auto step = [&] {
        return value_at(doc, Channel::shear, {103, 150}) / value_at(doc, Channel::shear, {97, 150});
    };
    CHECK(step() == doctest::Approx(10.0).epsilon(1e-3));
    json smooth = stroke("shear", "smooth", json::parse("[[100,150]]"), 1.0);
    smooth.erase("value");
    ok(doc, "map.stroke", smooth);
    CHECK(step() < 4.0);
    CHECK(value_at(doc, Channel::shear, {30, 150}) == doctest::Approx(1.0).epsilon(1e-3));

    // The result does not depend on how many points the pointer gave.
    Document few = rectangle();
    Document many = rectangle();
    ok(few, "map.stroke", stroke("shear", "add", json::parse("[[50,50],[150,250]]"), 3.0));
    json points = json::array();
    for (int i = 0; i <= 64; ++i) {
        points.push_back({50.0 + 100.0 * i / 64.0, 50.0 + 200.0 * i / 64.0});
    }
    ok(many, "map.stroke", stroke("shear", "add", points, 3.0));
    CHECK(few.project().maps == many.project().maps);
}

TEST_CASE("FR-PNT-04: fill, gradient, region, mirror line, clear, and undo as one step") {
    Document doc = rectangle();
    ok(doc, "map.gradient",
       {{"piece", piece_text},
        {"channel", "bending_warp"},
        {"from", {0, 300}},
        {"to", {0, 0}},
        {"from_value", 6.0},
        {"to_value", 1.0}});
    CHECK(value_at(doc, Channel::bending_warp, {20, 299}) == doctest::Approx(6.0).epsilon(0.01));
    CHECK(value_at(doc, Channel::bending_warp, {150, 150}) ==
          doctest::Approx(std::sqrt(6.0)).epsilon(0.01));
    CHECK(value_at(doc, Channel::bending_warp, {20, 1}) == doctest::Approx(1.0).epsilon(0.01));

    const std::string region = "c0000000-0000-4000-8000-000000000001";
    ok(doc, "internal.add",
       {{"piece", piece_text},
        {"id", region},
        {"kind", "region"},
        {"points", json::parse("[[50,200],[150,200],[150,280],[50,280]]")}});
    ok(doc, "map.fill",
       {{"piece", piece_text}, {"channel", "shear"}, {"value", 5.0}, {"region", region}});
    CHECK(value_at(doc, Channel::shear, {100, 240}) == doctest::Approx(5.0).epsilon(1e-3));
    CHECK(value_at(doc, Channel::shear, {100, 190}) == 1.0);
    CHECK(refused(doc, "map.fill",
                  {{"piece", piece_text},
                   {"channel", "shear"},
                   {"value", 5.0},
                   {"region", piece_text}}) == "command.error.not_found");

    json mirrored_stroke = stroke("thickness", "set", json::parse("[[40,100]]"), 3.0);
    mirrored_stroke["mirror_line"] = json::parse("[[100,0],[100,300]]");
    ok(doc, "map.stroke", mirrored_stroke);
    for (const double y : {70.0, 100.0, 125.0}) {
        for (const double dx : {40.0, 55.0, 75.0}) {
            CHECK(value_at(doc, Channel::thickness, {100 - dx, y}) ==
                  doctest::Approx(value_at(doc, Channel::thickness, {100 + dx, y})).epsilon(1e-3));
        }
    }

    // "stiffness" paints its five channels in one command, undone in one step.
    const Project before = doc.project();
    ok(doc, "map.fill", {{"piece", piece_text}, {"channel", "stiffness"}, {"value", 2.0}});
    for (const Channel c : fabric::stiffness_channels) {
        CHECK(value_at(doc, c, {100, 100}) == doctest::Approx(2.0).epsilon(1e-3));
    }
    CHECK(value_at(doc, Channel::density, {100, 100}) == 1.0);
    REQUIRE(doc.undo());
    CHECK(doc.project() == before);
    CHECK(to_json(doc.project()) == to_json(before));
    REQUIRE(doc.redo());
    ok(doc, "map.clear", {{"piece", piece_text}, {"channel", "stiffness"}});
    CHECK(fabric::find_map(doc.project(), piece_id, Channel::shear) == nullptr);
    CHECK(fabric::find_map(doc.project(), piece_id, Channel::thickness) != nullptr);

    // Out of range values, a stroke without its value and an unknown piece are refused.
    CHECK(
        refused(doc, "map.fill", {{"piece", piece_text}, {"channel", "shear"}, {"value", 21.0}}) ==
        "command.error.bad_value");
    json incomplete = stroke("shear", "set", json::parse("[[1,1]]"), 2.0);
    incomplete.erase("value");
    CHECK(refused(doc, "map.stroke", incomplete) == "command.error.missing");
    CHECK(refused(doc, "map.fill",
                  {{"piece", "a0000000-0000-4000-8000-00000000000f"},
                   {"channel", "shear"},
                   {"value", 2.0}}) == "command.error.not_found");
}

TEST_CASE("FR-PNT-08: moving, turning, reshaping and mirroring a piece keep its paint") {
    Document doc = rectangle();
    ok(doc, "map.stroke",
       stroke("bending_weft", "set", json::parse("[[20,20],[90,140],[180,280]]"), 9.0));
    std::vector<Vec2> probes;
    for (double x = 3.0; x < 200.0; x += 11.0) {
        for (double y = 3.0; y < 300.0; y += 13.0) {
            probes.push_back({x, y});
        }
    }
    std::vector<double> painted;
    for (const Vec2 p : probes) {
        painted.push_back(value_at(doc, Channel::bending_weft, p));
    }
    const auto unchanged = [&](const Project& project, const Uuid& piece, auto now_at,
                               double tolerance) {
        double worst = 0.0;
        for (std::size_t i = 0; i < probes.size(); ++i) {
            const double now = value_at(project, piece, Channel::bending_weft, now_at(probes[i]));
            worst = std::max(worst, std::abs(now / painted[i] - 1.0));
        }
        CHECK(worst < tolerance);
    };

    const std::shared_ptr<const Texels> texels = doc.project().maps[0].texels;
    ok(doc, "piece.move", {{"piece", piece_text}, {"offset", {1234.5, -77.25}}});
    ok(doc, "piece.rotate",
       {{"piece", piece_text}, {"centre", {1234.5, -77.25}}, {"degrees", 33.0}});
    CHECK(doc.project().maps[0].texels == texels); // never resampled
    const double a = 33.0 * 3.14159265358979323846 / 180.0;
    const auto turned = [a](Vec2 p) {
        return Vec2{1234.5 + std::cos(a) * p.x - std::sin(a) * p.y,
                    -77.25 + std::sin(a) * p.x + std::cos(a) * p.y};
    };
    unchanged(doc.project(), piece_id, turned, 1e-6);

    // A mirrored copy carries the mirror image.
    const std::string copy = "b0000000-0000-4000-8000-000000000001";
    ok(doc, "piece.mirror",
       {{"piece", piece_text},
        {"id", copy},
        {"axis_start", {2000, 0}},
        {"axis_end", {2100, 700}},
        {"linked", true}});
    unchanged(
        doc.project(), *Uuid::parse(copy),
        [&](Vec2 p) { return reflect(turned(p), {2000, 0}, {2100, 700}); }, 1e-6);
    // Moving one of a linked pair moves the other's paint with it.
    ok(doc, "piece.move", {{"piece", piece_text}, {"offset", {10, 20}}});
    unchanged(
        doc.project(), *Uuid::parse(copy),
        [&](Vec2 p) { return reflect(turned(p) + Vec2{10, 20}, {2000, 0}, {2100, 700}); }, 1e-6);

    // Painting the partner too, by the brush option.
    json both = stroke("shear", "set", json::array(), 3.0);
    const Vec2 at = turned({100, 150}) + Vec2{10, 20};
    both["points"] = json::array({json::array({at.x, at.y})});
    both["partner"] = true;
    ok(doc, "map.stroke", both);
    CHECK(value_at(doc.project(), *Uuid::parse(copy), Channel::shear,
                   reflect(at, {2000, 0}, {2100, 700})) == doctest::Approx(3.0).epsilon(1e-3));

    // A piece made longer keeps its paint; painting then extends the map and changes nothing else.
    Document longer = rectangle();
    ok(longer, "map.stroke",
       stroke("bending_weft", "set", json::parse("[[20,20],[90,140],[180,280]]"), 9.0));
    for (const std::size_t k : {std::size_t{2}, std::size_t{3}}) {
        ok(longer, "node.move",
           {{"piece", piece_text},
            {"node", longer.project().pieces[0].outline[k].id.to_string()},
            {"position", {k == 2 ? 200 : 0, 700}}});
    }
    unchanged(longer.project(), piece_id, [](Vec2 p) { return p; }, 1e-9);
    ok(longer, "map.stroke", stroke("bending_weft", "set", json::parse("[[100,640]]"), 2.0));
    unchanged(longer.project(), piece_id, [](Vec2 p) { return p; }, 1e-9);
    CHECK(value_at(longer, Channel::bending_weft, {100, 640}) ==
          doctest::Approx(2.0).epsilon(1e-3));

    ok(longer, "piece.delete", {{"piece", piece_text}});
    CHECK(longer.project().maps.empty());
}

TEST_CASE("FR-PNT-08, FR-PAT-05: unfolding a piece mirrors its paint and interfacing") {
    Document doc = rectangle();
    ok(doc, "map.stroke", stroke("density", "set", json::parse("[[160,80],[190,220]]"), 7.0));
    const std::string region = "c0000000-0000-4000-8000-000000000001";
    ok(doc, "internal.add",
       {{"piece", piece_text},
        {"id", region},
        {"kind", "region"},
        {"points", json::parse("[[20,200],[60,200],[60,280],[20,280]]")}});
    ok(doc, "interfacing.add",
       {{"piece", piece_text}, {"region", region}, {"preset", "medium_fusible"}});
    const Project before = doc.project();
    // The fold is the right-hand edge, x = 200.
    ok(doc, "fold.set",
       {{"piece", piece_text}, {"edge", before.pieces[0].outline[1].id.to_string()}});
    ok(doc, "piece.unfold", {{"piece", piece_text}});
    for (const Vec2 p : {Vec2{150, 90}, Vec2{185, 200}, Vec2{120, 80}, Vec2{40, 40}}) {
        const double painted = value_at(before, piece_id, Channel::density, p);
        CHECK(value_at(doc, Channel::density, p) == doctest::Approx(painted).epsilon(0.01));
        CHECK(value_at(doc, Channel::density, {400 - p.x, p.y}) ==
              doctest::Approx(painted).epsilon(0.01));
    }
    REQUIRE(doc.project().interfacing.size() == 2);
    CHECK(doc.project().interfacing[0].region != doc.project().interfacing[1].region);
}

TEST_CASE("FR-PNT-01, D6: each channel multiplies the solver parameter it names") {
    Document doc = rectangle();
    const sim::Model base = build(doc.project(), 15.0);
    const auto painted = [&](const char* channel, double value) {
        Document d = rectangle();
        ok(d, "map.fill", {{"piece", piece_text}, {"channel", channel}, {"value", value}});
        return build(d.project(), 15.0);
    };
    const auto ratio = [](auto now, auto was) { return static_cast<double>(now) / was; };
    const auto near = [](double v) { return doctest::Approx(v).epsilon(1e-3); };
    const std::size_t t = base.params.triangles.size() / 2;
    const std::size_t v = base.params.vertices.size() / 2;
    const sim::TriangleParams& tri = base.params.triangles[t];

    const sim::Model warp = painted("stretch_warp", 3.0);
    CHECK(ratio(warp.params.triangles[t].stretch_warp, tri.stretch_warp) == near(3.0));
    CHECK(warp.params.triangles[t].stretch_weft == tri.stretch_weft);
    CHECK(warp.params.hinges == base.params.hinges);
    CHECK(ratio(painted("stretch_weft", 0.5).params.triangles[t].stretch_weft, tri.stretch_weft) ==
          near(0.5));
    CHECK(ratio(painted("shear", 4.0).params.triangles[t].shear, tri.shear) == near(4.0));
    CHECK(ratio(painted("damping", 2.0).params.triangles[t].damping, tri.damping) == near(2.0));
    CHECK(ratio(total_mass(painted("density", 2.5)), total_mass(base)) == near(2.5));
    CHECK(ratio(painted("thickness", 3.0).params.vertices[v].thickness,
                base.params.vertices[v].thickness) == near(3.0));
    const sim::Model rough = painted("friction", 2.0);
    CHECK(ratio(rough.params.vertices[v].friction, base.params.vertices[v].friction) == near(2.0));
    CHECK(ratio(rough.params.vertices[v].friction_cloth, base.params.vertices[v].friction_cloth) ==
          near(2.0));

    // Bending both ways together scales every hinge; the warp alone leaves some hinges unchanged.
    Document bend = rectangle();
    for (const char* c : {"bending_warp", "bending_weft"}) {
        ok(bend, "map.fill", {{"piece", piece_text}, {"channel", c}, {"value", 6.0}});
    }
    const sim::Model stiff = build(bend.project(), 15.0);
    for (std::size_t h = 0; h < base.params.hinges.size(); ++h) {
        CHECK(ratio(stiff.params.hinges[h].stiffness, base.params.hinges[h].stiffness) ==
              near(6.0));
    }

    // Shrinking scales the rest shape and keeps the mass.
    const sim::Model shrunk = painted("shrink", 0.8);
    CHECK(ratio(shrunk.params.triangles[t].area, tri.area) == near(0.64));
    CHECK(ratio(shrunk.params.triangles[t].rest[0], tri.rest[0]) == near(1.25));
    CHECK(ratio(total_mass(shrunk), total_mass(base)) == near(1.0));

    // Pin weight holds each vertex where it starts, by the cloth it carries; none at 1x or below.
    CHECK(base.constraints.anchors.empty());
    CHECK(painted("pin_weight", 0.5).constraints.anchors.empty());
    const sim::Model held = painted("pin_weight", 5.0);
    REQUIRE(held.constraints.anchors.size() == held.mesh.positions.size());
    double stiffness = 0.0;
    for (const sim::Anchor& a : held.constraints.anchors) {
        stiffness += a.stiffness;
    }
    CHECK(stiffness == near(4.0 * 500.0 * 0.2 * 0.3));

    // Without paint or interfacing the parameters are the ones built before maps existed.
    Document cleared = rectangle();
    ok(cleared, "map.fill", {{"piece", piece_text}, {"channel", "shear"}, {"value", 1.0}});
    CHECK(build(cleared.project(), 15.0).params == base.params);
}

TEST_CASE("FR-PNT-08: halving the particle distance changes the sampled multipliers by under 5% "
          "RMS") {
    Document doc = rectangle();
    ok(doc, "map.gradient",
       {{"piece", piece_text},
        {"channel", "stiffness"},
        {"from", {0, 300}},
        {"to", {0, 0}},
        {"from_value", 6.0},
        {"to_value", 1.0}});
    json soft = stroke("stiffness", "add", json::parse("[[40,60],[100,200],[170,240]]"), 2.0);
    soft["hardness"] = 0.0;
    ok(doc, "map.stroke", soft);
    const sim::Model coarse = build(doc.project(), 10.0);
    const sim::Model fine = build(doc.project(), 5.0);
    double sum = 0.0;
    double weight = 0.0;
    for (std::size_t t = 0; t < fine.mesh.triangles.size(); ++t) {
        const Vec2 p = centroid(fine.mesh, t);
        // The coarse triangle holding the fine one's centroid.
        for (std::size_t k = 0; k < coarse.mesh.triangles.size(); ++k) {
            const auto& v = coarse.mesh.triangles[k];
            const Vec2 a = coarse.mesh.pattern_mm[v[0]];
            const Vec2 b = coarse.mesh.pattern_mm[v[1]];
            const Vec2 c = coarse.mesh.pattern_mm[v[2]];
            if (cross(b - a, p - a) < 0 || cross(c - b, p - b) < 0 || cross(a - c, p - c) < 0) {
                continue;
            }
            const double r = fine.params.triangles[t].stretch_warp /
                                 static_cast<double>(coarse.params.triangles[k].stretch_warp) -
                             1.0;
            sum += r * r * fine.params.triangles[t].area;
            weight += fine.params.triangles[t].area;
            break;
        }
    }
    REQUIRE(std::abs(weight / 0.06 - 1.0) < 0.01);
    const double rms = std::sqrt(sum / weight);
    MESSAGE("sampled multipliers, 10 mm to 5 mm: " << 100.0 * rms << "% RMS");
    CHECK(rms < 0.05);
}

TEST_CASE("FR-PNT-05: interfacing stiffens, weighs and thickens exactly its region") {
    Document doc = rectangle();
    const std::string region = "c0000000-0000-4000-8000-000000000001";
    ok(doc, "internal.add",
       {{"piece", piece_text},
        {"id", region},
        {"kind", "region"},
        {"points", json::parse("[[50,100],[150,100],[150,200],[50,200]]")}});
    const sim::Model base = build(doc.project(), 10.0);
    ok(doc, "interfacing.add",
       {{"piece", piece_text}, {"region", region}, {"preset", "medium_fusible"}});
    const Interfacing medium = doc.project().interfacing.at(0);
    CHECK(medium.name == "Medium fusible");
    const sim::Model fused = build(doc.project(), 10.0);
    REQUIRE(fused.mesh.triangles == base.mesh.triangles);
    std::size_t inside = 0;
    for (std::size_t t = 0; t < base.params.triangles.size(); ++t) {
        const Vec2 p = centroid(base.mesh, t);
        const bool in = p.x > 50 && p.x < 150 && p.y > 100 && p.y < 200;
        inside += in ? 1U : 0U;
        CHECK(fused.params.triangles[t].shear ==
              doctest::Approx(base.params.triangles[t].shear * (in ? medium.values.shear : 1.0)));
    }
    CHECK(inside > 100);
    // In grams and micrometres: doctest's Approx is no finer than its epsilon near zero.
    CHECK(1e3 * (total_mass(fused) - total_mass(base)) ==
          doctest::Approx(medium.values.added_g_m2 * 0.01).epsilon(1e-3));
    for (std::size_t v = 0; v < base.params.vertices.size(); ++v) {
        const Vec2 p = base.mesh.pattern_mm[v];
        const bool in = p.x > 49.99 && p.x < 150.01 && p.y > 99.99 && p.y < 200.01;
        CHECK(1e6 * (fused.params.vertices[v].thickness - base.params.vertices[v].thickness) ==
              doctest::Approx(in ? medium.values.added_mm * 1e3 : 0.0).epsilon(1e-3));
    }

    // On the whole piece, on top of the first; edited; and gone with its region.
    ok(doc, "interfacing.add", {{"piece", piece_text}, {"preset", "canvas"}});
    const Interfacing canvas = doc.project().interfacing.at(1);
    ok(doc, "interfacing.set",
       {{"interfacing", canvas.id.to_string()}, {"shear", 3.0}, {"name", "Hair canvas"}});
    CHECK(doc.project().interfacing[1].values.shear == 3.0);
    CHECK(doc.project().interfacing[1].values.bending_warp == canvas.values.bending_warp);
    ok(doc, "internal.delete", {{"piece", piece_text}, {"internal", region}});
    REQUIRE(doc.project().interfacing.size() == 1);
    CHECK(doc.project().interfacing[0].name == "Hair canvas");
    ok(doc, "interfacing.delete", {{"interfacing", canvas.id.to_string()}});
    CHECK(doc.project().interfacing.empty());

    // The presets run from light to stiff.
    const auto presets = fabric::interfacing_presets();
    REQUIRE(presets.size() == 4);
    for (std::size_t i = 1; i < presets.size(); ++i) {
        CHECK(presets[i].values.bending_warp > presets[i - 1].values.bending_warp);
        CHECK(presets[i].values.added_g_m2 > presets[i - 1].values.added_g_m2);
    }
}

TEST_CASE("FR-PNT-03, D13: maps travel in the container as 16-bit PNG, byte for byte") {
    Document doc = rectangle();
    ok(doc, "map.stroke", stroke("shear", "add", json::parse("[[20,20],[180,280]]"), 5.0));
    ok(doc, "interfacing.add", {{"piece", piece_text}, {"preset", "light_fusible"}});
    ProjectFile file{doc.project(), {{"notes.txt", {1, 2, 3}}}};
    Message error;
    const auto bytes = write_container(file, error);
    REQUIRE_MESSAGE(bytes.has_value(), error.key);
    const auto read = read_container(*bytes, error);
    REQUIRE_MESSAGE(read.has_value(), error.key);
    CHECK(*read == file);
    CHECK(write_container(*read, error) == bytes);

    // project.json on its own names the image and has no values.
    const auto bare = from_json(to_json(doc.project()), error);
    REQUIRE(bare.has_value());
    CHECK(bare->maps[0].texels == nullptr);
    CHECK(to_json(*bare) == to_json(doc.project()));
    CHECK_FALSE(write_container({*bare, {}}, error).has_value());
    CHECK(error.key == "container.error.missing_file");

    // The image itself: any byte changed is refused, as are cut-off files.
    const Texels& texels = *doc.project().maps[0].texels;
    const std::vector<std::uint8_t> png = fabric::encode_png16(texels);
    CHECK(fabric::decode_png16(png) == texels);
    for (std::size_t i = 0; i < png.size(); i += 1 + png.size() / 500) {
        std::vector<std::uint8_t> damaged = png;
        damaged[i] ^= 0x10U;
        CHECK_FALSE(fabric::decode_png16(damaged).has_value());
        CHECK_FALSE(fabric::decode_png16(std::span(png).first(i)).has_value());
    }
}

TEST_CASE("ADR 0009: a schema 4 project reads with no maps or interfacing") {
    const Document doc = rectangle();
    json file = json::parse(to_json(doc.project()));
    CHECK(file["schema"] == 6);
    file["schema"] = 4;
    Message error;
    CHECK_FALSE(from_json(file.dump(), error).has_value()); // schema 4 had no such keys
    file.erase("maps");
    file.erase("interfacing");
    file.erase("prints");
    file.erase("motion");
    const auto read = from_json(file.dump(), error);
    REQUIRE_MESSAGE(read.has_value(), error.key);
    CHECK(*read == doc.project());
}

TEST_CASE("ADR 0009: bad maps and interfacing are refused") {
    Document doc = rectangle();
    ok(doc, "map.fill", {{"piece", piece_text}, {"channel", "shear"}, {"value", 2.0}});
    ok(doc, "interfacing.add", {{"piece", piece_text}, {"preset", "light_fusible"}});
    const json good = json::parse(to_json(doc.project()));
    const auto reason = [&](auto change) {
        json file = good;
        change(file);
        Message error;
        return from_json(file.dump(), error) ? std::string() : error.key;
    };
    CHECK(reason([](json&) {}).empty());
    CHECK(reason([](json& f) { f["maps"].push_back(f["maps"][0]); }) ==
          "project.error.duplicate_entry");
    CHECK(reason([](json& f) { f["maps"][0]["image"] = "../x.png"; }) == "project.error.bad_value");
    CHECK(reason([](json& f) { f["maps"][0]["channel"] = "colour"; }) == "project.error.bad_value");
    CHECK(reason([](json& f) { f["maps"][0]["mm_per_texel"] = 0; }) == "project.error.bad_value");
    CHECK(reason([](json& f) { f["interfacing"][0]["shear"] = 0.5; }) == "project.error.bad_value");
    CHECK(reason([](json& f) { f["interfacing"][0]["region"] = f["pieces"][0]["id"]; }) ==
          "project.error.bad_reference");
    CHECK(reason([](json& f) { f["interfacing"][0]["name"] = ""; }) == "project.error.bad_value");
}
