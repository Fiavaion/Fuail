#include "scene_support.hpp"

#include "elements.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <set>
#include <span>
#include <string>
#include <utility>

using namespace fuail;

namespace scene {

pattern::Piece rectangle(UuidSource& ids, std::string name, double x0, double y0, double x1,
                         double y1) {
    pattern::Piece p;
    p.id = ids.next();
    p.name = std::move(name);
    for (const pattern::Vec2 q : {pattern::Vec2{x0, y0}, pattern::Vec2{x1, y0},
                                  pattern::Vec2{x1, y1}, pattern::Vec2{x0, y1}}) {
        pattern::Node n;
        n.id = ids.next();
        n.position = q;
        p.outline.push_back(n);
    }
    return p;
}

pattern::Seam edge_seam(UuidSource& ids, const pattern::Piece& a, std::size_t i,
                        const pattern::Piece& b, std::size_t k) {
    const auto whole = [](const pattern::Piece& p, std::size_t e, bool reversed) {
        return pattern::SeamRun{p.id, {p.outline[e].id, 0.0}, {p.outline[e].id, 1.0}, reversed};
    };
    return pattern::Seam{ids.next(), {whole(a, i, false)}, {whole(b, k, true)}};
}

std::vector<sim::Vec3f> Scene::positions() const {
    std::vector<sim::Vec3f> out(sim.mesh.positions.size());
    solver->readPositions(out);
    return out;
}

Scene make_scene(pattern::Project project, double h_mm, unsigned threads) {
    Scene s;
    s.project = std::move(project);
    Message error;
    auto mesh =
        mesh::mesh_project(s.project, {.particle_distance_mm = h_mm, .flatness_mm = 0.05}, error);
    REQUIRE_MESSAGE(mesh.has_value(), error.key);
    s.mesh = std::move(*mesh);
    auto sim = sim::build_simulation(s.project, s.mesh, error);
    REQUIRE_MESSAGE(sim.has_value(), error.key);
    s.sim = std::move(*sim);
    s.solver = sim::make_cpu_solver({.threads = threads});
    s.solver->build(s.sim.mesh, s.sim.params, s.sim.constraints);
    return s;
}

void cut_all_from(UuidSource& ids, pattern::Project& project, const fabric::Parameters& fabric) {
    pattern::ProjectFabric f;
    f.id = ids.next();
    f.fabric.name = "Test fabric";
    f.fabric.parameters = fabric;
    project.fabrics.push_back(f);
    for (const pattern::Piece& p : project.pieces) {
        project.assignments[p.id] = f.id;
    }
}

const sim::ColliderSet& default_body() {
    static const sim::ColliderSet colliders = [] {
        const auto start = std::chrono::steady_clock::now();
        Message message;
        auto body = sim::scene_colliders(pattern::Body{}, {}, message);
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        REQUIRE_MESSAGE(body.has_value(), message.key);
        std::printf("body mesh: %zu triangles, read in %.2f s\n", body->body->triangles.size(),
                    seconds);
        return std::move(*body);
    }();
    return colliders;
}

void place(pattern::Project& project, const Uuid& piece, pattern::Point3 position_mm,
           pattern::Point3 rotation_deg) {
    project.scene.placements.push_back({piece, position_mm, rotation_deg, std::nullopt});
}

std::uint64_t hash(const std::vector<sim::Vec3f>& x) {
    std::uint64_t h = 1469598103934665603ULL;
    for (const sim::Vec3f& p : x) {
        for (const float c : {p.x, p.y, p.z}) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &c, sizeof bits);
            for (int b = 0; b < 4; ++b) {
                h ^= (bits >> (8 * b)) & 0xFFU;
                h *= 1099511628211ULL;
            }
        }
    }
    return h;
}

double elastica_drop(double ratio) {
    return fabric::elastica_tip(ratio).drop;
}

