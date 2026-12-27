// OBJ export (FR-EXP-01, M2 prep criterion P9): vertex and face counts, welding, the thick shell,
// units and UV scale, determinism and errors.
#include <fuail/core/fabric.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/obj.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <map>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using fuail::Message;
using fuail::UuidSource;
using fuail::io::export_obj;
using fuail::io::flat_positions;
using fuail::io::ObjAxes;
using fuail::io::ObjOptions;
using fuail::io::ObjUnits;
using fuail::mesh::ProjectMesh;
using fuail::mesh::Vec3;
using namespace fuail::pattern;

namespace {

Piece polygon_piece(UuidSource& ids, std::string name, const std::vector<Vec2>& points) {
    Piece p;
    p.id = ids.next();
    p.name = std::move(name);
    for (const Vec2 at : points) {
        Node n;
        n.id = ids.next();
        n.position = at;
        p.outline.push_back(n);
    }
    return p;
}

// Two 100 x 50 mm rectangles, A's top sewn to B's bottom (B in denim, A in the default calico),
// and a 400 x 300 mm panel with a waist dart 40 mm wide and 100 mm deep.
Project sample() {
    UuidSource ids(7);
    Project project;
    project.pieces.push_back(polygon_piece(ids, "A", {{0, 0}, {100, 0}, {100, 50}, {0, 50}}));
    project.pieces.push_back(polygon_piece(ids, "B", {{0, 60}, {100, 60}, {100, 110}, {0, 110}}));
    Piece panel = polygon_piece(
        ids, "Panel",
        {{200, 0}, {600, 0}, {600, 300}, {420, 300}, {400, 200}, {380, 300}, {200, 300}});
    panel.darts.push_back(
        {ids.next(), panel.outline[3].id, panel.outline[4].id, panel.outline[5].id});
    project.pieces.push_back(panel);
    const Piece& a = project.pieces[0];
    const Piece& b = project.pieces[1];
    project.seams.push_back(
        Seam{ids.next(),
             {SeamRun{a.id, {a.outline[2].id, 0.0}, {a.outline[2].id, 1.0}, false}},
             {SeamRun{b.id, {b.outline[0].id, 0.0}, {b.outline[0].id, 1.0}, true}}});
    const fuail::fabric::Preset* denim = fuail::fabric::find_preset("denim");
    REQUIRE(denim != nullptr);
    project.fabrics.push_back({ids.next(), denim->fabric});
    project.assignments[b.id] = project.fabrics[0].id;
    return project;
}

Project square() {
    UuidSource ids(8);
    Project project;
    project.pieces.push_back(
        polygon_piece(ids, "Square", {{0, 0}, {100, 0}, {100, 100}, {0, 100}}));
    return project;
}

ProjectMesh mesh_of(const Project& project) {
    Message error;
    std::optional<ProjectMesh> m = fuail::mesh::mesh_project(project, {}, error);
    REQUIRE_MESSAGE(m.has_value(), error.key);
    return std::move(*m);
}

std::string export_at(const Project& project, const ProjectMesh& m,
                      const std::vector<std::vector<Vec3>>& positions, const ObjOptions& options) {
    Message error;
    const std::optional<std::string> text = export_obj(project, m, positions, options, error);
    REQUIRE_MESSAGE(text.has_value(), error.key);
    return *text;
}

std::string export_text(const Project& project, const ProjectMesh& m, const ObjOptions& options) {
    return export_at(project, m, flat_positions(m), options);
}

struct Corner {
    std::size_t v = 0;  // 0-based
    std::size_t vt = 0; // 0-based
};

struct Obj {
    std::map<std::string, std::string> header; // "# key: value" comments
    std::vector<Vec3> v;
    std::vector<std::pair<double, double>> vt;
    std::vector<std::vector<Corner>> f;
    std::vector<std::string> objects;
    std::vector<std::string> groups;
};

Obj parse(const std::string& text) {
    Obj obj;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        std::istringstream in(line);
        std::string tag;
        in >> tag;
        if (tag == "#") {
            const std::size_t colon = line.find(": ");
            if (colon != std::string::npos) {
                obj.header[line.substr(2, colon - 2)] = line.substr(colon + 2);
            }
        } else if (tag == "v") {
            Vec3 p;
            in >> p.x >> p.y >> p.z;
            obj.v.push_back(p);
        } else if (tag == "vt") {
            double u = 0.0;
            double w = 0.0;
            in >> u >> w;
            obj.vt.emplace_back(u, w);
        } else if (tag == "f") {
            std::vector<Corner> face;
            std::string corner;
            while (in >> corner) {
                const std::size_t slash = corner.find('/');
                face.push_back({std::stoul(corner.substr(0, slash)) - 1,
                                std::stoul(corner.substr(slash + 1)) - 1});
            }
            obj.f.push_back(face);
        } else if (tag == "o") {
            obj.objects.push_back(line.substr(2));
        } else if (tag == "g") {
            obj.groups.push_back(line.substr(2));
        }
    }
    return obj;
}

