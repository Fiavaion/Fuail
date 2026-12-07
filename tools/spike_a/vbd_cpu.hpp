// Spike A: Vertex Block Descent on the CPU, single-threaded, in colour order (Gauss–Seidel), or
// all vertices from the previous iterate (Jacobi, Spike A3), or colour order inside patches and
// the previous iterate across them (Spike A4). The GPU solver reproduces the
// float version exactly (vertices of one colour never share an element). The double version
// (Spike A2) shows what float32 positions cost.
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
    std::vector<V3<T>> next_;      // Jacobi and patches: the iterate being built
    std::vector<V3<T>> work_;      // patches: the previous iterate, except the patch being solved
    Patches patches_;
    int patch_target_ = 0; // the target `patches_` was built for

    void gauss_seidel_iterations(const StepSettings& settings, T h);
    void jacobi_iterations(const StepSettings& settings, T h);
    void patch_iterations(const StepSettings& settings, T h);
};
using CpuVbd = CpuVbdT<float>;
using CpuVbd64 = CpuVbdT<double>;

// Diagnostics shared by both solvers.
float max_speed(const Model& model, const std::vector<Vec3>& v);
float max_edge_strain(const Model& model, const std::vector<Vec3>& x);
float max_penetration(const Model& model, const std::vector<Vec3>& x); // m below the surface
bool all_finite(const std::vector<Vec3>& x);

} // namespace spike
