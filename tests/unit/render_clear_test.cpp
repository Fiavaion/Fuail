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
constexpr std::uint32_t clear_size = 64;
// Exact multiples of 1/255, so each channel stores one known byte.
constexpr fuail::render::Colour colour{51.0 / 255.0, 102.0 / 255.0, 204.0 / 255.0, 1.0};
constexpr std::uint8_t expected_clear[] = {51, 102, 204, 255};

// A row of 37 RGBA8 pixels is 148 bytes, so readback must strip the copy's 256-byte row padding;
// every byte differs between rows and channels, so a wrong stride, row order or swizzle shows.
constexpr std::uint32_t pattern_width = 37;
constexpr std::uint32_t pattern_height = 3;
constexpr std::uint32_t bytes_per_pixel = 4;

std::uint8_t pattern_byte(std::uint32_t x, std::uint32_t y, std::uint32_t channel) {
    return static_cast<std::uint8_t>((y * 61U + x * 7U + channel * 29U + 13U) & 0xFFU);
}

bool fail(std::string& failure, const std::string& message) {
    failure = message;
    return false;
}

bool check_clear(const fuail::render::Gpu& gpu, std::string& failure) {
    fuail::render::RenderTarget target;
    target.resize(gpu, clear_size, clear_size);
    if (!target.valid() || target.width() != clear_size || target.height() != clear_size) {
        return fail(failure, "render target was not created at 64x64");
    }
    fuail::render::clear(gpu, target.view(), colour);

    std::vector<std::uint8_t> pixels;
    std::string error;
    if (!fuail::render::read_rgba8(gpu, target.texture(), pixels, error)) {
        return fail(failure, "clear readback: " + error);
    }
    if (pixels.size() != std::size_t{clear_size} * clear_size * bytes_per_pixel) {
        return fail(failure, "clear readback returned " + std::to_string(pixels.size()) + " bytes");
    }
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        if (pixels[i] != expected_clear[i % bytes_per_pixel]) {
            return fail(failure, "cleared byte " + std::to_string(i) + " is " +
                                     std::to_string(pixels[i]) + ", expected " +
                                     std::to_string(expected_clear[i % bytes_per_pixel]));
        }
    }
    return true;
}

// Uploads the pattern in `format`'s own byte order and checks that readback returns it as RGBA,
// top row first.
bool check_pattern(const fuail::render::Gpu& gpu, wgpu::TextureFormat format,
                   std::string& failure) {
    const bool bgra = format == wgpu::TextureFormat::BGRA8Unorm;
    const std::string name = bgra ? "BGRA8Unorm" : "RGBA8Unorm";

    wgpu::TextureDescriptor descriptor;
    descriptor.size = {pattern_width, pattern_height, 1};
    descriptor.format = format;
    descriptor.usage = wgpu::TextureUsage::CopyDst | wgpu::TextureUsage::CopySrc;
    const wgpu::Texture texture = gpu.device().CreateTexture(&descriptor);

    // Stored bytes: B, G, R, A for BGRA8Unorm, so the logical RGBA value is the same for both.
    std::vector<std::uint8_t> stored(std::size_t{pattern_width} * pattern_height * bytes_per_pixel);
    for (std::uint32_t y = 0; y < pattern_height; ++y) {
        for (std::uint32_t x = 0; x < pattern_width; ++x) {
            for (std::uint32_t c = 0; c < bytes_per_pixel; ++c) {
                const std::uint32_t logical = bgra && c != 3 ? 2 - c : c;
                stored[((std::size_t{y} * pattern_width) + x) * bytes_per_pixel + c] =
                    pattern_byte(x, y, logical);
            }
        }
    }
    wgpu::TexelCopyTextureInfo destination;
    destination.texture = texture;
    wgpu::TexelCopyBufferLayout layout;
    layout.bytesPerRow = pattern_width * bytes_per_pixel;
    layout.rowsPerImage = pattern_height;
    const wgpu::Extent3D size = {pattern_width, pattern_height, 1};
    gpu.queue().WriteTexture(&destination, stored.data(), stored.size(), &layout, &size);

    std::vector<std::uint8_t> pixels;
    std::string error;
    if (!fuail::render::read_rgba8(gpu, texture, pixels, error)) {
        return fail(failure, name + " readback: " + error);
    }
    if (pixels.size() != stored.size()) {
        return fail(failure, name + " readback returned " + std::to_string(pixels.size()) +
                                 " bytes, expected " + std::to_string(stored.size()));
    }
    for (std::uint32_t y = 0; y < pattern_height; ++y) {
        for (std::uint32_t x = 0; x < pattern_width; ++x) {
            for (std::uint32_t c = 0; c < bytes_per_pixel; ++c) {
                const std::uint8_t got =
                    pixels[((std::size_t{y} * pattern_width) + x) * bytes_per_pixel + c];
                if (got != pattern_byte(x, y, c)) {
                    return fail(failure, name + " pixel (" + std::to_string(x) + ", " +
                                             std::to_string(y) + ") channel " + std::to_string(c) +
                                             " is " + std::to_string(got) + ", expected " +
                                             std::to_string(pattern_byte(x, y, c)));
                }
            }
        }
    }
    return true;
}

// What Windows offers without a graphics driver is a software adapter, whatever it calls itself.
bool check_software() {
    using fuail::render::is_software;
    using enum wgpu::AdapterType;
    return is_software(DiscreteGPU, 0x1414, 0x8C) && is_software(CPU, 0, 0) &&
           !is_software(DiscreteGPU, 0x10DE, 0x8C) && !is_software(IntegratedGPU, 0x8086, 0x9A49);
}

} // namespace

int main() {
    if (!check_software()) {
        std::fprintf(stderr, "FAIL: a software adapter is not known as one\n");
        return EXIT_FAILURE;
    }
    fuail::render::Gpu gpu;
    std::string error;
    fuail::render::GpuOptions options;
    // Software adapters are allowed: the result does not depend on the hardware.
    options.allow_fallback_adapter = true;
    const fuail::render::GpuStatus status = gpu.init(options, error);
    if (status == fuail::render::GpuStatus::no_adapter) {
        std::printf("SKIP: no GPU adapter: %s\n", error.c_str());
        return skip_exit_code;
    }
    if (status != fuail::render::GpuStatus::ok) {
        std::fprintf(stderr, "FAIL: device creation: %s\n", error.c_str());
        return EXIT_FAILURE;
    }
    std::printf("adapter: %s\n", gpu.adapter_name().c_str());

    std::string failure;
    const bool passed = check_clear(gpu, failure) &&
                        check_pattern(gpu, wgpu::TextureFormat::RGBA8Unorm, failure) &&
                        check_pattern(gpu, wgpu::TextureFormat::BGRA8Unorm, failure);
    if (!passed) {
        std::fprintf(stderr, "FAIL: %s\n", failure.c_str());
        return EXIT_FAILURE;
    }
    if (const std::vector<std::string> device_errors = gpu.take_errors(); !device_errors.empty()) {
        std::fprintf(stderr, "FAIL: device reported: %s\n", device_errors.front().c_str());
        return EXIT_FAILURE;
    }
    std::printf("PASS: clear, and %ux%u RGBA8 and BGRA8 patterns read back\n", pattern_width,
                pattern_height);
    return EXIT_SUCCESS;
}
