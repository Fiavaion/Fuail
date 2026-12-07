// Offscreen colour targets, clearing, and readback to CPU memory.
#pragma once

#include <fuail/render/gpu.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace fuail::render {

// A colour with components in 0..1, stored as is (no sRGB conversion).
struct Colour {
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    double a = 1.0;
};

// An RGBA8 colour texture a viewport can render into, sample from and read back.
class RenderTarget {
public:
    static constexpr wgpu::TextureFormat format = wgpu::TextureFormat::RGBA8Unorm;

    // Recreates the texture when the size changes. A zero width or height releases it.
    void resize(const Gpu& gpu, std::uint32_t width, std::uint32_t height);

    [[nodiscard]] bool valid() const { return texture_ != nullptr; }
    [[nodiscard]] std::uint32_t width() const { return width_; }
    [[nodiscard]] std::uint32_t height() const { return height_; }
    [[nodiscard]] const wgpu::Texture& texture() const { return texture_; }
    [[nodiscard]] const wgpu::TextureView& view() const { return view_; }

private:
    wgpu::Texture texture_;
    wgpu::TextureView view_;
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
};

// Fills `view` with `colour` and submits the work.
void clear(const Gpu& gpu, const wgpu::TextureView& view, const Colour& colour);

// Copies a 2D RGBA8Unorm or BGRA8Unorm texture (created with CopySrc usage) into `pixels` as
// tightly packed RGBA8 rows, top row first. False (with `error` set) on failure.
bool read_rgba8(const Gpu& gpu, const wgpu::Texture& texture, std::vector<std::uint8_t>& pixels,
                std::string& error);

} // namespace fuail::render
