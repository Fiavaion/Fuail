// M2 criterion C3 (D21, D22, PRD §8): the CPU solver, run to rest at the Fine step settings,
// settles where an independent static minimiser of the same discrete energy does. The minimiser
// (tools/oracle/minimise.py, Python and SciPy, development only) writes each scene's definition,
// reference positions and tolerance to tests/golden/oracle/ in the oracle-result format
// (docs/formats/oracle-result.md). It takes each scene's mesh from the skipped test case at the
// end of this file, which also writes this solver's energy and gradient at random configurations
// for the minimiser to cross-check against its own; everything else it computes from the
// fabric's values and the formulas in docs/formats/simulation.md.
#include "../scene_support.hpp"
#include "elements.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

using fuail::pattern::Vec2;
using fuail::sim::Vec3d;
using fuail::sim::Vec3f;
using Json = nlohmann::json;

// An analytic sphere, for the contact scene (world, m).
struct Sphere {
    std::array<double, 3> centre_m{};
    double radius_m = 0.0;
};

// A scene as the project describes it: pieces, fabrics, placements, frozen pieces, welded seams
// and pins all live in the pattern::Project (ADR 0005).
struct OracleScene {
    std::string name{};
    std::string description{};
    fuail::pattern::Project project{};
    double h_mm = 10.0;
    unsigned threads = 1; // the solver's; the result does not depend on it (NFR-QUAL-03)
    std::vector<Sphere> spheres{};
    // The minimiser starts from where this solver comes to rest, not from the start: for a scene
    // with more than one minimum (cloth folding round a sphere), so that both find the same one.
    bool minimise_from_rest = false;
};

const fuail::fabric::Parameters& preset(const char* id) {
    const fuail::fabric::Preset* p = fuail::fabric::find_preset(id);
    REQUIRE(p != nullptr);
    return p->fabric.parameters;
}

// The fabric piece `piece` is cut from: its assignment's, else the default fabric.
const fuail::fabric::Parameters& fabric_of(const fuail::pattern::Project& project,
                                           const fuail::Uuid& piece) {
    const auto assigned = project.assignments.find(piece);
    for (const fuail::pattern::ProjectFabric& f : project.fabrics) {
        if (assigned != project.assignments.end() && f.id == assigned->second) {
            return f.fabric.parameters;
        }
    }
    return fuail::fabric::default_fabric().parameters;
}

// A 200 x 200 mm sheet hanging in the world's x-y plane from pins at its two top corners, which
// hold where they start: world (-100, 0, 0) and (100, 0, 0) mm. The sheet stays in its plane (no
// force leaves it), so the scene checks the membrane, the strain limit, the pins and gravity.
OracleScene hanging_sheet(const char* fabric_id) {
    using namespace fuail;
    UuidSource ids(31);
    OracleScene o;
    o.name = std::string("hanging_sheet_") + fabric_id;
    o.description = "200 x 200 mm sheet hanging in a vertical plane from pins at its two top "
                    "corners, warp vertical";
    o.threads = 4; // the largest scenes, so the comparison's run time stays near the cantilevers'
    pattern::Project& project = o.project;
    project.pieces.push_back(scene::rectangle(ids, "Sheet", 0.0, 0.0, 200.0, 200.0));
    project.pieces[0].grainline = pattern::Grainline{{100.0, 0.0}, {100.0, 200.0}};
    scene::cut_all_from(ids, project, preset(fabric_id));
    scene::place(project, project.pieces[0].id, {0.0, -100.0, 0.0});
    for (const double u : {0.0, 200.0}) {
        pattern::Pin pin;
        pin.id = ids.next();
        pin.at = {project.pieces[0].id, {u, 200.0}};
        pin.world_mm = pattern::Point3{u - 100.0, 0.0, 0.0};
        project.pins.push_back(pin);
    }
    return o;
}

