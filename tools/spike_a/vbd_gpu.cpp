#include "vbd_gpu.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace spike {

GpuParams GpuSolver::base_params(const StepSettings& settings) const {
    const float h = settings.frame_dt / static_cast<float>(settings.substeps);
    GpuParams p{};
    p.gravity_h = {0, 0, -model_.gravity, h};
    p.misc = {1.0F / (1.0F + model_.damping * h), model_.contact_stiffness, model_.thickness,
              static_cast<float>(settings.init)};
    // No collider: radii so negative that no vertex is ever inside.
    p.sphere = {0, 0, 0, -1e9F};
    p.cap_a = {0, 0, 0, 0};
    p.cap_b = {1, 0, 0, -1e9F};
    if (!model_.spheres.empty()) {
        const Sphere& s = model_.spheres.front();
        p.sphere = {s.centre.x, s.centre.y, s.centre.z, s.radius};
    }
    if (!model_.capsules.empty()) {
        const Capsule& c = model_.capsules.front();
        p.cap_a = {c.a.x, c.a.y, c.a.z, 0};
        p.cap_b = {c.b.x, c.b.y, c.b.z, c.radius};
    }
    return p;
}

void GpuSolver::write_params(const std::vector<GpuParams>& params) {
    std::vector<std::uint8_t> bytes(param_stride * params.size());
    for (std::size_t i = 0; i < params.size(); ++i) {
        std::memcpy(bytes.data() + param_stride * i, &params[i], sizeof(GpuParams));
    }
    gpu_.queue().WriteBuffer(params_, 0, bytes.data(), bytes.size());
}

// --- VBD -----------------------------------------------------------------------------------

GpuVbd::GpuVbd(fuail::render::Gpu& gpu, const Model& model) : GpuSolver(gpu, model) {
    const std::size_t n = model.vertex_count();
    std::vector<std::array<float, 4>> aux(n, {0, 0, 0, -model.gravity});
    std::vector<std::uint32_t> index(model.incidence_offset.begin(), model.incidence_offset.end());
    for (const Incidence& inc : model.incidence) {
        index.push_back((inc.element << 3U) | (inc.hinge ? 4U : 0U) | inc.local);
    }
    index.insert(index.end(), model.color_vertices.begin(), model.color_vertices.end());
    index_words_ = index;
    struct TriGpu {
        std::array<std::uint32_t, 4> v;
        std::array<float, 4> b, k;
    };
    std::vector<TriGpu> tris;
    for (const Triangle& t : model.triangles) {
        tris.push_back({{t.v[0], t.v[1], t.v[2], 0}, t.b, t.k});
    }
    struct HingeGpu {
        std::array<std::uint32_t, 4> v;
        std::array<float, 4> k;
    };
    std::vector<HingeGpu> hinges;
    for (const Hinge& h : model.hinges) {
        hinges.push_back({h.v, {h.k, 0, 0, 0}});
    }

    const auto storage = wgpu::BufferUsage::Storage;
    const std::vector<std::array<float, 4>> zero(n, {0, 0, 0, 0});
    x_ = make_buffer(gpu, packed_positions(model), storage | wgpu::BufferUsage::CopySrc, "spike x");
    prev_ = make_buffer(gpu, zero, storage, "spike prev");
    vel_ = make_buffer(gpu, zero, storage | wgpu::BufferUsage::CopySrc, "spike vel");
    aux_ = make_buffer(gpu, aux, storage, "spike aux");
    index_ = make_buffer(gpu, index, storage, "spike index");
    tris_ = make_buffer(gpu, tris, storage, "spike triangles");
    hinges_ = make_buffer(gpu, hinges, storage, "spike hinges");
    km1_ = make_buffer(gpu, zero, storage, "spike chebyshev k-1");
    km2_ = make_buffer(gpu, zero, storage, "spike chebyshev k-2");
    // Uniform slots: [0] whole mesh, [1, colours] one per colour, then one per Chebyshev or
    // Jacobi iteration k = 0 (Chebyshev start) to max_iterations.
    params_ = make_buffer(gpu, nullptr, param_stride * (colors() + 2 + max_iterations),
                          wgpu::BufferUsage::Uniform, "spike params");
    program_ = make_program(gpu, std::string(vbd_common_wgsl()) + std::string(vbd_wgsl()),
                            {params_, x_, prev_, vel_, aux_, index_, tris_, hinges_},
                            sizeof(GpuParams), 4);
    predict_ = program_.pipeline(gpu, "predict");
    solve_ = program_.pipeline(gpu, "solve");
    finish_ = program_.pipeline(gpu, "finish");
    chebyshev_program_ =
        make_program(gpu, chebyshev_wgsl(), {params_, x_, km1_, km2_}, sizeof(GpuParams), 3);
    chebyshev_ = chebyshev_program_.pipeline(gpu, "chebyshev");
    y_ = make_buffer(gpu, zero, storage, "spike x (Jacobi)");
    const std::string jacobi_source = std::string(vbd_common_wgsl()) + std::string(jacobi_wgsl());
    for (std::size_t b = 0; b < 2; ++b) {
        const wgpu::Buffer& in = b == 0 ? x_ : y_;
        const wgpu::Buffer& out = b == 0 ? y_ : x_;
        jacobi_program_[b] = make_program(
            gpu, jacobi_source, {params_, out, km2_, in, aux_, index_, tris_, hinges_},
            sizeof(GpuParams), 2);
        jacobi_[b] = jacobi_program_[b].pipeline(gpu, "jacobi");
    }
}

