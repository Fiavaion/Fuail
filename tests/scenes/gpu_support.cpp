#include "gpu_support.hpp"

#include <fuail/render/gpu.hpp>

#include <cstdio>
#include <string>

namespace scene {

using namespace fuail;

const wgpu::Device* device() {
    static render::Gpu gpu;
    static const wgpu::Device found = [] {
        std::string error;
        render::GpuOptions options;
        options.shader_cache = render::user_shader_cache();
        if (gpu.init(options, error) != render::GpuStatus::ok) {
            std::printf("SKIP: no WebGPU adapter: %s\n", error.c_str());
            return wgpu::Device{};
        }
        if (!gpu.solver_device()) {
            std::printf("SKIP: %s is a software adapter\n", gpu.adapter_name().c_str());
        } else {
            std::printf("GPU solver on %s\n", gpu.adapter_name().c_str());
        }
        return gpu.solver_device();
    }();
    return found ? &found : nullptr;
}

} // namespace scene
