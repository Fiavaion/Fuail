// Mesher: triangulation of pattern pieces for simulation (FR-SIM-01, NFR-PERF-04, M1 criterion
// A4).
#include <fuail/core/dxf.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/sewing.hpp>
#include <fuail/core/svg.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <numbers>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

using fuail::Message;
using fuail::Uuid;
using fuail::UuidSource;
using namespace fuail::pattern;
using namespace fuail::mesh;

namespace {

Node line_node(UuidSource& ids, Vec2 p) {
    Node n;
    n.id = ids.next();
    n.position = p;
    return n;
}

// Makes the segment from node i a cubic with these handles.
void curve(std::vector<Node>& nodes, std::size_t i, Vec2 out, Vec2 in) {
    nodes[i].segment = SegmentKind::cubic;
    nodes[i].handle_out = out;
    nodes[i].handle_in = in;
}

std::vector<Node> polygon(UuidSource& ids, const std::vector<Vec2>& points) {
    std::vector<Node> nodes;
    for (const Vec2 p : points) {
        nodes.push_back(line_node(ids, p));
    }
    return nodes;
}

// A circle of radius r about c from four cubics, anticlockwise.
std::vector<Node> circle(UuidSource& ids, Vec2 c, double r) {
    const double k = 0.5522847498307936 * r;
    const std::array<Vec2, 4> at{Vec2{r, 0}, Vec2{0, r}, Vec2{-r, 0}, Vec2{0, -r}};
    const std::array<Vec2, 4> tangent{Vec2{0, 1}, Vec2{-1, 0}, Vec2{0, -1}, Vec2{1, 0}};
    std::vector<Node> nodes;
    for (std::size_t i = 0; i < 4; ++i) {
        Node n = line_node(ids, c + at[i]);
        n.segment = SegmentKind::cubic;
        n.handle_out = c + at[i] + k * tangent[i];
        n.handle_in = c + at[(i + 1) % 4] - k * tangent[(i + 1) % 4];
        nodes.push_back(n);
    }
    return nodes;
}

Piece make_piece(UuidSource& ids, std::string name, std::vector<Node> outline) {
    Piece p;
    p.id = ids.next();
    p.name = std::move(name);
    p.outline = std::move(outline);
    return p;
}

Piece rectangle(UuidSource& ids, double w, double h) {
    return make_piece(ids, "Rectangle", polygon(ids, {{0, 0}, {w, 0}, {w, h}, {0, h}}));
}

Hole hole_circle(UuidSource& ids, Vec2 c, double r) {
    Hole hole{ids.next(), circle(ids, c, r)};
    reverse_loop(hole.nodes); // holes run clockwise
    return hole;
}

Path open_path(UuidSource& ids, PathKind kind, const std::vector<Vec2>& points) {
    return {ids.next(), kind, false, polygon(ids, points)};
}

Project project_of(std::vector<Piece> pieces) {
    Project project;
    project.pieces = std::move(pieces);
    return project;
}

// A run over the whole of outline segment i.
SeamRun whole_edge(const Piece& p, std::size_t i, bool reversed = false) {
    return SeamRun{p.id, {p.outline[i].id, 0.0}, {p.outline[i].id, 1.0}, reversed};
}

// Outline segment i of `a` sewn to segment k of `b`, sewn backward so the seam is not twisted.
Seam edge_seam(UuidSource& ids, const Piece& a, std::size_t i, const Piece& b, std::size_t k) {
    return Seam{ids.next(), {whole_edge(a, i)}, {whole_edge(b, k, true)}};
}

// A synthetic 20-piece garment, sewn: bodice fronts and backs with darts and curved armholes and
// necklines, sleeves with curved caps, collars, cuffs, six skirt panels, pockets, a waistband,
// and a facing with a hole, internal lines, a region and drill points. Each half has its side
// seam and its shoulder (across the back's shoulder dart), the sleeve cap eased into the front
// and back armholes (1:N), the underarm, the cuff eased onto the sleeve hem and the collar onto
// the two necklines; the skirt panels are sewn into a tube and gathered onto the waistband
// (1:6). The four darts are closed. Pockets, collar fall edges, hems and the facing stay free.
Project garment() {
    UuidSource ids(20);
    std::vector<Piece> pieces;
    for (int side = 0; side < 2; ++side) {
        // Bodice front with a waist dart (legs at 70 and 100, apex 110 mm up).
        auto front = polygon(ids, {{0, 0},
                                   {70, 0},
                                   {85, 110},
                                   {100, 0},
                                   {230, 0},
                                   {250, 330},
                                   {170, 470},
                                   {90, 500},
                                   {0, 420}});
        curve(front, 5, {205, 350}, {175, 420}); // armhole
        curve(front, 7, {70, 440}, {30, 420});   // neckline
        Piece p = make_piece(ids, "Bodice front", std::move(front));
        p.grainline = Grainline{{40, 50}, {40, 350}};
        p.darts.push_back({ids.next(), p.outline[1].id, p.outline[2].id, p.outline[3].id});
        pieces.push_back(std::move(p));

        // Bodice back with a shoulder dart.
        auto back = polygon(ids, {{0, 0},
                                  {240, 0},
                                  {255, 340},
                                  {180, 480},
                                  {150, 486},
                                  {140, 400},
                                  {130, 490},
                                  {80, 500},
                                  {0, 480}});
        curve(back, 2, {215, 360}, {185, 430}); // armhole
        curve(back, 7, {50, 490}, {20, 480});   // back neck
        p = make_piece(ids, "Bodice back", std::move(back));
        p.grainline = Grainline{{60, 50}, {60, 400}};
        p.darts.push_back({ids.next(), p.outline[4].id, p.outline[5].id, p.outline[6].id});
        pieces.push_back(std::move(p));

        auto sleeve = polygon(ids, {{40, 0}, {260, 0}, {300, 420}, {150, 560}, {0, 420}});
        curve(sleeve, 2, {260, 440}, {210, 560}); // cap, back
        curve(sleeve, 3, {90, 560}, {40, 440});   // cap, front
        p = make_piece(ids, "Sleeve", std::move(sleeve));
        p.grainline = Grainline{{150, 50}, {150, 450}};
        pieces.push_back(std::move(p));

        auto collar = polygon(ids, {{0, 0}, {400, 0}, {390, 70}, {10, 70}});
        curve(collar, 0, {130, -30}, {270, -30});
        curve(collar, 2, {270, 50}, {130, 50});
        pieces.push_back(make_piece(ids, "Collar", std::move(collar)));

        p = make_piece(ids, "Cuff", polygon(ids, {{0, 0}, {250, 0}, {250, 60}, {0, 60}}));
        pieces.push_back(std::move(p));

        auto pocket = polygon(ids, {{0, 40}, {40, 0}, {160, 0}, {200, 40}, {200, 200}, {0, 200}});
        curve(pocket, 0, {0, 18}, {18, 0});
        curve(pocket, 2, {182, 0}, {200, 18});
        pieces.push_back(make_piece(ids, "Pocket", std::move(pocket)));
    }
    for (int i = 0; i < 6; ++i) {
        auto panel = polygon(ids, {{0, 0}, {300, 0}, {230, 600}, {70, 600}});
        curve(panel, 0, {100, -15}, {200, -15}); // hem
        curve(panel, 2, {180, 610}, {120, 610}); // waist
        Piece p = make_piece(ids, "Skirt panel", std::move(panel));
        // A bias-cut panel every other time: the lattice follows the grainline.
        p.grainline =
            (i % 2 == 0) ? Grainline{{150, 100}, {150, 500}} : Grainline{{100, 100}, {300, 300}};
        pieces.push_back(std::move(p));
    }
    pieces.push_back(
        make_piece(ids, "Waistband", polygon(ids, {{0, 0}, {700, 0}, {700, 80}, {0, 80}})));

    Piece facing = rectangle(ids, 300, 400);
    facing.name = "Facing";
    facing.holes.push_back(hole_circle(ids, {150, 250}, 30));
    // A fold line from edge to edge, a placement mark, a curved mark and a closed region.
    facing.internals.push_back(open_path(ids, PathKind::fold, {{0, 100}, {300, 100}}));
    facing.internals.push_back(open_path(ids, PathKind::placement, {{200, 150}, {260, 150}}));
    Path mark = open_path(ids, PathKind::mark, {{180, 320}, {260, 180}});
    curve(mark.nodes, 0, {240, 330}, {280, 240});
    facing.internals.push_back(mark);
    facing.internals.push_back({ids.next(), PathKind::region, true,
                                polygon(ids, {{40, 140}, {100, 140}, {100, 360}, {40, 360}})});
    facing.points.push_back({ids.next(), {220, 120}, PointKind::drill});
    facing.points.push_back({ids.next(), {60, 50}, PointKind::mark});
    pieces.push_back(std::move(facing));

    Project project = project_of(std::move(pieces));
    const auto& all = project.pieces;
    std::vector<Seam>& seams = project.seams;
    for (std::size_t half = 0; half < 2; ++half) {
        const Piece& front = all[6 * half];
        const Piece& back = all[6 * half + 1];
        const Piece& sleeve = all[6 * half + 2];
        const Piece& collar = all[6 * half + 3];
        const Piece& cuff = all[6 * half + 4];
        seams.push_back(edge_seam(ids, front, 4, back, 1)); // side seam
        seams.push_back(
            Seam{ids.next(), // shoulder, across the back's dart
                 {whole_edge(front, 6)},
                 {SeamRun{back.id, {back.outline[3].id, 0.0}, {back.outline[6].id, 1.0}, true}}});
        seams.push_back(Seam{
            ids.next(), // sleeve cap into the armholes
            {SeamRun{sleeve.id, {sleeve.outline[2].id, 0.0}, {sleeve.outline[3].id, 1.0}, false}},
            {whole_edge(front, 5, true), whole_edge(back, 2, true)}});
        seams.push_back(edge_seam(ids, sleeve, 1, sleeve, 4)); // underarm
        seams.push_back(edge_seam(ids, cuff, 0, sleeve, 0));
        seams.push_back(Seam{ids.next(), // collar onto the front and back necklines
                             {whole_edge(collar, 0)},
                             {whole_edge(back, 7, true), whole_edge(front, 7, true)}});
    }
    Seam waist{ids.next(), {whole_edge(all[18], 0)}, {}};
    for (std::size_t i = 0; i < 6; ++i) {
        const Piece& panel = all[12 + i];
        seams.push_back(edge_seam(ids, panel, 1, all[12 + (i + 1) % 6], 3));
        waist.b.push_back(whole_edge(panel, 2, true));
    }
    seams.push_back(std::move(waist));
    return project;
}

ProjectMesh sewn_or_fail(const Project& project, double h) {
    Message error;
    auto mesh = mesh_project(project, {.particle_distance_mm = h, .flatness_mm = 0.05}, error);
    INFO("error key: ", error.key);
    REQUIRE(mesh.has_value());
    return std::move(*mesh);
}

std::vector<PieceMesh> mesh_or_fail(const Project& project, double h) {
    return sewn_or_fail(project, h).pieces;
}

double triangle_area(const PieceMesh& m, const std::array<std::uint32_t, 3>& t) {
    return 0.5 *
           cross(m.positions[t[1]] - m.positions[t[0]], m.positions[t[2]] - m.positions[t[0]]);
}

bool meshes_ok(const Project& project, const MeshSettings& settings, Message& error) {
    return mesh_project(project, settings, error).has_value();
}

double mesh_area(const PieceMesh& m) {
    double sum = 0.0;
    for (const auto& t : m.triangles) {
        sum += triangle_area(m, t);
    }
    return sum;
}

double min_angle_degrees(const PieceMesh& m, const std::array<std::uint32_t, 3>& t) {
    double smallest = 180.0;
    for (int i = 0; i < 3; ++i) {
        const Vec2 at = m.positions[t[i]];
        const Vec2 p = m.positions[t[(i + 1) % 3]] - at;
        const Vec2 q = m.positions[t[(i + 2) % 3]] - at;
        smallest = std::min(smallest, std::atan2(std::abs(cross(p, q)), dot(p, q)) * 180.0 /
                                          std::numbers::pi);
    }
    return smallest;
}

// Every triangle anticlockwise and non-degenerate, every index in range, every vertex used.
void check_well_formed(const PieceMesh& m, double h) {
    REQUIRE_FALSE(m.triangles.empty());
    std::vector<bool> used(m.positions.size(), false);
    std::size_t bad = 0;
    for (const auto& t : m.triangles) {
        for (const auto v : t) {
            REQUIRE(v < m.positions.size());
            used[v] = true;
        }
        if (!(triangle_area(m, t) > 1e-6 * h * h) || !(min_angle_degrees(m, t) > 0.5)) {
            ++bad;
        }
    }
    CHECK(bad == 0);
    CHECK(std::count(used.begin(), used.end(), false) == 0);
}

std::set<std::pair<std::uint32_t, std::uint32_t>> edge_set(const PieceMesh& m) {
    std::set<std::pair<std::uint32_t, std::uint32_t>> edges;
    for (const auto& t : m.triangles) {
        for (int i = 0; i < 3; ++i) {
            const auto a = t[i];
            const auto b = t[(i + 1) % 3];
            edges.insert({std::min(a, b), std::max(a, b)});
        }
    }
    return edges;
}

// True when the straight segment a-b is a chain of mesh edges from a vertex at a to one at b.
bool segment_is_mesh_edges(const PieceMesh& m, Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const double len = std::hypot(d.x, d.y);
    std::vector<std::pair<double, std::uint32_t>> on;
    for (std::uint32_t v = 0; v < m.positions.size(); ++v) {
        const Vec2 p = m.positions[v] - a;
        const double t = dot(p, d) / (len * len);
        if (std::abs(cross(d, p)) / len < 1e-9 && t > -1e-12 && t < 1 + 1e-12) {
            on.emplace_back(t, v);
        }
    }
    std::sort(on.begin(), on.end());
    if (on.size() < 2 || on.front().first > 1e-9 || on.back().first < 1 - 1e-9) {
        return false;
    }
    const auto edges = edge_set(m);
    for (std::size_t i = 0; i + 1 < on.size(); ++i) {
        const auto u = on[i].second;
        const auto w = on[i + 1].second;
        if (edges.count({std::min(u, w), std::max(u, w)}) == 0) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("FR-SIM-01: a rectangle's triangles cover exactly its area") {
    UuidSource ids(1);
    const Project project = project_of({rectangle(ids, 300, 200)});
    for (const double h : {3.0, 10.0, 30.0}) {
        const auto meshes = mesh_or_fail(project, h);
        REQUIRE(meshes.size() == 1);
        CHECK(meshes[0].piece == project.pieces[0].id);
        check_well_formed(meshes[0], h);
        CHECK(mesh_area(meshes[0]) == doctest::Approx(60000.0).epsilon(1e-12));
    }
}

TEST_CASE("FR-SIM-01: a circle meshes to its area within the chord error") {
    UuidSource ids(2);
    const double r = 100.0;
    const Project project = project_of({make_piece(ids, "Circle", circle(ids, {0, 0}, r))});
    const double exact = signed_area(project.pieces[0].outline);
    for (const double h : {3.0, 10.0, 30.0}) {
        const auto meshes = mesh_or_fail(project, h);
        check_well_formed(meshes[0], h);
        // Each of the n chords, of length c, cuts off a circular segment of about c^3 / (12 r);
        // 5% margin for the four-cubic circle not being exactly round.
        const auto n = static_cast<double>(meshes[0].boundary.size());
        const double c = loop_length(project.pieces[0].outline) / n;
        const double chord_error = 1.05 * n * c * c * c / (12.0 * r);
        CHECK(mesh_area(meshes[0]) <= exact);
        CHECK(exact - mesh_area(meshes[0]) <= chord_error);
    }
}

TEST_CASE("FR-SIM-01: a hole stays empty") {
    UuidSource ids(3);
    Piece piece = rectangle(ids, 300, 300);
    const Vec2 centre{150, 150};
    const double r = 50.0;
    piece.holes.push_back(hole_circle(ids, centre, r));
    const Project project = project_of({piece});
    const double h = 10.0;
    const auto meshes = mesh_or_fail(project, h);
    const PieceMesh& m = meshes[0];
    check_well_formed(m, h);
    const double sagitta = h * h / (8.0 * r) + 1e-9;
    for (const auto& t : m.triangles) {
        const Vec2 c = (1.0 / 3.0) * (m.positions[t[0]] + m.positions[t[1]] + m.positions[t[2]]);
        const Vec2 d = c - centre;
        CHECK(std::hypot(d.x, d.y) > r - sagitta);
    }
    for (const Vec2 p : m.positions) {
        const Vec2 d = p - centre;
        CHECK(std::hypot(d.x, d.y) > r - 1e-6);
    }
    const double hole_area = -signed_area(piece.holes[0].nodes); // clockwise
    CHECK(mesh_area(m) > 90000.0 - hole_area);
    CHECK(mesh_area(m) < 90000.0 - hole_area + loop_length(piece.holes[0].nodes) * sagitta);
    // The hole has boundary records too. Its four cubics join smoothly, so it is one run, sampled
    // at the default count for its whole length.
    std::uint32_t records = 0;
    for (const auto& n : piece.holes[0].nodes) {
        records += static_cast<std::uint32_t>(
            std::count_if(m.boundary.begin(), m.boundary.end(),
                          [&](const TrackVertex& b) { return b.edge == n.id; }));
    }
    CHECK(records == default_segments(loop_length(piece.holes[0].nodes), h));
}

TEST_CASE("FR-SIM-01 (M1 A4): a dense polyline circle is sampled at h, not at every node") {
    UuidSource ids(10);
    std::vector<Vec2> points;
    const double r = 100.0;
    for (int i = 0; i < 200; ++i) {
        const double a = 2.0 * std::numbers::pi * i / 200.0;
        points.push_back({r * std::cos(a), r * std::sin(a)});
    }
    const Project project = project_of({make_piece(ids, "Polygon", polygon(ids, points))});
    const double h = 30.0;
    const auto meshes = mesh_or_fail(project, h);
    check_well_formed(meshes[0], h);
    const double expected = loop_length(project.pieces[0].outline) / h;
    CHECK(static_cast<double>(meshes[0].boundary.size()) >= 0.8 * expected);
    CHECK(static_cast<double>(meshes[0].boundary.size()) <= 1.2 * expected);
    std::size_t good = 0;
    for (const auto& t : meshes[0].triangles) {
        good += min_angle_degrees(meshes[0], t) >= 25.0 ? 1 : 0;
    }
    CHECK(static_cast<double>(good) >= 0.99 * static_cast<double>(meshes[0].triangles.size()));
    // Every record still names the edge it lies on, at a fraction that puts it there.
    for (const auto& b : meshes[0].boundary) {
        const auto it =
            std::find_if(project.pieces[0].outline.begin(), project.pieces[0].outline.end(),
                         [&](const Node& n) { return n.id == b.edge; });
        REQUIRE(it != project.pieces[0].outline.end());
        const auto i = static_cast<std::size_t>(it - project.pieces[0].outline.begin());
        const Cubic c = loop_segment(project.pieces[0].outline, i);
        const Vec2 d =
            meshes[0].positions[b.vertex] - point_at(c, parameter_at_fraction(c, b.fraction));
        CHECK(std::hypot(d.x, d.y) < 1e-9);
    }
}

TEST_CASE("FR-SIM-01: dart nodes, fold-edge ends and seam-allowance changes stay vertices") {
    UuidSource ids(11);
    // A gently curving polyline hem (turns of a few degrees, so no corners), then a dart. The
    // fold edge and the seam-allowance change are put on hem nodes, where only their own rule
    // can make them vertices.
    std::vector<Vec2> points{{0, 0}};
    for (int i = 1; i < 30; ++i) {
        points.push_back({10.0 * i, 2.0 * std::sin(i / 5.0)});
    }
    points.insert(points.end(),
                  {{300, 0}, {300, 300}, {170, 300}, {150, 200}, {130, 300}, {0, 300}});
    Piece piece = make_piece(ids, "Darted", polygon(ids, points));
    const std::size_t a = points.size() - 4;
    piece.darts.push_back(
        {ids.next(), piece.outline[a].id, piece.outline[a + 1].id, piece.outline[a + 2].id});
    piece.fold_edge = piece.outline[15].id; // from node 15 to node 16
    for (std::size_t i = 7; i < 22; ++i) {
        piece.outline[i].seam_allowance = 10.0; // changes at nodes 7 and 22
    }
    const auto meshes = mesh_or_fail(project_of({piece}), 30.0);
    check_well_formed(meshes[0], 30.0);
    const auto is_vertex = [&](const Node& n) {
        return std::any_of(meshes[0].boundary.begin(), meshes[0].boundary.end(),
                           [&](const TrackVertex& b) {
                               return b.edge == n.id && b.fraction == 0.0 &&
                                      meshes[0].positions[b.vertex] == n.position;
                           });
    };
    for (const std::size_t i :
         {a, a + 1, a + 2, std::size_t{7}, std::size_t{22}, std::size_t{15}, std::size_t{16}}) {
        INFO("node ", i);
        CHECK(is_vertex(piece.outline[i]));
    }
    // The hem's other polyline nodes are not forced: far fewer hem vertices than nodes.
    std::size_t hem = 0;
    for (std::size_t i = 1; i < 30; ++i) {
        hem += is_vertex(piece.outline[i]) ? 1 : 0;
    }
    CHECK(hem < 12);
}

TEST_CASE("FR-SIM-01: internal lines and regions are unions of mesh edges; points are vertices") {
    UuidSource ids(4);
    Piece piece = rectangle(ids, 300, 300);
    piece.internals.push_back(open_path(ids, PathKind::fold, {{50, 50}, {250, 250}}));
    piece.internals.push_back(open_path(ids, PathKind::pleat, {{40, 260}, {120, 200}, {200, 260}}));
    // Edge to edge, ending between the edges' default samples at every particle distance below.
    piece.internals.push_back(open_path(ids, PathKind::fold, {{0, 105}, {300, 105}}));
    piece.internals.push_back({ids.next(), PathKind::region, true,
                               polygon(ids, {{180, 60}, {270, 60}, {270, 140}, {180, 140}})});
    piece.points.push_back({ids.next(), {80, 150}, PointKind::drill});
    const Project project = project_of({piece});
    for (const double h : {4.0, 10.0, 30.0}) {
        const auto meshes = mesh_or_fail(project, h);
        const PieceMesh& m = meshes[0];
        check_well_formed(m, h);
        CHECK(m.warnings.empty());
        CHECK(segment_is_mesh_edges(m, {50, 50}, {250, 250}));
        CHECK(segment_is_mesh_edges(m, {40, 260}, {120, 200}));
        CHECK(segment_is_mesh_edges(m, {120, 200}, {200, 260}));
        CHECK(segment_is_mesh_edges(m, {0, 105}, {300, 105}));
        // The fold's ends are boundary vertices with their edge and arc-length fraction:
        // 105 mm up the right edge (node 1, running up) and down the left edge (node 3).
        const auto has_record = [&](const Uuid& edge, double fraction, Vec2 at) {
            return std::any_of(m.boundary.begin(), m.boundary.end(), [&](const TrackVertex& b) {
                const Vec2 d = m.positions[b.vertex] - at;
                return b.edge == edge && std::abs(b.fraction - fraction) < 1e-12 &&
                       std::hypot(d.x, d.y) < 1e-9;
            });
        };
        CHECK(has_record(piece.outline[1].id, 0.35, {300, 105}));
        CHECK(has_record(piece.outline[3].id, 0.65, {0, 105}));
        CHECK(segment_is_mesh_edges(m, {180, 60}, {270, 60}));
        CHECK(segment_is_mesh_edges(m, {270, 60}, {270, 140}));
        CHECK(segment_is_mesh_edges(m, {270, 140}, {180, 140}));
        CHECK(segment_is_mesh_edges(m, {180, 140}, {180, 60}));
        CHECK(std::count(m.positions.begin(), m.positions.end(), Vec2{80, 150}) == 1);
        CHECK(mesh_area(m) == doctest::Approx(90000.0).epsilon(1e-12));
    }
}

TEST_CASE("FR-SIM-01: a line along the outline is kept as boundary and reported") {
    UuidSource ids(7);
    Piece piece = rectangle(ids, 300, 200);
    piece.internals.push_back(open_path(ids, PathKind::mark, {{20, 2}, {280, 2}}));
    const auto meshes = mesh_or_fail(project_of({piece}), 10.0);
    check_well_formed(meshes[0], 10.0);
    REQUIRE(meshes[0].warnings.size() == 1);
    CHECK(meshes[0].warnings[0].key == "mesh.warning.line_on_outline");
    // Its ends are on the bottom edge, at 20 and 280 mm.
    CHECK(segment_is_mesh_edges(meshes[0], {20, 0}, {280, 0}));
}

TEST_CASE("FR-SIM-01: two-node loops get at least three vertices, so none is a slit") {
    UuidSource ids(8);
    const auto lens = [&](Vec2 c, double r) {
        // A circle from two cubics (handles 4/3 r): node 0 at the right, node 1 at the left.
        auto nodes = polygon(ids, {c + Vec2{r, 0}, c + Vec2{-r, 0}});
        const double k = 4.0 / 3.0 * r;
        curve(nodes, 0, c + Vec2{r, k}, c + Vec2{-r, k});
        curve(nodes, 1, c + Vec2{-r, -k}, c + Vec2{r, -k});
        return nodes;
    };
    const double h = 30.0;
    Piece holed = rectangle(ids, 300, 300);
    Hole hole{ids.next(), lens({150, 150}, 12)};
    reverse_loop(hole.nodes);
    holed.holes.push_back(hole);
    Piece small = make_piece(ids, "Lens", lens({0, 0}, 12));
    const auto meshes = mesh_or_fail(project_of({holed, small}), h);
    check_well_formed(meshes[0], h);
    check_well_formed(meshes[1], h);
    const double hole_area = -signed_area(hole.nodes);
    CHECK(mesh_area(meshes[0]) < 90000.0 - 0.25 * hole_area);
    CHECK(mesh_area(meshes[1]) > 0.25 * signed_area(small.outline));
    std::size_t on_hole = 0;
    for (const auto& b : meshes[0].boundary) {
        on_hole += (b.edge == hole.nodes[0].id || b.edge == hole.nodes[1].id) ? 1 : 0;
    }
    CHECK(on_hole >= 3);
    CHECK(meshes[1].boundary.size() >= 3);
}

TEST_CASE("NFR-QUAL-05: a pattern too large to mesh is refused before allocating") {
    UuidSource ids(9);
    Message error;
    const Project huge = project_of({rectangle(ids, 1e6, 1e6)});
    CHECK_FALSE(meshes_ok(huge, {.particle_distance_mm = 3.0, .flatness_mm = 0.05}, error));
    CHECK(error.key == "mesh.error.too_large");
}

TEST_CASE("FR-SIM-01: boundary records name each edge, at monotone arc-length fractions") {
    const Project project = garment();
    for (const double h : {3.0, 10.0, 30.0}) {
        const auto meshes = mesh_or_fail(project, h);
        for (std::size_t i = 0; i < meshes.size(); ++i) {
            const Piece& piece = project.pieces[i];
            const PieceMesh& m = meshes[i];
            std::map<Uuid, std::vector<const TrackVertex*>> by_edge;
            for (const auto& b : m.boundary) {
                REQUIRE(b.vertex < m.positions.size());
                by_edge[b.edge].push_back(&b);
            }
            // Every record names an outline edge of this piece; within an edge, the fractions
            // rise in [0, 1) and put each vertex on the edge. A record at fraction 0 is the
            // node itself.
            std::size_t named = 0;
            for (std::size_t k = 0; k < piece.outline.size(); ++k) {
                const Cubic c = loop_segment(piece.outline, k);
                const auto found = by_edge.find(piece.outline[k].id);
                if (found == by_edge.end()) {
                    continue;
                }
                const auto& records = found->second;
                named += records.size();
                if (records.front()->fraction == 0.0) {
                    CHECK(m.positions[records.front()->vertex] == piece.outline[k].position);
                }
                for (std::size_t r = 0; r < records.size(); ++r) {
                    CHECK(records[r]->fraction >= 0.0);
                    CHECK(records[r]->fraction < 1.0);
                    if (r > 0) {
                        CHECK(records[r]->fraction > records[r - 1]->fraction);
                    }
                    const Vec2 expected =
                        point_at(c, parameter_at_fraction(c, records[r]->fraction));
                    const Vec2 d = m.positions[records[r]->vertex] - expected;
                    CHECK(std::hypot(d.x, d.y) < 1e-9);
                }
            }
            std::size_t on_holes = 0;
            for (const auto& hole : piece.holes) {
                for (const auto& n : hole.nodes) {
                    on_holes += by_edge.contains(n.id) ? by_edge[n.id].size() : 0;
                }
            }
            CHECK(named + on_holes == m.boundary.size());
            CHECK(named >= 3);
        }
    }
}

namespace {

// Outline and hole nodes where the angle inside the piece is under `degrees`.
std::vector<Vec2> sharp_corners(const Piece& piece, double degrees) {
    const auto direction = [](Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
        // The first non-zero of b - a, c - a, d - a.
        for (const Vec2 v : {b - a, c - a, d - a}) {
            if (v.x != 0.0 || v.y != 0.0) {
                return v;
            }
        }
        return Vec2{};
    };
    std::vector<Vec2> corners;
    const auto scan = [&](const std::vector<Node>& nodes, bool anticlockwise) {
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const Cubic before = loop_segment(nodes, (i + nodes.size() - 1) % nodes.size());
            const Cubic after = loop_segment(nodes, i);
            const Vec2 in = -1.0 * direction(before.p3, before.p2, before.p1, before.p0);
            const Vec2 out = direction(after.p0, after.p1, after.p2, after.p3);
            const double turn = std::atan2(cross(in, out), dot(in, out)) * 180.0 / std::numbers::pi;
            const double inside = anticlockwise ? 180.0 - turn : 180.0 + turn;
            if (inside < degrees) {
                corners.push_back(nodes[i].position);
            }
        }
    };
    scan(piece.outline, true);
    for (const auto& hole : piece.holes) {
        scan(hole.nodes, false);
    }
    return corners;
}

// Minimum-angle statistics for M1 A4, printed per set and particle distance; returns the share
// of counted triangles at 25 degrees or more.
//
// How sharp corners are counted: where the pattern itself has a corner whose angle inside the
// piece is under 25 degrees, every triangle touching that corner has an angle under 25 degrees
// whatever the mesher does. Those triangles, and only those, are left out of the share and
// reported separately as "at sharp corners".
double angle_share(const char* set, const Project& project, double h) {
    const auto meshes = mesh_or_fail(project, h);
    constexpr std::array<double, 7> edges{15, 20, 25, 30, 40, 50, 60.0001};
    std::array<std::size_t, 8> bins{};
    std::size_t total = 0;
    std::size_t at_corners = 0;
    double smallest = 180.0;
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        const PieceMesh& m = meshes[i];
        check_well_formed(m, h);
        const std::vector<Vec2> corners = sharp_corners(project.pieces[i], 25.0);
        for (const auto& t : m.triangles) {
            if (std::any_of(t.begin(), t.end(), [&](std::uint32_t v) {
                    return std::find(corners.begin(), corners.end(), m.positions[v]) !=
                           corners.end();
                })) {
                ++at_corners;
                continue;
            }
            const double a = min_angle_degrees(m, t);
            smallest = std::min(smallest, a);
            ++bins[static_cast<std::size_t>(std::upper_bound(edges.begin(), edges.end(), a) -
                                            edges.begin())];
            ++total;
        }
    }
    const double good = 1.0 - static_cast<double>(bins[0] + bins[1] + bins[2]) / total;
    std::printf("FR-SIM-01 %s h=%g mm: %zu triangles, min angle %.2f deg, share >= 25 deg "
                "%.4f%%, %zu more at sharp corners\n  bins <15 %zu | 15-20 %zu | 20-25 %zu | "
                "25-30 %zu | 30-40 %zu | 40-50 %zu | 50-60 %zu\n",
                set, h, total, smallest, 100.0 * good, at_corners, bins[0], bins[1], bins[2],
                bins[3], bins[4], bins[5], bins[6]);
    return good;
}

} // namespace

namespace {

// Every piece of every file in the import corpus (tests/corpus), as one project.
Project corpus_project() {
    Project project;
    UuidSource ids(40);
    std::size_t files = 0;
    for (const char* dir : {FUAIL_SVG_CORPUS_DIR, FUAIL_DXF_CORPUS_DIR}) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(dir)) {
            const std::string ext = entry.path().extension().string();
            if (ext != ".svg" && ext != ".dxf") {
                continue;
            }
            std::ifstream in(entry.path(), std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)),
                                   std::istreambuf_iterator<char>());
            Message error;
            std::vector<Piece> pieces;
            if (ext == ".svg") {
                if (auto read = fuail::io::import_svg(text, ids, error)) {
                    pieces = std::move(read->pieces);
                }
            } else if (auto read = import_dxf(text, ids, error)) {
                pieces = std::move(read->pieces);
            }
            INFO(entry.path().filename().string());
            CHECK_FALSE(pieces.empty());
            ++files;
            for (Piece& p : pieces) {
                project.pieces.push_back(std::move(p));
            }
        }
    }
    MESSAGE("A4 corpus: " << project.pieces.size() << " pieces from " << files << " files");
    REQUIRE(files >= 20);
    return project;
}

} // namespace

