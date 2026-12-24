// The cloth model and the simulation build step (D6, D8, D10, ADR 0004): finite-difference checks
// of every energy's gradient, convergence of the bending energy to the plate energy under mesh
// refinement, SI conversion, placement, and barycentric binding of pins and tacks.
#include "collision.hpp"
#include "elements.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <numbers>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <vector>

using fuail::Message;
using fuail::Uuid;
using fuail::UuidSource;
using namespace fuail::pattern;
using namespace fuail::sim;
using D = detail::V3<double>;

namespace {

// ---- Finite differences ----------------------------------------------------------------------

// Checks the gradient of vertex `local` against central differences of `energy`.
template <std::size_t N>
void check_gradient(std::array<D, N> x, std::size_t local,
                    const std::function<double(const std::array<D, N>&)>& energy,
                    const std::function<detail::Block<double>(const std::array<D, N>&)>& block) {
    const detail::Block<double> b = block(x);
    const double step = 1e-7;
    for (int axis = 0; axis < 3; ++axis) {
        std::array<D, N> plus = x;
        std::array<D, N> minus = x;
        double* p = axis == 0 ? &plus[local].x : (axis == 1 ? &plus[local].y : &plus[local].z);
        double* m = axis == 0 ? &minus[local].x : (axis == 1 ? &minus[local].y : &minus[local].z);
        *p += step;
        *m -= step;
        const double fd = (energy(plus) - energy(minus)) / (2.0 * step);
        const double analytic =
            axis == 0 ? b.gradient.x : (axis == 1 ? b.gradient.y : b.gradient.z);
        const double scale = std::max({1e-9, std::abs(fd), std::abs(analytic)});
        CHECK_MESSAGE(std::abs(fd - analytic) <= 1e-5 * scale + 1e-12,
                      "vertex " << local << " axis " << axis << ": fd " << fd << " analytic "
                                << analytic);
    }
}

TriangleParams test_triangle() {
    TriangleParams t;
    // Rest triangle (0, 0), (0.01, 0), (0.004, 0.008) m in the grain frame.
    const double d00 = 0.01;
    const double d10 = 0.0;
    const double d01 = 0.004;
    const double d11 = 0.008;
    const double det = d00 * d11 - d01 * d10;
    t.rest = {static_cast<float>(d11 / det), static_cast<float>(-d01 / det),
              static_cast<float>(-d10 / det), static_cast<float>(d00 / det)};
    t.area = static_cast<float>(0.5 * det);
    t.stretch_warp = 5000.0F;
    t.stretch_weft = 4000.0F;
    t.shear = 60.0F;
    t.compression = 0.1F;
    t.strain_limit = 1.05F;
    t.limit_stiffness = 5e5F;
    return t;
}

} // namespace

TEST_CASE("D6: membrane gradient matches finite differences, in tension, compression and shear") {
    const TriangleParams t = test_triangle();
    // One yarn stretched, one compressed, and sheared, out of plane.
    const std::array<D, 3> x{D{0.001, 0.0, 0.0002}, D{0.0115, 0.0012, -0.0004},
                             D{0.0046, 0.0071, 0.0009}};
    for (std::size_t l = 0; l < 3; ++l) {
        check_gradient<3>(
            x, l, [&](const std::array<D, 3>& p) { return detail::membrane_energy(t, p); },
            [&](const std::array<D, 3>& p) {
                detail::Block<double> b;
                detail::membrane_block(t, p, static_cast<std::uint32_t>(l), b);
                return b;
            });
    }
}

TEST_CASE("FR-SIM-09: strain-limit gradient matches finite differences beyond the limit") {
    const TriangleParams t = test_triangle();
    const std::array<D, 3> x{D{0.0, 0.0, 0.0}, D{0.0112, 0.0003, 0.0002},
                             D{0.0047, 0.0086, -0.0003}};
    CHECK(detail::strain_limit_energy(t, x) > 0.0);
    for (std::size_t l = 0; l < 3; ++l) {
        check_gradient<3>(
            x, l, [&](const std::array<D, 3>& p) { return detail::strain_limit_energy(t, p); },
            [&](const std::array<D, 3>& p) {
                detail::Block<double> b;
                detail::strain_limit_block(t, p, static_cast<std::uint32_t>(l), b);
                return b;
            });
    }
}

TEST_CASE("D6: hinge gradient matches finite differences, with stiffening and a rest angle") {
    HingeParams h;
    h.stiffness = 2e-5F;
    h.stiffening = 0.7F;
    h.rest_angle = 0.2F;
    const std::array<D, 4> x{D{0.004, 0.006, 0.001}, D{0.005, -0.007, 0.003}, D{0.0, 0.0, 0.0},
                             D{0.01, 0.0005, -0.0002}};
    for (std::size_t l = 0; l < 4; ++l) {
        check_gradient<4>(
            x, l, [&](const std::array<D, 4>& p) { return detail::hinge_energy(h, p); },
            [&](const std::array<D, 4>& p) {
                detail::Block<double> b;
                detail::hinge_block(h, p, static_cast<std::uint32_t>(l), 1.0, b);
                return b;
            });
    }
}

TEST_CASE("FR-SEW-07: a fold pressed near 180 degrees that turns past it is a small turn") {
    // Wings 0.1 rad either side of folded flat: the angle is +-(pi - 0.1), past +-pi from the
    // other side of a 170-degree rest. Pick the wing that puts it at -(pi - 0.1).
    std::array<D, 4> x{D{0.005, 0.006, 0.0}, D{}, D{0.0, 0.0, 0.0}, D{0.01, 0.0, 0.0}};
    for (const double beta : {0.1, -0.1}) {
        x[1] = D{0.005, 0.006 * std::cos(beta), 0.006 * std::sin(beta)};
        if (detail::hinge_angle<double>(x, nullptr) < 0.0) {
            break;
        }
    }
    const double theta = detail::hinge_angle<double>(x, nullptr);
    REQUIRE(theta == doctest::Approx(-(std::numbers::pi - 0.1)).epsilon(1e-9));
    HingeParams h;
    h.stiffness = 2e-5F;
    h.stiffening = 0.7F;
    h.rest_angle = static_cast<float>(std::numbers::pi - 0.17);
    const double d = theta - h.rest_angle + 2.0 * std::numbers::pi; // about 0.27 rad
    CHECK(detail::hinge_turn(theta, h.rest_angle) == doctest::Approx(d));
    CHECK(detail::hinge_energy(h, x) ==
          doctest::Approx(0.5 * h.stiffness * (d * d + 0.5 * h.stiffening * d * d * d * d)));
    for (std::size_t l = 0; l < 4; ++l) {
        check_gradient<4>(
            x, l, [&](const std::array<D, 4>& p) { return detail::hinge_energy(h, p); },
            [&](const std::array<D, 4>& p) {
                detail::Block<double> b;
                detail::hinge_block(h, p, static_cast<std::uint32_t>(l), 1.0, b);
                return b;
            });
    }
}

