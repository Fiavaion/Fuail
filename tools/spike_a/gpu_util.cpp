#include "gpu_util.hpp"

#include <algorithm>

namespace spike {

wgpu::Buffer make_buffer(const fuail::render::Gpu& gpu, const void* data, std::size_t bytes,
                         wgpu::BufferUsage usage, const char* label) {
    wgpu::BufferDescriptor descriptor;
    descriptor.label = label;
    descriptor.size = (std::max<std::size_t>(bytes, 16) + 3) / 4 * 4;
    descriptor.usage = usage | wgpu::BufferUsage::CopyDst;
    wgpu::Buffer buffer = gpu.device().CreateBuffer(&descriptor);
    if (data != nullptr && bytes > 0) {
        gpu.queue().WriteBuffer(buffer, 0, data, bytes);
    }
    return buffer;
}

std::vector<std::array<float, 4>> packed_positions(const Model& model) {
    std::vector<std::array<float, 4>> x(model.vertex_count());
    for (std::size_t i = 0; i < x.size(); ++i) {
        const Vec3& p = model.rest_positions[i];
        x[i] = {p.x, p.y, p.z, model.mass[i]};
    }
    return x;
}

wgpu::ComputePipeline ComputeProgram::pipeline(const fuail::render::Gpu& gpu,
                                               const char* entry) const {
    wgpu::ComputePipelineDescriptor descriptor;
    descriptor.layout = layout;
    descriptor.compute.module = module;
    descriptor.compute.entryPoint = entry;
    return gpu.device().CreateComputePipeline(&descriptor);
}

ComputeProgram make_program(const fuail::render::Gpu& gpu, std::string_view wgsl,
                            const std::vector<wgpu::Buffer>& buffers, std::size_t uniform_size,
                            std::size_t storage_rw) {
    std::vector<wgpu::BindGroupLayoutEntry> entries(buffers.size());
    std::vector<wgpu::BindGroupEntry> bindings(buffers.size());
    for (std::uint32_t b = 0; b < buffers.size(); ++b) {
        entries[b].binding = b;
        entries[b].visibility = wgpu::ShaderStage::Compute;
        entries[b].buffer.type = b == 0             ? wgpu::BufferBindingType::Uniform
                                 : b <= storage_rw ? wgpu::BufferBindingType::Storage
                                                   : wgpu::BufferBindingType::ReadOnlyStorage;
        bindings[b].binding = b;
        bindings[b].buffer = buffers[b];
        bindings[b].size = b == 0 ? uniform_size : buffers[b].GetSize();
    }
    entries[0].buffer.hasDynamicOffset = true;
    entries[0].buffer.minBindingSize = uniform_size;

    wgpu::BindGroupLayoutDescriptor layout_descriptor;
    layout_descriptor.entryCount = entries.size();
    layout_descriptor.entries = entries.data();
    const wgpu::BindGroupLayout layout = gpu.device().CreateBindGroupLayout(&layout_descriptor);

    ComputeProgram program;
    wgpu::BindGroupDescriptor group_descriptor;
    group_descriptor.layout = layout;
    group_descriptor.entryCount = bindings.size();
    group_descriptor.entries = bindings.data();
    program.bind_group = gpu.device().CreateBindGroup(&group_descriptor);

    wgpu::PipelineLayoutDescriptor pipeline_layout_descriptor;
    pipeline_layout_descriptor.bindGroupLayoutCount = 1;
    pipeline_layout_descriptor.bindGroupLayouts = &layout;
    program.layout = gpu.device().CreatePipelineLayout(&pipeline_layout_descriptor);

    wgpu::ShaderSourceWGSL source;
    source.code = {wgsl.data(), wgsl.size()};
    wgpu::ShaderModuleDescriptor module_descriptor;
    module_descriptor.nextInChain = &source;
    program.module = gpu.device().CreateShaderModule(&module_descriptor);
    return program;
}

bool wait_idle(fuail::render::Gpu& gpu, std::string& error) {
    wgpu::QueueWorkDoneStatus status = wgpu::QueueWorkDoneStatus::Error;
    const wgpu::Future future = gpu.queue().OnSubmittedWorkDone(
        wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::QueueWorkDoneStatus result, wgpu::StringView) { status = result; });
    if (!gpu.wait(future, error)) {
        return false;
    }
    if (status != wgpu::QueueWorkDoneStatus::Success) {
        error = "queue work did not complete";
        return false;
    }
    if (const auto errors = gpu.take_errors(); !errors.empty()) {
        error = errors.front();
        return false;
    }
    return true;
}

bool read_state(fuail::render::Gpu& gpu, const wgpu::Buffer& x, const wgpu::Buffer& v,
                std::size_t count, State& state, std::string& error) {
    const std::uint64_t size = count * 4 * sizeof(float);
    wgpu::BufferDescriptor descriptor;
    descriptor.label = "spike readback";
    descriptor.size = size * 2;
    descriptor.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead;
    const wgpu::Buffer readback = gpu.device().CreateBuffer(&descriptor);
    const wgpu::CommandEncoder encoder = gpu.device().CreateCommandEncoder();
    encoder.CopyBufferToBuffer(x, 0, readback, 0, size);
    encoder.CopyBufferToBuffer(v, 0, readback, size, size);
    const wgpu::CommandBuffer commands = encoder.Finish();
    gpu.queue().Submit(1, &commands);

    wgpu::MapAsyncStatus status = wgpu::MapAsyncStatus::Error;
    const wgpu::Future future = readback.MapAsync(
        wgpu::MapMode::Read, 0, size * 2, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::MapAsyncStatus result, wgpu::StringView) { status = result; });
    if (!gpu.wait(future, error)) {
        return false;
    }
    if (status != wgpu::MapAsyncStatus::Success) {
        error = "could not map the readback buffer";
        return false;
    }
    const auto* data = static_cast<const float*>(readback.GetConstMappedRange(0, size * 2));
    const float* vel = data + count * 4;
    state.x.resize(count);
    state.v.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        state.x[i] = {data[4 * i], data[4 * i + 1], data[4 * i + 2]};
        state.v[i] = {vel[4 * i], vel[4 * i + 1], vel[4 * i + 2]};
    }
    readback.Unmap();
    if (const auto errors = gpu.take_errors(); !errors.empty()) {
        error = errors.front();
        return false;
    }
    return true;
}

} // namespace spike
