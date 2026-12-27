// WebGPU instance, adapter and device through Dawn (D3). Works headless: no window is needed
// unless the caller asks for an adapter that can present to a surface.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>
#include <webgpu/webgpu_cpp.h>

namespace fuail::render {

enum class GpuStatus : std::uint8_t {
    ok,
    // No usable adapter on this machine (no GPU, or only a software one that was not allowed).
    no_adapter,
    failed,
};

struct GpuOptions {
    // Accept a software (CPU) adapter when no hardware adapter is available.
    bool allow_fallback_adapter = false;
    // When set, the adapter must be able to present to this surface.
    wgpu::Surface compatible_surface;
    // Ask for timestamp queries, unquantised, where the adapter has them: for benches that time
    // GPU passes (NFR-PERF-01). Check with device().HasFeature(wgpu::FeatureName::TimestampQuery).
    bool timestamps = false;
    // The folder compiled shaders are kept in between runs; empty keeps none.
    std::filesystem::path shader_cache;
};

// The user's folder for compiled shaders, in their profile's cache folder; empty when they have
// none.
[[nodiscard]] std::filesystem::path user_shader_cache();

// Whether an adapter (wgpu::AdapterInfo's type and ids) draws on the processor. Without a graphics
// driver Windows offers its own software adapter as an ordinary one, so that one is known by its
// ids.
[[nodiscard]] bool is_software(wgpu::AdapterType type, std::uint32_t vendor_id,
                               std::uint32_t device_id);

class ShaderCache;

// Owns the instance, adapter and devices. Neither copyable nor movable: device callbacks hold
// its address. Use from one thread, but for the solver's device.
class Gpu {
public:
    // Creates the instance; init() then picks the adapter and creates the device.
    Gpu();
    ~Gpu();
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;
    Gpu(Gpu&&) = delete;
    Gpu& operator=(Gpu&&) = delete;

    // Requests the high-performance adapter and a device on it. On failure `error` says why.
    [[nodiscard]] GpuStatus init(const GpuOptions& options, std::string& error);

    [[nodiscard]] const wgpu::Instance& instance() const { return instance_; }
    [[nodiscard]] const wgpu::Adapter& adapter() const { return adapter_; }
    [[nodiscard]] const wgpu::Device& device() const { return device_; }
    // The device for the cloth solver (FR-SIM-11), for use from any thread. It is not the one that
    // draws, whose frames would each wait for the solver's work. None on a software adapter, which
    // takes minutes to compile the solver; the one of a Windows build server crashed on it.
    [[nodiscard]] const wgpu::Device& solver_device() const { return solver_device_; }
    [[nodiscard]] const wgpu::Queue& queue() const { return queue_; }
    // For logs, e.g. "NVIDIA GeForce RTX 3080 Laptop GPU (D3D12)".
    [[nodiscard]] const std::string& adapter_name() const { return adapter_name_; }

    // Blocks until `future` completes. False (with `error` set) if waiting failed.
    bool wait(wgpu::Future future, std::string& error) const;
    // Device errors (validation, out of memory, device lost) reported since the last call.
    [[nodiscard]] std::vector<std::string> take_errors();

private:
    [[nodiscard]] wgpu::Device make_device(const wgpu::Adapter& adapter, const GpuOptions& options,
                                           std::span<const wgpu::FeatureName> features,
                                           std::string& error);
    void add_error(std::string error);

    // Declared first so they outlive the devices, whose callbacks use them, on any thread.
    std::mutex errors_mutex_;
    std::vector<std::string> errors_;
    std::unique_ptr<ShaderCache> shader_cache_;
    wgpu::Instance instance_;
    wgpu::Adapter adapter_;
    wgpu::Device device_;
    wgpu::Device solver_device_;
    wgpu::Queue queue_;
    std::string adapter_name_;
};

} // namespace fuail::render
