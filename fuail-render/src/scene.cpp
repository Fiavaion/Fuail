#include <fuail/render/scene.hpp>

#include <cstddef>

namespace fuail::render {

namespace {

constexpr wgpu::TextureFormat depth_format = wgpu::TextureFormat::Depth32Float;
constexpr std::size_t floats_per_vertex = 9;
constexpr std::size_t colour_offset = 6;

// Lighting is worked out on linear colours and written gamma-encoded, as the UI's colours are
// (the target is not an sRGB format). A side facing away from the viewer is its wrong side: it
// takes the back colour and the flipped normal. With per-vertex colours (an overlay), both sides
// take the vertex's colour.
constexpr const char* shader = R"(
struct Uniforms {
    view_projection: mat4x4f,
    key: vec4f,   // xyz towards the light, w strength
    fill: vec4f,
    front: vec4f, // rgb, w the ambient light
    back: vec4f,
    eye: vec4f,   // xyz the eye, w how far to draw this mesh nearer it
    mode: vec4f,  // x 1 for the vertices' own colours
};
@group(0) @binding(0) var<uniform> u: Uniforms;

struct Varyings {
    @builtin(position) position: vec4f,
    @location(0) normal: vec3f,
    @location(1) colour: vec3f,
};

@vertex fn vs(@location(0) position: vec3f, @location(1) normal: vec3f,
              @location(2) colour: vec3f) -> Varyings {
    var out: Varyings;
    let to_eye = u.eye.xyz - position;
    let len = length(to_eye);
    let pulled = position + select(vec3f(0.0), (u.eye.w / len) * to_eye, len > u.eye.w);
    out.position = u.view_projection * vec4f(pulled, 1.0);
    out.normal = normal;
    out.colour = colour;
    return out;
}

@fragment fn fs(in: Varyings, @builtin(front_facing) front: bool) -> @location(0) vec4f {
    let len = length(in.normal);
    var n = select(vec3f(0.0, 0.0, 1.0), in.normal / len, len > 1e-12);
    var base = u.front.rgb;
    if (!front) {
        n = -n;
        base = u.back.rgb;
    }
    if (u.mode.x > 0.5) {
        base = in.colour;
    }
    let light = u.front.w + u.key.w * max(dot(n, u.key.xyz), 0.0) +
                u.fill.w * max(dot(n, u.fill.xyz), 0.0);
    return vec4f(pow(base * light, vec3f(1.0 / 2.2)), 1.0);
}
)";

struct Uniforms {
    std::array<float, 16> view_projection{};
    std::array<float, 4> key{};
    std::array<float, 4> fill{};
    std::array<float, 4> front{};
    std::array<float, 4> back{};
    std::array<float, 4> eye{};
    std::array<float, 4> mode{};
};

std::array<float, 4> light(const Light& l) {
    return {l.direction.x, l.direction.y, l.direction.z, l.strength};
}

std::array<float, 4> colour(const Colour& c, float w) {
    return {static_cast<float>(c.r), static_cast<float>(c.g), static_cast<float>(c.b), w};
}

wgpu::Texture attachment(const Gpu& gpu, wgpu::TextureFormat format, std::uint32_t width,
                         std::uint32_t height) {
    wgpu::TextureDescriptor descriptor;
    descriptor.size = {width, height, 1};
    descriptor.format = format;
    descriptor.sampleCount = SceneRenderer::samples;
    descriptor.usage = wgpu::TextureUsage::RenderAttachment;
    return gpu.device().CreateTexture(&descriptor);
}

} // namespace