TEST_CASE("FR-SIM-01 (M1 A4): at least 99% of triangles have a minimum angle of 25 degrees") {
    // The realistic sets: a synthetic garment, and every piece of the import corpus.
    const Project garment_project = garment();
    const Project corpus = corpus_project();
    for (const double h : {3.0, 10.0, 30.0}) {
        CHECK(angle_share("garment", garment_project, h) >= 0.99);
        CHECK(angle_share("corpus", corpus, h) >= 0.99);
    }
}

TEST_CASE("FR-SIM-01 (M1 A4): hard cases mesh validly; their angle share is reported") {
    // Not gated on 99%: thin strips, crowded edges and lines close to the outline cannot all
    // reach 25 degrees at a fixed particle distance. Printed so the numbers stay visible.
    UuidSource ids(30);
    std::vector<Piece> pieces;
    // A 15 degree dart cut into a panel.
    pieces.push_back(make_piece(
        ids, "Dart",
        polygon(ids,
                {{0, 0}, {300, 0}, {300, 300}, {170, 300}, {150, 148}, {130, 300}, {0, 300}})));
    // A 15 degree tip: its corner is sharper than 25 degrees.
    pieces.push_back(make_piece(ids, "Tip", polygon(ids, {{0, 0}, {300, 0}, {0, 80}})));
    // A 3 mm strip (piping).
    pieces.push_back(make_piece(ids, "Strip", polygon(ids, {{0, 0}, {300, 0}, {300, 3}, {0, 3}})));
    // A line 4 mm inside the edge.
    Piece near_line = rectangle(ids, 300, 200);
    near_line.internals.push_back(open_path(ids, PathKind::mark, {{20, 4}, {280, 4}}));
    pieces.push_back(near_line);
    // A hole 5 mm from the edge.
    Piece near_hole = rectangle(ids, 200, 200);
    near_hole.holes.push_back(hole_circle(ids, {25, 100}, 20));
    pieces.push_back(near_hole);
    // Cubic-heavy: a circle, a collar, and a lens of two cubics.
    pieces.push_back(make_piece(ids, "Circle", circle(ids, {0, 0}, 60)));
    auto collar = polygon(ids, {{0, 0}, {400, 0}, {390, 70}, {10, 70}});
    curve(collar, 0, {130, -30}, {270, -30});
    curve(collar, 2, {270, 50}, {130, 50});
    pieces.push_back(make_piece(ids, "Collar", std::move(collar)));
    auto lens = polygon(ids, {{0, 0}, {200, 0}});
    curve(lens, 0, {60, -60}, {140, -60});
    curve(lens, 1, {140, 60}, {60, 60});
    pieces.push_back(make_piece(ids, "Lens", std::move(lens)));
    // Gathered seams, 2:1 and 3:1.
    Piece two = rectangle(ids, 300, 150);
    Piece one = rectangle(ids, 150, 100);
    Piece three = rectangle(ids, 450, 150);
    Piece third = rectangle(ids, 150, 100);
    pieces.insert(pieces.end(), {two, one, three, third});
    Project project = project_of(std::move(pieces));
    project.seams.push_back(edge_seam(ids, two, 0, one, 0));
    project.seams.push_back(edge_seam(ids, three, 0, third, 0));
    for (const double h : {3.0, 10.0, 30.0}) {
        const double share = angle_share("hard cases", project, h);
        CHECK(share > 0.0);
    }
}

