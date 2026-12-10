// The body as a collider (FR-SIM-03): the distance grid of a mesh against the analytic distance
// of a sphere, closed, open and inside out; the grid's gradient; refused bodies; and the built-in
// body as a mesh.
#include "body.hpp"

#include <fuail/core/avatar.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <utility>
#include <vector>

using fuail::Message;
using namespace fuail::sim;

namespace {

constexpr double radius = 0.1; // m

// An icosphere of `radius` about the origin, wound outward, `levels` times subdivided.
BodyMesh icosphere(int levels) {
    const double t = (1.0 + std::sqrt(5.0)) / 2.0;
    std::vector<std::array<double, 3>> p{{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0},
                                         {0, -1, t}, {0, 1, t}, {0, -1, -t}, {0, 1, -t},
                                         {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    std::vector<std::array<std::uint32_t, 3>> f{
        {0, 11, 5},  {0, 5, 1},  {0, 1, 7},  {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
        {11, 10, 2}, {10, 7, 6}, {7, 1, 8},  {3, 9, 4},  {3, 4, 2},   {3, 2, 6}, {3, 6, 8},
        {3, 8, 9},   {4, 9, 5},  {2, 4, 11}, {6, 2, 10}, {8, 6, 7},   {9, 8, 1}};
    const auto unit = [&](std::array<double, 3> a) {
        const double l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        return std::array<double, 3>{a[0] / l, a[1] / l, a[2] / l};
    };
    for (auto& q : p) {
        q = unit(q);
    }
    for (int level = 0; level < levels; ++level) {
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> mid;
        const auto middle = [&](std::uint32_t a, std::uint32_t b) {
            const auto key = std::minmax(a, b);
            const auto found = mid.find(key);
            if (found != mid.end()) {
                return found->second;
            }
            p.push_back(unit({p[a][0] + p[b][0], p[a][1] + p[b][1], p[a][2] + p[b][2]}));
            const auto index = static_cast<std::uint32_t>(p.size() - 1);
            mid.emplace(key, index);
            return index;
        };
        std::vector<std::array<std::uint32_t, 3>> next;
        for (const auto& tri : f) {
            const std::uint32_t a = middle(tri[0], tri[1]);
            const std::uint32_t b = middle(tri[1], tri[2]);
            const std::uint32_t c = middle(tri[2], tri[0]);
            next.push_back({tri[0], a, c});
            next.push_back({tri[1], b, a});
            next.push_back({tri[2], c, b});
            next.push_back({a, b, c});
        }
        f = std::move(next);
    }
    BodyMesh m;
    for (const auto& q : p) {
        m.positions.push_back({static_cast<float>(radius * q[0]), static_cast<float>(radius * q[1]),
                               static_cast<float>(radius * q[2])});
    }
    m.triangles = f;
    return m;
}

DistanceGrid grid_of(const BodyMesh& m) {
    Message error;
    std::optional<DistanceGrid> g = build_distance_grid(m, error);
    REQUIRE_MESSAGE(g.has_value(), error.key);
    return std::move(*g);
}

// Points on rays through the sphere's centre at distances r from it.
std::vector<Vec3d> points(std::initializer_list<double> distances) {
    std::vector<Vec3d> out;
    for (int i = 0; i < 40; ++i) {
        // A spiral of directions over the sphere.
        const double z = -0.95 + 1.9 * (i + 0.5) / 40.0;
        const double a = 2.39996 * i + 0.1; // off the grid planes
        const double s = std::sqrt(1.0 - z * z);
        for (const double r : distances) {
            out.push_back({r * s * std::cos(a), r * s * std::sin(a), r * z});
        }
    }
    return out;
}

double analytic(Vec3d p) {
    return std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z) - radius;
}

} // namespace

TEST_CASE("FR-SIM-03: the distance grid of a closed mesh matches the sphere's distance") {
    // Level 4: the facets lie within 0.05 mm of the sphere.
    const DistanceGrid g = grid_of(icosphere(4));
    CHECK(g.spacing == default_grid_spacing_m);
    // Within the band (12.5 mm of the surface) the distance is exact but for interpolation.
    double worst = 0.0;
    for (const Vec3d p : points({0.09, 0.098, 0.1, 0.102, 0.11})) {
        worst = std::max(worst, std::abs(signed_distance(g, p) - analytic(p)));
    }
    MESSAGE("largest error near the surface " << worst * 1e3 << " mm");
    CHECK(worst < 5e-4);
    // Deeper inside, the chamfer transform is within 5%.
    for (const Vec3d p : points({0.03, 0.06})) {
        CHECK(signed_distance(g, p) == doctest::Approx(analytic(p)).epsilon(0.05));
    }
}

TEST_CASE("FR-SIM-03: winding either way gives the same grid") {
    BodyMesh m = icosphere(3);
    const DistanceGrid out = grid_of(m);
    for (auto& t : m.triangles) {
        std::swap(t[1], t[2]);
    }
    CHECK(grid_of(m) == out);
}

TEST_CASE("FR-SIM-03: a mesh with holes still tells inside from outside") {
    // Cut away a cap of the sphere 30 mm across and a second one 45 mm across.
    BodyMesh m = icosphere(4);
    std::erase_if(m.triangles, [&](const std::array<std::uint32_t, 3>& t) {
        const Vec3f c{(m.positions[t[0]].x + m.positions[t[1]].x + m.positions[t[2]].x) / 3,
                      (m.positions[t[0]].y + m.positions[t[1]].y + m.positions[t[2]].y) / 3,
                      (m.positions[t[0]].z + m.positions[t[1]].z + m.positions[t[2]].z) / 3};
        return c.z > 0.0985F || c.x > 0.097F;
    });
    const DistanceGrid g = grid_of(m);
    for (const Vec3d p : points({0.0, 0.04, 0.08})) {
        CHECK(signed_distance(g, p) < 0.0);
    }
    for (const Vec3d p : points({0.12, 0.2})) {
        CHECK(signed_distance(g, p) > 0.0);
    }
    // Away from the holes the distance is still right.
    for (const Vec3d p : points({0.09, 0.105})) {
        if (p.z < 0.05 && p.x < 0.05) {
            CHECK(std::abs(signed_distance(g, p) - analytic(p)) < 3e-4);
        }
    }
}

TEST_CASE("FR-SIM-03: the grid's gradient is the gradient of its interpolant") {
    const DistanceGrid g = grid_of(icosphere(3));
    const double h = 1e-6;
    for (const Vec3d p : points({0.095, 0.1, 0.105})) {
        const fuail::sim::detail::V3<double> q{p.x - g.origin.x, p.y - g.origin.y,
                                               p.z - g.origin.z};
        const auto at = [&](double dx, double dy, double dz) {
            return fuail::sim::detail::sample(g, {q.x + dx, q.y + dy, q.z + dz}).phi;
        };
        const auto s = fuail::sim::detail::sample(g, q);
        CHECK(s.gradient.x ==
              doctest::Approx((at(h, 0, 0) - at(-h, 0, 0)) / (2 * h)).epsilon(1e-4));
        CHECK(s.gradient.y ==
              doctest::Approx((at(0, h, 0) - at(0, -h, 0)) / (2 * h)).epsilon(1e-4));
        CHECK(s.gradient.z ==
              doctest::Approx((at(0, 0, h) - at(0, 0, -h)) / (2 * h)).epsilon(1e-4));
        // Near the sphere it points outward and is close to unit length.
        const double len = fuail::sim::detail::length(s.gradient);
        CHECK(len == doctest::Approx(1.0).epsilon(0.05));
    }
    // Beyond the grid the distance keeps growing.
    const Vec3d far{1.0, 0.0, 0.0};
    CHECK(signed_distance(g, far) == doctest::Approx(0.9).epsilon(0.01));
}

TEST_CASE("FR-SIM-03: a body that cannot be gridded is refused with a message") {
    Message error;
    CHECK_FALSE(build_distance_grid(BodyMesh{}, error).has_value());
    CHECK(error.key == "sim.error.body_empty");
    BodyMesh m = icosphere(0);
    m.triangles.push_back({0, 1, 99});
    CHECK_FALSE(build_distance_grid(m, error).has_value());
    CHECK(error.key == "sim.error.body_invalid");
    m = icosphere(0);
    m.positions[3].y = std::nanf("");
    CHECK_FALSE(build_distance_grid(m, error).has_value());
    CHECK(error.key == "sim.error.body_invalid");
    m = icosphere(0);
    m.positions[3].y = 500.0F; // a body in millimetres read as metres
    CHECK_FALSE(build_distance_grid(m, error).has_value());
    CHECK(error.key == "sim.error.body_too_large");
    CHECK_FALSE(build_distance_grid(icosphere(0), error, 0.0).has_value());
    CHECK(error.key == "sim.error.body_too_large");
}

TEST_CASE("FR-SIM-03, D11: the built-in body in its rest pose is a triangle mesh") {
    std::string error;
    const std::optional<fuail::avatar::BodyModel> model =
        fuail::avatar::BodyModel::load(FUAIL_AVATAR_FILE, error);
    REQUIRE_MESSAGE(model.has_value(), error);
    const BodyMesh body = rest_body_mesh(*model);
    CHECK(body.positions.size() == 13380);
    CHECK(body.triangles.size() == 26756);
    float lo = body.positions[0].y;
    float hi = lo;
    for (const Vec3f& p : body.positions) {
        lo = std::min(lo, p.y);
        hi = std::max(hi, p.y);
    }
    CHECK(hi - lo == doctest::Approx(1.838).epsilon(0.01)); // metres, Spike C
    CHECK(std::abs(lo) < 1e-6F);                            // on the floor (ADR 0006)
}

TEST_CASE("FR-SIM-03, NFR-PLAT-05: the built-in body is compiled in, the same as its file") {
    std::string error;
    const auto file = fuail::avatar::BodyModel::load(FUAIL_AVATAR_FILE, error);
    REQUIRE_MESSAGE(file.has_value(), error);
    const auto builtin = fuail::avatar::BodyModel::builtin(error);
    REQUIRE_MESSAGE(builtin.has_value(), error);
    const BodyMesh a = rest_body_mesh(*file);
    const BodyMesh b = rest_body_mesh(*builtin);
    CHECK(a.positions == b.positions);
    CHECK(a.triangles == b.triangles);
}

TEST_CASE("FR-SIM-03, ADR 0005: the scene's body becomes colliders") {
    using fuail::pattern::Body;
    using fuail::pattern::BodySource;
    std::map<std::string, std::vector<std::uint8_t>> files;
    Message error;

    // The default: the built-in body in its rest pose, standing on y = 0 (ADR 0006).
    const auto builtin = scene_colliders(Body{}, files, error);
    REQUIRE_MESSAGE(builtin.has_value(), error.key);
    REQUIRE(builtin->body != nullptr);
    CHECK(builtin->planes.empty());
    CHECK(builtin->spheres.empty());
    CHECK(signed_distance(*builtin->body, {0.0, 1.32, 0.05}) < 0.0); // the chest
    CHECK(signed_distance(*builtin->body, {0.0, 2.02, 0.0}) > 0.15); // above the head
    CHECK(signed_distance(*builtin->body, {0.0, -0.05, 0.0}) > 0.0); // below the floor
    const auto builtin_mesh = scene_body_mesh(Body{}, files, error);
    REQUIRE_MESSAGE(builtin_mesh.has_value(), error.key);
    CHECK_FALSE(builtin_mesh->triangles.empty());

    // A mesh: the container entry, as OBJ, scaled into metres. A sphere written in millimetres.
    const BodyMesh sphere = icosphere(3);
    std::string obj;
    for (const Vec3f& p : sphere.positions) {
        obj += "v " + std::to_string(1e3 * p.x) + ' ' + std::to_string(1e3 * p.y) + ' ' +
               std::to_string(1e3 * p.z) + '\n';
    }
    for (const auto& t : sphere.triangles) {
        obj += "f " + std::to_string(t[0] + 1) + ' ' + std::to_string(t[1] + 1) + ' ' +
               std::to_string(t[2] + 1) + '\n';
    }
    files["bodies/sphere.obj"] = std::vector<std::uint8_t>(obj.begin(), obj.end());
    Body mesh;
    mesh.source = BodySource::mesh;
    mesh.file = "bodies/sphere.obj";
    mesh.scale = 0.001;
    const auto ball = scene_colliders(mesh, files, error);
    REQUIRE_MESSAGE(ball.has_value(), error.key);
    // The same mesh, for drawing (the app's 3D view): the OBJ's triangles, in metres.
    const auto drawn = scene_body_mesh(mesh, files, error);
    REQUIRE_MESSAGE(drawn.has_value(), error.key);
    CHECK(drawn->triangles == sphere.triangles);
    REQUIRE(drawn->positions.size() == sphere.positions.size());
    CHECK(std::abs(drawn->positions[0].y - sphere.positions[0].y) < 1e-5F);
    for (const Vec3d p : points({0.09, 0.1, 0.11})) {
        CHECK(std::abs(signed_distance(*ball->body, p) - analytic(p)) < 1e-3);
    }

    // Refused: an entry that is not there, text that is not OBJ, a scale that makes it too large.
    mesh.file = "bodies/missing.obj";
    CHECK_FALSE(scene_colliders(mesh, files, error).has_value());
    CHECK(error.key == "container.error.missing_file");
    CHECK(error.args.at(0).second == "bodies/missing.obj");
    files["bodies/bad.obj"] = {'v', ' ', 'x', '\n'};
    mesh.file = "bodies/bad.obj";
    CHECK_FALSE(scene_colliders(mesh, files, error).has_value());
    CHECK(error.key.starts_with("obj.error."));
    mesh.file = "bodies/sphere.obj";
    mesh.scale = 1.0; // millimetres read as metres
    CHECK_FALSE(scene_colliders(mesh, files, error).has_value());
    CHECK(error.key == "sim.error.body_too_large");
}