TEST_CASE("FR-SEW-05, FR-SEW-09: spring gradient matches finite differences") {
    // A tack: weights (0.2, 0.5, 0.3) on one triangle minus (0.6, 0.4) on two vertices of another.
    const std::array<double, 5> c{0.2, 0.5, 0.3, -0.6, -0.4};
    const double k = 1e4;
    const D target{0.001, -0.002, 0.0005};
    const std::array<D, 5> x{D{0.0, 0.0, 0.0}, D{0.01, 0.0, 0.001}, D{0.0, 0.01, 0.0},
                             D{0.003, 0.004, 0.002}, D{0.006, 0.001, -0.001}};
    const auto residual = [&](const std::array<D, 5>& p) {
        D r = D{} - target;
        for (std::size_t j = 0; j < 5; ++j) {
            r = r + c[j] * p[j];
        }
        return r;
    };
    for (std::size_t l = 0; l < 5; ++l) {
        check_gradient<5>(
            x, l, [&](const std::array<D, 5>& p) { return detail::spring_energy(k, residual(p)); },
            [&](const std::array<D, 5>& p) {
                detail::Block<double> b;
                detail::spring_block(k, c[l], residual(p), b);
                return b;
            });
    }
}

TEST_CASE("FR-SIM-03: contact gradient matches finite differences inside the thickness") {
    // On a sphere, phi = |x - c| - r and g = (x - c) / |x - c|.
    const D c{0.1, -0.2, 0.05};
    const double r = 0.15;
    const double thickness = 0.0005;
    const double k = 1e4;
    const D dir{0.0, 0.6, 0.8};
    const std::array<D, 1> x{c + (r + 0.0002) * dir}; // 0.3 mm inside the thickness
    const auto phi = [&](const D& p) { return detail::length(p - c) - r; };
    CHECK(detail::contact_energy(phi(x[0]), thickness, k) > 0.0);
    check_gradient<1>(
        x, 0,
        [&](const std::array<D, 1>& p) { return detail::contact_energy(phi(p[0]), thickness, k); },
        [&](const std::array<D, 1>& p) {
            detail::Block<double> b;
            const D g = (1.0 / detail::length(p[0] - c)) * (p[0] - c);
            detail::contact_block(phi(p[0]), g, thickness, k, b);
            return b;
        });
    detail::Block<double> outside;
    detail::contact_block(phi(c + (r + 0.001) * dir), dir, thickness, k, outside);
    CHECK(detail::length(outside.gradient) == 0.0);
}

TEST_CASE("FR-SIM-03: friction gradient matches finite differences, sticking and sliding") {
    const D n{0.0, 0.6, 0.8};
    const double mu_lambda = 2e-4; // N
    const double eps = 1e-4;       // m, large beside the finite-difference step
    const D x_prev{0.01, 0.02, -0.03};
    // Tangential slides of a third of eps (static) and of 5 eps (kinetic), plus a normal part
    // that friction ignores.
    for (const double slide : {eps / 3.0, 5.0 * eps}) {
        const D dx = slide * D{1.0, 0.0, 0.0} + 2e-6 * n;
        const std::array<D, 1> x{x_prev + dx};
        check_gradient<1>(
            x, 0,
            [&](const std::array<D, 1>& p) {
                return detail::friction_energy(mu_lambda, n, p[0] - x_prev, eps);
            },
            [&](const std::array<D, 1>& p) {
                detail::Block<double> b;
                detail::friction_block(mu_lambda, n, p[0] - x_prev, eps, b);
                return b;
            });
        detail::Block<double> b;
        detail::friction_block(mu_lambda, n, dx, eps, b);
        // The force lies in the tangent plane and never exceeds mu lambda.
        CHECK(std::abs(detail::dot(b.gradient, n)) < 1e-12);
        CHECK(detail::length(b.gradient) <= mu_lambda * (1.0 + 1e-12));
    }
    detail::Block<double> sliding;
    detail::friction_block(mu_lambda, n, D{5.0 * eps, 0.0, 0.0}, eps, sliding);
    CHECK(detail::length(sliding.gradient) == doctest::Approx(mu_lambda).epsilon(1e-9));
}

TEST_CASE("D6: Rayleigh damping vanishes at rest and in rigid motion, and opposes straining") {
    const TriangleParams t = test_triangle();
    const std::array<D, 3> x{D{0.0, 0.0, 0.0}, D{0.0105, 0.0, 0.0}, D{0.004, 0.008, 0.0}};
    const auto damping = [&](const std::array<D, 3>& dx, std::uint32_t local) {
        detail::Block<double> b;
        detail::Block<double> elastic;
        detail::membrane_block(t, x, local, b, &dx, 0.5);
        detail::membrane_block(t, x, local, elastic);
        return b.gradient - elastic.gradient;
    };
    CHECK(detail::length(damping({}, 1)) == 0.0);
    // A small rigid rotation about z and a translation: the strains do not change.
    const double a = 1e-6;
    std::array<D, 3> rigid;
    for (std::size_t j = 0; j < 3; ++j) {
        rigid[j] = D{-a * x[j].y + 1e-5, a * x[j].x, 2e-5};
    }
    for (std::uint32_t l = 0; l < 3; ++l) {
        CHECK(detail::length(damping(rigid, l)) <
              1e-9 * detail::length(damping({D{}, D{1e-5, 0, 0}, D{}}, l)) + 1e-12);
    }
    // Stretching the warp yarn: the force on the moving vertex opposes its motion.
    const D dx{1e-5, 0.0, 0.0};
    CHECK(detail::dot(damping({D{}, dx, D{}}, 1), dx) > 0.0);

    HingeParams h;
    h.stiffness = 2e-5F;
    const std::array<D, 4> hx{D{0.004, 0.006, 0.0}, D{0.005, -0.007, 0.0}, D{0.0, 0.0, 0.0},
                              D{0.01, 0.0, 0.0}};
    std::array<D, 4> lift;
    lift.fill(D{0.0, 0.0, 1e-5}); // the whole hinge rises: no change of angle
    detail::Block<double> still;
    detail::hinge_block(h, hx, 0, 1.0, still, &lift, 0.5);
    CHECK(detail::length(still.gradient) < 1e-15);
    detail::Block<double> folding;
    const std::array<D, 4> fold{D{0.0, 0.0, 1e-5}, D{}, D{}, D{}};
    detail::hinge_block(h, hx, 0, 1.0, folding, &fold, 0.5);
    CHECK(detail::dot(folding.gradient, fold[0]) > 0.0);

    TriangleParams with_drag = t;
    with_drag.drag = 1.0F;
    const std::array<D, 3> v{D{0.0, 0.0, -2.0}, D{0.0, 0.0, -2.0}, D{0.0, 0.0, -2.0}};
    D normal;
    const double c = detail::drag_coefficient(with_drag, 1.0, x, v, normal);
    // 0.5 rho C A |v_n| / 3 per vertex.
    CHECK(c == doctest::Approx(0.5 * 1.2 * t.area * 2.0 / 3.0).epsilon(1e-6));
    CHECK(std::abs(normal.z) == doctest::Approx(1.0));
    CHECK(detail::drag_coefficient(with_drag, 1.0, x, std::array<D, 3>{}, normal) == 0.0);
}

