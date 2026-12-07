// Spike A scenes and the cantilever analytics (ported from tools/oracle/scenes.py, Spike B).
#pragma once

#include "cloth.hpp"

namespace spike {

struct Scene {
    Model model;
    std::vector<std::uint32_t> tip; // cantilever free-end vertices (empty for the drape)
    float overhang = 0;             // m
};

// 25 mm x 200 mm calico strip, warp along its length, clamped behind x = 0, overhang nearest 2c.
// `stretch_scale` multiplies the membrane stiffness (stretch and shear), for the stiffness-ratio
// experiment.
Scene cantilever(float cell, float stretch_scale = 1.0F);
// 1 m x 1 m calico sheet, n x n vertices, 50 mm above a sphere (r = 0.25 m) with a capsule below.
Scene drape(int n);

// Peirce bending length c = (B / (rho g))^(1/3), m.
double bending_length(double rigidity, double density);
// Exact elastica of a clamped strip: tip drop as a fraction of the overhang, for overhang / c.
double elastica_drop(double ratio, int steps = 4000);
// Bending length whose elastica gives this drop for this overhang.
double elastica_bending_length(double overhang, double drop);

} // namespace spike
