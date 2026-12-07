// Spike A: Dawn helpers shared by the VBD and XPBD compute solvers.
#pragma once

#include "cloth.hpp"

#include <fuail/render/gpu.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace spike {

inline constexpr std::uint32_t workgroup = 32; // every shader's @workgroup_size; 32 timed best (Spike A2)
inline constexpr std::uint64_t param_stride = 256; // minUniformBufferOffsetAlignment

inline std::uint32_t groups(std::uint32_t count) { return (count + workgroup - 1) / workgroup; }

// With `data` null the buffer is allocated (zeroed) but not written.
wgpu::Buffer make_buffer(const fuail::render::Gpu& gpu, const void* data, std::size_t bytes,
                         wgpu::BufferUsage usage, const char* label);

template <typename T>
wgpu::Buffer make_buffer(const fuail::render::Gpu& gpu, const std::vector<T>& data,
                         wgpu::BufferUsage usage, const char* label) {
    return make_buffer(gpu, data.data(), data.size() * sizeof(T), usage, label);
}

// Positions (w = mass) as uploaded to the GPU.
std::vector<std::array<float, 4>> packed_positions(const Model& model);

// One bind group layout: binding 0 a dynamic-offset uniform of `uniform_size` bytes, then
// `storage_rw` read-write and the rest read-only storage buffers, in `buffers` order.
struct ComputeProgram {
    wgpu::BindGroup bind_group;
    wgpu::PipelineLayout layout;
    wgpu::ShaderModule module;
    [[nodiscard]] wgpu::ComputePipeline pipeline(const fuail::render::Gpu& gpu,
                                                 const char* entry) const;
};
ComputeProgram make_program(const fuail::render::Gpu& gpu, std::string_view wgsl,
                            const std::vector<wgpu::Buffer>& buffers, std::size_t uniform_size,
                            std::size_t storage_rw);

// Blocks until submitted work is done; false with `error` on a device error.
bool wait_idle(fuail::render::Gpu& gpu, std::string& error);
// Copies positions and velocities (vec4 buffers) back into `state`.
bool read_state(fuail::render::Gpu& gpu, const wgpu::Buffer& x, const wgpu::Buffer& v,
                std::size_t count, State& state, std::string& error);

} // namespace spike