Cantilever make_cantilever(const fabric::Parameters& fabric, bool weft, double h_mm, Split split,
                           double root_stiffness) {
    Cantilever c;
    const double rigidity = (weft ? fabric.bending_weft_un_m : fabric.bending_warp_un_m) * 1e-6;
    c.bending_length_m = bending_length(rigidity, fabric.density_g_m2 * 1e-3);
    const double h = h_mm * 1e-3;
    const double most = std::floor(3.9 * c.bending_length_m / h);
    const double cells = std::clamp(std::round(2.0 * c.bending_length_m / h), 2.0, most);
    c.overhang_m = cells * h;
    const double length = c.overhang_m * 1e3; // mm
    pattern::Project project = sim::cantilever_project(
        fabric, weft ? fabric::Direction::weft : fabric::Direction::warp, length, h_mm);
    project.seams[0].stiffness = root_stiffness;
    if (split != Split::none) {
        // Cut across its middle: the strip keeps the half at the clamp, and a second piece like it
        // is sewn on where the cut was.
        UuidSource ids(17);
        pattern::Piece& root = project.pieces[1];
        root.outline[1].position.x = root.outline[2].position.x = 0.5 * length;
        pattern::Piece tip =
            rectangle(ids, "Tip", 0.5 * length, 0.0, length, root.outline[2].position.y);
        tip.grainline = root.grainline;
        project.assignments[tip.id] = project.fabrics[0].id;
        pattern::Placement place = project.scene.placements[1];
        place.piece = tip.id;
        place.position_mm.x = 0.75 * length;
        project.scene.placements[1].position_mm.x = 0.25 * length;
        project.scene.placements.push_back(place);
        project.seams.push_back(edge_seam(ids, root, 1, tip, 3));
        project.seams.back().welded = split == Split::welded;
        project.pieces.push_back(std::move(tip));
    }
    c.scene = make_scene(std::move(project), h_mm);
    const std::size_t last = c.scene.project.pieces.size() - 1;
    c.tip = c.scene.vertices(last, [&](pattern::Vec2 q) { return std::abs(q.x - length) < 1e-6; });
    return c;
}

double tip_drop(const Cantilever& c) {
    const auto x = c.scene.positions();
    double sum = 0.0;
    for (const std::uint32_t v : c.tip) {
        sum -= x[v].y;
    }
    return sum / static_cast<double>(c.tip.size());
}

Hang make_hang(const fabric::Parameters& fabric, bool weft, double h_mm, double strain) {
    Hang hang;
    const double width = 50.0;   // mm
    const double length = 100.0; // mm
    hang.scene = make_scene(
        sim::hang_project(fabric, weft ? fabric::Direction::weft : fabric::Direction::warp, width,
                          length, h_mm),
        h_mm);
    hang.bottom =
        hang.scene.vertices(1, [&](pattern::Vec2 q) { return std::abs(q.y + length) < 1e-6; });
    const double k = weft ? fabric.stretch_weft_n_m : fabric.stretch_warp_n_m;
    const double w = width * 1e-3;
    hang.length_m = length * 1e-3;
    hang.load_n = strain * k * w;
    const double rho = fabric.density_g_m2 * 1e-3;
    hang.extension_m =
        (hang.load_n * hang.length_m + 0.5 * rho * gravity * w * hang.length_m * hang.length_m) /
        (k * w);
    hang.load = sim::hang_load(hang.scene.sim, hang.load_n);
    hang.scene.solver->updateParams(hang.load);
    return hang;
}

double extension(const Hang& hang) {
    const auto x = hang.scene.positions();
    double sum = 0.0;
    for (const std::uint32_t v : hang.bottom) {
        sum += -hang.length_m - x[v].y;
    }
    return sum / static_cast<double>(hang.bottom.size());
}

