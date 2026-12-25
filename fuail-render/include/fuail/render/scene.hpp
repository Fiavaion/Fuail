// The 3D view (FR-VIS-01, 02, 04; ADR 0011): a body and a garment lit by an environment, with
// depth, a shadow and 4x multisampling, into a RenderTarget. Materials follow glTF 2.0's
// metallic-roughness model without metal, with the Charlie sheen of KHR_materials_sheen, so that
// the window shows what the .glb export describes. Cloth has two sides, each with its own colour,
// and its thickness. The garment's positions are replaced every frame; normals are computed here.
//
// The garment is drawn `garment_pull_m` nearer the eye along each view ray: the same pixels, but it
// wins the depth test against the body up to that far in front of it. The solver keeps cloth
// within its thickness of the body (docs/formats/simulation.md), so a flat triangle of cloth
// across a curved shoulder would otherwise let the skin show through between its corners. At 1 mm
// the bust points still showed through the T-shirt sample's 10 mm triangles; at 2 mm nothing did.
#pragma once

#include <fuail/core/image.hpp>
#include <fuail/render/environment.hpp>
#include <fuail/render/gpu.hpp>
#include <fuail/render/target.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fuail::render {

// The floor casts no shadow, and may reach far beyond what does.
enum class Layer : std::uint8_t { body, garment, floor };
inline constexpr std::size_t layer_count = 3;

// Colours as a screen shows them (sRGB).
struct Material {
    Colour front{};
    Colour back{};
    Colour sheen{0.0, 0.0, 0.0, 1.0};
    float sheen_roughness = 0.5F;
    float roughness = 0.8F;
    float opacity = 1.0F;
    std::shared_ptr<const Image> texture{};    // multiplies the colours; repeats
    std::shared_ptr<const Image> normal_map{}; // tangent space, +Y up the image, as in glTF
    bool lit = true; // false: the colours as they are, as the pattern window shows a print
};

// A run of a mesh's triangles drawn in one of the layer's materials.
struct Part {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t material = 0;
};

// A free edge of cloth, from a to b as its triangle winds, and that triangle's part.
struct FreeEdge {
    std::uint32_t a = 0;
    std::uint32_t b = 0;
    std::uint32_t part = 0;
};

// A mesh and what may come with it; every array but the first two may be empty.
struct MeshData {
    std::span<const Point3f> positions;
    std::span<const std::array<std::uint32_t, 3>> triangles;
    std::span<const Part> parts;                 // empty: all of it, in material 0
    std::span<const std::array<float, 2>> print; // per vertex: across the image and up it, in
                                                 // widths of the image
    std::span<const std::uint32_t> joined;       // per vertex, the first of those sewn to it: they
                                                 // share a normal
    std::span<const float> thickness;            // per vertex, m; without it cloth is a surface
    std::span<const FreeEdge> free_edges;        // closed with a strip when it has a thickness
};

struct SceneView {
    std::array<float, 16> view_projection{}; // column by column, WebGPU depth 0 to 1
    Point3f eye{};                           // world, where view_projection looks from
    // How far the environment is turned about the vertical, radians: anticlockwise from above.
    float environment_turn = 0.0F;
    Colour above{}; // the background at the top of the view, and at the bottom; written as is
    Colour below{};
    bool transparent = false; // no background: alpha 0 behind, colours premultiplied
};

// A texture of an image and its smaller copies; `colour` when a shader is to read it as light. One
// larger than the graphics card takes is halved to fit.
[[nodiscard]] wgpu::TextureView image_view(const Gpu& gpu, const Image& image, bool colour);

class SceneRenderer {
public:
    static constexpr std::uint32_t samples = 4;
    static constexpr float garment_pull_m = 2e-3F;

    // Creates the pipelines and lights the studio. False, with `error` set, on failure.
    bool init(const Gpu& gpu, std::string& error);

    void set_environment(const Gpu& gpu, Environment environment);
    // Replaces a layer's mesh; an empty one draws nothing.
    void set_mesh(const Gpu& gpu, Layer layer, const MeshData& data);
    // New positions for a layer's mesh, as many as it has.
    void update_positions(const Gpu& gpu, Layer layer, std::span<const Point3f> positions);
    // The materials the layer's parts name; a part naming none that exists takes the last.
    void set_materials(const Gpu& gpu, Layer layer, std::span<const Material> materials);
    // A colour per vertex for both sides, as an overlay shows a value (FR-VIS-03), one for each
    // of the layer's vertices, linear, lit plainly from the eye; empty goes back to the materials.
    // Kept until the mesh is replaced.
    void set_vertex_colours(const Gpu& gpu, Layer layer, std::span<const Colour> colours);

    // Draws the layers into the target and submits the work.
    void draw(const Gpu& gpu, const RenderTarget& target, const SceneView& view);

private:
    struct Surface { // a material on the GPU
        wgpu::Buffer uniforms{};
        wgpu::BindGroup bind_group{};
        bool see_through = false;
        bool lit = true;
    };
    // The indices of a part: its triangles, then, on thick cloth, the same again for its wrong side
    // and the strips along its free edges. See-through cloth draws only the first.
    struct Range {
        std::uint32_t first = 0;
        std::uint32_t surface = 0;
        std::uint32_t all = 0;
        std::uint32_t material = 0;
    };
    struct Mesh {
        std::size_t points = 0; // vertices given; the buffer holds each twice for thick cloth
        std::vector<std::array<std::uint32_t, 3>> triangles{};
        std::vector<std::uint32_t> joined{};
        std::vector<float> thickness{};
        std::vector<Range> ranges{};
        std::vector<float> vertices{};
        std::uint32_t index_count = 0;
        wgpu::Buffer vertex_buffer{};
        wgpu::Buffer index_buffer{};
        std::vector<Surface> surfaces{};
        bool per_vertex = false; // the vertices' own colours, not the materials
        Point3f low{};
        Point3f high{};
    };

    void upload(const Gpu& gpu, Mesh& mesh, std::span<const Point3f> positions) const;
    void resize(const Gpu& gpu, std::uint32_t width, std::uint32_t height);

    wgpu::RenderPipeline backdrop_{};
    wgpu::RenderPipeline opaque_{};
    wgpu::RenderPipeline far_side_{}; // of see-through cloth, drawn first
    wgpu::RenderPipeline near_side_{};
    wgpu::RenderPipeline shadow_{};
    wgpu::BindGroupLayout frame_layout_{};
    wgpu::BindGroupLayout material_layout_{};
    wgpu::BindGroupLayout light_layout_{};
    wgpu::Sampler repeat_{};
    wgpu::Sampler around_{};
    wgpu::Sampler compare_{};
    wgpu::TextureView blank_{};
    wgpu::TextureView shadow_map_{};
    wgpu::Buffer frame_uniforms_{};
    wgpu::Buffer light_uniforms_{};
    wgpu::BindGroup frame_group_{};
    wgpu::BindGroup light_group_{};
    std::array<Point3f, 9> diffuse_{};
    KeyLight key_{};
    std::array<Mesh, layer_count> meshes_{};
    wgpu::Texture colour_{};
    wgpu::Texture depth_{};
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
};

} // namespace fuail::render