void GpuVbd::build_patches(int target) {
    patches_ = make_patches(model_, target);
    patch_target_ = target;
    std::vector<std::uint32_t> index = index_words_;
    const auto at = [&index] { return static_cast<std::uint32_t>(index.size()); };
    patch_bases_[0] = at();
    index.insert(index.end(), patches_.patch_of.begin(), patches_.patch_of.end());
    patch_bases_[1] = at();
    index.insert(index.end(), patches_.offset.begin(), patches_.offset.end());
    patch_bases_[2] = at();
    index.insert(index.end(), patches_.vertices.begin(), patches_.vertices.end());
    patch_bases_[3] = patches_.colors;
    patch_index_ = make_buffer(gpu_, index, wgpu::BufferUsage::Storage, "spike index (patches)");

    const std::uint32_t largest = std::max<std::uint32_t>(patches_.largest_color, 1);
    const std::uint32_t threads = std::min<std::uint32_t>(256, (largest + 31) / 32 * 32);
    std::string source = std::string(vbd_common_wgsl()) + std::string(patch_wgsl());
    const std::string line = "const threads: u32 = 64u;";
    const std::size_t found = source.find(line);
    if (found == std::string::npos) {
        std::fprintf(stderr, "FAIL: patch.wgsl has no threads constant\n");
        std::abort();
    }
    source.replace(found, line.size(), "const threads: u32 = " + std::to_string(threads) + "u;");
    for (std::size_t b = 0; b < 2; ++b) {
        const wgpu::Buffer& in = b == 0 ? x_ : y_;
        const wgpu::Buffer& out = b == 0 ? y_ : x_;
        patch_program_[b] = make_program(
            gpu_, source, {params_, out, km2_, in, aux_, patch_index_, tris_, hinges_},
            sizeof(GpuParams), 2);
        patch_[b] = patch_program_[b].pipeline(gpu_, "patch_solve");
    }
}

std::size_t GpuVbd::dispatches_per_frame(const StepSettings& s) const {
    if (s.jacobi || s.patch > 0) {
        return static_cast<std::size_t>(s.substeps) * (2 + static_cast<std::size_t>(s.iterations));
    }
    const std::size_t per_iteration = colors() + (s.chebyshev_rho > 0 ? 1 : 0);
    const std::size_t start = s.chebyshev_rho > 0 ? 1 : 0;
    return static_cast<std::size_t>(s.substeps) *
           (2 + start + static_cast<std::size_t>(s.iterations) * per_iteration);
}

