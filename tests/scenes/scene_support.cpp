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

double bending_length(double rigidity_n_m, double density_kg_m2) {
    return std::cbrt(rigidity_n_m / (density_kg_m2 * gravity));
}

namespace {

struct ElasticaEnd {
    double slope_rate = 0.0;
    double z = 0.0;
};

// theta'' = -(ratio - s) cos(theta), theta(0) = 0, theta'(0) = p, in units of c; RK4.
ElasticaEnd integrate(double ratio, double p, int steps) {
    const double h = ratio / steps;
    double th = 0.0;
    double om = p;
    double z = 0.0;
    double s = 0.0;
    const auto f = [ratio](double s_, double th_, double om_) {
        return std::array<double, 3>{om_, -(ratio - s_) * std::cos(th_), std::sin(th_)};
    };
    for (int i = 0; i < steps; ++i) {
        const auto k1 = f(s, th, om);
        const auto k2 = f(s + h / 2, th + h / 2 * k1[0], om + h / 2 * k1[1]);
        const auto k3 = f(s + h / 2, th + h / 2 * k2[0], om + h / 2 * k2[1]);
        const auto k4 = f(s + h, th + h * k3[0], om + h * k3[1]);
        th += h / 6 * (k1[0] + 2 * k2[0] + 2 * k3[0] + k4[0]);
        om += h / 6 * (k1[1] + 2 * k2[1] + 2 * k3[1] + k4[1]);
        z += h / 6 * (k1[2] + 2 * k2[2] + 2 * k3[2] + k4[2]);
        s += h;
    }
    return {om, z};
}

double elastica_drop_steps(double ratio, int steps) {
    double lo = 0.0;
    double hi = ratio * ratio; // theta'(ratio) rises with theta'(0); linear theory gives ratio²/2
    for (int i = 0; i < 60; ++i) {
        const double mid = 0.5 * (lo + hi);
        if (integrate(ratio, mid, steps).slope_rate > 0.0) {
            hi = mid;
        } else {
            lo = mid;
        }
    }
    return integrate(ratio, 0.5 * (lo + hi), steps).z / ratio;
}

} // namespace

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
    return elastica_drop_steps(ratio, 4000);
}

double elastica_bending_length(double overhang, double drop) {
    double lo = 0.05;
    double hi = 4.0;
    for (int i = 0; i < 60; ++i) {
        const double mid = std::sqrt(lo * hi);
        if (elastica_drop_steps(mid, 1000) * overhang < drop) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return overhang / std::sqrt(lo * hi);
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
    const double width = std::max(25.0, 4.0 * h_mm);

    UuidSource ids(7);
    pattern::Project project;
    project.pieces.push_back(rectangle(ids, "Clamp", -2.0 * h_mm, 0.0, 0.0, width));
    if (split == Split::none) {
        project.pieces.push_back(rectangle(ids, "Strip", 0.0, 0.0, length, width));
    } else {
        project.pieces.push_back(rectangle(ids, "Root", 0.0, 0.0, 0.5 * length, width));
        project.pieces.push_back(rectangle(ids, "Tip", 0.5 * length, 0.0, length, width));
    }
    // The strip runs along +x: the warp for a warp test, the weft for a weft test.
    const pattern::Grainline grain = weft ? pattern::Grainline{{0.0, 0.0}, {0.0, 1.0}}
                                          : pattern::Grainline{{0.0, 0.0}, {1.0, 0.0}};
    for (pattern::Piece& p : project.pieces) {
        p.grainline = grain;
    }
    project.seams.push_back(edge_seam(ids, project.pieces[0], 1, project.pieces[1], 3));
    project.seams.back().welded = true;
    project.seams.back().stiffness = root_stiffness;
    if (split != Split::none) {
        project.seams.push_back(edge_seam(ids, project.pieces[1], 1, project.pieces[2], 3));
        project.seams.back().welded = split == Split::welded;
    }
    cut_all_from(ids, project, fabric);
    for (const pattern::Piece& p : project.pieces) {
        // The pattern plane laid horizontal at y = 0, pattern +y towards -z, each piece about its
        // own centre.
        const pattern::Vec2 centre = 0.5 * (p.outline[0].position + p.outline[2].position);
        place(project, p.id, {centre.x, 0.0, -centre.y}, {-90.0, 0.0, 0.0});
    }
    project.scene.frozen.push_back(project.pieces[0].id);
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
    UuidSource ids(11);
    pattern::Project project;
    project.pieces.push_back(rectangle(ids, "Clamp", 0.0, 0.0, width, 2.0 * h_mm));
    project.pieces.push_back(rectangle(ids, "Strip", 0.0, -length, width, 0.0));
    // The strip hangs along -y: the warp for a warp test, the weft for a weft test.
    const pattern::Grainline grain = weft ? pattern::Grainline{{0.0, 0.0}, {1.0, 0.0}}
                                          : pattern::Grainline{{0.0, 0.0}, {0.0, 1.0}};
    project.seams.push_back(edge_seam(ids, project.pieces[0], 0, project.pieces[1], 2));
    project.seams.back().welded = true;
    cut_all_from(ids, project, fabric);
    for (pattern::Piece& p : project.pieces) {
        p.grainline = grain;
        // The pattern plane is the world's x-y plane, each piece where it lies in the pattern.
        const pattern::Vec2 centre = 0.5 * (p.outline[0].position + p.outline[2].position);
        place(project, p.id, {centre.x, centre.y, 0.0});
    }
    project.scene.frozen.push_back(project.pieces[0].id);
    hang.scene = make_scene(std::move(project), h_mm);
    hang.bottom =
        hang.scene.vertices(1, [&](pattern::Vec2 q) { return std::abs(q.y + length) < 1e-6; });
    std::sort(hang.bottom.begin(), hang.bottom.end(), [&](std::uint32_t a, std::uint32_t b) {
        return hang.scene.sim.mesh.pattern_mm[a].x < hang.scene.sim.mesh.pattern_mm[b].x;
    });

    const double k = weft ? fabric.stretch_weft_n_m : fabric.stretch_warp_n_m;
    const double w = width * 1e-3;
    hang.length_m = length * 1e-3;
    hang.load_n = strain * k * w;
    const double rho = fabric.density_g_m2 * 1e-3;
    hang.extension_m =
        (hang.load_n * hang.length_m + 0.5 * rho * gravity * w * hang.length_m * hang.length_m) /
        (k * w);
    // The weight, as extra mass on the bottom vertices in proportion to their share of the edge.
    for (std::size_t i = 0; i < hang.bottom.size(); ++i) {
        const auto x = [&](std::size_t j) {
            return hang.scene.sim.mesh.pattern_mm[hang.bottom[j]].x;
        };
        const double lo = i == 0 ? x(0) : 0.5 * (x(i - 1) + x(i));
        const double hi = i + 1 == hang.bottom.size() ? x(i) : 0.5 * (x(i) + x(i + 1));
        sim::VertexParams v = hang.scene.sim.params.vertices[hang.bottom[i]];
        v.mass += static_cast<float>(hang.load_n / gravity * (hi - lo) / width);
        hang.load.emplace_back(sim::VertexPatch{hang.bottom[i], v});
    }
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
