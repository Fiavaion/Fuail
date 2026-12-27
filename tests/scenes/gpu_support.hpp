// The WebGPU device of the GPU scene tests.
#pragma once

#include <webgpu/webgpu_cpp.h>

namespace scene {

// The device the app would run the GPU solver on; none, with a line that says so, without a GPU or
// with only a software adapter (FR-SIM-11). Prints the adapter, so a CI log shows what ran.
const wgpu::Device* device();

} // namespace scene