TEST_CASE("NFR-PERF-04: a sewn 20-piece garment meshes at 10 mm in under one second") {
    const Project project = garment();
    REQUIRE(project.pieces.size() == 20);
    REQUIRE(project.seams.size() == 19);
    const auto start = std::chrono::steady_clock::now();
    const auto meshes = mesh_or_fail(project, 10.0);
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::size_t vertices = 0;
    for (const auto& m : meshes) {
        vertices += m.positions.size();
    }
    std::printf("NFR-PERF-04: 20 pieces, 19 seams, 4 darts, %zu vertices at 10 mm in %.3f s\n",
                vertices, seconds);
#ifdef NDEBUG
    CHECK(seconds < 1.0);
#endif
}

TEST_CASE("FR-SIM-01: the same pattern gives the same mesh, byte for byte") {
    const Project project = garment();
    const auto first = mesh_or_fail(project, 10.0);
    const auto second = mesh_or_fail(project, 10.0);
    REQUIRE(first.size() == second.size());
    for (std::size_t i = 0; i < first.size(); ++i) {
        REQUIRE(first[i].positions.size() == second[i].positions.size());
        CHECK(std::equal(first[i].positions.begin(), first[i].positions.end(),
                         second[i].positions.begin(), [](Vec2 a, Vec2 b) {
                             return std::bit_cast<std::uint64_t>(a.x) ==
                                        std::bit_cast<std::uint64_t>(b.x) &&
                                    std::bit_cast<std::uint64_t>(a.y) ==
                                        std::bit_cast<std::uint64_t>(b.y);
                         }));
        CHECK(first[i].triangles == second[i].triangles);
        REQUIRE(first[i].boundary.size() == second[i].boundary.size());
        for (std::size_t k = 0; k < first[i].boundary.size(); ++k) {
            CHECK(first[i].boundary[k].vertex == second[i].boundary[k].vertex);
            CHECK(first[i].boundary[k].edge == second[i].boundary[k].edge);
            CHECK(first[i].boundary[k].fraction == second[i].boundary[k].fraction);
        }
    }
}