// A 40 mm wide strip, warp along its length, laid horizontal at y = 0 and welded to a frozen
// clamp at x = 0; the overhang is the whole number of 10 mm cells nearest three bending lengths,
// where the elastica bends it well past the linear range. Checks bending (hinges inside the strip
// and the welded hinges across the clamp seam), the membrane, the sewing springs and gravity.
OracleScene cantilever_strip(const char* fabric_id) {
    using namespace fuail;
    UuidSource ids(37);
    OracleScene o;
    o.name = std::string("cantilever_strip_") + fabric_id;
    o.description = "40 mm wide strip, warp along its length, overhanging a frozen clamp it is "
                    "welded to by about three bending lengths";
    const fabric::Parameters& f = preset(fabric_id);
    const double c_mm =
        1e3 * scene::bending_length(f.bending_warp_un_m * 1e-6, f.density_g_m2 * 1e-3);
    const double length = std::round(3.0 * c_mm / o.h_mm) * o.h_mm;
    const double width = 40.0;
    pattern::Project& project = o.project;
    project.pieces.push_back(scene::rectangle(ids, "Clamp", -2.0 * o.h_mm, 0.0, 0.0, width));
    project.pieces.push_back(scene::rectangle(ids, "Strip", 0.0, 0.0, length, width));
    for (pattern::Piece& p : project.pieces) {
        p.grainline = pattern::Grainline{{0.0, 0.0}, {1.0, 0.0}};
    }
    project.seams.push_back(scene::edge_seam(ids, project.pieces[0], 1, project.pieces[1], 3));
    project.seams.back().welded = true;
    scene::cut_all_from(ids, project, f);
    // Horizontal at y = 0, pattern +y towards world -z, each piece where it lies in the pattern.
    for (std::size_t i = 0; i < project.pieces.size(); ++i) {
        const Vec2 centre =
            0.5 * (project.pieces[i].outline[0].position + project.pieces[i].outline[2].position);
        scene::place(project, project.pieces[i].id, {centre.x, 0.0, -centre.y}, {-90.0, 0.0, 0.0});
    }
    project.scene.frozen.push_back(project.pieces[0].id);
    return o;
}

// A 240 x 240 mm sheet laid horizontal, centred 2 mm above an analytic sphere of radius 100 mm
// whose top is at the world origin, meshed at 30 mm, held by three pins round its centre where
// they start; its edges drape down round the sphere. Checks the collider contact energy
// (docs/formats/simulation.md) with the membrane, bending, pins and gravity. Without friction,
// which dissipates and has no static energy (mu = 0 here), a free sheet on a sphere has no stable
// rest: it can turn about the vertical, and slides off once its centre of mass leaves the top.
// The pins hold it. Denim and a coarse mesh keep the solver's run to rest within the comparison's
// time budget; folding round the sphere, the sheet has more than one minimum, hence
// minimise_from_rest.
OracleScene sheet_on_sphere(const char* fabric_id) {
    using namespace fuail;
    UuidSource ids(41);
    OracleScene o;
    o.name = std::string("sheet_on_sphere_") + fabric_id;
    o.description = "240 x 240 mm sheet laid horizontal 2 mm above a sphere of radius 100 mm, "
                    "pinned at three points about 20 mm from its centre, frictionless";
    o.h_mm = 30.0;
    pattern::Project& project = o.project;
    project.pieces.push_back(scene::rectangle(ids, "Sheet", 0.0, 0.0, 240.0, 240.0));
    project.pieces[0].grainline = pattern::Grainline{{0.0, 120.0}, {240.0, 120.0}};
    fabric::Parameters f = preset(fabric_id);
    f.friction_body = 0.0;
    scene::cut_all_from(ids, project, f);
    // Pattern +x along world +x, pattern +y towards world -z.
    constexpr double height_mm = 2.0;
    scene::place(project, project.pieces[0].id, {0.0, height_mm, 0.0}, {-90.0, 0.0, 0.0});
    // Pins near the origin, where the solver's float32 barycentric weights place a pin to about
    // 1e-9 m (at y = 0.1 m that rounding alone was 1e-5 of the pins' force, past the energy
    // cross-check's limit), and off the mesh's edges, so that each lies in one triangle.
    for (const Vec2 q : {Vec2{101.3, 113.7}, Vec2{138.7, 113.7}, Vec2{119.3, 138.7}}) {
        pattern::Pin pin;
        pin.id = ids.next();
        pin.at = {project.pieces[0].id, q};
        pin.world_mm = pattern::Point3{q.x - 120.0, height_mm, 120.0 - q.y};
        project.pins.push_back(pin);
    }
    o.spheres.push_back({{0.0, -0.1, 0.0}, 0.1});
    o.minimise_from_rest = true;
    return o;
}