// ---- Bending under refinement ------------------------------------------------------------------

namespace {

Piece square(UuidSource& ids, double size) {
    Piece p;
    p.id = ids.next();
    p.name = "Square";
    for (const Vec2 q : {Vec2{0, 0}, Vec2{size, 0}, Vec2{size, size}, Vec2{0, size}}) {
        Node n;
        n.id = ids.next();
        n.position = q;
        p.outline.push_back(n);
    }
    return p;
}

Piece disc(UuidSource& ids, double r) {
    Piece p;
    p.id = ids.next();
    p.name = "Disc";
    const double k = 0.5522847498307936 * r;
    const std::array<Vec2, 4> at{Vec2{r, 0}, Vec2{0, r}, Vec2{-r, 0}, Vec2{0, -r}};
    const std::array<Vec2, 4> tangent{Vec2{0, 1}, Vec2{-1, 0}, Vec2{0, -1}, Vec2{1, 0}};
    for (std::size_t i = 0; i < 4; ++i) {
        Node n;
        n.id = ids.next();
        n.position = at[i];
        n.segment = SegmentKind::cubic;
        n.handle_out = at[i] + k * tangent[i];
        n.handle_in = at[(i + 1) % 4] - k * tangent[(i + 1) % 4];
        p.outline.push_back(n);
    }
    return p;
}

Model build_one(const Piece& piece, const fuail::fabric::Parameters& fabric,
                std::optional<Grainline> grain, double h) {
    Project project;
    project.pieces.push_back(piece);
    project.pieces.back().grainline = grain;
    ProjectFabric cloth;
    cloth.id = UuidSource(42).next();
    cloth.fabric.name = "Test fabric";
    cloth.fabric.parameters = fabric;
    project.fabrics.push_back(cloth);
    project.assignments[piece.id] = cloth.id;
    Message error;
    const auto mesh =
        fuail::mesh::mesh_project(project, {.particle_distance_mm = h, .flatness_mm = 0.05}, error);
    REQUIRE_MESSAGE(mesh.has_value(), error.key);
    auto sim = build_simulation(project, *mesh, error);
    REQUIRE_MESSAGE(sim.has_value(), error.key);
    return std::move(*sim);
}

double bending_energy(const Model& sim, const std::vector<D>& x) {
    double e = 0.0;
    for (std::size_t i = 0; i < sim.mesh.hinges.size(); ++i) {
        const auto& v = sim.mesh.hinges[i].v;
        e += detail::hinge_energy(sim.params.hinges[i],
                                  std::array<D, 4>{x[v[0]], x[v[1]], x[v[2]], x[v[3]]});
    }
    return e;
}

double rest_area(const Model& sim) {
    double a = 0.0;
    for (const TriangleParams& t : sim.params.triangles) {
        a += t.area;
    }
    return a;
}

// Pattern points (mm) wrapped exactly onto a circular cylinder of curvature kappa (1/m) whose
// bending direction is `dir` (a unit pattern vector): an isometry, so only bending energy changes.
std::vector<D> cylinder(const Model& sim, Vec2 dir, double kappa) {
    std::vector<D> x;
    for (const Vec2 p : sim.mesh.pattern_mm) {
        const double s = dot(p, dir) * 1e-3;
        const double t = cross(dir, p) * 1e-3;
        const Vec2 across{-dir.y, dir.x};
        const double along = std::sin(kappa * s) / kappa;
        x.push_back({along * dir.x + t * across.x, along * dir.y + t * across.y,
                     (1.0 - std::cos(kappa * s)) / kappa});
    }
    return x;
}

// Pattern points lifted onto the small quadratic surface z = 0.5 p^T K p (K in 1/m, pattern axes).
std::vector<D> quadratic(const Model& sim, double kxx, double kyy, double kxy) {
    std::vector<D> x;
    for (const Vec2 p : sim.mesh.pattern_mm) {
        const double u = p.x * 1e-3;
        const double v = p.y * 1e-3;
        x.push_back({u, v, 0.5 * (kxx * u * u + kyy * v * v) + kxy * u * v});
    }
    return x;
}

// The discrete bending energy over the plate energy 0.5 B kappa² A of a cylindrical bend along
// `dir`, where `rigidity` is the fabric's stiffness for that direction (N·m).
double bend_ratio(const Model& sim, Vec2 dir, double rigidity) {
    const double kappa = 2.0; // 1/m: a 0.5 m radius
    return bending_energy(sim, cylinder(sim, dir, kappa)) /
           (0.5 * rigidity * kappa * kappa * rest_area(sim));
}

fuail::fabric::Parameters fabric_with(double warp, double weft) {
    fuail::fabric::Parameters f = fuail::fabric::default_fabric().parameters;
    f.bending_warp_un_m = warp;
    f.bending_weft_un_m = weft;
    return f;
}

} // namespace

TEST_CASE("D6: hinge bending converges to the plate energy under refinement, warp and weft") {
    UuidSource ids(3);
    const Piece piece = square(ids, 200.0);
    const Vec2 warp{1, 0};
    const Vec2 weft{0, 1};
    for (const auto& [bw, bf] : {std::pair{15.0, 12.0}, std::pair{120.0, 70.0}, std::pair{2.0, 3.0},
                                 std::pair{10.0, 10.0}}) {
        const auto fabric = fabric_with(bw, bf);
        double previous_warp = 1.0;
        double previous_weft = 1.0;
        for (const double h : {20.0, 10.0, 5.0, 3.0}) {
            const Model sim = build_one(piece, fabric, Grainline{{0, 0}, {1, 0}}, h);
            const double rw = bend_ratio(sim, warp, bw * 1e-6);
            const double rf = bend_ratio(sim, weft, bf * 1e-6);
            MESSAGE("Bw " << bw << " Bf " << bf << " h " << h << ": warp " << rw << " weft " << rf);
            // Only the hinge-free boundary row is missing, and it shrinks with h.
            CHECK(std::abs(rw - 1.0) <= previous_warp + 1e-3);
            CHECK(std::abs(rf - 1.0) <= previous_weft + 1e-3);
            previous_warp = std::abs(rw - 1.0);
            previous_weft = std::abs(rf - 1.0);
        }
        CHECK(previous_warp < 0.02);
        CHECK(previous_weft < 0.02);
    }
}