TEST_CASE("FR-SIM-01: bad settings and bad internals are refused with a string-table key") {
    UuidSource ids(6);
    Message error;
    const Project ok = project_of({rectangle(ids, 100, 100)});
    for (const double h : {2.9, 30.1, std::nan("")}) {
        CHECK_FALSE(meshes_ok(ok, {.particle_distance_mm = h, .flatness_mm = 0.05}, error));
        CHECK(error.key == "mesh.error.particle_distance");
    }
    for (const double f : {0.0, -1.0, 11.0}) {
        CHECK_FALSE(meshes_ok(ok, {.particle_distance_mm = 10.0, .flatness_mm = f}, error));
        CHECK(error.key == "mesh.error.flatness");
    }

    Piece outside = rectangle(ids, 100, 100);
    outside.points.push_back({ids.next(), {150, 50}, PointKind::drill});
    CHECK_FALSE(meshes_ok(project_of({outside}), {}, error));
    CHECK(error.key == "mesh.error.outside_piece");

    Piece in_hole = rectangle(ids, 300, 300);
    in_hole.holes.push_back(hole_circle(ids, {150, 150}, 50));
    in_hole.internals.push_back(open_path(ids, PathKind::mark, {{140, 150}, {160, 150}}));
    CHECK_FALSE(meshes_ok(project_of({in_hole}), {}, error));
    CHECK(error.key == "mesh.error.outside_piece");

    Piece crossing = rectangle(ids, 300, 300);
    // Starts inside the piece (at its node 0) and runs out across the left edge.
    crossing.holes.push_back(hole_circle(ids, {10, 150}, 50));
    CHECK_FALSE(meshes_ok(project_of({crossing}), {}, error));
    CHECK(error.key == "mesh.error.crossing");

    Piece hole_outside = rectangle(ids, 100, 100);
    hole_outside.holes.push_back(hole_circle(ids, {300, 50}, 20));
    CHECK_FALSE(meshes_ok(project_of({hole_outside}), {}, error));
    CHECK(error.key == "mesh.error.hole_outside");

    Piece nested = rectangle(ids, 300, 300);
    nested.holes.push_back(hole_circle(ids, {150, 150}, 80));
    nested.holes.push_back(hole_circle(ids, {150, 150}, 20));
    CHECK_FALSE(meshes_ok(project_of({nested}), {}, error));
    CHECK(error.key == "mesh.error.hole_outside");

    Piece invalid = rectangle(ids, 100, 100);
    std::reverse(invalid.outline.begin(), invalid.outline.end()); // clockwise
    CHECK_FALSE(meshes_ok(project_of({invalid}), {}, error));
    CHECK(error.key == "project.error.winding");
}

