#include "shader_cache.hpp"

#include <fuail/render/gpu.hpp>

#include <array>
#include <cstdint>
#include <iterator>
#include <limits>
#include <sstream>
#include <string_view>
#include <utility>
#include <webgpu/webgpu_cpp_print.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <dawn/native/DawnNative.h>
#include <windows.h>
#endif

namespace fuail::render {

namespace {

#ifdef _WIN32
// LESSON-API-001: Dawn's DLL loader needs full paths. Dawn's D3D12 backend loads the FXC shader
// compiler, d3dcompiler_47.dll, from its runtime search paths with
// LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR, which needs a full path, so its default bare-name entry never
// succeeds. The compiler ships with Windows in System32; name that directory.
std::string system_directory() {
    std::array<char, MAX_PATH> buffer{};
    const UINT length = GetSystemDirectoryA(buffer.data(), static_cast<UINT>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return {};
    }
    return std::string(buffer.data(), length) + '\\';
}
#endif

std::string to_string(wgpu::StringView text) {
    return std::string(std::string_view(text));
}

template <typename T>
std::string describe(const T& value) {
    std::ostringstream out;
    out << value;
    return out.str();
}

enum class AdapterResult : std::uint8_t { found, none, failed };

AdapterResult request_adapter(const Gpu& gpu, const wgpu::RequestAdapterOptions& options,
                              wgpu::Adapter& adapter, std::string& error) {
    wgpu::RequestAdapterStatus status = wgpu::RequestAdapterStatus::Error;
    std::string message;
    const wgpu::Future future = gpu.instance().RequestAdapter(
        &options, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::RequestAdapterStatus result, wgpu::Adapter found, wgpu::StringView text) {
            status = result;
            adapter = std::move(found);
            message = to_string(text);
        });
    if (!gpu.wait(future, error)) {
        return AdapterResult::failed;
    }
    if (status == wgpu::RequestAdapterStatus::Success && adapter != nullptr) {
        return AdapterResult::found;
    }
    error = message;
    return status == wgpu::RequestAdapterStatus::Error ? AdapterResult::failed
                                                       : AdapterResult::none;
}

} // namespace

bool is_software(wgpu::AdapterType type, std::uint32_t vendor_id, std::uint32_t device_id) {
    constexpr std::uint32_t microsoft = 0x1414;
    constexpr std::uint32_t basic_render_driver = 0x8C;
    return type == wgpu::AdapterType::CPU ||
           (vendor_id == microsoft && device_id == basic_render_driver);
}

Gpu::~Gpu() = default;

Gpu::Gpu() {
    static constexpr wgpu::InstanceFeatureName features[] = {
        wgpu::InstanceFeatureName::TimedWaitAny};
    wgpu::InstanceDescriptor descriptor;
    descriptor.requiredFeatureCount = std::size(features);
    descriptor.requiredFeatures = features;
#ifdef _WIN32
    const std::string system_dir = system_directory();
    std::string_view search_path = system_dir;
    dawn::native::DawnInstanceDescriptor dawn_descriptor;
    if (!system_dir.empty()) {
        dawn_descriptor.additionalRuntimeSearchPaths = {&search_path, 1};
        descriptor.nextInChain = &dawn_descriptor;
    }
#endif
    instance_ = wgpu::CreateInstance(&descriptor);
}

GpuStatus Gpu::init(const GpuOptions& options, std::string& error) {
    if (instance_ == nullptr) {
        error = "could not create a WebGPU instance";
        return GpuStatus::failed;
    }

    // D3D12 compiles shaders with FXC from Windows, not DXC: DXC's DLLs are under the NCSA licence,
    // which is not on the D14 list, so they are not shipped (THIRD_PARTY.md). Other backends
    // ignore this toggle.
    static constexpr const char* disabled_toggles[] = {"use_dxc"};
    wgpu::DawnTogglesDescriptor toggles;
    toggles.disabledToggleCount = std::size(disabled_toggles);
    toggles.disabledToggles = disabled_toggles;

    wgpu::RequestAdapterOptions adapter_options;
    adapter_options.nextInChain = &toggles;
    adapter_options.powerPreference = wgpu::PowerPreference::HighPerformance;
    adapter_options.compatibleSurface = options.compatible_surface;
    AdapterResult result = request_adapter(*this, adapter_options, adapter_, error);
    if (result == AdapterResult::none && options.allow_fallback_adapter) {
        adapter_options.forceFallbackAdapter = true;
        result = request_adapter(*this, adapter_options, adapter_, error);
    }
    if (result != AdapterResult::found) {
        return result == AdapterResult::none ? GpuStatus::no_adapter : GpuStatus::failed;
    }

    wgpu::AdapterInfo info;
    if (adapter_.GetInfo(&info) != wgpu::Status::Success) {
        error = "could not read the adapter's details";
        return GpuStatus::failed;
    }
    adapter_name_ = to_string(info.device) + " (" + describe(info.backendType) + ")";
    const bool software = is_software(info.adapterType, info.vendorID, info.deviceID);
    if (info.adapterType == wgpu::AdapterType::CPU && !options.allow_fallback_adapter) {
        error = "only a software adapter is available: " + adapter_name_;
        return GpuStatus::no_adapter;
    }

    if (!options.shader_cache.empty()) {
        shader_cache_ = std::make_unique<ShaderCache>(options.shader_cache);
    }
    std::vector<wgpu::FeatureName> features;
    if (options.timestamps && adapter_.HasFeature(wgpu::FeatureName::TimestampQuery)) {
        features.push_back(wgpu::FeatureName::TimestampQuery);
    }
    device_ = make_device(adapter_, options, features, error);
    if (device_ == nullptr) {
        return GpuStatus::failed;
    }
    queue_ = device_.GetQueue();
    if (!software) {
        // An adapter makes one device only.
        wgpu::Adapter again;
        if (request_adapter(*this, adapter_options, again, error) != AdapterResult::found) {
            return GpuStatus::failed;
        }
        static constexpr std::array any_thread{wgpu::FeatureName::ImplicitDeviceSynchronization};
        solver_device_ = make_device(again, options, any_thread, error);
        if (solver_device_ == nullptr) {
            return GpuStatus::failed;
        }
    }
    return GpuStatus::ok;
}