TEST_CASE("D6: hinge bending converges on irregular meshes: a disc and a bias-cut piece") {
    UuidSource ids(4);
    const auto fabric = fabric_with(15.0, 12.0);
    const double bw = 15e-6;
    const double bf = 12e-6;
    // A disc's outline cuts the lattice everywhere; a bias grainline turns the lattice 45 degrees
    // to the outline. Bending along the grain is checked against Bw and Bf.
    const Piece round = disc(ids, 100.0);
    const Piece bias = square(ids, 200.0);
    const double r = std::numbers::sqrt2 / 2.0;
    for (const auto& [piece, grain] : {std::pair{&round, Grainline{{0, 0}, {1, 0}}},
                                       std::pair{&bias, Grainline{{0, 0}, {1, 1}}}}) {
        const Vec2 w = grain.end.y == 0.0 ? Vec2{1, 0} : Vec2{r, r};
        const Vec2 f{-w.y, w.x};
        double rw = 0.0;
        double rf = 0.0;
        for (const double h : {10.0, 5.0, 3.0}) {
            const Model sim = build_one(*piece, fabric, grain, h);
            rw = bend_ratio(sim, w, bw);
            rf = bend_ratio(sim, f, bf);
            MESSAGE(piece->name << " h " << h << ": warp " << rw << " weft " << rf);
        }
        CHECK(std::abs(rw - 1.0) < 0.03);
        CHECK(std::abs(rf - 1.0) < 0.03);
    }
}

TEST_CASE("D6: hinge bending does not couple to twist") {
    // With bending-twist coupling the cloth can lower its bending energy by twisting (Spike A2).
    // On a bend plus or minus a twist the energies must agree.
    UuidSource ids(5);
    const Piece piece = square(ids, 200.0);
    for (const double h : {10.0, 5.0}) {
        const Model sim = build_one(piece, fabric_with(15.0, 12.0), Grainline{{0, 0}, {1, 0}}, h);
        const double bend = bending_energy(sim, quadratic(sim, 0.2, 0.0, 0.0));
        const double plus = bending_energy(sim, quadratic(sim, 0.2, 0.0, 0.1));
        const double minus = bending_energy(sim, quadratic(sim, 0.2, 0.0, -0.1));
        MESSAGE("h " << h << ": bend " << bend << " +twist " << plus << " -twist " << minus);
        CHECK(std::abs(plus - minus) < 0.01 * bend);
    }
}

// ---- The build step ----------------------------------------------------------------------------

namespace {

struct TwoPieces {
    Project project;
    fuail::mesh::ProjectMesh mesh;
};

// A 100 x 50 mm and an 80 x 50 mm rectangle side by side, sewn along their touching edges.
TwoPieces two_pieces(UuidSource& ids) {
    TwoPieces t;
    Piece a = square(ids, 50.0);
    a.outline[1].position = {100, 0};
    a.outline[2].position = {100, 50};
    Piece b = square(ids, 50.0);
    for (Node& n : b.outline) {
        n.position.x = n.position.x == 0.0 ? 100.0 : 180.0;
    }
    t.project.pieces = {a, b};
    t.project.seams.push_back(
        Seam{ids.next(),
             {SeamRun{a.id, {a.outline[1].id, 0.0}, {a.outline[1].id, 1.0}, false}},
             {SeamRun{b.id, {b.outline[3].id, 0.0}, {b.outline[3].id, 1.0}, true}}});
    Message error;
    auto mesh = fuail::mesh::mesh_project(t.project, {.particle_distance_mm = 10.0}, error);
    REQUIRE_MESSAGE(mesh.has_value(), error.key);
    t.mesh = std::move(*mesh);
    return t;
}

double sim_pair_distance(const Model& s, const SewingPair& p) {
    const Vec3f a = s.mesh.positions[p.a];
    const Vec3f b = s.mesh.positions[p.b];
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}

// Every piece flat, placed back where it lies in the pattern (placement is about its centre).
void place_flat(Project& project) {
    for (const Piece& p : project.pieces) {
        const Vec2 centre = 0.5 * (p.outline[0].position + p.outline[2].position);
        project.scene.placements.push_back({p.id, {centre.x, centre.y, 0.0}, {}, std::nullopt});
    }
}

} // namespace

TEST_CASE("D10: the build converts to SI and simulates in a garment-local frame") {
    UuidSource ids(6);
    TwoPieces t = two_pieces(ids);
    place_flat(t.project);
    auto& placements = t.project.scene.placements;
    placements[0].position_mm = {1000.0, 1500.0, 200.0}; // far from the world origin
    placements[1].position_mm = {1000.0, 1500.0, 200.0};
    Message error;
    const auto sim = build_simulation(t.project, t.mesh, error);
    REQUIRE(sim.has_value());
    const fuail::fabric::Parameters& calico = fuail::fabric::default_fabric().parameters;

    // Each piece is placed about its own centre, so both sit round (1000, 1500, 200) mm, and the
    // local frame's origin is the centre of the start bounding box.
    CHECK(sim->mesh.origin.x == doctest::Approx(1.000));
    CHECK(sim->mesh.origin.y == doctest::Approx(1.500));
    CHECK(sim->mesh.origin.z == doctest::Approx(0.200));
    float largest = 0.0F;
    for (const Vec3f& p : sim->mesh.positions) {
        largest = std::max({largest, std::abs(p.x), std::abs(p.y), std::abs(p.z)});
    }
    CHECK(largest == doctest::Approx(0.050).epsilon(1e-5));

    // Areas sum to the pattern's 0.009 m², masses to density times area.
    double area = 0.0;
    for (const TriangleParams& tp : sim->params.triangles) {
        area += tp.area;
        CHECK(tp.stretch_warp == doctest::Approx(calico.stretch_warp_n_m));
        CHECK(tp.strain_limit == doctest::Approx(1.0 + calico.strain_limit_percent / 100.0));
    }
    CHECK(area == doctest::Approx(0.009).epsilon(1e-6));
    double mass = 0.0;
    for (const VertexParams& v : sim->params.vertices) {
        mass += v.mass;
        CHECK(v.thickness == doctest::Approx(calico.thickness_mm * 1e-3));
    }
    CHECK(mass == doctest::Approx(calico.density_g_m2 * 1e-3 * 0.009).epsilon(1e-5));
}

TEST_CASE("FR-SEW-10, ADR 0008: each piece's layer comes from its placement") {
    UuidSource ids(9);
    TwoPieces t = two_pieces(ids);
    Message error;
    const auto flat = build_simulation(t.project, t.mesh, error);
    REQUIRE(flat.has_value());
    CHECK(flat->mesh.layers == std::vector<std::uint8_t>{0, 0}); // unplaced: layer 0
    Placement over{t.project.pieces[1].id, {}, {}, std::nullopt};
    over.layer = 2;
    t.project.scene.placements.push_back(over);
    const auto layered = build_simulation(t.project, t.mesh, error);
    REQUIRE(layered.has_value());
    CHECK(layered->mesh.layers == std::vector<std::uint8_t>{0, 2});
}