// --- seams (FR-SIM-01 "matched along sewn edges", ADR 0003; M2 prep criterion P5) -------------

namespace {

// One run of a seam side, laid out for looking up sewn distances.
struct RunMap {
    const Piece* piece = nullptr;
    std::vector<Node> nodes;
    std::vector<SegmentSpan> spans;
    bool reversed = false;
    double start = 0.0; // sewn distance where it starts
    double length = 0.0;
};

std::vector<RunMap> side_map(const Project& project, const std::vector<SeamRun>& runs,
                             double& total) {
    std::vector<RunMap> out;
    total = 0.0;
    for (const SeamRun& run : runs) {
        RunMap m;
        m.piece = find_piece(project, run.piece);
        REQUIRE(m.piece != nullptr);
        const auto at = find_segment(*m.piece, run.from.edge);
        const auto spans = covered_spans(*m.piece, run);
        REQUIRE(at.has_value());
        REQUIRE(spans.has_value());
        m.nodes.assign(at->track.nodes.begin(), at->track.nodes.end());
        m.spans = *spans;
        m.reversed = run.reversed;
        m.start = total;
        m.length = spans_length(at->track, *spans);
        total += m.length;
        out.push_back(std::move(m));
    }
    return out;
}

// Every sewn distance along a side at which a vertex recorded at (edge, fraction) of `piece` lies.
std::vector<double> distances_of(const std::vector<RunMap>& side, const Uuid& piece,
                                 const Uuid& edge, double fraction) {
    std::vector<double> out;
    for (const RunMap& r : side) {
        if (r.piece->id != piece) {
            continue;
        }
        double along = 0.0;
        for (const SegmentSpan& s : r.spans) {
            const double len = length(loop_segment(r.nodes, s.segment));
            const double covered = (s.to - s.from) * len;
            const auto add = [&](double d) {
                out.push_back(r.start + (r.reversed ? r.length - d : d));
            };
            if (r.nodes[s.segment].id == edge && fraction >= s.from - 1e-12 &&
                fraction <= s.to + 1e-12) {
                add(along + (fraction - s.from) * len);
            }
            if (fraction == 0.0 && s.to == 1.0 &&
                r.nodes[(s.segment + 1) % r.nodes.size()].id == edge) {
                add(along + covered);
            }
            along += covered;
        }
    }
    return out;
}

// Where each vertex of a piece's mesh is recorded on outline, holes and internal paths.
std::map<std::uint32_t, std::vector<const TrackVertex*>> records_of(const PieceMesh& m) {
    std::map<std::uint32_t, std::vector<const TrackVertex*>> out;
    for (const TrackVertex& t : m.boundary) {
        out[t.vertex].push_back(&t);
    }
    for (const TrackVertex& t : m.lines) {
        out[t.vertex].push_back(&t);
    }
    return out;
}

// P5: for every seam, both sides have one vertex per pair, in sewing order from the side's start
// to its end, with a vertex at every run end, and no mesh vertex inside a sewn stretch is left
// out of the pairs.
void check_sewn(const Project& project, const ProjectMesh& mesh, double h) {
    REQUIRE(mesh.seams.size() == project.seams.size());
    std::map<Uuid, const PieceMesh*> by_piece;
    std::map<Uuid, std::map<std::uint32_t, std::vector<const TrackVertex*>>> records;
    for (const PieceMesh& m : mesh.pieces) {
        by_piece[m.piece] = &m;
        records[m.piece] = records_of(m);
    }
    constexpr double tol = 1e-6;
    for (std::size_t q = 0; q < project.seams.size(); ++q) {
        CAPTURE(q);
        const Seam& seam = project.seams[q];
        const SewnPairs& sewn = mesh.seams[q];
        CHECK(sewn.id == seam.id);
        REQUIRE(sewn.pairs.size() >= 2);
        double lengths[2] = {0.0, 0.0};
        for (int x = 0; x < 2; ++x) {
            CAPTURE(x);
            double total = 0.0;
            const std::vector<RunMap> side = side_map(project, x == 0 ? seam.a : seam.b, total);
            lengths[x] = total;
            std::vector<double> got;
            for (const VertexPair& pair : sewn.pairs) {
                const VertexRef& ref = x == 0 ? pair.a : pair.b;
                REQUIRE(by_piece.contains(ref.piece));
                REQUIRE(ref.vertex < by_piece[ref.piece]->positions.size());
                const double after = got.empty() ? -tol : got.back() + 1e-9;
                std::optional<double> next;
                for (const TrackVertex* t : records[ref.piece][ref.vertex]) {
                    for (const double s : distances_of(side, ref.piece, t->edge, t->fraction)) {
                        if (s > after && (!next || s < *next)) {
                            next = s;
                        }
                    }
                }
                REQUIRE(next.has_value());
                got.push_back(*next);
            }
            CHECK(got.front() < tol);
            CHECK(std::abs(got.back() - total) < tol);
            for (const RunMap& r : side) {
                for (const double end : {r.start, r.start + r.length}) {
                    CHECK(std::any_of(got.begin(), got.end(),
                                      [&](double s) { return std::abs(s - end) < tol; }));
                }
            }
            std::size_t unpaired = 0;
            for (const RunMap& r : side) {
                for (const auto& [vertex, list] : records[r.piece->id]) {
                    for (const TrackVertex* t : list) {
                        for (const double s :
                             distances_of(side, r.piece->id, t->edge, t->fraction)) {
                            unpaired += std::none_of(got.begin(), got.end(), [&](double g) {
                                return std::abs(g - s) < tol;
                            });
                        }
                    }
                }
            }
            CHECK(unpaired == 0);
        }
        CHECK(sewn.pairs.size() - 1 >= match_counts(lengths[0], lengths[1], h));
    }
}

// A T-shirt-like garment: front and back with curved armholes and necklines, two sleeves with
// curved caps. Side seams and shoulders join front to back; each cap is sewn into the armhole as
// one run against two (1:N); each sleeve's underarm is sewn to itself.
Project tshirt() {
    UuidSource ids(50);
    const auto body = [&](const char* name, double x, double neck) {
        auto o = polygon(ids, {{x, 0},
                               {x + 400, 0},
                               {x + 400, 400},
                               {x + 380, 520},
                               {x + 260, 560},
                               {x + 140, 560},
                               {x + 20, 520},
                               {x, 400}});
        curve(o, 2, {x + 400, 470}, {x + 390, 500});   // armhole
        curve(o, 4, {x + 230, neck}, {x + 170, neck}); // neckline
        curve(o, 6, {x + 10, 500}, {x, 470});          // armhole
        Piece p = make_piece(ids, name, std::move(o));
        p.grainline = Grainline{{x + 200, 50}, {x + 200, 400}};
        return p;
    };
    const auto sleeve = [&](double x) {
        auto o = polygon(ids, {{x, 0}, {x + 300, 0}, {x + 260, 200}, {x + 40, 200}});
        curve(o, 2, {x + 220, 300}, {x + 80, 300}); // cap
        return make_piece(ids, "Sleeve", std::move(o));
    };
    Piece front = body("Front", 0, 480);
    Piece back = body("Back", 500, 540);
    Piece left = sleeve(1000);
    Piece right = sleeve(1400);
    Project p = project_of({front, back, left, right});
    p.seams.push_back(edge_seam(ids, front, 1, back, 7)); // side seams
    p.seams.push_back(edge_seam(ids, front, 7, back, 1));
    p.seams.push_back(edge_seam(ids, front, 3, back, 5)); // shoulders
    p.seams.push_back(edge_seam(ids, front, 5, back, 3));
    p.seams.push_back(Seam{ids.next(),
                           {whole_edge(left, 2)}, // caps into armholes
                           {whole_edge(front, 2, true), whole_edge(back, 6, true)}});
    p.seams.push_back(Seam{ids.next(),
                           {whole_edge(right, 2)},
                           {whole_edge(back, 2, true), whole_edge(front, 6, true)}});
    p.seams.push_back(edge_seam(ids, left, 1, left, 3)); // underarms
    p.seams.push_back(edge_seam(ids, right, 1, right, 3));
    return p;
}

} // namespace