// The scenes with a committed reference.
std::vector<OracleScene> compared_scenes() {
    return {hanging_sheet("calico"), hanging_sheet("satin"), cantilever_strip("calico"),
            cantilever_strip("satin"), sheet_on_sphere("denim")};
}

fuail::sim::ColliderSet colliders(const OracleScene& o) {
    fuail::sim::ColliderSet c;
    for (const Sphere& s : o.spheres) {
        c.spheres.push_back({{s.centre_m[0], s.centre_m[1], s.centre_m[2]}, s.radius_m});
    }
    return c;
}

scene::Scene build(const OracleScene& o) {
    scene::Scene s = scene::make_scene(o.project, o.h_mm, o.threads);
    s.solver->setColliders(colliders(o));
    return s;
}

std::vector<Vec3d> world_start(const scene::Scene& s) {
    std::vector<Vec3d> out;
    const Vec3d& origin = s.sim.mesh.origin;
    for (const Vec3f& p : s.sim.mesh.positions) {
        out.push_back({origin.x + p.x, origin.y + p.y, origin.z + p.z});
    }
    return out;
}

std::filesystem::path reference_path(const std::string& name) {
    return std::filesystem::path(FUAIL_ORACLE_DIR) / (name + ".json");
}

// ---- The scene definition for tools/oracle ---------------------------------------------------

using V3 = fuail::sim::detail::V3<double>;

V3 v3(const Vec3d& p) {
    return {p.x, p.y, p.z};
}

// One term of this solver's energy at a configuration, and its gradient.
struct Term {
    double energy = 0.0;
    std::vector<V3> gradient{};
};