bool SceneRenderer::init(const Gpu& gpu, std::string& error) {
    wgpu::ShaderSourceWGSL wgsl;
    wgsl.code = shader;
    wgpu::ShaderModuleDescriptor module_descriptor;
    module_descriptor.nextInChain = &wgsl;
    module_descriptor.label = "fuail scene shader";
    gpu.device().PushErrorScope(wgpu::ErrorFilter::Validation);
    const wgpu::ShaderModule module = gpu.device().CreateShaderModule(&module_descriptor);

    // Position, normal, then colour.
    const std::array<wgpu::VertexAttribute, 3> attributes{
        wgpu::VertexAttribute{
            .format = wgpu::VertexFormat::Float32x3, .offset = 0, .shaderLocation = 0},
        wgpu::VertexAttribute{.format = wgpu::VertexFormat::Float32x3,
                              .offset = 3 * sizeof(float),
                              .shaderLocation = 1},
        wgpu::VertexAttribute{.format = wgpu::VertexFormat::Float32x3,
                              .offset = colour_offset * sizeof(float),
                              .shaderLocation = 2}};
    wgpu::VertexBufferLayout vertex_layout;
    vertex_layout.arrayStride = floats_per_vertex * sizeof(float);
    vertex_layout.attributeCount = attributes.size();
    vertex_layout.attributes = attributes.data();

    wgpu::ColorTargetState target;
    target.format = RenderTarget::format;
    wgpu::FragmentState fragment;
    fragment.module = module;
    fragment.entryPoint = "fs";
    fragment.targetCount = 1;
    fragment.targets = &target;

    wgpu::DepthStencilState depth;
    depth.format = depth_format;
    depth.depthWriteEnabled = wgpu::OptionalBool::True;
    depth.depthCompare = wgpu::CompareFunction::Less;

    wgpu::RenderPipelineDescriptor descriptor;
    descriptor.label = "fuail scene";
    descriptor.vertex.module = module;
    descriptor.vertex.entryPoint = "vs";
    descriptor.vertex.bufferCount = 1;
    descriptor.vertex.buffers = &vertex_layout;
    descriptor.fragment = &fragment;
    descriptor.primitive.topology = wgpu::PrimitiveTopology::TriangleList;
    descriptor.primitive.frontFace = wgpu::FrontFace::CCW;
    descriptor.primitive.cullMode = wgpu::CullMode::None; // cloth has two sides
    descriptor.depthStencil = &depth;
    descriptor.multisample.count = samples;
    pipeline_ = gpu.device().CreateRenderPipeline(&descriptor);

    for (Mesh& mesh : meshes_) {
        wgpu::BufferDescriptor buffer;
        buffer.size = sizeof(Uniforms);
        buffer.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst;
        mesh.uniforms = gpu.device().CreateBuffer(&buffer);
        wgpu::BindGroupEntry entry;
        entry.binding = 0;
        entry.buffer = mesh.uniforms;
        entry.size = sizeof(Uniforms);
        wgpu::BindGroupDescriptor group;
        group.layout = pipeline_.GetBindGroupLayout(0);
        group.entryCount = 1;
        group.entries = &entry;
        mesh.bind_group = gpu.device().CreateBindGroup(&group);
    }

    bool failed = true;
    const wgpu::Future scope = gpu.device().PopErrorScope(
        wgpu::CallbackMode::WaitAnyOnly,
        [&](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView text) {
            failed =
                status != wgpu::PopErrorScopeStatus::Success || type != wgpu::ErrorType::NoError;
            error = std::string(std::string_view(text));
        });
    if (!gpu.wait(scope, error)) {
        return false;
    }
    return !failed;
}

void SceneRenderer::set_mesh(const Gpu& gpu, Layer layer, std::span<const Point3f> positions,
                             std::span<const std::array<std::uint32_t, 3>> triangles) {
    Mesh& mesh = meshes_.at(static_cast<std::size_t>(layer));
    mesh.triangles.assign(triangles.begin(), triangles.end());
    mesh.vertices.assign(positions.size() * floats_per_vertex, 0.0F);
    mesh.per_vertex = false;
    mesh.vertex_buffer = nullptr;
    mesh.index_buffer = nullptr;
    if (positions.empty() || triangles.empty()) {
        mesh.triangles.clear();
        return;
    }
    wgpu::BufferDescriptor vertex;
    vertex.label = "fuail scene vertices";
    vertex.size = mesh.vertices.size() * sizeof(float);
    vertex.usage = wgpu::BufferUsage::Vertex | wgpu::BufferUsage::CopyDst;
    mesh.vertex_buffer = gpu.device().CreateBuffer(&vertex);
    wgpu::BufferDescriptor index;
    index.label = "fuail scene indices";
    index.size = mesh.triangles.size() * sizeof(mesh.triangles[0]);
    index.usage = wgpu::BufferUsage::Index | wgpu::BufferUsage::CopyDst;
    mesh.index_buffer = gpu.device().CreateBuffer(&index);
    gpu.queue().WriteBuffer(mesh.index_buffer, 0, mesh.triangles.data(), index.size);
    upload(gpu, mesh, positions);
}

void SceneRenderer::update_positions(const Gpu& gpu, Layer layer,
                                     std::span<const Point3f> positions) {
    Mesh& mesh = meshes_.at(static_cast<std::size_t>(layer));
    if (mesh.vertex_buffer != nullptr &&
        positions.size() * floats_per_vertex == mesh.vertices.size()) {
        upload(gpu, mesh, positions);
    }
}

void SceneRenderer::set_colours(Layer layer, const Colour& front, const Colour& back) {
    Mesh& mesh = meshes_.at(static_cast<std::size_t>(layer));
    mesh.front = front;
    mesh.back = back;
}

void SceneRenderer::set_vertex_colours(const Gpu& gpu, Layer layer,
                                       std::span<const Colour> colours) {
    Mesh& mesh = meshes_.at(static_cast<std::size_t>(layer));
    const std::size_t n = mesh.vertices.size() / floats_per_vertex;
    mesh.per_vertex = !colours.empty() && colours.size() == n && mesh.vertex_buffer != nullptr;
    if (!mesh.per_vertex) {
        return;
    }
    for (std::size_t i = 0; i < n; ++i) {
        float* out = &mesh.vertices[i * floats_per_vertex + colour_offset];
        out[0] = static_cast<float>(colours[i].r);
        out[1] = static_cast<float>(colours[i].g);
        out[2] = static_cast<float>(colours[i].b);
    }
    gpu.queue().WriteBuffer(mesh.vertex_buffer, 0, mesh.vertices.data(),
                            mesh.vertices.size() * sizeof(float));
}