wgpu::Device Gpu::make_device(const wgpu::Adapter& adapter, const GpuOptions& options,
                              std::span<const wgpu::FeatureName> features, std::string& error) {
    wgpu::DeviceDescriptor device_descriptor;
    static constexpr const char* unquantised[] = {"timestamp_quantization"};
    // FXC's optimiser takes two thirds of the solver's compile time and gains nothing: the graphics
    // driver optimises what it is given again (docs/formats/simulation.md).
    static constexpr const char* unoptimised[] = {"d3d_skip_shader_optimizations"};
    wgpu::DawnTogglesDescriptor device_toggles;
    device_toggles.enabledToggleCount = std::size(unoptimised);
    device_toggles.enabledToggles = unoptimised;
    device_descriptor.nextInChain = &device_toggles;
    // The C descriptor: the C++ one cannot take these callbacks in this Dawn.
    WGPUDawnCacheDeviceDescriptor cache = WGPU_DAWN_CACHE_DEVICE_DESCRIPTOR_INIT;
    if (shader_cache_ != nullptr) {
        cache.dawnLoadCacheDataCallbackInfo.callback =
            [](std::size_t key_size, const std::uint8_t* key, std::size_t value_size,
               std::uint8_t* value, void* self, void*) {
                return static_cast<const ShaderCache*>(self)->load({key, key_size},
                                                                   {value, value_size});
            };
        cache.dawnLoadCacheDataCallbackInfo.userdata1 = shader_cache_.get();
        cache.dawnStoreCacheDataCallbackInfo.callback =
            [](std::size_t key_size, const std::uint8_t* key, std::size_t value_size,
               const std::uint8_t* value, void* self, void*) {
                static_cast<const ShaderCache*>(self)->store({key, key_size}, {value, value_size});
            };
        cache.dawnStoreCacheDataCallbackInfo.userdata1 = shader_cache_.get();
        device_toggles.nextInChain = reinterpret_cast<const wgpu::ChainedStruct*>(&cache);
    }
    device_descriptor.requiredFeatureCount = features.size();
    device_descriptor.requiredFeatures = features.data();
    if (options.timestamps) {
        device_toggles.disabledToggleCount = std::size(unquantised);
        device_toggles.disabledToggles = unquantised;
    }
    device_descriptor.SetUncapturedErrorCallback(
        [](const wgpu::Device&, wgpu::ErrorType type, wgpu::StringView message, Gpu* self) {
            self->add_error(describe(type) + " error: " + to_string(message));
        },
        this);
    device_descriptor.SetDeviceLostCallback(
        wgpu::CallbackMode::AllowSpontaneous,
        [this](const wgpu::Device&, wgpu::DeviceLostReason reason, wgpu::StringView message) {
            // Destroyed and CallbackCancelled come from our own shutdown, not a fault.
            if (reason != wgpu::DeviceLostReason::Destroyed &&
                reason != wgpu::DeviceLostReason::CallbackCancelled) {
                add_error("device lost (" + describe(reason) + "): " + to_string(message));
            }
        });

    std::string message;
    bool created = false;
    wgpu::Device made;
    const wgpu::Future future = adapter.RequestDevice(
        &device_descriptor, wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::RequestDeviceStatus status, wgpu::Device device, wgpu::StringView text) {
            created = status == wgpu::RequestDeviceStatus::Success && device != nullptr;
            made = std::move(device);
            message = to_string(text);
        });
    if (!wait(future, error)) {
        return nullptr;
    }
    if (!created) {
        error = "could not create a device on " + adapter_name_ + ": " + message;
        return nullptr;
    }
    return made;
}

bool Gpu::wait(wgpu::Future future, std::string& error) const {
    const wgpu::WaitStatus status =
        instance_.WaitAny(future, std::numeric_limits<std::uint64_t>::max());
    if (status != wgpu::WaitStatus::Success) {
        error = "waiting for the GPU failed: " + describe(status);
        return false;
    }
    return true;
}

std::vector<std::string> Gpu::take_errors() {
    const std::scoped_lock lock(errors_mutex_);
    return std::exchange(errors_, {});
}

void Gpu::add_error(std::string error) {
    const std::scoped_lock lock(errors_mutex_);
    errors_.push_back(std::move(error));
}

} // namespace fuail::render