TEST_CASE("FR-SIM-01, FR-SEW-01, FR-SEW-03 (P5): a sewn T-shirt pairs every seam vertex") {
    const Project project = tshirt();
    REQUIRE_FALSE(validate(project).has_value());
    for (const double h : {3.0, 10.0, 30.0}) {
        CAPTURE(h);
        const ProjectMesh mesh = sewn_or_fail(project, h);
        check_sewn(project, mesh, h);
        CHECK(mesh.darts.empty());
        CHECK(angle_share("sewn T-shirt", project, h) >= 0.99);
    }
}

TEST_CASE("FR-SEW-03 (P5): a gathered seam, 300 mm sewn to 150 mm, pairs one to one") {
    CHECK(match_counts(300.0, 150.0, 10.0) == match_counts(150.0, 300.0, 10.0));
    CHECK(match_counts(300.0, 150.0, 10.0) == 23);
    UuidSource ids(5);
    const Piece skirt = rectangle(ids, 300, 200);
    Piece band = rectangle(ids, 150, 100);
    for (Node& n : band.outline) {
        n.position.x += 400;
    }
    Project project = project_of({skirt, band});
    project.seams.push_back(edge_seam(ids, skirt, 2, band, 0));
    for (const double h : {3.0, 10.0, 30.0}) {
        CAPTURE(h);
        const ProjectMesh mesh = sewn_or_fail(project, h);
        check_sewn(project, mesh, h);
        REQUIRE(mesh.seams.size() == 1);
        CHECK(mesh.seams[0].pairs.size() == match_counts(300, 150, h) + 1);
        // Equal spacing on each side: the gathered side's segments twice the other's.
        const auto& pairs = mesh.seams[0].pairs;
        const Vec2 a0 = mesh.pieces[0].positions[pairs[0].a.vertex];
        const Vec2 a1 = mesh.pieces[0].positions[pairs[1].a.vertex];
        const Vec2 b0 = mesh.pieces[1].positions[pairs[0].b.vertex];
        const Vec2 b1 = mesh.pieces[1].positions[pairs[1].b.vertex];
        CHECK(std::hypot(a1.x - a0.x, a1.y - a0.y) ==
              doctest::Approx(2.0 * std::hypot(b1.x - b0.x, b1.y - b0.y)).epsilon(1e-9));
        CHECK(a0 == Vec2{300, 200}); // the skirt's top edge runs right to left
        CHECK(b0 == Vec2{550, 0});   // the band's bottom edge, sewn backward, starts at its right
        check_well_formed(mesh.pieces[0], h);
        check_well_formed(mesh.pieces[1], h);
    }
}

