// The WebGPU surface for a GLFW window.
#pragma once

#include <webgpu/webgpu.h>

struct GLFWwindow;

namespace fuail::app {

// Creates a surface that presents into `window` (Win32, Cocoa or X11). Null on failure.
// Kept in its own file: the native window headers define macros that clash with webgpu_cpp.h.
WGPUSurface create_surface(WGPUInstance instance, GLFWwindow* window);

} // namespace fuail::app