// How many pairs of `v` lines lie within 1e-9 of each other.
std::size_t coincident(const Obj& obj) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < obj.v.size(); ++i) {
        for (std::size_t k = i + 1; k < obj.v.size(); ++k) {
            const Vec3 d{obj.v[i].x - obj.v[k].x, obj.v[i].y - obj.v[k].y, obj.v[i].z - obj.v[k].z};
            n += std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) <= 1e-9 ? 1U : 0U;
        }
    }
    return n;
}

std::size_t vertices(const ProjectMesh& m) {
    std::size_t n = 0;
    for (const auto& p : m.pieces) {
        n += p.positions.size();
    }
    return n;
}

std::size_t triangles(const ProjectMesh& m) {
    std::size_t n = 0;
    for (const auto& p : m.pieces) {
        n += p.triangles.size();
    }
    return n;
}

// Edges used by one triangle only, over every piece's own mesh.
std::size_t boundary_edges(const ProjectMesh& m) {
    std::size_t n = 0;
    for (const auto& p : m.pieces) {
        std::map<std::pair<std::uint32_t, std::uint32_t>, int> uses;
        for (const auto& t : p.triangles) {
            for (std::size_t k = 0; k < 3; ++k) {
                ++uses[std::minmax(t[k], t[(k + 1) % 3])];
            }
        }
        for (const auto& [edge, count] : uses) {
            n += count == 1 ? 1U : 0U;
        }
    }
    return n;
}

// True when every directed edge appears exactly once and its reverse exactly once: a closed,
// consistently oriented surface.
bool closed_and_oriented(const Obj& obj) {
    std::map<std::pair<std::size_t, std::size_t>, int> directed;
    for (const auto& face : obj.f) {
        for (std::size_t k = 0; k < face.size(); ++k) {
            ++directed[{face[k].v, face[(k + 1) % face.size()].v}];
        }
    }
    for (const auto& [edge, count] : directed) {
        const auto reverse = directed.find({edge.second, edge.first});
        if (count != 1 || reverse == directed.end() || reverse->second != 1) {
            return false;
        }
    }
    return true;
}

// The enclosed volume, positive when the faces point outward.
double volume(const Obj& obj) {
    double sum = 0.0;
    for (const auto& face : obj.f) {
        const Vec3 a = obj.v[face[0].v];
        for (std::size_t k = 1; k + 1 < face.size(); ++k) {
            const Vec3 b = obj.v[face[k].v];
            const Vec3 c = obj.v[face[k + 1].v];
            sum += a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) +
                   a.z * (b.x * c.y - b.y * c.x);
        }
    }
    return sum / 6.0;
}

} // namespace