void GpuVbd::step(const StepSettings& settings) {
    const auto n = static_cast<std::uint32_t>(model_.vertex_count());
    const auto incidence_base = n + 1;
    GpuParams base = base_params(settings);
    base.bases = {incidence_base + static_cast<std::uint32_t>(model_.incidence.size()), 0, 0, 0};
    const bool accelerate = settings.chebyshev_rho > 0;
    const int iterations = settings.iterations;
    const bool patched = settings.patch > 0;
    if (settings.jacobi && patched) {
        std::fprintf(stderr, "FAIL: choose Jacobi or patch iterations, not both\n");
        std::abort();
    }
    if (patched && patch_target_ != settings.patch) {
        build_patches(settings.patch);
    }
    base.patches = patch_bases_;
    const bool ping_pong = settings.jacobi || patched;
    const bool slots = accelerate || ping_pong; // a uniform slot per iteration
    if (slots && iterations > max_iterations) {
        std::fprintf(stderr, "FAIL: the GPU supports at most %d Chebyshev, Jacobi or patch "
                             "iterations\n", max_iterations);
        std::abort();
    }
    if (ping_pong && iterations % 2 != 0) { // the result must end in x_
        std::fprintf(stderr, "FAIL: Jacobi or patches on the GPU need an even iteration count\n");
        std::abort();
    }
    std::vector<GpuParams> params(colors() + 1, base);
    params[0].counts = {0, n, n, incidence_base};
    for (std::size_t c = 1; c <= colors(); ++c) {
        const std::uint32_t start = model_.color_offset[c - 1];
        params[c].counts = {start, model_.color_offset[c] - start, n, incidence_base};
    }
    const std::size_t chebyshev_base = params.size();
    if (slots) {
        auto bits = [](float f) {
            std::uint32_t b = 0;
            std::memcpy(&b, &f, sizeof(b));
            return b;
        };
        float omega = 1;
        for (int k = 0; k <= iterations; ++k) {
            GpuParams p = params[0];
            if (accelerate && k > 0) {
                omega = chebyshev_omega(k, settings.chebyshev_rho, omega);
            }
            const std::uint32_t mode = k == 0 ? 0U : (k == 1 ? 1U : 2U);
            p.bases[1] = bits(omega);
            p.bases[2] = ping_pong && !accelerate ? 0U : mode;
            p.bases[3] = bits(settings.gamma);
            params.push_back(p);
        }
    }
    write_params(params);

    const wgpu::CommandEncoder encoder = gpu_.device().CreateCommandEncoder();
    const wgpu::ComputePassEncoder pass = encoder.BeginComputePass();
    const std::uint32_t whole = 0;
    auto slot = [&](int k) {
        return static_cast<std::uint32_t>(param_stride * (chebyshev_base + k));
    };
    auto chebyshev = [&](int k) {
        const std::uint32_t offset = slot(k);
        pass.SetPipeline(chebyshev_);
        pass.SetBindGroup(0, chebyshev_program_.bind_group, 1, &offset);
        pass.DispatchWorkgroups(groups(n));
    };
    for (int sub = 0; sub < settings.substeps; ++sub) {
        pass.SetPipeline(predict_);
        pass.SetBindGroup(0, program_.bind_group, 1, &whole);
        pass.DispatchWorkgroups(groups(n));
        if (ping_pong) {
            for (int it = 0; it < iterations; ++it) {
                const std::uint32_t offset = slot(it + 1);
                const std::size_t b = static_cast<std::size_t>(it) % 2;
                if (patched) {
                    pass.SetPipeline(patch_[b]);
                    pass.SetBindGroup(0, patch_program_[b].bind_group, 1, &offset);
                    pass.DispatchWorkgroups(patches_.count);
                } else {
                    pass.SetPipeline(jacobi_[b]);
                    pass.SetBindGroup(0, jacobi_program_[b].bind_group, 1, &offset);
                    pass.DispatchWorkgroups(groups(n));
                }
            }
        } else {
            if (accelerate) {
                chebyshev(0);
            }
            for (int it = 0; it < iterations; ++it) {
                pass.SetPipeline(solve_);
                for (std::size_t c = 1; c <= colors(); ++c) {
                    const auto offset = static_cast<std::uint32_t>(param_stride * c);
                    pass.SetBindGroup(0, program_.bind_group, 1, &offset);
                    pass.DispatchWorkgroups(groups(params[c].counts[1]));
                }
                if (accelerate) {
                    chebyshev(it + 1);
                }
            }
        }
        pass.SetPipeline(finish_);
        pass.SetBindGroup(0, program_.bind_group, 1, &whole);
        pass.DispatchWorkgroups(groups(n));
    }
    pass.End();
    const wgpu::CommandBuffer commands = encoder.Finish();
    gpu_.queue().Submit(1, &commands);
}

