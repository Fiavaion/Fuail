#include "scenes.hpp"

#include <cmath>

namespace spike {

Scene cantilever(float cell, float stretch_scale) {
    Fabric fabric;
    fabric.stretch_warp *= stretch_scale;
    fabric.stretch_weft *= stretch_scale;
    fabric.shear *= stretch_scale;
    const double c = bending_length(fabric.bending_warp, fabric.density);
    const float length = 0.2F;
    const float width = 0.025F;
    const float overhang = std::round(static_cast<float>(2.0 * c) / cell) * cell;
    const int nu = static_cast<int>(std::lround(length / cell)) + 1;
    const int nv = static_cast<int>(std::lround(width / cell)) + 1;
    Grid grid = make_grid(nu, nv, cell);
    std::vector<bool> pinned(grid.positions.size());
    Scene scene;
    for (std::size_t i = 0; i < grid.positions.size(); ++i) {
        Vec3& p = grid.positions[i];
        p.x -= length - overhang;
        p.y -= 0.5F * width;
        pinned[i] = p.x <= 1e-3F * cell;
        if (i % static_cast<std::size_t>(nu) == static_cast<std::size_t>(nu - 1)) {
            scene.tip.push_back(static_cast<std::uint32_t>(i));
        }
    }
    scene.model = build_model(grid, fabric, pinned);
    // A hinge on the clamp line (both edge vertices pinned, one wing free) stands for only half
    // a cell of free cloth, so it carries twice the stiffness. Without this the root rotates
    // twice too far and the strip is too floppy by a first-order error of about 2 * cell /
    // overhang in deflection (Spike A2).
    for (Hinge& h : scene.model.hinges) {
        const auto fixed = [&](std::uint32_t v) { return scene.model.mass[v] == 0; };
        if (fixed(h.v[2]) && fixed(h.v[3]) && fixed(h.v[0]) != fixed(h.v[1])) {
            h.k *= 2;
        }
    }
    scene.overhang = overhang;
    return scene;
}

Scene drape(int n) {
    const Fabric fabric;
    const float size = 1.0F;
    const float radius = 0.25F;
    const float cell = size / static_cast<float>(n - 1);
    Grid grid = make_grid(n, n, cell);
    for (Vec3& p : grid.positions) {
        p.x -= 0.5F * size;
        p.y -= 0.5F * size;
        p.z = radius + 0.05F;
    }
    Scene scene;
    scene.model = build_model(grid, fabric, std::vector<bool>(grid.positions.size()));
    scene.model.spheres.push_back({{0, 0, 0}, radius});
    scene.model.capsules.push_back({{-0.45F, 0, -0.3F}, {0.45F, 0, -0.3F}, 0.1F});
    return scene;
}

double bending_length(double rigidity, double density) {
    return std::cbrt(rigidity / (density * 9.81));
}

namespace {

struct ElasticaEnd {
    double slope_rate, x, z;
};

// theta'' = -(ratio - s) cos(theta), theta(0) = 0, theta'(0) = p; lengths in units of c.
ElasticaEnd integrate(double ratio, double p, int steps) {
    const double h = ratio / steps;
    double th = 0;
    double om = p;
    double x = 0;
    double z = 0;
    double s = 0;
    auto f = [ratio](double s_, double th_, double om_, double out[4]) {
        out[0] = om_;
        out[1] = -(ratio - s_) * std::cos(th_);
        out[2] = std::cos(th_);
        out[3] = std::sin(th_);
    };
    double k1[4];
    double k2[4];
    double k3[4];
    double k4[4];
    for (int i = 0; i < steps; ++i) {
        f(s, th, om, k1);
        f(s + h / 2, th + h / 2 * k1[0], om + h / 2 * k1[1], k2);
        f(s + h / 2, th + h / 2 * k2[0], om + h / 2 * k2[1], k3);
        f(s + h, th + h * k3[0], om + h * k3[1], k4);
        th += h / 6 * (k1[0] + 2 * k2[0] + 2 * k3[0] + k4[0]);
        om += h / 6 * (k1[1] + 2 * k2[1] + 2 * k3[1] + k4[1]);
        x += h / 6 * (k1[2] + 2 * k2[2] + 2 * k3[2] + k4[2]);
        z += h / 6 * (k1[3] + 2 * k2[3] + 2 * k3[3] + k4[3]);
        s += h;
    }
    return {om, x, z};
}

} // namespace

double elastica_drop(double ratio, int steps) {
    double lo = 0;
    double hi = ratio * ratio;
    for (int i = 0; i < 60; ++i) {
        const double mid = 0.5 * (lo + hi);
        if (integrate(ratio, mid, steps).slope_rate > 0) {
            hi = mid;
        } else {
            lo = mid;
        }
    }
    return integrate(ratio, 0.5 * (lo + hi), steps).z / ratio;
}

double elastica_bending_length(double overhang, double drop) {
    double lo = 0.05;
    double hi = 4.0;
    for (int i = 0; i < 60; ++i) {
        const double mid = std::sqrt(lo * hi);
        if (elastica_drop(mid, 1000) * overhang < drop) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return overhang / std::sqrt(lo * hi);
}

} // namespace spike