// This solver's energy at world positions x, term by term (membrane with the strain limit,
// bending, sewing and pins, gravity, contact with the colliders), from the solver's own element
// functions and parameters; welded sewing pairs closed.
std::map<std::string, Term> solver_energy(const scene::Scene& s, const fuail::sim::ColliderSet& col,
                                          const std::vector<Vec3d>& x) {
    namespace d = fuail::sim::detail;
    const fuail::sim::SimMesh& mesh = s.sim.mesh;
    const fuail::sim::ElementParams& params = s.sim.params;
    const fuail::sim::ConstraintSet& c = s.sim.constraints;
    std::map<std::string, Term> terms;
    for (const char* name : {"membrane", "bending", "constraints", "gravity", "contact"}) {
        terms[name].gradient.assign(x.size(), V3{});
    }
    Term& membrane = terms["membrane"];
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
        const auto& tri = mesh.triangles[t];
        const std::array<V3, 3> p{v3(x[tri[0]]), v3(x[tri[1]]), v3(x[tri[2]])};
        membrane.energy += d::membrane_energy(params.triangles[t], p) +
                           d::strain_limit_energy(params.triangles[t], p);
        for (std::uint32_t j = 0; j < 3; ++j) {
            d::Block<double> b;
            d::membrane_block(params.triangles[t], p, j, b);
            d::strain_limit_block(params.triangles[t], p, j, b);
            membrane.gradient[tri[j]] = membrane.gradient[tri[j]] + b.gradient;
        }
    }
    Term& bending = terms["bending"];
    for (std::size_t h = 0; h < mesh.hinges.size(); ++h) {
        const auto& v = mesh.hinges[h].v;
        const std::array<V3, 4> p{v3(x[v[0]]), v3(x[v[1]]), v3(x[v[2]]), v3(x[v[3]])};
        bending.energy += d::hinge_energy(params.hinges[h], p);
        for (std::uint32_t j = 0; j < 4; ++j) {
            d::Block<double> b;
            d::hinge_block(params.hinges[h], p, j, 1.0, b);
            bending.gradient[v[j]] = bending.gradient[v[j]] + b.gradient;
        }
    }
    Term& constraints = terms["constraints"];
    for (const fuail::sim::SewingPair& pair : c.sewing) {
        const double k = pair.welded ? c.closed_stiffness : c.sewing_stiffness;
        const V3 r = v3(x[pair.a]) - v3(x[pair.b]);
        constraints.energy += d::spring_energy(k, r);
        d::Block<double> a;
        d::Block<double> b;
        d::spring_block(k, 1.0, r, a);
        d::spring_block(k, -1.0, r, b);
        constraints.gradient[pair.a] = constraints.gradient[pair.a] + a.gradient;
        constraints.gradient[pair.b] = constraints.gradient[pair.b] + b.gradient;
    }
    for (const fuail::sim::Pin& pin : c.pins) {
        const auto& tri = mesh.triangles[pin.at.triangle];
        V3 r = V3{} - v3(pin.target);
        for (std::size_t j = 0; j < 3; ++j) {
            r = r + static_cast<double>(pin.at.weights[j]) * v3(x[tri[j]]);
        }
        constraints.energy += d::spring_energy<double>(c.pin_stiffness, r);
        for (std::size_t j = 0; j < 3; ++j) {
            d::Block<double> b;
            d::spring_block<double>(c.pin_stiffness, pin.at.weights[j], r, b);
            constraints.gradient[tri[j]] = constraints.gradient[tri[j]] + b.gradient;
        }
    }
    REQUIRE(c.tacks.empty());
    Term& gravity = terms["gravity"];
    for (std::size_t v = 0; v < x.size(); ++v) {
        const double weight = params.vertices[v].mass * scene::gravity;
        gravity.energy += weight * x[v].y;
        gravity.gradient[v].y += weight;
    }
    Term& contact = terms["contact"];
    const double k_c =
        fuail::sim::quality_preset(fuail::pattern::Quality::fine).step.contact_stiffness;
    for (const fuail::sim::Sphere& sphere : col.spheres) {
        for (std::size_t v = 0; v < x.size(); ++v) {
            const V3 r = v3(x[v]) - v3(sphere.centre);
            const double distance = d::length(r);
            const double t = params.vertices[v].thickness;
            const double phi = distance - sphere.radius;
            contact.energy += d::contact_energy<double>(phi, t, k_c);
            d::Block<double> b;
            d::contact_block<double>(phi, (1.0 / distance) * r, t, k_c, b);
            contact.gradient[v] = contact.gradient[v] + b.gradient;
        }
    }
    return terms;
}

Json flat(const std::vector<Vec3d>& x) {
    Json out = Json::array();
    for (const Vec3d& p : x) {
        out.insert(out.end(), {p.x, p.y, p.z});
    }
    return out;
}