// --- XPBD ----------------------------------------------------------------------------------

GpuXpbd::GpuXpbd(fuail::render::Gpu& gpu, const Model& model, const XpbdModel& xpbd)
    : GpuSolver(gpu, model), xpbd_(xpbd) {
    const std::size_t n = model.vertex_count();
    struct ConstraintGpu {
        std::array<std::uint32_t, 4> v;
        std::array<float, 4> p;
    };
    std::vector<ConstraintGpu> constraints;
    for (const XpbdConstraint& c : xpbd.constraints) {
        constraints.push_back({c.v, {c.rest, c.compliance, c.hinge ? 1.0F : 0.0F, 0}});
    }
    const auto storage = wgpu::BufferUsage::Storage;
    const std::vector<std::array<float, 4>> zero(n, {0, 0, 0, 0});
    x_ = make_buffer(gpu, packed_positions(model), storage | wgpu::BufferUsage::CopySrc, "spike x");
    prev_ = make_buffer(gpu, zero, storage, "spike prev");
    vel_ = make_buffer(gpu, zero, storage | wgpu::BufferUsage::CopySrc, "spike vel");
    lambda_ = make_buffer(gpu, std::vector<float>(constraints.size(), 0.0F), storage,
                          "spike lambda");
    constraints_ = make_buffer(gpu, constraints, storage, "spike constraints");
    params_ = make_buffer(gpu, nullptr, param_stride * (colors() + 1),
                          wgpu::BufferUsage::Uniform, "spike params");
    program_ = make_program(gpu, xpbd_wgsl(), {params_, x_, prev_, vel_, lambda_, constraints_},
                            sizeof(GpuParams), 4);
    predict_ = program_.pipeline(gpu, "predict");
    project_ = program_.pipeline(gpu, "project");
    collide_ = program_.pipeline(gpu, "collide");
    finish_ = program_.pipeline(gpu, "finish");
}

std::size_t GpuXpbd::dispatches_per_frame(const StepSettings& s) const {
    return static_cast<std::size_t>(s.substeps) *
           (2 + static_cast<std::size_t>(s.iterations) * (colors() + 1));
}

void GpuXpbd::step(const StepSettings& settings) {
    const auto n = static_cast<std::uint32_t>(model_.vertex_count());
    const auto m = static_cast<std::uint32_t>(xpbd_.constraints.size());
    const GpuParams base = base_params(settings);
    std::vector<GpuParams> params(colors() + 1, base);
    params[0].counts = {0, n, n, m};
    for (std::size_t c = 1; c <= colors(); ++c) {
        const std::uint32_t start = xpbd_.color_offset[c - 1];
        params[c].counts = {start, xpbd_.color_offset[c] - start, n, m};
    }
    write_params(params);

    const wgpu::CommandEncoder encoder = gpu_.device().CreateCommandEncoder();
    const wgpu::ComputePassEncoder pass = encoder.BeginComputePass();
    const std::uint32_t whole = 0;
    for (int sub = 0; sub < settings.substeps; ++sub) {
        pass.SetPipeline(predict_);
        pass.SetBindGroup(0, program_.bind_group, 1, &whole);
        pass.DispatchWorkgroups(groups(std::max(n, m))); // also clears lambda
        for (int it = 0; it < settings.iterations; ++it) {
            pass.SetPipeline(project_);
            for (std::size_t c = 1; c <= colors(); ++c) {
                const auto offset = static_cast<std::uint32_t>(param_stride * c);
                pass.SetBindGroup(0, program_.bind_group, 1, &offset);
                pass.DispatchWorkgroups(groups(params[c].counts[1]));
            }
            pass.SetPipeline(collide_);
            pass.SetBindGroup(0, program_.bind_group, 1, &whole);
            pass.DispatchWorkgroups(groups(n));
        }
        pass.SetPipeline(finish_);
        pass.SetBindGroup(0, program_.bind_group, 1, &whole);
        pass.DispatchWorkgroups(groups(n));
    }
    pass.End();
    const wgpu::CommandBuffer commands = encoder.Finish();
    gpu_.queue().Submit(1, &commands);
}

} // namespace spike
