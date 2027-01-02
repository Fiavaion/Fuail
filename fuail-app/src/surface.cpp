#include "surface.hpp"

#include <cstdint>
#include <imgui_impl_wgpu.h>

#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#elif defined(__APPLE__)
#define GLFW_EXPOSE_NATIVE_COCOA
#else
#define GLFW_EXPOSE_NATIVE_X11
#endif
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#if defined(_WIN32)
#include <dwmapi.h>
#endif

namespace fuail::app {

WGPUSurface create_surface(WGPUInstance instance, GLFWwindow* window) {
    // Dear ImGui's backend ships the per-platform surface code (including the CAMetalLayer
    // setup on macOS); we only hand it the native handles.
    ImGui_ImplWGPU_CreateSurfaceInfo info{};
    info.Instance = instance;
#if defined(_WIN32)
    info.System = "win32";
    info.RawWindow = glfwGetWin32Window(window);
    info.RawInstance = GetModuleHandleW(nullptr);
#elif defined(__APPLE__)
    info.System = "cocoa";
    info.RawWindow = glfwGetCocoaWindow(window);
#else
    info.System = "x11";
    info.RawDisplay = glfwGetX11Display();
    // An X11 window is an integer ID; the helper's pointer field carries it and is cast straight
    // back (imgui_impl_wgpu.cpp: `(uint64_t)info->RawWindow`), so this cast is the API's contract.
    // NOLINTNEXTLINE(performance-no-int-to-ptr)
    info.RawWindow = reinterpret_cast<void*>(static_cast<std::uintptr_t>(glfwGetX11Window(window)));
#endif
    if (info.RawWindow == nullptr) {
        return nullptr;
    }
    return ImGui_ImplWGPU_CreateWGPUSurfaceHelper(&info);
}

void darken_title_bar([[maybe_unused]] GLFWwindow* window) {
#if defined(_WIN32)
    const BOOL dark = TRUE;
    // Only a look: where Windows refuses, the bar stays light.
    DwmSetWindowAttribute(glfwGetWin32Window(window), DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                          sizeof(dark));
#endif
}

} // namespace fuail::app