TEST_CASE("FR-EXP-01: thin and unwelded, every piece vertex and triangle is written once") {
    const Project project = sample();
    const ProjectMesh m = mesh_of(project);
    const Obj obj = parse(export_text(project, m, {}));
    CHECK(obj.v.size() == vertices(m));
    CHECK(obj.vt.size() == vertices(m));
    CHECK(obj.f.size() == triangles(m));
    CHECK(obj.objects == std::vector<std::string>{"A", "B", "Panel"});
    CHECK(obj.header.at("units") == "mm (1 unit = 1 mm)");
    CHECK(obj.header.at("seams") == "unwelded");
    CHECK(obj.header.at("shell") == "thin");
    for (const auto& face : obj.f) {
        CHECK(face.size() == 3);
    }
}

TEST_CASE("FR-EXP-01: welding merges every seam and dart pair and leaves no duplicate vertex") {
    const Project project = sample();
    const ProjectMesh m = mesh_of(project);
    REQUIRE(m.seams.size() == 1);
    REQUIRE(m.darts.size() == 1);
    // No vertex is in two pairs here; the dart's last pair is the apex with itself.
    const std::size_t merged = m.seams[0].pairs.size() + m.darts[0].pairs.size() - 1;
    ObjOptions options;
    options.welded = true;
    const Obj obj = parse(export_text(project, m, options));
    CHECK(obj.v.size() == vertices(m) - merged);
    CHECK(obj.vt.size() == vertices(m)); // UVs stay per piece
    CHECK(obj.f.size() == triangles(m));
    CHECK(obj.objects == std::vector<std::string>{"garment"});
    CHECK(obj.groups == std::vector<std::string>{"A", "B", "Panel"});
    CHECK(obj.header.at("seams") == "welded");
    // A welded seam vertex sits halfway between A's top (y = 50) and B's bottom (y = 60), and
    // keeps a different UV on each piece.
    std::size_t on_seam = 0;
    for (const Vec3 p : obj.v) {
        on_seam += std::abs(p.y - 55.0) < 1e-9 ? 1U : 0U;
    }
    CHECK(on_seam == m.seams[0].pairs.size());
    std::map<std::size_t, std::vector<std::size_t>> uvs_of;
    for (const auto& face : obj.f) {
        for (const Corner c : face) {
            uvs_of[c.v].push_back(c.vt);
        }
    }
    std::size_t split = 0;
    for (auto& [v, uvs] : uvs_of) {
        if (std::abs(obj.v[v].y - 55.0) < 1e-9 && obj.v[v].x > 1.0 && obj.v[v].x < 99.0) {
            std::ranges::sort(uvs);
            split += uvs.front() != uvs.back() ? 1U : 0U;
        }
    }
    CHECK(split == m.seams[0].pairs.size() - 2); // every seam vertex but the two corners checked

    // Placed as sewn, B's bottom lying on A's top: unwelded, every seam vertex is there twice;
    // welded, no two vertices coincide.
    std::vector<std::vector<Vec3>> sewn = flat_positions(m);
    for (Vec3& p : sewn[1]) {
        p.y -= 10.0;
    }
    CHECK(coincident(parse(export_at(project, m, sewn, {}))) == m.seams[0].pairs.size());
    CHECK(coincident(parse(export_at(project, m, sewn, options))) == 0);
}

TEST_CASE("FR-EXP-01: thick output is a closed, outward-facing shell, fabric thickness thick") {
    const Project project = sample();
    const ProjectMesh m = mesh_of(project);
    // Calico is 0.35 mm, denim 0.8 mm; A and the panel are calico, B denim.
    const double calico = fuail::fabric::default_fabric().parameters.thickness_mm;
    const double denim = fuail::fabric::find_preset("denim")->fabric.parameters.thickness_mm;
    const double panel_area = 400.0 * 300.0 - 0.5 * 40.0 * 100.0;

    ObjOptions options;
    options.thick = true;
    SUBCASE("unwelded: one shell per piece") {
        const Obj obj = parse(export_text(project, m, options));
        CHECK(obj.v.size() == 2 * vertices(m));
        CHECK(obj.f.size() == 2 * triangles(m) + 2 * boundary_edges(m));
        CHECK(closed_and_oriented(obj));
        CHECK(
            volume(obj) ==
            doctest::Approx(5000.0 * calico + 5000.0 * denim + panel_area * calico).epsilon(1e-9));
        CHECK(obj.header.at("shell") == "thick");
    }
    SUBCASE("welded: one shell for the garment") {
        options.welded = true;
        const Obj obj = parse(export_text(project, m, options));
        const std::size_t merged = m.seams[0].pairs.size() + m.darts[0].pairs.size() - 1;
        CHECK(obj.v.size() == 2 * (vertices(m) - merged));
        CHECK(closed_and_oriented(obj));
        CHECK(volume(obj) > 0.0);
    }
}