TEST_CASE("ADR 0005: placement rotates, translates and wraps the pattern plane") {
    UuidSource ids(8);
    TwoPieces t = two_pieces(ids);
    // Piece a (centre (50, 25) mm) lies horizontal, pattern +y towards -z, lifted 1 m.
    t.project.scene.placements.push_back(
        {t.project.pieces[0].id, {0.0, 1000.0, 0.0}, {-90.0, 0.0, 0.0}, std::nullopt});
    // Piece b (centre (140, 25) mm) is wrapped round a 100 mm cylinder.
    t.project.scene.placements.push_back({t.project.pieces[1].id, {}, {}, 100.0});
    Message error;
    const auto sim = build_simulation(t.project, t.mesh, error);
    REQUIRE(sim.has_value());
    const auto world = [&](std::uint32_t v) {
        const Vec3f p = sim->mesh.positions[v];
        return Vec3d{sim->mesh.origin.x + p.x, sim->mesh.origin.y + p.y, sim->mesh.origin.z + p.z};
    };
    for (std::uint32_t v = sim->mesh.piece_vertex_offset[0]; v < sim->mesh.piece_vertex_offset[1];
         ++v) {
        const Vec2 q = sim->mesh.pattern_mm[v];
        CHECK(world(v).x == doctest::Approx((q.x - 50.0) * 1e-3).epsilon(1e-5));
        CHECK(world(v).y == doctest::Approx(1.0).epsilon(1e-5));
        CHECK(world(v).z == doctest::Approx(-(q.y - 25.0) * 1e-3).epsilon(1e-5));
    }
    for (std::uint32_t v = sim->mesh.piece_vertex_offset[1]; v < sim->mesh.piece_vertex_offset[2];
         ++v) {
        const Vec2 q = sim->mesh.pattern_mm[v];
        const Vec3d w = world(v);
        // On the cylinder with its axis at z = -0.1 m, at arc length u from the piece's centre.
        CHECK(std::hypot(w.x, w.z + 0.1) == doctest::Approx(0.1).epsilon(1e-5));
        CHECK(std::atan2(w.x, w.z + 0.1) * 0.1 ==
              doctest::Approx((q.x - 140.0) * 1e-3).epsilon(1e-5));
        CHECK(w.y == doctest::Approx((q.y - 25.0) * 1e-3).epsilon(1e-5));
    }
}

TEST_CASE("D8, FR-SEW-09: pins and tacks bind to the triangle holding their pattern point") {
    UuidSource ids(9);
    TwoPieces t = two_pieces(ids);
    place_flat(t.project);
    const Uuid a = t.project.pieces[0].id;
    const Uuid b = t.project.pieces[1].id;
    t.project.pins.push_back({ids.next(), {a, {33.3, 21.7}}, std::nullopt});
    t.project.pins.push_back({ids.next(), {b, {180.0, 50.0}}, Point3{1.0, 2.0, 3.0}}); // a corner
    t.project.tacks.push_back({ids.next(), {a, {90.0, 10.0}}, ClothPoint{b, {120.0, 40.0}}});
    Message error;
    const auto sim = build_simulation(t.project, t.mesh, error);
    REQUIRE(sim.has_value());
    REQUIRE(sim->constraints.pins.size() == 2);
    REQUIRE(sim->constraints.tacks.size() == 1);
    const auto pattern_point = [&](const BaryPoint& p) {
        Vec2 q;
        for (std::size_t i = 0; i < 3; ++i) {
            CHECK(p.weights[i] >= 0.0F);
            q = q + static_cast<double>(p.weights[i]) *
                        sim->mesh.pattern_mm[sim->mesh.triangles[p.triangle][i]];
        }
        return q;
    };
    const Vec2 p0 = pattern_point(sim->constraints.pins[0].at);
    CHECK(p0.x == doctest::Approx(33.3).epsilon(1e-5));
    CHECK(p0.y == doctest::Approx(21.7).epsilon(1e-5));
    // The first pin holds where its point starts; the second at world_mm.
    CHECK(sim->constraints.pins[0].target.x == doctest::Approx(0.0333));
    CHECK(sim->constraints.pins[0].target.y == doctest::Approx(0.0217));
    CHECK(sim->constraints.pins[0].target.z == doctest::Approx(0.0));
    CHECK(sim->constraints.pins[1].target == Vec3d{0.001, 0.002, 0.003});
    CHECK(sim->constraints.pins[1].at.triangle >= sim->mesh.piece_triangle_offset[1]);
    const Vec2 ta = pattern_point(sim->constraints.tacks[0].a);
    const Vec2 tb = pattern_point(sim->constraints.tacks[0].b);
    CHECK(ta.x == doctest::Approx(90.0));
    CHECK(tb.y == doctest::Approx(40.0));

    t.project.pins.push_back({ids.next(), {a, {120.0, 10.0}}, std::nullopt}); // on b, not a
    CHECK_FALSE(build_simulation(t.project, t.mesh, error).has_value());
    CHECK(error.key == "sim.error.point_outside_piece");
    t.project.pins.back().at.piece = UuidSource(99).next();
    CHECK_FALSE(build_simulation(t.project, t.mesh, error).has_value());
    CHECK(error.key == "sim.error.unknown_piece");
    t.project.pins.pop_back();

    // A tack to the body holds its cloth point to the body point, mm in the body's frame, which
    // is the world frame: a pin after the two pins, with nothing added to the cloth tacks.
    t.project.tacks.push_back({ids.next(), {a, {50.0, 25.0}}, BodyPoint{{10.0, 1000.0, 100.0}}});
    const auto body = build_simulation(t.project, t.mesh, error);
    REQUIRE(body.has_value());
    REQUIRE(body->constraints.pins.size() == 3);
    CHECK(body->constraints.tacks == sim->constraints.tacks);
    CHECK(body->constraints.pins[2].target.x == doctest::Approx(0.01));
    CHECK(body->constraints.pins[2].target.y == doctest::Approx(1.0));
    CHECK(body->constraints.pins[2].target.z == doctest::Approx(0.1));
    const Vec2 tp = pattern_point(body->constraints.pins[2].at);
    CHECK(tp.x == doctest::Approx(50.0));
    CHECK(tp.y == doctest::Approx(25.0));
    CHECK(body->constraints.pins[2].at.triangle < body->mesh.piece_triangle_offset[1]);
    // Its cloth point must lie on its piece, as any tack's.
    t.project.tacks.back().a.point_mm = {500.0, 25.0};
    CHECK_FALSE(build_simulation(t.project, t.mesh, error).has_value());
    CHECK(error.key == "sim.error.point_outside_piece");
}