double max_principal_stretch(const Scene& s, std::size_t piece) {
    const auto x = s.positions();
    double most = 0.0;
    for (auto t = s.sim.mesh.piece_triangle_offset[piece];
         t < s.sim.mesh.piece_triangle_offset[piece + 1]; ++t) {
        const auto& tri = s.sim.mesh.triangles[t];
        std::array<sim::detail::V3<double>, 3> p;
        for (std::size_t j = 0; j < 3; ++j) {
            p[j] = {x[tri[j]].x, x[tri[j]].y, x[tri[j]].z};
        }
        const auto f = sim::detail::triangle_frame(s.sim.params.triangles[t], p);
        most = std::max(most, sim::detail::principal_stretch(f).sigma);
    }
    return most;
}

namespace {
double widest_pair(const Scene& s, const std::vector<sim::Vec3f>& x) {
    double most = 0.0;
    for (const sim::SewingPair& p : s.sim.constraints.sewing) {
        most = std::max(most, std::hypot(static_cast<double>(x[p.a].x) - x[p.b].x,
                                         static_cast<double>(x[p.a].y) - x[p.b].y,
                                         static_cast<double>(x[p.a].z) - x[p.b].z));
    }
    return most;
}
} // namespace

double max_pair_gap(const Scene& s) {
    return widest_pair(s, s.positions());
}

PartedSeam part_seam(const Scene& s, sim::ISolver& solver) {
    const sim::StepSettings normal = sim::quality_preset(pattern::Quality::normal).step;
    constexpr float dt = 1.0F / 30.0F;
    solver.build(s.sim.mesh, s.sim.params, s.sim.constraints);
    for (int f = 0; f < 30; ++f) { // the seam closes
        solver.step(dt, normal);
    }
    std::vector<sim::Vec3f> x(s.sim.mesh.positions.size());
    solver.readPositions(x);
    for (const std::uint32_t v : s.vertices(2, [](pattern::Vec2) { return true; })) {
        x[v].x += 0.05F;
    }
    solver.writePositions(x);
    PartedSeam r;
    std::vector<sim::Vec3f> next(x.size());
    for (int f = 0; f < 60; ++f) {
        solver.step(dt, normal);
        solver.readPositions(next);
        r.fastest_mps = std::max(r.fastest_mps, window_speed(x, next, dt));
        std::swap(x, next);
    }
    r.gap_m = widest_pair(s, x);
    return r;
}

Carried carried_layers(sim::ISolver& solver, double speed_m_s) {
    UuidSource ids(91);
    pattern::Project project;
    for (const double height : {0.0, 1.0}) {
        project.pieces.push_back(rectangle(ids, "Sheet", 0.0, 0.0, 200.0, 200.0));
        place(project, project.pieces.back().id, {0.0, height, 0.0}, {-90.0, 0.0, 0.0});
    }
    sim::QualityPreset normal = sim::quality_preset(pattern::Quality::normal);
    const Scene s = make_scene(std::move(project), normal.particle_distance_mm);
    solver.build(s.sim.mesh, s.sim.params, s.sim.constraints);
    const std::vector<sim::Vec3f>& rest = s.sim.mesh.positions;
    std::vector<sim::Vec3f> x(rest.size());
    const auto centre = [&x] {
        sim::Vec3d c{};
        for (const sim::Vec3f& p : x) {
            c.x += p.x / static_cast<double>(x.size());
            c.y += p.y / static_cast<double>(x.size());
            c.z += p.z / static_cast<double>(x.size());
        }
        return c;
    };
    x = rest;
    const sim::Vec3d first = centre();
    constexpr float dt = 1.0F / 30.0F;
    constexpr int pushes = 8; // no jolt: 1.2 m/s takes half of gravity
    // A body that moves, as in a walk, but far off.
    sim::BodyMesh body;
    body.positions = {
        {0.0F, -9.0F, 0.0F}, {0.1F, -9.0F, 0.0F}, {0.0F, -8.9F, 0.0F}, {0.0F, -9.0F, 0.1F}};
    body.triangles = {{0, 2, 1}, {0, 1, 3}, {0, 3, 2}, {1, 2, 3}};
    const auto step = [&] {
        for (sim::Vec3f& p : body.positions) {
            p.x += 0.001F;
        }
        sim::ColliderSet colliders;
        colliders.body = std::make_shared<const sim::BodyMesh>(body);
        solver.setColliders(colliders);
        solver.step(dt, normal.step);
    };
    constexpr int frames = 15;
    normal.step.global_damping = 0.0F;
    normal.step.air_damping = 0.0F;
    const auto push = static_cast<float>(speed_m_s / std::numbers::sqrt2) / (pushes * dt);
    normal.step.gravity = {push, push, 0.0F};
    for (int f = 0; f < pushes; ++f) {
        step();
    }
    solver.readPositions(x);
    const sim::Vec3d pushed = centre();
    normal.step.gravity = {};
    for (int f = 0; f < frames; ++f) {
        step();
    }
    solver.readPositions(x);
    const sim::Vec3d last = centre();
    Carried out;
    out.went_m = std::hypot(last.x - pushed.x, last.y - pushed.y, last.z - pushed.z);
    out.due_m = speed_m_s * frames * static_cast<double>(dt);
    for (std::size_t v = 0; v < x.size(); ++v) {
        out.bent_m = std::max(out.bent_m, std::hypot((x[v].x - last.x) - (rest[v].x - first.x),
                                                     (x[v].y - last.y) - (rest[v].y - first.y),
                                                     (x[v].z - last.z) - (rest[v].z - first.z)));
    }
    return out;
}