TEST_CASE("FR-EXP-01: a 100 mm square in metres measures 0.1 and its UVs give back millimetres") {
    const Project project = square();
    const ProjectMesh m = mesh_of(project);
    ObjOptions options;
    options.units = ObjUnits::m;
    const Obj obj = parse(export_text(project, m, options));
    CHECK(obj.header.at("units") == "m (1 unit = 1000 mm)");
    double lo_x = std::numeric_limits<double>::infinity();
    double lo_y = lo_x;
    double hi_x = -lo_x;
    double hi_y = -lo_x;
    for (const Vec3 p : obj.v) {
        lo_x = std::min(lo_x, p.x);
        lo_y = std::min(lo_y, p.y);
        hi_x = std::max(hi_x, p.x);
        hi_y = std::max(hi_y, p.y);
        CHECK(p.z == 0.0);
    }
    CHECK(std::abs(hi_x - lo_x - 0.1) < 1e-9);
    CHECK(std::abs(hi_y - lo_y - 0.1) < 1e-9);

    // "uv_scale_mm: 100 (...)" and "uv_origin_mm: 0 0 (...)".
    const double scale = std::stod(obj.header.at("uv_scale_mm"));
    std::istringstream origin(obj.header.at("uv_origin_mm"));
    double ox = 0.0;
    double oy = 0.0;
    origin >> ox >> oy;
    CHECK(scale == 100.0);
    for (const auto& [u, w] : obj.vt) {
        CHECK(u >= 0.0);
        CHECK(u <= 1.0);
        CHECK(w >= 0.0);
        CHECK(w <= 1.0);
    }
    for (const auto& face : obj.f) {
        for (const Corner c : face) {
            CHECK(std::abs(obj.vt[c.vt].first * scale + ox - obj.v[c.v].x * 1000.0) < 1e-9);
            CHECK(std::abs(obj.vt[c.vt].second * scale + oy - obj.v[c.v].y * 1000.0) < 1e-9);
        }
    }

    options.units = ObjUnits::cm;
    const Obj cm = parse(export_text(project, m, options));
    CHECK(cm.header.at("units") == "cm (1 unit = 10 mm)");
    CHECK(cm.v[0].x * 10.0 == doctest::Approx(obj.v[0].x * 1000.0));

    // Draped positions say they are in world axes; the positions themselves are unchanged.
    CHECK(obj.header.at("axes") ==
          "x and y are the pattern's x and y; z is along the pattern's normal");
    options.axes = ObjAxes::world;
    const Obj world = parse(export_text(project, m, options));
    CHECK(world.header.at("axes") == "world; y up, z the body's front, x the body's left");
    CHECK(world.v == cm.v);

    // Standing up along +z, as Unreal takes an OBJ (FR-EXP-07, M6 C14).
    options.units = fuail::io::obj_frame(fuail::io::ExportTarget::unreal).units;
    options.up = fuail::io::obj_frame(fuail::io::ExportTarget::unreal).up;
    const Obj standing = parse(export_text(project, m, options));
    CHECK(standing.header.at("axes") == "world; z up, -y the body's front, x the body's left");
    REQUIRE(standing.v.size() == cm.v.size());
    for (std::size_t i = 0; i < cm.v.size(); ++i) {
        CHECK(standing.v[i].x == cm.v[i].x);
        CHECK(standing.v[i].y == -cm.v[i].z);
        CHECK(standing.v[i].z == cm.v[i].y);
    }
}