TEST_CASE("ADR 0005, FR-FAB-02, FR-SIM-06: the build reads fabrics, frozen pieces and the mesh") {
    UuidSource ids(12);
    TwoPieces t = two_pieces(ids);
    const Uuid a = t.project.pieces[0].id;
    const Uuid b = t.project.pieces[1].id;
    // Piece b is cut from denim and frozen; piece a has no fabric, so it is cut from calico; no
    // piece has a placement, so each starts flat about the origin.
    ProjectFabric denim;
    denim.id = ids.next();
    denim.fabric = fuail::fabric::find_preset("denim")->fabric;
    t.project.fabrics.push_back(denim);
    t.project.assignments[b] = denim.id;
    t.project.scene.frozen.push_back(b);
    Message error;
    const auto sim = build_simulation(t.project, t.mesh, error);
    REQUIRE_MESSAGE(sim.has_value(), error.key);
    const double calico_mm = fuail::fabric::default_fabric().parameters.thickness_mm;
    const double denim_mm = denim.fabric.parameters.thickness_mm;
    REQUIRE(calico_mm != denim_mm);
    for (std::uint32_t v = 0; v < sim->mesh.positions.size(); ++v) {
        const bool on_b = v >= sim->mesh.piece_vertex_offset[1];
        CHECK(sim->params.vertices[v].thickness ==
              doctest::Approx((on_b ? denim_mm : calico_mm) * 1e-3));
        CHECK(sim->constraints.frozen[v] == (on_b ? 1 : 0));
    }
    // Unplaced: both pieces centred on the world origin, so the start box is centred there too.
    CHECK(std::abs(sim->mesh.origin.x) < 1e-9);
    CHECK(std::abs(sim->mesh.origin.y) < 1e-9);
    CHECK(std::abs(sim->mesh.origin.z) < 1e-9);

    // A fabric assignment that names no fabric of the project, and a mesh of another project.
    t.project.assignments[a] = ids.next();
    CHECK_FALSE(build_simulation(t.project, t.mesh, error).has_value());
    CHECK(error.key == "sim.error.unknown_fabric");
    t.project.assignments.erase(a);
    t.project.pieces.pop_back();
    CHECK_FALSE(build_simulation(t.project, t.mesh, error).has_value());
    CHECK(error.key == "sim.error.unknown_piece");
}

TEST_CASE("FR-SEW-05: sewn vertex pairs become springs, and welded seams get hinges across") {
    UuidSource ids(10);
    TwoPieces t = two_pieces(ids);
    place_flat(t.project);
    Message error;
    const auto loose = build_simulation(t.project, t.mesh, error);
    REQUIRE(loose.has_value());
    const std::size_t pairs = t.mesh.seams.front().pairs.size();
    CHECK(loose->constraints.sewing.size() == pairs);
    for (const SewingPair& p : loose->constraints.sewing) {
        CHECK_FALSE(p.welded);
        CHECK(sim_pair_distance(*loose, p) < 1e-6);
    }
    const std::size_t inside = loose->mesh.hinges.size();

    t.project.seams.front().welded = true;
    const auto welded = build_simulation(t.project, t.mesh, error);
    REQUIRE(welded.has_value());
    CHECK(welded->mesh.hinges.size() == inside + pairs - 1); // one per sewn edge
    for (std::size_t i = inside; i < welded->mesh.hinges.size(); ++i) {
        const Hinge& h = welded->mesh.hinges[i];
        CHECK(h.seam_pairs[0] != no_index);
        CHECK(h.seam_pairs[1] != no_index);
        CHECK(welded->params.hinges[i].stiffness > 0.0F);
    }
    for (const SewingPair& p : welded->constraints.sewing) {
        CHECK(p.welded);
    }

    t.project.scene.placements[0].wrap_radius_mm = 0.0;
    CHECK_FALSE(build_simulation(t.project, t.mesh, error).has_value());
    CHECK(error.key == "sim.error.wrap_radius");
}

TEST_CASE("FR-SEW-06, FR-SEW-07, FR-SEW-08: the build applies seam stiffness, fold angles and "
          "elastic") {
    UuidSource ids(12);
    TwoPieces t = two_pieces(ids);
    place_flat(t.project);
    Message error;
    const auto plain = build_simulation(t.project, t.mesh, error);
    REQUIRE(plain.has_value());

    // Seam stiffness: the triangles and hinges with a vertex on the seam line, and only they.
    Seam& seam = t.project.seams.front();
    seam.welded = true;
    const auto welded = build_simulation(t.project, t.mesh, error);
    REQUIRE(welded.has_value());
    seam.stiffness = 5.0;
    seam.fold_angle_deg = 30.0;
    seam.fold_strength = 2.0;
    const auto stiff = build_simulation(t.project, t.mesh, error);
    REQUIRE(stiff.has_value());
    std::vector<std::uint8_t> on_line(stiff->mesh.positions.size(), 0);
    for (const SewingPair& p : stiff->constraints.sewing) {
        on_line[p.a] = 1;
        on_line[p.b] = 1;
    }
    std::size_t touched = 0;
    for (std::size_t i = 0; i < stiff->mesh.triangles.size(); ++i) {
        const auto& tri = stiff->mesh.triangles[i];
        const bool touches = on_line[tri[0]] + on_line[tri[1]] + on_line[tri[2]] > 0;
        touched += touches ? 1 : 0;
        const float k = touches ? 5.0F : 1.0F;
        CHECK(stiff->params.triangles[i].stretch_warp ==
              doctest::Approx(k * welded->params.triangles[i].stretch_warp));
        CHECK(stiff->params.triangles[i].shear ==
              doctest::Approx(k * welded->params.triangles[i].shear));
    }
    CHECK(touched > 0);
    const std::size_t inside = plain->mesh.hinges.size();
    for (std::size_t i = 0; i < stiff->mesh.hinges.size(); ++i) {
        const auto& v = stiff->mesh.hinges[i].v;
        const bool touches = on_line[v[0]] + on_line[v[1]] + on_line[v[2]] + on_line[v[3]] > 0;
        const bool across = i >= inside;
        const float k = (touches ? 5.0F : 1.0F) * (across ? 2.0F : 1.0F);
        CHECK(stiff->params.hinges[i].stiffness ==
              doctest::Approx(k * welded->params.hinges[i].stiffness));
        CHECK(std::abs(stiff->params.hinges[i].rest_angle) ==
              doctest::Approx(across ? 30.0 * std::numbers::pi / 180.0 : 0.0));
    }

    // Fold lines: along the path only.
    seam = Seam{seam.id, seam.a, seam.b};
    Path fold;
    fold.id = ids.next();
    fold.kind = PathKind::fold;
    for (const Vec2 q : {Vec2{50.0, 0.0}, Vec2{50.0, 50.0}}) {
        Node n;
        n.id = ids.next();
        n.position = q;
        fold.nodes.push_back(n);
    }
    fold.fold_angle_deg = 45.0;
    t.project.pieces[0].internals.push_back(fold);
    auto mesh = fuail::mesh::mesh_project(t.project, {.particle_distance_mm = 10.0}, error);
    REQUIRE_MESSAGE(mesh.has_value(), error.key);
    const auto folded = build_simulation(t.project, *mesh, error);
    REQUIRE(folded.has_value());
    // Piece 0 folded 45 degrees about the line towards its wrong side (-z): there, every hinge
    // along the line is at its rest angle.
    const auto folded_at = [&](std::uint32_t v) {
        const Vec2 q = folded->mesh.pattern_mm[v];
        const double d = std::max(q.x - 50.0, 0.0);
        const double a = std::numbers::pi / 4.0;
        return D{50.0 + d * std::cos(a) + std::min(q.x - 50.0, 0.0), q.y, -d * std::sin(a)};
    };
    std::size_t along = 0;
    for (std::size_t i = 0; i < folded->mesh.hinges.size(); ++i) {
        const auto& v = folded->mesh.hinges[i].v;
        const bool on_fold = folded->mesh.hinges[i].seam_pairs[0] == no_index &&
                             v[2] < folded->mesh.piece_vertex_offset[1] &&
                             std::abs(folded->mesh.pattern_mm[v[2]].x - 50.0) < 1e-6 &&
                             std::abs(folded->mesh.pattern_mm[v[3]].x - 50.0) < 1e-6;
        if (!on_fold) {
            CHECK(folded->params.hinges[i].rest_angle == 0.0F);
            continue;
        }
        ++along;
        const double there = detail::hinge_angle<double>(
            {folded_at(v[0]), folded_at(v[1]), folded_at(v[2]), folded_at(v[3])}, nullptr);
        CHECK(folded->params.hinges[i].rest_angle == doctest::Approx(there).epsilon(1e-5));
    }
    CHECK(along >= 4); // a 50 mm line at 10 mm

    // Elastic: links along the run, their rest lengths ratio times its 50 mm.
    t.project.elastics.push_back({ids.next(),
                                  SeamRun{t.project.pieces[1].id,
                                          {t.project.pieces[1].outline[1].id, 0.0},
                                          {t.project.pieces[1].outline[1].id, 1.0},
                                          false},
                                  0.6, 10.0});
    const auto elastic = build_simulation(t.project, *mesh, error);
    REQUIRE(elastic.has_value());
    const auto& links = elastic->constraints.elastics;
    REQUIRE(links.size() >= 4);
    double rest = 0.0;
    for (const ElasticLink& l : links) {
        rest += l.rest_length;
        CHECK(l.stiffness * l.rest_length == doctest::Approx(10.0)); // 10 N at 100% stretch
        CHECK(std::abs(elastic->mesh.pattern_mm[l.a].x - 180.0) < 1e-6);
        CHECK(std::abs(elastic->mesh.pattern_mm[l.b].x - 180.0) < 1e-6);
    }
    CHECK(rest == doctest::Approx(0.6 * 0.05).epsilon(1e-5));
}