double resumed_run_gap(sim::ISolver& first, sim::ISolver& second) {
    Scene s = two_sheets(12.0, 1);
    s.sim.mesh.layers = {1, 0};
    constexpr int saved = 20;
    constexpr int stops = 30;
    constexpr int frames = 40;
    const sim::BodyMesh ball = ball_body(0.15);
    const auto body = [&](int frame) {
        sim::BodyMesh moved = ball;
        for (sim::Vec3f& p : moved.positions) {
            p.x += 0.01F * static_cast<float>(std::min(frame, stops));
        }
        sim::ColliderSet out;
        out.body = std::make_shared<const sim::BodyMesh>(std::move(moved));
        return out;
    };
    const sim::StepSettings draft = sim::quality_preset(pattern::Quality::draft).step;
    using Positions = std::vector<sim::Vec3f>;
    const auto go_on = [&](sim::ISolver& solver, int from) {
        std::vector<Positions> out;
        for (int f = from + 1; f <= frames; ++f) {
            solver.setColliders(body(f));
            solver.step(1.0F / 30.0F, draft);
            solver.readPositions(out.emplace_back(s.sim.mesh.positions.size()));
        }
        return out;
    };
    for (sim::ISolver* solver : {&first, &second}) {
        solver->build(s.sim.mesh, s.sim.params, s.sim.constraints);
        solver->setColliders(body(0));
    }
    for (int f = 1; f <= saved; ++f) {
        first.setColliders(body(f));
        first.step(1.0F / 30.0F, draft);
    }
    const std::vector<std::uint8_t> state = first.saveState();
    const std::vector<Positions> whole = go_on(first, saved);
    double worst = 0.0;
    for (sim::ISolver* solver : {&second, &first}) {
        solver->setColliders(body(saved));
        solver->restoreState(state);
        const std::vector<Positions> again = go_on(*solver, saved);
        for (std::size_t f = 0; f < whole.size(); ++f) {
            for (std::size_t v = 0; v < whole[f].size(); ++v) {
                worst = std::max(worst, std::hypot(double{whole[f][v].x} - again[f][v].x,
                                                   double{whole[f][v].y} - again[f][v].y,
                                                   double{whole[f][v].z} - again[f][v].z));
            }
        }
    }
    return worst;
}

