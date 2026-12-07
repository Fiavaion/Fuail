// Spike A: Vertex Block Descent on the CPU, single-threaded, in colour order. The GPU solver
// reproduces the float version exactly (vertices of one colour never share an element). The
// double version (Spike A2) shows what float32 positions cost.
#pragma once

#include "cloth.hpp"

namespace spike {

template <typename T> class CpuVbdT {
public:
    explicit CpuVbdT(const Model& model);

    void step(const StepSettings& settings);
    [[nodiscard]] const StateT<T>& state() const { return state_; }
    StateT<T>& state() { return state_; }

private:
    const Model& model_;
    StateT<T> state_;
    std::vector<V3<T>> prev_, target_;
    std::vector<V3<T>> km1_, km2_; // Chebyshev: x of the last two iterations
};
using CpuVbd = CpuVbdT<float>;
using CpuVbd64 = CpuVbdT<double>;

// Diagnostics shared by both solvers.
float max_speed(const Model& model, const std::vector<Vec3>& v);
float max_edge_strain(const Model& model, const std::vector<Vec3>& x);
float max_penetration(const Model& model, const std::vector<Vec3>& x); // m below the surface
bool all_finite(const std::vector<Vec3>& x);

} // namespace spike