TEST_CASE("FR-SIM-08: quality presets, and Fine is the accurate setting of ADR 0004") {
    const QualityPreset fine = quality_preset(Quality::fine);
    CHECK(fine.step.substeps == 10);
    CHECK(fine.step.iterations == 20);
    CHECK(fine.step.chebyshev_rho == doctest::Approx(0.9F));
    const QualityPreset normal = quality_preset(Quality::normal);
    const QualityPreset draft = quality_preset(Quality::draft);
    CHECK(draft.particle_distance_mm > normal.particle_distance_mm);
    CHECK(normal.particle_distance_mm > fine.particle_distance_mm);
    CHECK(draft.step.substeps * draft.step.iterations <
          normal.step.substeps * normal.step.iterations);
}

TEST_CASE("FR-SIM-02: the project's overrides replace the preset's values") {
    fuail::pattern::Simulation settings;
    settings.quality = Quality::draft;
    const QualityPreset draft = quality_preset(Quality::draft);
    CHECK(simulation_settings(settings).particle_distance_mm == draft.particle_distance_mm);
    CHECK(simulation_settings(settings).step == draft.step);
    settings.overrides.particle_distance_mm = 7.5;
    settings.overrides.substeps = 4;
    settings.overrides.iterations = 30;
    settings.overrides.gravity_m_s2 = 1.62;
    settings.overrides.air_damping = 0.0;
    settings.overrides.global_damping = 5.0;
    const QualityPreset set = simulation_settings(settings);
    CHECK(set.particle_distance_mm == 7.5);
    CHECK(set.step.substeps == 4);
    CHECK(set.step.iterations == 30);
    CHECK(set.step.gravity == Vec3f{0.0F, -1.62F, 0.0F});
    CHECK(set.step.air_damping == 0.0F);
    CHECK(set.step.global_damping == 5.0F);
    CHECK(set.step.chebyshev_rho == draft.step.chebyshev_rho);
}

namespace {

// Two strips of cloth, a and b, each a seam edge of three vertices 10 mm apart along X and two
// vertices 9 mm in from it: a in the plane z = 0, b `apart` mm above it, layer 1 over layer 0. The
// seam edges are sewn together vertex by vertex: a's vertices are 0 to 4, b's 5 to 9.
struct Strips {
    SimMesh mesh{};
    std::vector<SewingPair> sewing{};
    std::vector<std::uint8_t> latched{0, 0, 0}; // per sewing pair
    std::vector<D> x{};

    explicit Strips(double apart) {
        for (std::uint32_t k = 0; k < 2; ++k) {
            const double z = 1e-3 * apart * k;
            for (const D& p : {D{0.0, 0.0, z}, D{0.01, 0.0, z}, D{0.02, 0.0, z},
                               D{0.005, -0.009, z}, D{0.015, -0.009, z}}) {
                x.push_back(p);
                mesh.positions.push_back(
                    {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)});
            }
            const std::uint32_t v = 5 * k;
            // Anticlockwise from +Z.
            mesh.triangles.push_back({v, v + 3, v + 1});
            mesh.triangles.push_back({v + 1, v + 3, v + 4});
            mesh.triangles.push_back({v + 1, v + 4, v + 2});
        }
        mesh.piece_vertex_offset = {0, 5, 10};
        mesh.piece_triangle_offset = {0, 3, 6};
        mesh.layers = {0, 1};
        for (std::uint32_t i = 0; i < 3; ++i) {
            sewing.push_back({i, i + 5, false, 0});
        }
    }

    [[nodiscard]] bool joined(std::uint32_t v, std::uint32_t w) const {
        const detail::SeamLines seam = detail::seam_lines(x.size(), mesh, sewing);
        const std::vector<std::uint32_t> node{0, 1, 2, 3, 4, 0, 1, 2, 8, 9};
        return detail::joined(node, seam.offset, seam.seams, latched, x, 5e-4, v, w);
    }

    [[nodiscard]] std::vector<std::uint8_t> wrong() const {
        return detail::started_wrong(detail::build_cloth_topology(mesh), mesh, x);
    }
};

} // namespace