Json definition(const OracleScene& o, const scene::Scene& s) {
    using namespace fuail;
    const sim::SimMesh& mesh = s.sim.mesh;
    const sim::ConstraintSet& c = s.sim.constraints;
    Json j;
    j["format"] = "fuail-oracle-result";
    j["format_version"] = 2;
    j["scene"] = o.name;
    j["description"] = o.description;
    j["units"] = {{"length", "m"}, {"mass", "kg"}, {"time", "s"}, {"force", "N"}};
    j["frame"] = {{"up_axis", "+Y"},
                  {"gravity_m_per_s2", {0.0, -scene::gravity, 0.0}},
                  {"handedness", "right"}};
    j["seed"] = nullptr;
    Json spheres = Json::array();
    for (const Sphere& sphere : o.spheres) {
        spheres.push_back({{"centre_m", sphere.centre_m}, {"radius_m", sphere.radius_m}});
    }
    j["parameters"] = {
        {"particle_distance_mm", o.h_mm},
        {"sewing_stiffness_N_per_m", c.sewing_stiffness},
        {"closed_stiffness_N_per_m", c.closed_stiffness},
        {"pin_stiffness_N_per_m", c.pin_stiffness},
        {"contact_stiffness_N_per_m",
         fuail::sim::quality_preset(fuail::pattern::Quality::fine).step.contact_stiffness},
        {"spheres", spheres}};

    Json pieces = Json::array();
    std::map<Uuid, std::uint32_t> offset;
    for (std::size_t i = 0; i < mesh.pieces.size(); ++i) {
        offset[mesh.pieces[i]] = mesh.piece_vertex_offset[i];
        const pattern::Piece& piece = o.project.pieces[i];
        REQUIRE(piece.id == mesh.pieces[i]);
        const fabric::Parameters& f = fabric_of(o.project, piece.id);
        Json fab;
        for (const fabric::ParameterInfo& info : fabric::parameter_table()) {
            fab[info.key] = f.*info.value;
        }
        fab[fabric::bias_key] = f.bending_bias_un_m ? Json(*f.bending_bias_un_m) : Json(nullptr);
        Json grain = nullptr;
        if (piece.grainline) {
            grain = {piece.grainline->start.x, piece.grainline->start.y, piece.grainline->end.x,
                     piece.grainline->end.y};
        }
        const std::vector<Uuid>& frozen = o.project.scene.frozen;
        pieces.push_back(
            {{"name", piece.name},
             {"vertex_offset", mesh.piece_vertex_offset[i]},
             {"vertex_count", mesh.piece_vertex_offset[i + 1] - mesh.piece_vertex_offset[i]},
             {"frozen", std::find(frozen.begin(), frozen.end(), piece.id) != frozen.end()},
             {"grainline_mm", grain},
             {"fabric", fab}});
    }
    Json pattern = Json::array();
    for (const Vec2& q : mesh.pattern_mm) {
        pattern.insert(pattern.end(), {q.x, q.y});
    }
    Json triangles = Json::array();
    for (const auto& t : mesh.triangles) {
        triangles.insert(triangles.end(), {t[0], t[1], t[2]});
    }
    Json seams = Json::array();
    const auto sewn = [&](const mesh::SewnPairs& list, bool welded) {
        Json pairs = Json::array();
        for (const mesh::VertexPair& p : list.pairs) {
            pairs.insert(pairs.end(),
                         {offset.at(p.a.piece) + p.a.vertex, offset.at(p.b.piece) + p.b.vertex});
        }
        seams.push_back({{"welded", welded}, {"pairs", pairs}});
    };
    for (const mesh::SewnPairs& seam : s.mesh.seams) {
        for (const pattern::Seam& p : o.project.seams) {
            if (p.id == seam.id) {
                sewn(seam, p.welded);
            }
        }
    }
    for (const mesh::SewnPairs& dart : s.mesh.darts) {
        sewn(dart, true);
    }
    Json pins = Json::array();
    for (const pattern::Pin& pin : o.project.pins) {
        REQUIRE(pin.world_mm.has_value());
        std::size_t piece = 0;
        while (mesh.pieces[piece] != pin.at.piece) {
            ++piece;
        }
        pins.push_back(
            {{"piece", piece},
             {"point_mm", {pin.at.point_mm.x, pin.at.point_mm.y}},
             {"target_m",
              {pin.world_mm->x * 1e-3, pin.world_mm->y * 1e-3, pin.world_mm->z * 1e-3}}});
    }
    j["mesh"] = {{"vertex_count", mesh.positions.size()},
                 {"triangle_count", mesh.triangles.size()},
                 {"pieces", pieces},
                 {"pattern_mm", pattern},
                 {"triangles", triangles},
                 {"initial_positions", flat(world_start(s))},
                 {"seams", seams},
                 {"pins", pins}};

    // This solver's energy at random configurations about the start and, for a scene with
    // colliders, about the start lowered 8 mm, into them.
    Json checks = Json::array();
    const std::vector<Vec3d> start = world_start(s);
    std::mt19937 engine(2026);
    std::vector<std::pair<double, double>> configurations{{0.2e-3, 0.0}, {1e-3, 0.0}, {3e-3, 0.0}};
    if (!o.spheres.empty()) {
        configurations.emplace_back(1e-3, 8e-3);
    }
    for (const auto& [amplitude, lower] : configurations) {
        std::uniform_real_distribution<double> jitter(-amplitude, amplitude);
        std::vector<Vec3d> x = start;
        for (Vec3d& p : x) {
            p = {p.x + jitter(engine), p.y - lower + jitter(engine), p.z + jitter(engine)};
        }
        Json terms;
        for (const auto& [name, term] : solver_energy(s, colliders(o), x)) {
            Json g = Json::array();
            for (const V3& q : term.gradient) {
                g.insert(g.end(), {q.x, q.y, q.z});
            }
            terms[name] = {{"energy_J", term.energy}, {"gradient_N", g}};
        }
        checks.push_back({{"positions", flat(x)}, {"terms", terms}});
    }
    j["solver_checks"] = checks;
    return j;
}