TEST_CASE(
    "FR-SEW-02, FR-SIM-01 (P5): seams on holes, internal lines, past node 0 and across darts") {
    UuidSource ids(60);
    // A panel with a waist dart, a round hole and a straight internal line.
    Piece panel = make_piece(
        ids, "Panel",
        polygon(ids, {{0, 0}, {400, 0}, {400, 300}, {220, 300}, {200, 200}, {180, 300}, {0, 300}}));
    panel.darts.push_back(
        {ids.next(), panel.outline[3].id, panel.outline[4].id, panel.outline[5].id});
    panel.holes.push_back(hole_circle(ids, {100, 120}, 40));
    panel.internals.push_back(open_path(ids, PathKind::placement, {{250, 60}, {350, 160}}));
    // Partners: a waistband, a circle sewn into the hole, a strip sewn along the line, a hem.
    Piece band = rectangle(ids, 380, 60);
    for (Node& n : band.outline) {
        n.position.y += 500;
    }
    Piece disc = make_piece(ids, "Disc", circle(ids, {700, 100}, 40));
    Piece strip = rectangle(ids, 150, 30);
    for (Node& n : strip.outline) {
        n.position.x += 600;
        n.position.y += 300;
    }
    Piece hem = rectangle(ids, 600, 40);
    for (Node& n : hem.outline) {
        n.position.y -= 200;
    }
    Project project = project_of({panel, band, disc, strip, hem});
    const Uuid line = panel.internals[0].nodes[0].id;
    const Uuid hole = panel.holes[0].nodes[0].id;
    // Waist, across the dart (segments 2 to 5, leaving out the legs), to the band's bottom.
    project.seams.push_back(
        Seam{ids.next(),
             {SeamRun{panel.id, {panel.outline[2].id, 0.0}, {panel.outline[5].id, 1.0}, false}},
             {whole_edge(band, 0, true)}});
    // The whole hole, from the middle of a segment round to the same place, to the disc.
    project.seams.push_back(
        Seam{ids.next(),
             {SeamRun{panel.id, {hole, 0.5}, {hole, 0.5}, false}},
             {SeamRun{disc.id, {disc.outline[1].id, 0.25}, {disc.outline[1].id, 0.25}, true}}});
    // Part of the internal line to the strip's top edge.
    project.seams.push_back(Seam{
        ids.next(), {SeamRun{panel.id, {line, 0.1}, {line, 0.9}, false}}, {whole_edge(strip, 2)}});
    // Past node 0: the left side's lower half and the bottom edge, to the hem's top.
    project.seams.push_back(
        Seam{ids.next(),
             {SeamRun{panel.id, {panel.outline[6].id, 0.5}, {panel.outline[0].id, 1.0}, false}},
             {whole_edge(hem, 2, true)}});
    REQUIRE_FALSE(validate(project).has_value());
    for (const double h : {3.0, 10.0, 30.0}) {
        CAPTURE(h);
        const ProjectMesh mesh = sewn_or_fail(project, h);
        check_sewn(project, mesh, h);
        for (const PieceMesh& m : mesh.pieces) {
            check_well_formed(m, h);
        }
        // The dart: its legs pair from the leg ends to the apex, which ends paired with itself.
        REQUIRE(mesh.darts.size() == 1);
        const auto& dart = mesh.darts[0].pairs;
        CHECK(mesh.darts[0].id == panel.darts[0].id);
        const PieceMesh& m = mesh.pieces[0];
        CHECK(m.positions[dart.front().a.vertex] == Vec2{220, 300});
        CHECK(m.positions[dart.front().b.vertex] == Vec2{180, 300});
        CHECK(dart.back().a.vertex == dart.back().b.vertex);
        CHECK(m.positions[dart.back().a.vertex] == Vec2{200, 200});
        // The waist seam names the first leg end it reaches: (220, 300).
        const auto& waist = mesh.seams[0].pairs;
        CHECK(std::any_of(waist.begin(), waist.end(), [&](const VertexPair& p) {
            return p.a.vertex == dart.front().a.vertex;
        }));
        // Every sewn vertex of the internal line is recorded on it.
        for (const VertexPair& pair : mesh.seams[2].pairs) {
            CHECK(std::any_of(m.lines.begin(), m.lines.end(), [&](const TrackVertex& t) {
                return t.edge == line && t.vertex == pair.a.vertex;
            }));
        }
    }
}