double carried_strip_gap(sim::ISolver& solver) {
    // The board is upright, 400 mm square, its face to +Z; its tacks are on it, 2 mm out.
    const auto board = [](double t) {
        const double turn = 0.5 * std::numbers::pi * t;
        const auto place = [&](double x, double y, double z) {
            return sim::Vec3f{static_cast<float>(t + x * std::cos(turn) + z * std::sin(turn)),
                              static_cast<float>(1.0 + y),
                              static_cast<float>(z * std::cos(turn) - x * std::sin(turn))};
        };
        sim::ColliderSet out;
        out.body = std::make_shared<const sim::BodyMesh>(
            sim::BodyMesh{{place(-0.2, -0.2, 0.0), place(0.2, -0.2, 0.0), place(0.2, 0.2, 0.0),
                           place(-0.2, 0.2, 0.0)},
                          {{0, 1, 2}, {0, 2, 3}}});
        return std::pair{out, std::array{place(-0.04, 0.1, 0.002), place(0.04, 0.1, 0.002)}};
    };
    UuidSource ids(47);
    pattern::Project project;
    project.pieces.push_back(rectangle(ids, "Strip", 0.0, 0.0, 100.0, 150.0));
    place(project, project.pieces[0].id, {0.0, 1030.0, 2.0});
    for (const double x : {-40.0, 40.0}) {
        project.tacks.push_back({ids.next(),
                                 {project.pieces[0].id, {50.0 + x, 145.0}},
                                 pattern::BodyPoint{{x, 1100.0, 2.0}}});
    }
    Scene s = make_scene(project, 10.0, 1);
    const auto [start, unused] = board(0.0);
    sim::hold_to_body(s.sim.constraints, *start.body);
    solver.build(s.sim.mesh, s.sim.params, s.sim.constraints);
    solver.setColliders(start);
    const sim::StepSettings normal = sim::quality_preset(pattern::Quality::normal).step;
    std::vector<sim::Vec3f> x(s.sim.mesh.positions.size());
    double worst = 0.0;
    for (int f = 1; f <= 30; ++f) {
        const auto [body, tacks] = board(f / 30.0);
        solver.setColliders(body);
        solver.step(1.0F / 30.0F, normal);
        solver.readPositions(x);
        for (std::size_t k = 0; k < tacks.size(); ++k) {
            const sim::BaryPoint& at = s.sim.constraints.pins[k].at;
            std::array<double, 3> p{-double{tacks[k].x}, -double{tacks[k].y}, -double{tacks[k].z}};
            for (std::size_t j = 0; j < 3; ++j) {
                const sim::Vec3f& q = x[s.sim.mesh.triangles[at.triangle][j]];
                p[0] += double{at.weights[j]} * q.x;
                p[1] += double{at.weights[j]} * q.y;
                p[2] += double{at.weights[j]} * q.z;
            }
            worst = std::max(worst, std::hypot(p[0], p[1], p[2]));
        }
    }
    return worst;
}

const sim::BodyDistance& body_distance(const sim::BodyMesh& body) {
    // Tests run on one thread; a body is measured often, so its hierarchy is built once per
    // distinct mesh (compared by value: a freed mesh's address can be reused).
    static std::vector<std::pair<sim::BodyMesh, std::unique_ptr<sim::BodyDistance>>> cache;
    for (const auto& [mesh, distance] : cache) {
        if (mesh == body) {
            return *distance;
        }
    }
    cache.emplace_back(body, std::make_unique<sim::BodyDistance>(body));
    return *cache.back().second;
}

double min_distance(const Scene& s, const sim::ColliderSet& colliders) {
    double least = std::numeric_limits<double>::infinity();
    for (const sim::Vec3f& p : s.positions()) {
        const sim::Vec3d x{p.x, p.y, p.z};
        for (const sim::Plane& plane : colliders.planes) {
            least = std::min(least, plane.normal.x * x.x + plane.normal.y * x.y +
                                        plane.normal.z * x.z - plane.offset);
        }
        for (const sim::Sphere& sphere : colliders.spheres) {
            least = std::min(least, std::hypot(x.x - sphere.centre.x, x.y - sphere.centre.y,
                                               x.z - sphere.centre.z) -
                                        sphere.radius);
        }
        if (colliders.body) {
            least = std::min(least, body_distance(*colliders.body).signed_distance(x));
        }
    }
    return least;
}

