// Spike A: checks of the energy derivatives, the bending calibration and the elastica.
#include "scenes.hpp"
#include "xpbd.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>

using spike::Vec3;

TEST_CASE("Spike A: hinge angle gradient matches finite differences") {
    const std::array<Vec3, 4> base = {Vec3{0.3F, -0.9F, 0.2F}, Vec3{0.6F, 1.1F, -0.15F},
                                      Vec3{0, 0, 0}, Vec3{1.0F, 0.1F, 0.05F}};
    std::array<Vec3, 4> gradient;
    spike::hinge_angle(base, &gradient);
    const float eps = 1e-3F;
    for (int v = 0; v < 4; ++v) {
        for (int axis = 0; axis < 3; ++axis) {
            auto plus = base;
            auto minus = base;
            float* p = &plus[v].x + axis;
            float* m = &minus[v].x + axis;
            *p += eps;
            *m -= eps;
            const float fd = (spike::hinge_angle<float>(plus, nullptr) - spike::hinge_angle<float>(minus, nullptr)) /
                             (2 * eps);
            const float analytic = (&gradient[v].x)[axis];
            CHECK(analytic == doctest::Approx(fd).epsilon(2e-3).scale(1.0));
        }
    }
}

TEST_CASE("Spike A: vertex gradient matches finite differences of the elastic energy") {
    spike::Fabric fabric;
    fabric.stretch_warp = 50;
    fabric.stretch_weft = 30;
    fabric.shear = 20;
    fabric.compression = 0.3F;
    spike::Grid grid = spike::make_grid(4, 4, 0.01F);
    for (std::size_t i = 0; i < grid.positions.size(); ++i) {
        const auto k = static_cast<float>(i);
        grid.positions[i] = grid.positions[i] + Vec3{0.0012F * std::sin(k * 1.7F),
                                                     0.0009F * std::cos(k * 2.3F),
                                                     0.0020F * std::sin(k * 0.9F + 0.4F)};
    }
    const spike::Model model =
        spike::build_model(grid, fabric, std::vector<bool>(grid.positions.size()));
    std::vector<Vec3> x = grid.positions;
    const float eps = 2e-5F;
    for (std::uint32_t i = 0; i < x.size(); ++i) {
        Vec3 gradient;
        spike::Sym3 hessian;
        spike::accumulate_vertex(model, x, i, gradient, hessian);
        for (int axis = 0; axis < 3; ++axis) {
            float& c = (&x[i].x)[axis];
            const float saved = c;
            c = saved + eps;
            const double plus = spike::elastic_energy(model, x);
            c = saved - eps;
            const double minus = spike::elastic_energy(model, x);
            c = saved;
            const double fd = (plus - minus) / (2.0 * eps);
            CHECK((&gradient.x)[axis] == doctest::Approx(fd).epsilon(0.02).scale(1e-4));
        }
    }
}

TEST_CASE("Spike A: grid hinges reproduce plate bending energy along warp and weft") {
    spike::Fabric fabric;
    fabric.stretch_warp = fabric.stretch_weft = fabric.shear = 0;
    const int n = 41;
    const float cell = 0.005F;
    const float kappa = 2.0F; // 1/m
    for (const bool along_warp : {true, false}) {
        spike::Grid grid = spike::make_grid(n, n, cell);
        for (std::size_t i = 0; i < grid.positions.size(); ++i) {
            const float s = along_warp ? grid.uv[i][0] : grid.uv[i][1];
            const float t = along_warp ? grid.uv[i][1] : grid.uv[i][0];
            const float r = 1.0F / kappa;
            const Vec3 bent{r * std::sin(s / r), t, r * (1.0F - std::cos(s / r))};
            grid.positions[i] = along_warp ? bent : Vec3{bent.y, bent.x, bent.z};
        }
        const spike::Model model =
            spike::build_model(grid, fabric, std::vector<bool>(grid.positions.size()));
        const double rigidity = along_warp ? fabric.bending_warp : fabric.bending_weft;
        const double side = (n - 1) * static_cast<double>(cell);
        const double expected = 0.5 * rigidity * kappa * kappa * side * side;
        const double ratio = spike::elastic_energy(model, grid.positions) / expected;
        // Hinges exist on interior edges only, so one row of n - 1 is missing.
        CHECK(ratio == doctest::Approx((n - 2.0) / (n - 1.0)).epsilon(0.01));
    }
}

// Spike A2: with every diagonal one way, a grain hinge's angle is a * (kappa - twist), so a
// cantilever lowers its energy by twisting and comes out about 10% too floppy.
TEST_CASE("Spike A2: grid hinges do not couple bending to twist") {
    spike::Fabric fabric;
    fabric.stretch_warp = fabric.stretch_weft = fabric.shear = 0;
    const int n = 21;
    const float cell = 0.005F;
    auto energy = [&](float kappa_u, float kappa_v, float twist) {
        spike::Grid grid = spike::make_grid(n, n, cell);
        for (std::size_t i = 0; i < grid.positions.size(); ++i) {
            const float u = grid.uv[i][0];
            const float v = grid.uv[i][1];
            grid.positions[i].z =
                0.5F * kappa_u * u * u + 0.5F * kappa_v * v * v + twist * u * v;
        }
        const spike::Model model =
            spike::build_model(grid, fabric, std::vector<bool>(grid.positions.size()));
        return spike::elastic_energy(model, grid.positions);
    };
    // Small, so the hinge angle's nonlinear terms (relative size slope², about 1e-4 here) stay
    // under the tolerance. The one-way mesh fails this by a factor of about 500.
    const float kappa = 0.1F; // 1/m
    for (const bool along_warp : {true, false}) {
        const float ku = along_warp ? kappa : 0.0F;
        const float kv = along_warp ? 0.0F : kappa;
        const double cross = 0.25 * (energy(ku, kv, kappa) - energy(ku, kv, -kappa));
        const double scale = std::sqrt(energy(ku, kv, 0) * energy(0, 0, kappa));
        CHECK(std::abs(cross) < 1e-3 * scale);
    }
}