TEST_CASE("FR-PAT-04, FR-SIM-01 (P5): the sewn garment pairs its seams, and each dart's legs") {
    const Project project = garment();
    REQUIRE_FALSE(validate(project).has_value());
    const ProjectMesh mesh = sewn_or_fail(project, 10.0);
    check_sewn(project, mesh, 10.0);
    std::size_t darts = 0;
    for (std::size_t i = 0; i < project.pieces.size(); ++i) {
        const Piece& piece = project.pieces[i];
        for (const Dart& d : piece.darts) {
            REQUIRE(darts < mesh.darts.size());
            const SewnPairs& sewn = mesh.darts[darts++];
            CHECK(sewn.id == d.id);
            const auto on = [&](const Uuid& edge) {
                return std::count_if(mesh.pieces[i].boundary.begin(), mesh.pieces[i].boundary.end(),
                                     [&](const TrackVertex& t) { return t.edge == edge; });
            };
            CHECK(static_cast<std::size_t>(on(d.leg_a)) + 1 == sewn.pairs.size());
            CHECK(static_cast<std::size_t>(on(d.apex)) + 1 == sewn.pairs.size());
            CHECK(sewn.pairs.back().a.vertex == sewn.pairs.back().b.vertex);
        }
    }
    CHECK(darts == mesh.darts.size());
    CHECK(darts == 4);
}

TEST_CASE("FR-SEW-11: two seams that sew one stretch share its vertices, whichever is first") {
    UuidSource ids(70);
    const Piece a = rectangle(ids, 100, 103);
    const Piece b = rectangle(ids, 100, 90);
    const Piece c = rectangle(ids, 100, 92);
    const Seam whole = edge_seam(ids, a, 1, b, 3);
    // Overlaps the first from 41 mm up, and runs on round the corner.
    const Seam part{ids.next(),
                    {SeamRun{a.id, {a.outline[1].id, 0.4}, {a.outline[2].id, 0.3}, false}},
                    {whole_edge(c, 3, true)}};
    for (const bool part_first : {false, true}) {
        Project project = project_of({a, b, c});
        project.seams = part_first ? std::vector{part, whole} : std::vector{whole, part};
        REQUIRE_FALSE(validate(project).has_value());
        Message error;
        const auto mesh = mesh_project(project, {}, error);
        REQUIRE_MESSAGE(mesh.has_value(), error.key);
        // Every vertex of the shared cloth is sewn to both of the others.
        const auto shared = [&](const SewnPairs& sewn) {
            std::vector<std::uint32_t> out;
            for (const VertexPair& p : sewn.pairs) {
                const VertexRef& on_a = p.a.piece == a.id ? p.a : p.b;
                const Vec2 at = mesh->pieces[0].positions[on_a.vertex];
                if (at.x > 99.99 && at.y > 0.4 * 103 - 1e-6) {
                    out.push_back(on_a.vertex);
                }
            }
            return out;
        };
        const std::vector<std::uint32_t> first = shared(mesh->seams[0]);
        CHECK(first == shared(mesh->seams[1]));
        CHECK(first.size() == 7);
        for (std::size_t i = 0; i + 1 < first.size(); ++i) {
            const double gap =
                mesh->pieces[0].positions[first[i + 1]].y - mesh->pieces[0].positions[first[i]].y;
            CHECK(gap == doctest::Approx(10.3).epsilon(0.12));
        }
    }
}