namespace {

sim::Vec3d sub(sim::Vec3d a, sim::Vec3d b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

sim::Vec3d cross(sim::Vec3d a, sim::Vec3d b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

double dot(sim::Vec3d a, sim::Vec3d b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Whether segment pq passes through the inside of triangle abc (Möller-Trumbore): a crossing, not
// a touch at an edge or a corner.
bool crosses(sim::Vec3d p, sim::Vec3d q, sim::Vec3d a, sim::Vec3d b, sim::Vec3d c) {
    const sim::Vec3d d = sub(q, p);
    const sim::Vec3d e1 = sub(b, a);
    const sim::Vec3d e2 = sub(c, a);
    const sim::Vec3d s = cross(d, e2);
    const double det = dot(e1, s);
    if (std::abs(det) < 1e-18) {
        return false;
    }
    const sim::Vec3d o = sub(p, a);
    const double u = dot(o, s) / det;
    const sim::Vec3d r = cross(o, e1);
    const double v = dot(d, r) / det;
    const double t = dot(e2, r) / det;
    constexpr double eps = 1e-9;
    return u > eps && v > eps && u + v < 1.0 - eps && t > eps && t < 1.0 - eps;
}

std::string read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), path.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

std::size_t crossings(const sim::SimMesh& mesh, const std::vector<sim::Vec3f>& xf,
                      std::span<const sim::SewingPair> sewing) {
    // Sewn vertices are one point of the cloth (ADR 0008): each vertex's representative.
    std::vector<std::uint32_t> node(xf.size());
    for (std::uint32_t v = 0; v < node.size(); ++v) {
        node[v] = v;
    }
    const auto root = [&](std::uint32_t v) {
        while (node[v] != v) {
            node[v] = node[node[v]];
            v = node[v];
        }
        return v;
    };
    for (const sim::SewingPair& p : sewing) {
        node[root(p.a)] = root(p.b);
    }
    for (std::uint32_t v = 0; v < node.size(); ++v) {
        node[v] = root(v);
    }
    std::vector<sim::Vec3d> x(xf.size());
    std::transform(xf.begin(), xf.end(), x.begin(),
                   [](sim::Vec3f p) { return sim::Vec3d{p.x, p.y, p.z}; });
    std::set<std::pair<std::uint32_t, std::uint32_t>> edges;
    for (const auto& t : mesh.triangles) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = t[k];
            const std::uint32_t b = t[(k + 1) % 3];
            edges.emplace(std::min(a, b), std::max(a, b));
        }
    }
    struct Box {
        sim::Vec3d lo, hi;
    };
    std::vector<Box> boxes;
    boxes.reserve(mesh.triangles.size());
    for (const auto& t : mesh.triangles) {
        Box box{x[t[0]], x[t[0]]};
        for (int k = 1; k < 3; ++k) {
            const sim::Vec3d p = x[t[k]];
            box.lo = {std::min(box.lo.x, p.x), std::min(box.lo.y, p.y), std::min(box.lo.z, p.z)};
            box.hi = {std::max(box.hi.x, p.x), std::max(box.hi.y, p.y), std::max(box.hi.z, p.z)};
        }
        boxes.push_back(box);
    }
    std::size_t count = 0;
    for (const auto& [a, b] : edges) {
        const sim::Vec3d p = x[a];
        const sim::Vec3d q = x[b];
        const sim::Vec3d lo{std::min(p.x, q.x), std::min(p.y, q.y), std::min(p.z, q.z)};
        const sim::Vec3d hi{std::max(p.x, q.x), std::max(p.y, q.y), std::max(p.z, q.z)};
        for (std::size_t k = 0; k < mesh.triangles.size(); ++k) {
            const Box& box = boxes[k];
            if (box.lo.x > hi.x || box.hi.x < lo.x || box.lo.y > hi.y || box.hi.y < lo.y ||
                box.lo.z > hi.z || box.hi.z < lo.z) {
                continue;
            }
            const auto& t = mesh.triangles[k];
            const auto shares = [&](std::uint32_t v) {
                return node[t[0]] == node[v] || node[t[1]] == node[v] || node[t[2]] == node[v];
            };
            if (shares(a) || shares(b)) {
                continue;
            }
            count += crosses(p, q, x[t[0]], x[t[1]], x[t[2]]) ? 1 : 0;
        }
    }
    return count;
}

sim::ColliderSet body_of(const pattern::Project& project) {
    Message error;
    std::optional<sim::ColliderSet> body = sim::scene_colliders(project.scene.body, {}, error);
    REQUIRE_MESSAGE(body.has_value(), error.key);
    return std::move(*body);
}

pattern::Project load_sample(const std::string& name) {
    const std::string text =
        read_text(std::filesystem::path(FUAIL_SAMPLES_DIR) / name / "project.json");
    Message error;
    std::optional<pattern::Project> project = pattern::from_json(text, error);
    REQUIRE_MESSAGE(project.has_value(), error.key);
    return std::move(*project);
}

double window_speed(const std::vector<sim::Vec3f>& from, const std::vector<sim::Vec3f>& to,
                    double seconds) {
    double most = 0.0;
    for (std::size_t v = 0; v < to.size(); ++v) {
        most = std::max(most, std::hypot(static_cast<double>(to[v].x) - from[v].x,
                                         static_cast<double>(to[v].y) - from[v].y,
                                         static_cast<double>(to[v].z) - from[v].z));
    }
    return most / seconds;
}

Slope slope(double mu, double degrees) {
    UuidSource ids(23);
    pattern::Project project;
    project.pieces.push_back(rectangle(ids, "Strip", 0.0, 0.0, 100.0, 40.0));
    fabric::Parameters cloth = fabric::default_fabric().parameters;
    cloth.friction_body = mu;
    cut_all_from(ids, project, cloth);
    const double a = degrees * std::numbers::pi / 180.0;
    const sim::Vec3d normal{std::sin(a), std::cos(a), 0.0};
    // Face up (X by -90), then tilted with the plane (Z by -degrees), resting at its thickness.
    const double t = cloth.thickness_mm;
    place(project, project.pieces[0].id, {t * normal.x, t * normal.y, 0.0}, {-90.0, 0.0, -degrees});
    Slope s{make_scene(project, sim::quality_preset(pattern::Quality::normal).particle_distance_mm),
            {},
            {std::cos(a), -std::sin(a), 0.0}};
    s.colliders.planes.push_back(
        {{static_cast<float>(normal.x), static_cast<float>(normal.y), 0.0F}, 0.0});
    s.scene.solver->setColliders(s.colliders);
    return s;
}

double travelled(const Slope& s, const std::vector<sim::Vec3f>& x) {
    double sum = 0.0;
    for (const sim::Vec3f& p : x) {
        sum += p.x * s.downhill.x + p.y * s.downhill.y;
    }
    return sum / static_cast<double>(x.size());
}

Scene two_sheets(double gap_mm, unsigned threads) {
    UuidSource ids(67);
    pattern::Project project;
    project.pieces.push_back(rectangle(ids, "Lower", 0.0, 0.0, 400.0, 400.0));
    project.pieces.push_back(rectangle(ids, "Upper", 0.0, 0.0, 400.0, 400.0));
    place(project, project.pieces[0].id, {0.0, 180.0, 0.0}, {-90.0, 0.0, 0.0});
    place(project, project.pieces[1].id, {0.0, 180.0 + gap_mm, 0.0}, {-90.0, 0.0, 0.0});
    Scene s = make_scene(project, sim::quality_preset(pattern::Quality::draft).particle_distance_mm,
                         threads);
    s.solver->setColliders(two_sheets_ball());
    return s;
}

// A ball of radius r (m) at the origin as a body mesh, its triangles anticlockwise from outside.
sim::BodyMesh ball_body(double r) {
    constexpr int rings = 16;
    constexpr int sectors = 32;
    sim::BodyMesh mesh;
    mesh.positions.push_back({0.0F, static_cast<float>(r), 0.0F});
    for (int j = 1; j < rings; ++j) {
        const double polar = std::numbers::pi * j / rings;
        for (int k = 0; k < sectors; ++k) {
            const double a = 2.0 * std::numbers::pi * k / sectors;
            mesh.positions.push_back({static_cast<float>(r * std::sin(polar) * std::cos(a)),
                                      static_cast<float>(r * std::cos(polar)),
                                      static_cast<float>(r * std::sin(polar) * std::sin(a))});
        }
    }
    mesh.positions.push_back({0.0F, static_cast<float>(-r), 0.0F});
    const auto at = [](int j, int k) {
        return static_cast<std::uint32_t>(1 + (j - 1) * sectors + (k % sectors));
    };
    const auto south = static_cast<std::uint32_t>(mesh.positions.size() - 1);
    for (int k = 0; k < sectors; ++k) {
        mesh.triangles.push_back({0, at(1, k + 1), at(1, k)});
        for (int j = 1; j + 1 < rings; ++j) {
            mesh.triangles.push_back({at(j, k), at(j, k + 1), at(j + 1, k)});
            mesh.triangles.push_back({at(j, k + 1), at(j + 1, k + 1), at(j + 1, k)});
        }
        mesh.triangles.push_back({south, at(rings - 1, k), at(rings - 1, k + 1)});
    }
    return mesh;
}

Scene crossed_seam(double overlap_mm, double tilt_deg, unsigned threads) {
    UuidSource ids(89);
    pattern::Project project;
    for (const char* name : {"Left", "Right"}) {
        project.pieces.push_back(rectangle(ids, name, 0.0, 0.0, 150.0, 300.0));
    }
    const auto& p = project.pieces;
    project.seams.push_back(edge_seam(ids, p[0], 1, p[1], 3));
    const double x = 75.0 - 0.5 * overlap_mm;
    place(project, p[0].id, {-x, 160.0, 0.0}, {-90.0, 0.0, 0.0});
    place(project, p[1].id, {x, 160.0, 0.0}, {-90.0 + tilt_deg, 0.0, 0.0});
    return make_scene(std::move(project),
                      sim::quality_preset(pattern::Quality::draft).particle_distance_mm, threads);
}

sim::ColliderSet two_sheets_ball() {
    sim::ColliderSet colliders;
    colliders.spheres.push_back({{0.0, 0.0, 0.0}, 0.15});
    return colliders;
}

Scene satin_strip() {
    UuidSource ids(71);
    pattern::Project project;
    project.pieces.push_back(rectangle(ids, "Strip", 0.0, 0.0, 500.0, 100.0));
    const fabric::Preset* satin = fabric::find_preset("satin");
    REQUIRE(satin != nullptr);
    cut_all_from(ids, project, satin->fabric.parameters);
    return make_scene(project, 10.0);
}

std::vector<sim::Vec3f> folded_strip(const Scene& s, std::vector<std::uint8_t>& top) {
    constexpr double flat = 0.23;
    constexpr double radius = 0.015;
    constexpr double floor_gap = 0.001;
    std::vector<sim::Vec3f> folded(s.sim.mesh.positions.size());
    top.assign(folded.size(), 0);
    for (std::size_t i = 0; i < folded.size(); ++i) {
        const double u = 1e-3 * s.sim.mesh.pattern_mm[i].x;
        const double v = 1e-3 * s.sim.mesh.pattern_mm[i].y;
        double x = u;
        double y = floor_gap;
        if (u > flat + std::numbers::pi * radius) {
            x = flat - (u - flat - std::numbers::pi * radius);
            y = floor_gap + 2.0 * radius;
            top[i] = 1;
        } else if (u > flat) {
            const double a = (u - flat) / radius;
            x = flat + radius * std::sin(a);
            y = floor_gap + radius * (1.0 - std::cos(a));
        }
        folded[i] = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(v)};
    }
    return folded;
}

} // namespace scene
