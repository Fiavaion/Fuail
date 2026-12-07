// Spike A: minimal XPBD (Macklin et al. 2016) for the D5 comparison. Edge-length constraints
// carry stretch and shear, hinge-angle constraints carry bending, colliders are projected.
// Constraints are coloured so a colour can be projected in parallel (Gauss–Seidel by colour).
#pragma once

#include "cloth.hpp"

namespace spike {

struct XpbdConstraint {
    std::array<std::uint32_t, 4> v{}; // edge: v[0], v[1]; hinge: all four
    float rest = 0;                   // edge rest length (m); hinges are flat at rest
    float compliance = 0;             // 1 / stiffness
    bool hinge = false;
};

struct XpbdModel {
    std::vector<XpbdConstraint> constraints; // sorted by colour
    std::vector<std::uint32_t> color_offset;
};

// Grain edges get the warp or weft stretch stiffness (N/m), diagonals the shear stiffness; on the
// square grid a spring of stiffness k per cell gives a membrane modulus of k. Hinges reuse the
// VBD hinge stiffness, so the bending energy is identical.
XpbdModel build_xpbd(const Model& model, const Fabric& fabric);

class CpuXpbd {
public:
    CpuXpbd(const Model& model, const XpbdModel& xpbd)
        : model_(model), xpbd_(xpbd), state_(initial_state(model)) {}
    void step(const StepSettings& settings);
    [[nodiscard]] const State& state() const { return state_; }

private:
    const Model& model_;
    const XpbdModel& xpbd_;
    State state_;
    std::vector<Vec3> prev_;
    std::vector<float> lambda_;
};

// Pushes x out of the colliders (surface plus thickness). Shared with the GPU shader's logic.
Vec3 project_colliders(const Model& model, Vec3 x);

} // namespace spike
