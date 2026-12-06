// FR-VIS-05: headless device creation, clear of an offscreen target, readback to CPU.
// Exits 77 (CTest skip) when the machine has no usable GPU adapter; 1 on any other failure.
#include <fuail/render/gpu.hpp>
#include <fuail/render/target.hpp>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

constexpr int skip_exit_code = 77;
constexpr std::uint32_t size = 64;
// Exact multiples of 1/255, so each channel stores one known byte.
constexpr fuail::render::Colour colour{51.0 / 255.0, 102.0 / 255.0, 204.0 / 255.0, 1.0};
constexpr std::uint8_t expected[] = {51, 102, 204, 255};

int fail(const std::string& message) {
    std::fprintf(stderr, "FAIL: %s\n", message.c_str());
    return EXIT_FAILURE;
}

} // namespace

int main() {
    fuail::render::Gpu gpu;
    std::string error;
    // Software adapters are allowed: the result does not depend on the hardware.
    const fuail::render::GpuStatus status = gpu.init({.allow_fallback_adapter = true}, error);
    if (status == fuail::render::GpuStatus::no_adapter) {
        std::printf("SKIP: no GPU adapter: %s\n", error.c_str());
        return skip_exit_code;
    }
    if (status != fuail::render::GpuStatus::ok) {
        return fail("device creation: " + error);
    }
    std::printf("adapter: %s\n", gpu.adapter_name().c_str());

    fuail::render::RenderTarget target;
    target.resize(gpu, size, size);
    if (!target.valid() || target.width() != size || target.height() != size) {
        return fail("render target was not created at 64x64");
    }
    fuail::render::clear(gpu, target.view(), colour);

    std::vector<std::uint8_t> pixels;
    if (!fuail::render::read_rgba8(gpu, target.texture(), pixels, error)) {
        return fail("readback: " + error);
    }
    if (pixels.size() != std::size_t{size} * size * 4) {
        return fail("readback returned " + std::to_string(pixels.size()) + " bytes");
    }
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        if (pixels[i] != expected[i % 4]) {
            return fail("byte " + std::to_string(i) + " is " + std::to_string(pixels[i]) +
                        ", expected " + std::to_string(expected[i % 4]));
        }
    }
    const std::vector<std::string> device_errors = gpu.take_errors();
    if (!device_errors.empty()) {
        return fail("device reported: " + device_errors.front());
    }
    std::printf("PASS: %ux%u target cleared and read back\n", size, size);
    return EXIT_SUCCESS;
}