// ---- Comparison ------------------------------------------------------------------------------

struct Run {
    scene::Scene scene{};
    std::string name{};
    Json reference{};
};

std::vector<double> numbers(const Json& j) {
    return j.get<std::vector<double>>();
}

// The reference was made from this mesh: same vertices, triangles and starting positions.
void check_same_mesh(const Run& r) {
    const Json& m = r.reference.at("mesh");
    const fuail::sim::SimMesh& mesh = r.scene.sim.mesh;
    REQUIRE_MESSAGE(m.at("vertex_count").get<std::size_t>() == mesh.positions.size(),
                    r.name << ": the mesh has changed; regenerate the reference with "
                              "tools/oracle/minimise.py");
    REQUIRE(m.at("triangles").get<std::vector<std::uint32_t>>().size() ==
            3 * mesh.triangles.size());
    const auto tri = m.at("triangles").get<std::vector<std::uint32_t>>();
    const auto pattern = numbers(m.at("pattern_mm"));
    const auto start = numbers(m.at("initial_positions"));
    const std::vector<Vec3d> x0 = world_start(r.scene);
    bool same = true;
    for (std::size_t t = 0; t < mesh.triangles.size(); ++t) {
        for (std::size_t j = 0; j < 3; ++j) {
            same = same && tri[3 * t + j] == mesh.triangles[t][j];
        }
    }
    for (std::size_t v = 0; v < mesh.positions.size(); ++v) {
        same = same && std::abs(pattern[2 * v] - mesh.pattern_mm[v].x) < 1e-5 &&
               std::abs(pattern[2 * v + 1] - mesh.pattern_mm[v].y) < 1e-5 &&
               std::abs(start[3 * v] - x0[v].x) < 1e-8 &&
               std::abs(start[3 * v + 1] - x0[v].y) < 1e-8 &&
               std::abs(start[3 * v + 2] - x0[v].z) < 1e-8;
    }
    REQUIRE_MESSAGE(same, r.name << ": the mesh has changed; regenerate the reference with "
                                    "tools/oracle/minimise.py");
}

} // namespace

