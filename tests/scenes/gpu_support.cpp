#include "gpu_support.hpp"

#include <fuail/render/gpu.hpp>

#include <cstdio>

namespace scene {

using namespace fuail;

const Adapter& adapter() {
    static render::Gpu gpu;
    static const Adapter found = [] {
        Adapter out;
        std::string error;
        render::GpuOptions options;
        options.allow_fallback_adapter = true;
        options.shader_cache = render::user_shader_cache();
        if (gpu.init(options, error) != render::GpuStatus::ok) {
            std::printf("SKIP: no WebGPU adapter: %s\n", error.c_str());
            return out;
        }
        wgpu::AdapterInfo info;
        out.software = gpu.adapter().GetInfo(&info) == wgpu::Status::Success &&
                       info.adapterType == wgpu::AdapterType::CPU;
        out.device = &gpu.device();
        out.name = gpu.adapter_name();
        std::printf("GPU solver on %s, a %s adapter\n", out.name.c_str(),
                    out.software ? "software" : "hardware");
        return out;
    }();
    return found;
}

const wgpu::Device* device() {
    return adapter().device;
}

bool software_skip() {
    if (!adapter().software) {
        return false;
    }
    std::printf("SKIP: %s is a software adapter; this scene needs a hardware GPU to finish "
                "in reasonable time\n",
                adapter().name.c_str());
    return true;
}

} // namespace scene
