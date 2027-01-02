// What needs a GLFW window's native handle: its WebGPU surface and its title bar.
#pragma once

#include <webgpu/webgpu.h>

struct GLFWwindow;

namespace fuail::app {

// Creates a surface that presents into `window` (Win32, Cocoa or X11). Null on failure.
// Kept in its own file: the native window headers define macros that clash with webgpu_cpp.h.
WGPUSurface create_surface(WGPUInstance instance, GLFWwindow* window);

#if defined(_WIN32)
// Has Windows draw the window's title bar dark, as both themes are, whatever its own setting.
void darken_title_bar(GLFWwindow* window);
#endif

} // namespace fuail::app