// Positions and area-weighted vertex normals, interleaved with the colours already there.
void SceneRenderer::upload(const Gpu& gpu, Mesh& mesh, std::span<const Point3f> positions) const {
    std::vector<float>& v = mesh.vertices;
    for (std::size_t i = 0; i < positions.size(); ++i) {
        float* out = &v[i * floats_per_vertex];
        out[0] = positions[i].x;
        out[1] = positions[i].y;
        out[2] = positions[i].z;
        out[3] = out[4] = out[5] = 0.0F;
    }
    for (const std::array<std::uint32_t, 3>& t : mesh.triangles) {
        const Point3f& a = positions[t[0]];
        const Point3f& b = positions[t[1]];
        const Point3f& c = positions[t[2]];
        const float ux = b.x - a.x;
        const float uy = b.y - a.y;
        const float uz = b.z - a.z;
        const float wx = c.x - a.x;
        const float wy = c.y - a.y;
        const float wz = c.z - a.z;
        const float nx = uy * wz - uz * wy;
        const float ny = uz * wx - ux * wz;
        const float nz = ux * wy - uy * wx;
        for (const std::uint32_t corner : t) {
            float* out = &v[corner * floats_per_vertex];
            out[3] += nx;
            out[4] += ny;
            out[5] += nz;
        }
    }
    gpu.queue().WriteBuffer(mesh.vertex_buffer, 0, v.data(), v.size() * sizeof(float));
}

void SceneRenderer::resize(const Gpu& gpu, std::uint32_t width, std::uint32_t height) {
    if (width == width_ && height == height_ && colour_ != nullptr) {
        return;
    }
    width_ = width;
    height_ = height;
    colour_ = attachment(gpu, RenderTarget::format, width, height);
    depth_ = attachment(gpu, depth_format, width, height);
}

void SceneRenderer::draw(const Gpu& gpu, const RenderTarget& target, const SceneView& view) {
    if (!target.valid()) {
        return;
    }
    resize(gpu, target.width(), target.height());
    for (std::size_t layer = 0; layer < meshes_.size(); ++layer) {
        const Mesh& mesh = meshes_[layer];
        Uniforms u;
        u.view_projection = view.view_projection;
        u.key = light(view.key);
        u.fill = light(view.fill);
        u.front = colour(mesh.front, view.ambient);
        u.back = colour(mesh.back, 0.0F);
        u.eye = {view.eye.x, view.eye.y, view.eye.z,
                 layer == static_cast<std::size_t>(Layer::garment) ? garment_pull_m : 0.0F};
        u.mode = {mesh.per_vertex ? 1.0F : 0.0F, 0.0F, 0.0F, 0.0F};
        gpu.queue().WriteBuffer(mesh.uniforms, 0, &u, sizeof(u));
    }

    wgpu::RenderPassColorAttachment colour_attachment;
    colour_attachment.view = colour_.CreateView();
    colour_attachment.resolveTarget = target.view();
    colour_attachment.loadOp = wgpu::LoadOp::Clear;
    colour_attachment.storeOp = wgpu::StoreOp::Discard;
    colour_attachment.clearValue = {view.background.r, view.background.g, view.background.b,
                                    view.background.a};
    wgpu::RenderPassDepthStencilAttachment depth_attachment;
    depth_attachment.view = depth_.CreateView();
    depth_attachment.depthLoadOp = wgpu::LoadOp::Clear;
    depth_attachment.depthStoreOp = wgpu::StoreOp::Discard;
    depth_attachment.depthClearValue = 1.0F;
    wgpu::RenderPassDescriptor pass_descriptor;
    pass_descriptor.colorAttachmentCount = 1;
    pass_descriptor.colorAttachments = &colour_attachment;
    pass_descriptor.depthStencilAttachment = &depth_attachment;

    const wgpu::CommandEncoder encoder = gpu.device().CreateCommandEncoder();
    const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&pass_descriptor);
    pass.SetPipeline(pipeline_);
    for (const Mesh& mesh : meshes_) {
        if (mesh.index_buffer == nullptr) {
            continue;
        }
        pass.SetBindGroup(0, mesh.bind_group);
        pass.SetVertexBuffer(0, mesh.vertex_buffer);
        pass.SetIndexBuffer(mesh.index_buffer, wgpu::IndexFormat::Uint32);
        pass.DrawIndexed(static_cast<std::uint32_t>(mesh.triangles.size() * 3));
    }
    pass.End();
    const wgpu::CommandBuffer commands = encoder.Finish();
    gpu.queue().Submit(1, &commands);
}

} // namespace fuail::render