TEST_CASE("Spike A: no element has two vertices of one colour (VBD and XPBD)") {
    const spike::Scene scene = spike::drape(40);
    const spike::Model& model = scene.model;
    std::vector<int> color(model.vertex_count(), -1);
    for (std::size_t c = 0; c + 1 < model.color_offset.size(); ++c) {
        for (std::uint32_t k = model.color_offset[c]; k < model.color_offset[c + 1]; ++k) {
            CHECK(color[model.color_vertices[k]] == -1);
            color[model.color_vertices[k]] = static_cast<int>(c);
        }
    }
    auto distinct = [&](const std::uint32_t* v, int count) {
        for (int a = 0; a < count; ++a) {
            for (int b = a + 1; b < count; ++b) {
                if (color[v[a]] == color[v[b]]) {
                    return false;
                }
            }
        }
        return true;
    };
    for (const spike::Triangle& t : model.triangles) {
        CHECK(distinct(t.v.data(), 3));
    }
    for (const spike::Hinge& h : model.hinges) {
        CHECK(distinct(h.v.data(), 4));
    }
    // XPBD: constraints of one colour share no vertex.
    const spike::XpbdModel xpbd = spike::build_xpbd(model, spike::Fabric{});
    for (std::size_t c = 0; c + 1 < xpbd.color_offset.size(); ++c) {
        std::vector<bool> used(model.vertex_count());
        for (std::uint32_t k = xpbd.color_offset[c]; k < xpbd.color_offset[c + 1]; ++k) {
            const spike::XpbdConstraint& con = xpbd.constraints[k];
            for (int j = 0; j < (con.hinge ? 4 : 2); ++j) {
                CHECK_FALSE(used[con.v[j]]);
                used[con.v[j]] = true;
            }
        }
    }
}

TEST_CASE("Spike A4: patches list every vertex once, by patch and colour") {
    const spike::Scene scene = spike::drape(40);
    const spike::Model& model = scene.model;
    std::vector<std::uint32_t> color(model.vertex_count());
    for (std::uint32_t c = 0; c + 1 < model.color_offset.size(); ++c) {
        for (std::uint32_t k = model.color_offset[c]; k < model.color_offset[c + 1]; ++k) {
            color[model.color_vertices[k]] = c;
        }
    }
    const spike::Patches p = spike::make_patches(model, 64);
    REQUIRE(p.offset.size() == std::size_t{p.count} * p.colors + 1);
    REQUIRE(p.offset.back() == model.vertex_count());
    std::vector<int> seen(model.vertex_count());
    for (std::uint32_t s = 0; s + 1 < p.offset.size(); ++s) {
        for (std::uint32_t k = p.offset[s]; k < p.offset[s + 1]; ++k) {
            const std::uint32_t i = p.vertices[k];
            ++seen[i];
            CHECK(p.patch_of[i] == s / p.colors);
            CHECK(color[i] == s % p.colors);
        }
    }
    CHECK(std::all_of(seen.begin(), seen.end(), [](int n) { return n == 1; }));
}

TEST_CASE("Spike A4: tiles cut the cantilever's free part as pre-registered") {
    // docs/spikes/spike-a4-patch.md: patches over the free part for P = 16, 64, 256 (tile
    // columns times rows; the strip is centred on y = 0, a tile edge).
    const std::array<std::array<std::size_t, 3>, 2> expected{{{6, 4, 2}, {20, 6, 4}}};
    const std::array<float, 2> cells{0.005F, 0.0025F};
    const std::array<int, 3> targets{16, 64, 256};
    for (std::size_t g = 0; g < cells.size(); ++g) {
        const spike::Scene scene = spike::cantilever(cells[g]);
        for (std::size_t t = 0; t < targets.size(); ++t) {
            const spike::Patches p = spike::make_patches(scene.model, targets[t]);
            std::set<std::uint32_t> free;
            for (std::size_t i = 0; i < scene.model.vertex_count(); ++i) {
                if (scene.model.mass[i] > 0) {
                    free.insert(p.patch_of[i]);
                }
            }
            CHECK(free.size() == expected[g][t]);
        }
    }
    CHECK(spike::make_patches(spike::drape(173).model, 1024).count == 36);
}

TEST_CASE("Spike A: elastica reproduces Spike B's cantilever reference") {
    const double c = spike::bending_length(15e-6, 0.150);
    CHECK(c * 1e3 == doctest::Approx(21.68).epsilon(1e-3));
    const double overhang = 0.0425;
    const double drop = spike::elastica_drop(overhang / c) * overhang;
    CHECK(drop * 1e3 == doctest::Approx(26.5).epsilon(0.01));
    CHECK(spike::elastica_bending_length(overhang, drop) == doctest::Approx(c).epsilon(1e-3));
}

TEST_CASE("Spike A2: Chebyshev weights start at 1 and tend to the optimal over-relaxation") {
    for (const float rho : {0.9F, 0.99F}) {
        float omega = 1;
        for (int k = 1; k <= 200; ++k) {
            omega = spike::chebyshev_omega(k, rho, omega);
            if (k == 1) {
                CHECK(omega == 1.0F);
            }
            CHECK(omega >= 1.0F);
            CHECK(omega < 2.0F);
        }
        const float optimal = 2.0F / (1.0F + std::sqrt(1.0F - rho * rho));
        CHECK(omega == doctest::Approx(optimal).epsilon(1e-3));
    }
}
