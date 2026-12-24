// The lit 3D view (FR-VIS-01 basic, M2): a body and a garment drawn as triangle meshes with a key,
// a fill and an ambient light, depth and 4x multisampling, into a RenderTarget. Cloth is
// double-sided: its right side and its wrong side take their own colours. Full PBR and sheen are
// M4. The garment's positions are replaced every frame; normals are computed here.
//
// The garment is drawn `garment_pull_m` nearer the eye along each view ray: the same pixels, but it
// wins the depth test against the body up to that far in front of it. The solver keeps cloth
// within its thickness of the body (docs/formats/simulation.md), so a flat triangle of cloth
// across a curved shoulder would otherwise let the skin show through between its corners. At 1 mm
// the bust points still showed through the T-shirt sample's 10 mm triangles; at 2 mm nothing did.
#pragma once

#include <fuail/render/gpu.hpp>
#include <fuail/render/target.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace fuail::render {

struct Point3f {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
};

enum class Layer : std::uint8_t { body, garment };

// A light: the unit direction towards it, world, and its strength.
struct Light {
    Point3f direction{};
    float strength = 0.0F;
};

struct SceneView {
    std::array<float, 16> view_projection{}; // column by column, WebGPU depth 0 to 1
    Point3f eye{};                           // world, where view_projection looks from
    Light key{};
    Light fill{};
    float ambient = 0.0F;
    Colour background{};
};

class SceneRenderer {
public:
    static constexpr std::uint32_t samples = 4;
    static constexpr float garment_pull_m = 2e-3F;

    // Creates the pipeline. False, with `error` set, on failure.
    bool init(const Gpu& gpu, std::string& error);

    // Replaces a layer's mesh; an empty one draws nothing.
    void set_mesh(const Gpu& gpu, Layer layer, std::span<const Point3f> positions,
                  std::span<const std::array<std::uint32_t, 3>> triangles);
    // New positions for a layer's mesh, as many as it has.
    void update_positions(const Gpu& gpu, Layer layer, std::span<const Point3f> positions);
    // The colour of the side facing the way the triangles wind anticlockwise, and of the other.
    void set_colours(Layer layer, const Colour& front, const Colour& back);
    // A colour per vertex for both sides, as an overlay shows a value (FR-VIS-03), one for each
    // of the layer's vertices; empty goes back to the layer's two colours. Kept until the mesh
    // is replaced.
    void set_vertex_colours(const Gpu& gpu, Layer layer, std::span<const Colour> colours);

    // Draws both layers into the target and submits the work.
    void draw(const Gpu& gpu, const RenderTarget& target, const SceneView& view);

private:
    struct Mesh {
        std::vector<std::array<std::uint32_t, 3>> triangles{};
        std::vector<float> vertices{}; // position, normal and colour, 9 floats each
        wgpu::Buffer vertex_buffer{};
        wgpu::Buffer index_buffer{};
        wgpu::Buffer uniforms{};
        wgpu::BindGroup bind_group{};
        Colour front{};
        Colour back{};
        bool per_vertex = false; // the vertices' own colours, not front and back
    };

    void upload(const Gpu& gpu, Mesh& mesh, std::span<const Point3f> positions) const;
    void resize(const Gpu& gpu, std::uint32_t width, std::uint32_t height);

    wgpu::RenderPipeline pipeline_{};
    std::array<Mesh, 2> meshes_{};
    wgpu::Texture colour_{};
    wgpu::Texture depth_{};
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
};

} // namespace fuail::render