TEST_CASE("D21, D22: the CPU solver at rest matches the static energy minimiser (M2 C3)") {
    const fuail::sim::StepSettings fine =
        fuail::sim::quality_preset(fuail::pattern::Quality::fine).step;
    std::vector<Run> runs;
    for (const OracleScene& o : compared_scenes()) {
        std::ifstream file(reference_path(o.name));
        REQUIRE_MESSAGE(file.good(), "no reference for " << o.name);
        Run r;
        r.reference = Json::parse(file);
        REQUIRE(r.reference.at("format") == "fuail-oracle-result");
        REQUIRE(r.reference.at("format_version") == 2);
        r.scene = build(o);
        r.name = o.name;
        check_same_mesh(r);
        runs.push_back(std::move(r));
    }
    // Settled: the mean distance every vertex moves over a frame, watched for 5 s once every
    // vertex is slower than the rest speed, changes by less than 1%.
    const std::vector<double> settled =
        scene::run_all_to_rest(runs, fine, 60.0, 1e-4, [](const Run& r) {
            const auto x = r.scene.positions();
            const auto ref = numbers(r.reference.at("result").at("positions"));
            double sum = 0.0;
            for (std::size_t v = 0; v < x.size(); ++v) {
                sum += std::hypot(x[v].x - ref[3 * v], x[v].y - ref[3 * v + 1],
                                  x[v].z - ref[3 * v + 2]);
            }
            return sum / static_cast<double>(x.size());
        });
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const Run& r = runs[i];
        const auto x = r.scene.positions();
        const auto ref = numbers(r.reference.at("result").at("positions"));
        double sum = 0.0;
        double most = 0.0;
        for (std::size_t v = 0; v < x.size(); ++v) {
            const double d =
                std::hypot(x[v].x - ref[3 * v], x[v].y - ref[3 * v + 1], x[v].z - ref[3 * v + 2]);
            sum += d;
            most = std::max(most, d);
        }
        const double mean = sum / static_cast<double>(x.size());
        const Json& tol = r.reference.at("tolerance");
        const double mean_tol = tol.at("mean_vertex_distance_m").get<double>();
        const double max_tol = tol.at("max_vertex_distance_m").get<double>();
        std::printf("%s: settled after %.1f s, mean vertex distance %.3f um (tolerance %.3f), "
                    "max %.3f um (tolerance %.3f)\n",
                    r.name.c_str(), settled[i], mean * 1e6, mean_tol * 1e6, most * 1e6,
                    max_tol * 1e6);
        CHECK_MESSAGE(settled[i] > 0.0, r.name << " did not settle");
        CHECK_MESSAGE(mean <= mean_tol, r.name);
        CHECK_MESSAGE(most <= max_tol, r.name);
    }
}

// Writes each scene's definition, for tools/oracle/minimise.py to minimise, into the working
// directory. Run only by that tool (doctest --no-skip).
TEST_CASE("D21: write the oracle scene definitions" * doctest::skip()) {
    const fuail::sim::StepSettings fine =
        fuail::sim::quality_preset(fuail::pattern::Quality::fine).step;
    for (const OracleScene& o : compared_scenes()) {
        scene::Scene s = build(o);
        Json j = definition(o, s);
        if (o.minimise_from_rest) {
            // As the comparison runs it, watching the mean distance from the start.
            const std::vector<Vec3d> start = world_start(s);
            const double settled = scene::run_to_rest(s, fine, 60.0, 1e-4, [&] {
                const auto x = s.positions();
                double sum = 0.0;
                for (std::size_t v = 0; v < x.size(); ++v) {
                    sum +=
                        std::hypot(x[v].x - start[v].x, x[v].y - start[v].y, x[v].z - start[v].z);
                }
                return sum / static_cast<double>(x.size());
            });
            REQUIRE_MESSAGE(settled > 0.0, o.name << " did not settle");
            std::vector<Vec3d> rest;
            for (const Vec3f& p : s.positions()) {
                rest.push_back({p.x, p.y, p.z});
            }
            j["minimiser_start"] = {
                {"from",
                 "this solver at rest at the Fine step settings, as the comparison runs it"},
                {"positions", flat(rest)}};
        }
        std::ofstream out(o.name + ".scene.json");
        out << j.dump() << '\n';
        REQUIRE(out.good());
    }
}