TEST_CASE(
    "FR-SIM-04, ADR 0008: the contact force between cloth is linear down to half the contact "
    "distance, then grows as 1/d; its energy's slope is the force, its force's the stiffness") {
    constexpr double k = 1e4;
    constexpr double r = 5e-4;
    detail::ContactPair pair;
    pair.radius = r;
    detail::PairGeometry g;
    g.active = true;
    const auto law = [&](detail::PairKind kind, double d) {
        pair.kind = kind;
        g.distance = d;
        return detail::pair_law(pair, g, k);
    };
    using detail::PairKind;
    CHECK(law(PairKind::vf, 0.7 * r).force == doctest::Approx(0.3 * k * r));
    CHECK(law(PairKind::vf, 0.1 * r).force == doctest::Approx(2.5 * k * r));
    CHECK(law(PairKind::vf, 0.0).force > 20.0 * k * r);
    // The body, and the wrong side of another layer: linear, however deep.
    CHECK(law(PairKind::vb, 0.1 * r).force == doctest::Approx(0.9 * k * r));
    CHECK(law(PairKind::vf, -2.0 * r).force == doctest::Approx(3.0 * k * r));
    for (const double d : {0.9, 0.5, 0.3, 0.05, 0.01, 0.004}) {
        CAPTURE(d);
        constexpr double h = 1e-6 * r;
        const detail::PairLaw a = law(PairKind::ee, d * r - h);
        const detail::PairLaw b = law(PairKind::ee, d * r + h);
        CHECK((a.energy - b.energy) / (2.0 * h) ==
              doctest::Approx(law(PairKind::ee, d * r).force).epsilon(1e-4));
    }
}

TEST_CASE("FR-SIM-04, ADR 0008: opposite sides of a seam collide once it has closed, and one side "
          "always collides with itself") {
    Strips open(5.0);
    CHECK(open.joined(0, 5));
    CHECK_FALSE(open.joined(0, 6)); // between layers, as a lining on its shell
    open.mesh.layers = {0, 0};
    CHECK(open.joined(0, 5));       // sewn together
    CHECK(open.joined(0, 6));       // along the seam's other side
    CHECK_FALSE(open.joined(0, 2)); // along its own side
    CHECK_FALSE(open.joined(0, 8)); // cloth off the seam
    open.latched = {1, 1, 0};       // sewn shut and jolted apart again
    CHECK(open.joined(0, 5));
    CHECK_FALSE(open.joined(0, 6));
    CHECK(open.joined(0, 7));
    Strips closed(0.0);
    closed.mesh.layers = {0, 0};
    CHECK(closed.joined(0, 5));
    CHECK_FALSE(closed.joined(0, 6));
    CHECK_FALSE(closed.joined(0, 2));
}

TEST_CASE("FR-SIM-05, ADR 0008: a piece that passes through no other layer starts on one side of "
          "it, whatever a few of its vertices are nearest to") {
    // A sheet, one of the layer above over it, and a smaller one of that layer under its end: the
    // small one starts on the wrong side, and the sheet's vertices nearest to it do not.
    SimMesh mesh;
    std::vector<D> x;
    mesh.piece_vertex_offset = {0};
    mesh.piece_triangle_offset = {0};
    mesh.layers = {0, 1, 1};
    const auto sheet = [&](std::uint32_t columns, double from, double z) {
        const auto first = static_cast<std::uint32_t>(x.size());
        for (std::uint32_t row = 0; row < 3; ++row) {
            for (std::uint32_t c = 0; c < columns; ++c) {
                x.push_back({from + 0.01 * c, 0.01 * row, z});
                mesh.positions.push_back({static_cast<float>(x.back().x),
                                          static_cast<float>(x.back().y), static_cast<float>(z)});
                if (row < 2 && c + 1 < columns) {
                    const std::uint32_t v = first + row * columns + c;
                    mesh.triangles.push_back({v, v + 1, v + columns});
                    mesh.triangles.push_back({v + 1, v + columns + 1, v + columns});
                }
            }
        }
        mesh.piece_vertex_offset.push_back(static_cast<std::uint32_t>(x.size()));
        mesh.piece_triangle_offset.push_back(static_cast<std::uint32_t>(mesh.triangles.size()));
    };
    sheet(5, 0.0, 0.0);
    sheet(5, 0.0, 0.002);
    sheet(3, 0.03, -0.0005);
    const std::vector<std::uint8_t> wrong =
        detail::started_wrong(detail::build_cloth_topology(mesh), mesh, x);
    for (std::size_t i = 0; i < x.size(); ++i) {
        CAPTURE(i);
        CHECK(wrong[i] == (i < 30 ? 0 : 1));
    }
}

TEST_CASE("FR-SIM-04, ADR 0008: a vertex pressed flat into its own triangle meets the triangle "
          "across the far edge, once, whichever comes first") {
    // Vertex 0 lies 0.1 mm from the edge from 1 to 2, which triangle {2, 1, 3} shares.
    const std::vector<D> x{
        {0.0, 1e-4, 0.0}, {-0.005, 0.0, 0.0}, {0.005, 0.0, 0.0}, {0.0, -0.009, 0.0}};
    const std::vector<double> thickness(4, 5e-4);
    const std::vector<double> friction(4, 0.3);
    const std::vector<double> query(4, 1e-3);
    const std::vector<std::uint8_t> layer(4, 0);
    const std::vector<std::uint32_t> node{0, 1, 2, 3};
    const std::vector<std::uint32_t> seam_offset(5, 0);
    for (const std::uint32_t own : {0U, 1U}) { // the number of vertex 0's own triangle
        CAPTURE(own);
        SimMesh mesh;
        mesh.positions.resize(4);
        mesh.triangles.assign(2, {2, 1, 3});
        mesh.triangles[own] = {0, 1, 2};
        const detail::ClothTopology topo = detail::build_cloth_topology(mesh);
        const detail::ClothVertexData data{node,     seam_offset, {},    {}, layer, thickness,
                                           friction, friction,    query, {}, D{}};
        detail::Detector detector;
        detector.start_sides(std::vector<std::uint8_t>(4, 0));
        detail::Proximity found;
        detector.detect(x, mesh.triangles, topo, data, {}, false, {}, 0, 1, [] {}, found);
        std::uint32_t pairs = 0;
        for (const detail::ContactPair& pair : found.pairs) {
            pairs += pair.kind == detail::PairKind::vf && pair.v[0] == 0 ? 1U : 0U;
        }
        CHECK(pairs == 1);
    }
}

TEST_CASE("FR-SEW-10, FR-SIM-05: only cloth that starts over or under the wrong side of another "
          "layer starts astray, however far off") {
    const std::vector<std::uint8_t> none(10, 0);
    CHECK(Strips(5.0).wrong() == none); // layer 1 above layer 0
    // Layer 1 under layer 0, and shifted so that some vertices lie over the other strip's inside
    // and the rest beside it, nearest to its border.
    Strips under(-300.0);
    for (std::uint32_t i = 5; i < 10; ++i) {
        under.x[i].x += 0.004;
        under.x[i].y -= 0.003;
    }
    const std::vector<std::uint8_t> wrong = under.wrong();
    CHECK(wrong[5] == 1); // (4, -3) mm: inside strip a
    CHECK(wrong[6] == 1); // (14, -3) mm
    CHECK(wrong[7] == 1); // (24, -3) mm: beside it, and goes with its piece
    // Laid off to one side, every vertex of both is beside the other.
    Strips beside(-5.0);
    for (std::uint32_t i = 5; i < 10; ++i) {
        beside.x[i].x += 0.05;
    }
    CHECK(beside.wrong() == none);
    // One layer: nothing to be on the wrong side of.
    Strips same(-5.0);
    same.mesh.layers = {0, 0};
    CHECK(same.wrong() == none);
}
