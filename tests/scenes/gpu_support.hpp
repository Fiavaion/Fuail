// The WebGPU device of the GPU scene tests.
#pragma once

#include <string>
#include <webgpu/webgpu_cpp.h>

namespace scene {

// The first adapter Dawn offers; a software adapter (WARP, SwiftShader) is accepted, so CI runners
// without a GPU still run the small scenes. Every test prints the adapter, its backend and whether
// it is software, so a CI log shows what ran. No device when there is none.
struct Adapter {
    const wgpu::Device* device = nullptr;
    bool software = false;
    std::string name{};
};

const Adapter& adapter();
const wgpu::Device* device();

// Some scenes run hundreds of frames, too slow on a software adapter: there they are skipped,
// naming it.
bool software_skip();

} // namespace scene
