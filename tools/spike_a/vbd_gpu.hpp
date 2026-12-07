// Spike A: Vertex Block Descent and XPBD in WGSL compute on Dawn. One compute pass per simulated
// frame; each colour is one dispatch, or (Spike A3 Jacobi, Spike A4 patches) each VBD
// iteration is one.
#pragma once

#include "gpu_util.hpp"
#include "xpbd.hpp"

namespace spike {

std::string_view vbd_common_wgsl(); // embedded vbd_common.wgsl, prepended to vbd and jacobi
std::string_view vbd_wgsl();  // embedded vbd.wgsl
std::string_view jacobi_wgsl(); // embedded jacobi.wgsl
std::string_view patch_wgsl(); // embedded patch.wgsl
std::string_view xpbd_wgsl(); // embedded xpbd.wgsl
std::string_view chebyshev_wgsl(); // embedded chebyshev.wgsl

// Most accelerated, Jacobi or patch VBD iterations per substep the uniform buffer has room for.
inline constexpr int max_iterations = 128;

// Common uniform block; each shader reads the fields it needs.
struct GpuParams {
    std::array<float, 4> gravity_h;
    std::array<float, 4> misc;
    std::array<std::uint32_t, 4> counts;
    std::array<float, 4> sphere;
    std::array<float, 4> cap_a;
    std::array<float, 4> cap_b;
    std::array<std::uint32_t, 4> bases;
    std::array<std::uint32_t, 4> patches;
};

class GpuSolver {
public:
    explicit GpuSolver(fuail::render::Gpu& gpu, const Model& model) : gpu_(gpu), model_(model) {}
    virtual ~GpuSolver() = default;
    GpuSolver(const GpuSolver&) = delete;
    GpuSolver& operator=(const GpuSolver&) = delete;
    GpuSolver(GpuSolver&&) = delete;
    GpuSolver& operator=(GpuSolver&&) = delete;

    // Encodes and submits one frame; does not wait.
    virtual void step(const StepSettings& settings) = 0;
    [[nodiscard]] virtual std::size_t dispatches_per_frame(const StepSettings& s) const = 0;
    [[nodiscard]] virtual std::size_t colors() const = 0;
    bool finish(std::string& error) { return wait_idle(gpu_, error); }
    bool read(State& state, std::string& error) {
        return read_state(gpu_, x_, vel_, model_.vertex_count(), state, error);
    }

protected:
    // Fills gravity, damping, thickness and colliders for substep length h.
    [[nodiscard]] GpuParams base_params(const StepSettings& settings) const;
    void write_params(const std::vector<GpuParams>& params);

    fuail::render::Gpu& gpu_;
    const Model& model_;
    wgpu::Buffer params_, x_, prev_, vel_;
};

class GpuVbd final : public GpuSolver {
public:
    GpuVbd(fuail::render::Gpu& gpu, const Model& model);
    void step(const StepSettings& settings) override;
    [[nodiscard]] std::size_t dispatches_per_frame(const StepSettings& s) const override;
    [[nodiscard]] std::size_t colors() const override { return model_.color_offset.size() - 1; }

private:
    wgpu::Buffer aux_, index_, tris_, hinges_, km1_, km2_;
    wgpu::Buffer y_; // Jacobi and patches: the other position buffer
    ComputeProgram program_, chebyshev_program_;
    std::array<ComputeProgram, 2> jacobi_program_; // [0] reads x_, writes y_; [1] the reverse
    wgpu::ComputePipeline predict_, solve_, finish_, chebyshev_;
    std::array<wgpu::ComputePipeline, 2> jacobi_;
    // Spike A4: built on the first step with a patch target; the index buffer gains the patches.
    std::vector<std::uint32_t> index_words_;
    Patches patches_;
    int patch_target_ = 0;
    std::array<std::uint32_t, 4> patch_bases_{};
    wgpu::Buffer patch_index_;
    std::array<ComputeProgram, 2> patch_program_; // as jacobi_program_
    std::array<wgpu::ComputePipeline, 2> patch_;
    void build_patches(int target);
};

class GpuXpbd final : public GpuSolver {
public:
    GpuXpbd(fuail::render::Gpu& gpu, const Model& model, const XpbdModel& xpbd);
    void step(const StepSettings& settings) override;
    [[nodiscard]] std::size_t dispatches_per_frame(const StepSettings& s) const override;
    [[nodiscard]] std::size_t colors() const override { return xpbd_.color_offset.size() - 1; }

private:
    const XpbdModel& xpbd_;
    wgpu::Buffer lambda_, constraints_;
    ComputeProgram program_;
    wgpu::ComputePipeline predict_, project_, collide_, finish_;
};

} // namespace spike
