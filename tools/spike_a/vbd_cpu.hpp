// Spike A: Vertex Block Descent on the CPU, single-threaded, in colour order. The GPU solver
// reproduces this sequence exactly (vertices of one colour never share an element).
#pragma once

#include "cloth.hpp"

namespace spike {

class CpuVbd {
public:
    explicit CpuVbd(const Model& model) : model_(model), state_(initial_state(model)) {}

    void step(const StepSettings& settings);
    [[nodiscard]] const State& state() const { return state_; }
    State& state() { return state_; }

private:
    const Model& model_;
    State state_;
    std::vector<Vec3> prev_, target_;
};

// Diagnostics shared by both solvers.
float max_speed(const Model& model, const std::vector<Vec3>& v);
float max_edge_strain(const Model& model, const std::vector<Vec3>& x);
float max_penetration(const Model& model, const std::vector<Vec3>& x); // m below the surface
bool all_finite(const std::vector<Vec3>& x);

} // namespace spike