TEST_CASE("FR-EXP-01: the layout's longer side spans the UV square, the other keeps the scale") {
    const Project project = sample();
    const ProjectMesh m = mesh_of(project);
    const Obj obj = parse(export_text(project, m, {}));
    // The layout runs from (0, 0) to (600, 300) mm.
    CHECK(std::stod(obj.header.at("uv_scale_mm")) == 600.0);
    double hi_u = 0.0;
    double hi_v = 0.0;
    for (const auto& [u, w] : obj.vt) {
        hi_u = std::max(hi_u, u);
        hi_v = std::max(hi_v, w);
    }
    CHECK(hi_u == 1.0);
    CHECK(hi_v == doctest::Approx(0.5));
}

TEST_CASE("FR-EXP-01: the same input gives the same bytes") {
    const Project project = sample();
    ObjOptions options;
    options.welded = true;
    options.thick = true;
    options.units = ObjUnits::cm;
    const std::string first = export_text(project, mesh_of(project), options);
    const std::string second = export_text(project, mesh_of(project), options);
    CHECK(first == second);
}

TEST_CASE("FR-EXP-01: piece names become OBJ names that parsers accept, each once") {
    Project project = sample();
    project.pieces[0].name = "Front piece #1";
    project.pieces[1].name = "Front_piece__1";
    project.pieces[2].name = "Cúl";
    const ProjectMesh m = mesh_of(project);
    const Obj obj = parse(export_text(project, m, {}));
    CHECK(obj.objects == std::vector<std::string>{"Front_piece__1", "Front_piece__1_2", "Cúl"});
}

TEST_CASE("FR-EXP-01: bad input is refused with a string-table key") {
    const Project project = sample();
    const ProjectMesh m = mesh_of(project);
    std::vector<std::vector<Vec3>> positions = flat_positions(m);
    Message error;
    const auto fails_with = [&](const Project& p, const ProjectMesh& pm,
                                const std::vector<std::vector<Vec3>>& at) {
        error = {};
        return !export_obj(p, pm, at, {}, error).has_value() ? error.key : std::string("passed");
    };

    CHECK(fails_with(project, m, {positions[0], positions[1]}) == "obj.error.position_sets");
    CHECK(error.args.size() == 2);

    std::vector<std::vector<Vec3>> short_piece = positions;
    short_piece[1].pop_back();
    CHECK(fails_with(project, m, short_piece) == "obj.error.positions");
    CHECK(error.args[0].second == "B");

    std::vector<std::vector<Vec3>> nan = positions;
    nan[2][3].z = std::numeric_limits<double>::quiet_NaN();
    CHECK(fails_with(project, m, nan) == "obj.error.not_finite");

    const Project other = square();
    CHECK(fails_with(other, m, positions) == "obj.error.mesh_mismatch");
    ProjectMesh bad_triangle = m;
    bad_triangle.pieces[0].triangles[0][1] = 100000;
    CHECK(fails_with(project, bad_triangle, positions) == "obj.error.mesh_mismatch");

    CHECK(fails_with(Project{}, ProjectMesh{}, {}) == "obj.error.empty");

    Project invalid = project;
    invalid.assignments[invalid.pieces[0].id] = invalid.pieces[1].id; // not a fabric
    CHECK(fails_with(invalid, m, positions).starts_with("project.error."));

    // Welding checks the pairs too.
    ProjectMesh bad_pair = m;
    bad_pair.seams[0].pairs[0].a.vertex = 100000;
    ObjOptions welded;
    welded.welded = true;
    error = {};
    CHECK_FALSE(export_obj(project, bad_pair, positions, welded, error).has_value());
    CHECK(error.key == "obj.error.mesh_mismatch");
}
