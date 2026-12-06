#include <fuail/render/target.hpp>

#include <cstddef>
#include <cstring>
#include <string_view>
#include <utility>

namespace fuail::render {

void RenderTarget::resize(const Gpu& gpu, std::uint32_t width, std::uint32_t height) {
    if (width == width_ && height == height_) {
        return;
    }
    width_ = width;
    height_ = height;
    texture_ = nullptr;
    view_ = nullptr;
    if (width == 0 || height == 0) {
        return;
    }
    wgpu::TextureDescriptor descriptor;
    descriptor.label = "fuail render target";
    descriptor.size = {width, height, 1};
    descriptor.format = format;
    descriptor.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding |
                       wgpu::TextureUsage::CopySrc;
    texture_ = gpu.device().CreateTexture(&descriptor);
    view_ = texture_.CreateView();
}

void clear(const Gpu& gpu, const wgpu::TextureView& view, const Colour& colour) {
    wgpu::RenderPassColorAttachment attachment;
    attachment.view = view;
    attachment.loadOp = wgpu::LoadOp::Clear;
    attachment.storeOp = wgpu::StoreOp::Store;
    attachment.clearValue = {colour.r, colour.g, colour.b, colour.a};

    wgpu::RenderPassDescriptor pass_descriptor;
    pass_descriptor.colorAttachmentCount = 1;
    pass_descriptor.colorAttachments = &attachment;

    const wgpu::CommandEncoder encoder = gpu.device().CreateCommandEncoder();
    encoder.BeginRenderPass(&pass_descriptor).End();
    const wgpu::CommandBuffer commands = encoder.Finish();
    gpu.queue().Submit(1, &commands);
}

bool read_rgba8(const Gpu& gpu, const wgpu::Texture& texture, std::vector<std::uint8_t>& pixels,
                std::string& error) {
    const wgpu::TextureFormat format = texture.GetFormat();
    if (format != wgpu::TextureFormat::RGBA8Unorm && format != wgpu::TextureFormat::BGRA8Unorm) {
        error = "readback supports only RGBA8Unorm and BGRA8Unorm textures";
        return false;
    }
    constexpr std::uint32_t bytes_per_pixel = 4;
    // Buffer rows must be a multiple of 256 bytes for texture-to-buffer copies.
    constexpr std::uint32_t row_alignment = 256;
    const std::uint32_t width = texture.GetWidth();
    const std::uint32_t height = texture.GetHeight();
    const std::uint32_t row_bytes = width * bytes_per_pixel;
    const std::uint32_t padded_row_bytes =
        (row_bytes + row_alignment - 1) / row_alignment * row_alignment;
    const std::uint64_t buffer_size = std::uint64_t{padded_row_bytes} * height;

    wgpu::BufferDescriptor buffer_descriptor;
    buffer_descriptor.label = "fuail readback";
    buffer_descriptor.size = buffer_size;
    buffer_descriptor.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead;
    const wgpu::Buffer buffer = gpu.device().CreateBuffer(&buffer_descriptor);

    wgpu::TexelCopyTextureInfo source;
    source.texture = texture;
    wgpu::TexelCopyBufferInfo destination;
    destination.buffer = buffer;
    destination.layout.bytesPerRow = padded_row_bytes;
    destination.layout.rowsPerImage = height;
    const wgpu::Extent3D size = {width, height, 1};

    // A copy that fails validation would otherwise leave the buffer zeroed and look like a black
    // image, so catch it here.
    gpu.device().PushErrorScope(wgpu::ErrorFilter::Validation);
    const wgpu::CommandEncoder encoder = gpu.device().CreateCommandEncoder();
    encoder.CopyTextureToBuffer(&source, &destination, &size);
    const wgpu::CommandBuffer commands = encoder.Finish();
    gpu.queue().Submit(1, &commands);
    bool copy_failed = true;
    std::string copy_message;
    const wgpu::Future scope = gpu.device().PopErrorScope(
        wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::PopErrorScopeStatus result, wgpu::ErrorType type, wgpu::StringView text) {
            copy_failed =
                result != wgpu::PopErrorScopeStatus::Success || type != wgpu::ErrorType::NoError;
            copy_message = std::string(std::string_view(text));
        });
    if (!gpu.wait(scope, error)) {
        return false;
    }
    if (copy_failed) {
        error = "the copy to the readback buffer failed: " + copy_message;
        return false;
    }

    wgpu::MapAsyncStatus status = wgpu::MapAsyncStatus::Error;
    std::string message;
    const wgpu::Future future =
        buffer.MapAsync(wgpu::MapMode::Read, 0, buffer_size, wgpu::CallbackMode::WaitAnyOnly,
                        [&](wgpu::MapAsyncStatus result, wgpu::StringView text) {
                            status = result;
                            message = std::string(std::string_view(text));
                        });
    if (!gpu.wait(future, error)) {
        return false;
    }
    if (status != wgpu::MapAsyncStatus::Success) {
        error = "could not map the readback buffer: " + message;
        return false;
    }

    const auto* mapped =
        static_cast<const std::uint8_t*>(buffer.GetConstMappedRange(0, buffer_size));
    if (mapped == nullptr) {
        error = "the readback buffer has no mapped memory";
        return false;
    }
    pixels.resize(std::size_t{row_bytes} * height);
    for (std::uint32_t y = 0; y < height; ++y) {
        std::memcpy(pixels.data() + std::size_t{y} * row_bytes,
                    mapped + std::size_t{y} * padded_row_bytes, row_bytes);
    }
    buffer.Unmap();
    if (format == wgpu::TextureFormat::BGRA8Unorm) {
        for (std::size_t i = 0; i < pixels.size(); i += bytes_per_pixel) {
            std::swap(pixels[i], pixels[i + 2]);
        }
    }
    return true;
}

} // namespace fuail::render
