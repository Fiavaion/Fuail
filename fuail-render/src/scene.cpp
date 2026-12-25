#include <fuail/render/scene.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace fuail::render {

namespace {

constexpr wgpu::TextureFormat depth_format = wgpu::TextureFormat::Depth32Float;
constexpr std::uint32_t shadow_size = 2048;
constexpr std::size_t floats_per_vertex = 11; // position, normal, colour, print
constexpr std::size_t colour_offset = 6;
constexpr std::size_t print_offset = 9;
constexpr std::size_t table_size = 16;

constexpr const char* shader = R"(
struct Frame {
    view_projection: mat4x4f,
    light: mat4x4f,        // world to the shadow map: 0 to 1 across, up and deep
    eye: vec4f,
    key: vec4f,            // towards the light; w a shadow texel's width, m
    key_colour: vec4f,
    turn: vec4f,           // cosine and sine of the environment's turn; z the roughest level
    diffuse: array<vec4f, 9>,
    above: vec4f,
    below: vec4f,
};
struct Material {
    front: vec4f,          // rgb; w the opacity
    back: vec4f,           // rgb; w the roughness
    sheen: vec4f,          // rgb; w its roughness
    maps: vec4f,           // width over height of the print and the normal map, 0 without one;
                           // z how far to draw the cloth nearer the eye;
                           // w 1 for vertex colours, -1 for the colours unlit
    reflect: array<vec4f, 16>, // by the cosine to the eye: x and y the scale and bias of the
                               // reflectance at normal incidence, z the sheen's albedo
};
@group(0) @binding(0) var<uniform> frame: Frame;
@group(0) @binding(1) var reflection_map: texture_2d<f32>;
@group(0) @binding(2) var around: sampler;
@group(0) @binding(3) var shadow_map: texture_depth_2d;
@group(0) @binding(4) var shadow_compare: sampler_comparison;
@group(1) @binding(0) var<uniform> material: Material;
@group(1) @binding(1) var repeat: sampler;
@group(1) @binding(2) var print_map: texture_2d<f32>;
@group(1) @binding(3) var normal_map: texture_2d<f32>;

const pi = 3.14159265;

struct Varyings {
    @builtin(position) position: vec4f,
    @location(0) normal: vec3f,
    @location(1) colour: vec3f,
    @location(2) print: vec2f,
    @location(3) world: vec3f,
};

@vertex fn vs(@location(0) position: vec3f, @location(1) normal: vec3f,
              @location(2) colour: vec3f, @location(3) print: vec2f) -> Varyings {
    var out: Varyings;
    let to_eye = frame.eye.xyz - position;
    let len = length(to_eye);
    let pull = material.maps.z;
    let pulled = position + select(vec3f(0.0), (pull / len) * to_eye, len > pull);
    out.position = frame.view_projection * vec4f(pulled, 1.0);
    out.normal = normal;
    out.colour = colour;
    out.print = print;
    out.world = position;
    return out;
}

fn encode(c: vec3f) -> vec3f {
    let x = clamp(c, vec3f(0.0), vec3f(1.0));
    return select(1.055 * pow(x, vec3f(1.0 / 2.4)) - 0.055, 12.92 * x, x < vec3f(0.0031308));
}

// Light brighter than the screen: colours to 0.8 stay as they are, the rest is rolled off to
// white (as Khronos's neutral tone mapper does).
fn roll_off(c: vec3f) -> vec3f {
    let peak = max(c.r, max(c.g, c.b));
    if (peak < 0.8) {
        return c;
    }
    let to = 1.0 - 0.04 / (peak - 0.6);
    let grey = 1.0 - 1.0 / (0.15 * (peak - to) + 1.0);
    return mix(c * (to / peak), vec3f(to), grey);
}

fn in_environment(d: vec3f) -> vec3f {
    return vec3f(d.x * frame.turn.x - d.z * frame.turn.y, d.y,
                 d.x * frame.turn.y + d.z * frame.turn.x);
}

fn diffuse_light(world: vec3f) -> vec3f {
    let n = in_environment(world);
    let d = &frame.diffuse;
    let sum = 0.282095 * d[0].rgb + 0.488603 * (n.y * d[1].rgb + n.z * d[2].rgb + n.x * d[3].rgb) +
              1.092548 * (n.x * n.y * d[4].rgb + n.y * n.z * d[5].rgb + n.x * n.z * d[7].rgb) +
              0.315392 * (3.0 * n.z * n.z - 1.0) * d[6].rgb +
              0.546274 * (n.x * n.x - n.y * n.y) * d[8].rgb;
    return max(sum, vec3f(0.0));
}

fn reflected(world: vec3f, roughness: f32) -> vec3f {
    let d = in_environment(world);
    let at = vec2f(atan2(d.x, -d.z) / (2.0 * pi), acos(clamp(d.y, -1.0, 1.0)) / pi);
    return textureSampleLevel(reflection_map, around, at, roughness * frame.turn.z).rgb;
}

// The share of the key light that reaches a point: 25 taps over 6 texels.
fn lit(world: vec3f, n: vec3f) -> f32 {
    let p = frame.light * vec4f(world + 3.0 * frame.key.w * n, 1.0);
    // Beyond the box of what casts a shadow, a point is still behind it.
    let deep = min(p.z - 0.0005, 1.0);
    var sum = 0.0;
    for (var i = -2; i <= 2; i++) {
        for (var j = -2; j <= 2; j++) {
            sum += textureSampleCompareLevel(shadow_map, shadow_compare,
                                             p.xy + vec2f(f32(i), f32(j)) * (1.5 / 2048.0),
                                             deep);
        }
    }
    return sum / 25.0;
}

@fragment fn fs(in: Varyings, @builtin(front_facing) front: bool) -> @location(0) vec4f {
    let print = textureSample(print_map, repeat, vec2f(in.print.x, -in.print.y * material.maps.x));
    let bump = textureSample(normal_map, repeat, vec2f(in.print.x, -in.print.y * material.maps.y));
    // How the world moves with the print, for the normal map.
    let px = dpdx(in.world);
    let py = dpdy(in.world);
    let ux = dpdx(in.print);
    let uy = dpdy(in.print);

    let len = length(in.normal);
    var n = select(vec3f(0.0, 0.0, 1.0), in.normal / len, len > 1e-12);
    let v = normalize(frame.eye.xyz - in.world);
    if (material.maps.y > 0.0) {
        let across = cross(py, n);
        let along = cross(n, px);
        let t = across * ux.x + along * uy.x;
        let b = across * ux.y + along * uy.y;
        let size = max(dot(t, t), dot(b, b));
        if (size > 0.0) {
            // The two crosses share the sign of the face's turn on screen.
            let hand = sign(dot(cross(px, py), n));
            let m = 2.0 * bump.xyz - 1.0;
            n = normalize(hand * inverseSqrt(size) * (t * m.x + b * m.y) + n * m.z);
        }
    }
    // A side facing away from the eye is the wrong side.
    var base = material.front.rgb;
    if (!front) {
        n = -n;
        base = material.back.rgb;
    }
    let nv = clamp(dot(n, v), 0.001, 1.0);
    if (material.maps.w > 0.5) {
        return vec4f(encode(in.colour * (0.45 + 0.55 * nv)), 1.0);
    }
    var alpha = material.front.w;
    if (material.maps.x > 0.0) {
        base *= print.rgb;
        alpha *= print.a;
    }
    if (material.maps.w < -0.5) {
        return vec4f(encode(base) * alpha, alpha);
    }

    let row = nv * 15.0;
    let low = u32(row);
    let table = mix(material.reflect[low], material.reflect[min(low + 1u, 15u)], fract(row));
    let roughness = material.back.w;
    let ambient = diffuse_light(n);
    var body = base * ambient +
               (0.04 * table.x + table.y) * reflected(reflect(-v, n), roughness);
    var glow = material.sheen.rgb * table.z * ambient;

    let l = frame.key.xyz;
    let nl = dot(n, l);
    if (nl > 0.0) {
        let light = frame.key_colour.rgb * nl * lit(in.world, n);
        let h = normalize(l + v);
        let nh = clamp(dot(n, h), 0.0, 1.0);
        let vh = clamp(dot(v, h), 0.0, 1.0);
        let a2 = pow(roughness, 4.0);
        let lobe = nh * nh * (a2 - 1.0) + 1.0;
        let spread = a2 / (lobe * lobe); // D, by pi
        let seen = 0.5 / (nl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(nl * nl * (1.0 - a2) + a2));
        let fresnel = 0.04 + 0.96 * pow(1.0 - vh, 5.0);
        body += light * (base + spread * seen * fresnel);
        let fibre = 1.0 / (material.sheen.w * material.sheen.w);
        let sheen = 0.5 * (2.0 + fibre) * pow(max(1.0 - nh * nh, 0.0), 0.5 * fibre); // D, by pi
        glow += light * material.sheen.rgb * sheen / (4.0 * (nl + nv - nl * nv));
    }
    let taken = max(material.sheen.r, max(material.sheen.g, material.sheen.b)) * table.z;
    return vec4f(encode(roll_off(body * (1.0 - taken) + glow)) * alpha, alpha);
}

struct Backdrop {
    @builtin(position) position: vec4f,
    @location(0) up: f32,
};
@vertex fn backdrop_vs(@builtin(vertex_index) i: u32) -> Backdrop {
    let p = vec2f(select(-1.0, 3.0, i == 1u), select(-1.0, 3.0, i == 2u));
    return Backdrop(vec4f(p, 1.0, 1.0), 0.5 * p.y + 0.5);
}
@fragment fn backdrop_fs(in: Backdrop) -> @location(0) vec4f {
    // A third of a level of noise, so that a slow gradient shows no bands.
    let noise = fract(52.9829189 * fract(dot(in.position.xy, vec2f(0.06711056, 0.00583715))));
    return vec4f(mix(frame.below.rgb, frame.above.rgb, in.up) + (noise - 0.5) / 255.0 / 1.5, 1.0);
}
)";

constexpr const char* shadow_shader = R"(
@group(0) @binding(0) var<uniform> light: mat4x4f;
@vertex fn vs(@location(0) position: vec3f) -> @builtin(position) vec4f {
    let p = light * vec4f(position, 1.0);
    return vec4f(2.0 * p.x - 1.0, 1.0 - 2.0 * p.y, p.z, 1.0);
}
)";

using Four = std::array<float, 4>;

struct FrameUniforms {
    std::array<float, 16> view_projection{};
    std::array<float, 16> light{};
    Four eye{};
    Four key{};
    Four key_colour{};
    Four turn{};
    std::array<Four, 9> diffuse{};
    Four above{};
    Four below{};
};

struct MaterialUniforms {
    Four front{};
    Four back{};
    Four sheen{};
    Four maps{};
    std::array<Four, table_size> reflect{};
};

// Where the material's own numbers sit in the uniforms, for the choice draw() makes.
constexpr std::uint64_t vertex_colours_at = offsetof(MaterialUniforms, maps) + 3 * sizeof(float);

double to_linear(double c) {
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

Four linear(const Colour& c, float w) {
    return {static_cast<float>(to_linear(c.r)), static_cast<float>(to_linear(c.g)),
            static_cast<float>(to_linear(c.b)), w};
}

Four as_is(const Colour& c) {
    return {static_cast<float>(c.r), static_cast<float>(c.g), static_cast<float>(c.b), 1.0F};
}

// What cloth of a roughness and a sheen roughness sends back of light coming evenly from
// everywhere, by the cosine to the eye (Material::reflect in the shader).
std::array<Four, table_size> reflect_table(double roughness, double sheen_roughness) {
    constexpr double pi = std::numbers::pi;
    constexpr int samples = 256;
    const double a2 = std::pow(roughness, 4.0);
    const double fibre = 1.0 / (sheen_roughness * sheen_roughness);
    std::array<Four, table_size> table{};
    for (std::size_t k = 0; k < table_size; ++k) {
        const double nv = std::max(static_cast<double>(k) / (table_size - 1), 0.01);
        const std::array<double, 3> v{std::sqrt(1.0 - nv * nv), 0.0, nv};
        double scale = 0.0;
        double bias = 0.0;
        double sheen = 0.0;
        for (int s = 0; s < samples; ++s) {
            const double x = (s + 0.5) / samples;
            const double round = 2.0 * pi * std::fmod(s * std::numbers::phi, 1.0);
            // The reflection: half vectors spread as the roughness spreads them.
            const double nh = std::sqrt((1.0 - x) / (1.0 + (a2 - 1.0) * x));
            const double sh = std::sqrt(1.0 - nh * nh);
            const double vh = v[0] * sh * std::cos(round) + v[2] * nh;
            const double nl = 2.0 * vh * nh - nv;
            if (nl > 0.0 && vh > 0.0) {
                const double seen = 0.5 / (nl * std::sqrt(nv * nv * (1.0 - a2) + a2) +
                                           nv * std::sqrt(nl * nl * (1.0 - a2) + a2));
                const double share = seen * 4.0 * nl * vh / nh / samples;
                const double edge = std::pow(1.0 - vh, 5.0);
                scale += (1.0 - edge) * share;
                bias += edge * share;
            }
            // The sheen: light directions spread evenly over the hemisphere.
            const std::array<double, 3> l{std::sqrt(1.0 - x * x) * std::cos(round),
                                          std::sqrt(1.0 - x * x) * std::sin(round), x};
            const double hz = l[2] + v[2];
            const double hh = std::pow(l[0] + v[0], 2.0) + l[1] * l[1] + hz * hz;
            const double off = std::max(1.0 - hz * hz / hh, 0.0);
            sheen += 0.5 * (2.0 + fibre) * std::pow(off, 0.5 * fibre) / (4.0 * (x + nv - x * nv)) *
                     x * 2.0 / samples;
        }
        table[k] = {static_cast<float>(scale), static_cast<float>(bias),
                    static_cast<float>(std::min(sheen, 1.0)), 0.0F};
    }
    return table;
}

// A half float of a number from 0 to 65504.
std::uint16_t half(float x) {
    const auto bits = std::bit_cast<std::uint32_t>(x);
    constexpr std::uint32_t smallest = 113U << 23U; // 2^-14: anything below is 0 here
    return bits < smallest ? std::uint16_t{0}
                           : static_cast<std::uint16_t>((bits - (112U << 23U)) >> 13U);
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

wgpu::Buffer buffer(const Gpu& gpu, const char* label, std::uint64_t size,
                    wgpu::BufferUsage usage) {
    wgpu::BufferDescriptor descriptor;
    descriptor.label = label;
    descriptor.size = size;
    descriptor.usage = usage | wgpu::BufferUsage::CopyDst;
    return gpu.device().CreateBuffer(&descriptor);
}

void write_level(const Gpu& gpu, const wgpu::Texture& texture, std::uint32_t level,
                 const void* data, std::uint32_t width, std::uint32_t height,
                 std::uint32_t texel_bytes) {
    wgpu::TexelCopyTextureInfo to;
    to.texture = texture;
    to.mipLevel = level;
    wgpu::TexelCopyBufferLayout layout;
    layout.bytesPerRow = width * texel_bytes;
    layout.rowsPerImage = height;
    const wgpu::Extent3D size{width, height, 1};
    gpu.queue().WriteTexture(&to, data, std::size_t{width} * height * texel_bytes, &layout, &size);
}

} // namespace

wgpu::TextureView image_view(const Gpu& gpu, const Image& image, bool colour) {
    wgpu::Limits limits;
    gpu.device().GetLimits(&limits);
    Image level = image;
    while (std::max(level.width, level.height) > limits.maxTextureDimension2D) {
        level = halved(level, colour);
    }
    wgpu::TextureDescriptor descriptor;
    descriptor.label = "fuail cloth image";
    descriptor.size = {level.width, level.height, 1};
    descriptor.format =
        colour ? wgpu::TextureFormat::RGBA8UnormSrgb : wgpu::TextureFormat::RGBA8Unorm;
    descriptor.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
    descriptor.mipLevelCount =
        static_cast<std::uint32_t>(std::bit_width(std::max(level.width, level.height)));
    const wgpu::Texture texture = gpu.device().CreateTexture(&descriptor);
    for (std::uint32_t k = 0; k < descriptor.mipLevelCount; ++k) {
        if (k > 0) {
            level = halved(level, colour);
        }
        write_level(gpu, texture, k, level.rgba.data(), level.width, level.height, 4);
    }
    return texture.CreateView();
}

namespace {

wgpu::BindGroupLayoutEntry uniform_entry(std::uint32_t binding) {
    wgpu::BindGroupLayoutEntry entry;
    entry.binding = binding;
    entry.visibility = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment;
    entry.buffer.type = wgpu::BufferBindingType::Uniform;
    return entry;
}

wgpu::BindGroupLayoutEntry texture_entry(std::uint32_t binding, wgpu::TextureSampleType type) {
    wgpu::BindGroupLayoutEntry entry;
    entry.binding = binding;
    entry.visibility = wgpu::ShaderStage::Fragment;
    entry.texture.sampleType = type;
    return entry;
}

wgpu::BindGroupLayoutEntry sampler_entry(std::uint32_t binding, wgpu::SamplerBindingType type) {
    wgpu::BindGroupLayoutEntry entry;
    entry.binding = binding;
    entry.visibility = wgpu::ShaderStage::Fragment;
    entry.sampler.type = type;
    return entry;
}

wgpu::BindGroupLayout layout_of(const Gpu& gpu,
                                std::span<const wgpu::BindGroupLayoutEntry> entries) {
    wgpu::BindGroupLayoutDescriptor descriptor;
    descriptor.entryCount = entries.size();
    descriptor.entries = entries.data();
    return gpu.device().CreateBindGroupLayout(&descriptor);
}

wgpu::BindGroupEntry bound(std::uint32_t binding, const wgpu::Buffer& uniforms) {
    wgpu::BindGroupEntry entry;
    entry.binding = binding;
    entry.buffer = uniforms;
    return entry;
}
wgpu::BindGroupEntry bound(std::uint32_t binding, const wgpu::TextureView& view) {
    wgpu::BindGroupEntry entry;
    entry.binding = binding;
    entry.textureView = view;
    return entry;
}
wgpu::BindGroupEntry bound(std::uint32_t binding, const wgpu::Sampler& sampler) {
    wgpu::BindGroupEntry entry;
    entry.binding = binding;
    entry.sampler = sampler;
    return entry;
}

wgpu::BindGroup group_of(const Gpu& gpu, const wgpu::BindGroupLayout& layout,
                         std::span<const wgpu::BindGroupEntry> entries) {
    wgpu::BindGroupDescriptor descriptor;
    descriptor.layout = layout;
    descriptor.entryCount = entries.size();
    descriptor.entries = entries.data();
    return gpu.device().CreateBindGroup(&descriptor);
}

wgpu::ShaderModule compiled(const Gpu& gpu, const char* label, const char* code) {
    wgpu::ShaderSourceWGSL wgsl;
    wgsl.code = code;
    wgpu::ShaderModuleDescriptor descriptor;
    descriptor.nextInChain = &wgsl;
    descriptor.label = label;
    return gpu.device().CreateShaderModule(&descriptor);
}

} // namespace

bool SceneRenderer::init(const Gpu& gpu, std::string& error) {
    gpu.device().PushErrorScope(wgpu::ErrorFilter::Validation);
    const wgpu::ShaderModule module = compiled(gpu, "fuail scene shader", shader);
    const wgpu::ShaderModule shadow_module = compiled(gpu, "fuail shadow shader", shadow_shader);

    frame_layout_ = layout_of(
        gpu, std::array{uniform_entry(0), texture_entry(1, wgpu::TextureSampleType::Float),
                        sampler_entry(2, wgpu::SamplerBindingType::Filtering),
                        texture_entry(3, wgpu::TextureSampleType::Depth),
                        sampler_entry(4, wgpu::SamplerBindingType::Comparison)});
    material_layout_ = layout_of(
        gpu, std::array{uniform_entry(0), sampler_entry(1, wgpu::SamplerBindingType::Filtering),
                        texture_entry(2, wgpu::TextureSampleType::Float),
                        texture_entry(3, wgpu::TextureSampleType::Float)});
    light_layout_ = layout_of(gpu, std::array{uniform_entry(0)});

    const std::array<wgpu::VertexAttribute, 4> attributes{
        wgpu::VertexAttribute{
            .format = wgpu::VertexFormat::Float32x3, .offset = 0, .shaderLocation = 0},
        wgpu::VertexAttribute{.format = wgpu::VertexFormat::Float32x3,
                              .offset = 3 * sizeof(float),
                              .shaderLocation = 1},
        wgpu::VertexAttribute{.format = wgpu::VertexFormat::Float32x3,
                              .offset = colour_offset * sizeof(float),
                              .shaderLocation = 2},
        wgpu::VertexAttribute{.format = wgpu::VertexFormat::Float32x2,
                              .offset = print_offset * sizeof(float),
                              .shaderLocation = 3}};
    wgpu::VertexBufferLayout vertex_layout;
    vertex_layout.arrayStride = floats_per_vertex * sizeof(float);
    vertex_layout.attributeCount = attributes.size();
    vertex_layout.attributes = attributes.data();

    wgpu::BlendState over; // premultiplied
    over.color = {.operation = wgpu::BlendOperation::Add,
                  .srcFactor = wgpu::BlendFactor::One,
                  .dstFactor = wgpu::BlendFactor::OneMinusSrcAlpha};
    over.alpha = over.color;
    wgpu::ColorTargetState target;
    target.format = RenderTarget::format;
    target.blend = &over;
    wgpu::FragmentState fragment;
    fragment.module = module;
    fragment.entryPoint = "fs";
    fragment.targetCount = 1;
    fragment.targets = &target;

    const std::array<wgpu::BindGroupLayout, 2> groups{frame_layout_, material_layout_};
    wgpu::PipelineLayoutDescriptor pipeline_layout;
    pipeline_layout.bindGroupLayoutCount = groups.size();
    pipeline_layout.bindGroupLayouts = groups.data();

    wgpu::DepthStencilState depth;
    depth.format = depth_format;
    depth.depthWriteEnabled = wgpu::OptionalBool::True;
    depth.depthCompare = wgpu::CompareFunction::Less;

    wgpu::RenderPipelineDescriptor descriptor;
    descriptor.label = "fuail scene";
    descriptor.layout = gpu.device().CreatePipelineLayout(&pipeline_layout);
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
    opaque_ = gpu.device().CreateRenderPipeline(&descriptor);
    // See-through cloth is behind what is drawn, but hides nothing.
    depth.depthWriteEnabled = wgpu::OptionalBool::False;
    descriptor.primitive.cullMode = wgpu::CullMode::Front;
    far_side_ = gpu.device().CreateRenderPipeline(&descriptor);
    descriptor.primitive.cullMode = wgpu::CullMode::Back;
    near_side_ = gpu.device().CreateRenderPipeline(&descriptor);

    pipeline_layout.bindGroupLayoutCount = 1;
    descriptor.label = "fuail backdrop";
    descriptor.layout = gpu.device().CreatePipelineLayout(&pipeline_layout);
    descriptor.vertex.entryPoint = "backdrop_vs";
    descriptor.vertex.bufferCount = 0;
    fragment.entryPoint = "backdrop_fs";
    descriptor.primitive.cullMode = wgpu::CullMode::None;
    depth.depthCompare = wgpu::CompareFunction::Always;
    backdrop_ = gpu.device().CreateRenderPipeline(&descriptor);

    pipeline_layout.bindGroupLayouts = &light_layout_;
    descriptor.label = "fuail shadow";
    descriptor.layout = gpu.device().CreatePipelineLayout(&pipeline_layout);
    descriptor.vertex.module = shadow_module;
    descriptor.vertex.entryPoint = "vs";
    descriptor.vertex.bufferCount = 1;
    descriptor.fragment = nullptr;
    descriptor.multisample.count = 1;
    depth.depthWriteEnabled = wgpu::OptionalBool::True;
    depth.depthCompare = wgpu::CompareFunction::Less;
    depth.depthBiasSlopeScale = 2.0F;
    shadow_ = gpu.device().CreateRenderPipeline(&descriptor);

    wgpu::SamplerDescriptor sampler;
    sampler.addressModeU = wgpu::AddressMode::Repeat;
    sampler.minFilter = wgpu::FilterMode::Linear;
    sampler.magFilter = wgpu::FilterMode::Linear;
    sampler.mipmapFilter = wgpu::MipmapFilterMode::Linear;
    around_ = gpu.device().CreateSampler(&sampler);
    sampler.addressModeV = wgpu::AddressMode::Repeat;
    sampler.maxAnisotropy = 8;
    repeat_ = gpu.device().CreateSampler(&sampler);
    wgpu::SamplerDescriptor compare;
    compare.minFilter = wgpu::FilterMode::Linear;
    compare.magFilter = wgpu::FilterMode::Linear;
    compare.compare = wgpu::CompareFunction::LessEqual;
    compare_ = gpu.device().CreateSampler(&compare);

    blank_ = image_view(gpu, Image{1, 1, {255, 255, 255, 255}}, false);
    wgpu::TextureDescriptor map;
    map.label = "fuail shadow map";
    map.size = {shadow_size, shadow_size, 1};
    map.format = depth_format;
    map.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding;
    shadow_map_ = gpu.device().CreateTexture(&map).CreateView();
    frame_uniforms_ = buffer(gpu, "fuail frame", sizeof(FrameUniforms), wgpu::BufferUsage::Uniform);
    light_uniforms_ = buffer(gpu, "fuail light", 16 * sizeof(float), wgpu::BufferUsage::Uniform);
    light_group_ = group_of(gpu, light_layout_, std::array{bound(0, light_uniforms_)});
    set_environment(gpu, Environment::studio);
    set_materials(gpu, Layer::body, std::array{Material{}});
    set_materials(gpu, Layer::garment, std::array{Material{}});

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

void SceneRenderer::set_environment(const Gpu& gpu, Environment environment) {
    key_ = key_light(environment);
    diffuse_ = diffuse_light(environment);
    const std::vector<ReflectionLevel> levels = reflections(environment);
    wgpu::TextureDescriptor descriptor;
    descriptor.label = "fuail reflections";
    descriptor.size = {levels.front().width, levels.front().height, 1};
    descriptor.format = wgpu::TextureFormat::RGBA16Float;
    descriptor.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
    descriptor.mipLevelCount = reflection_levels;
    const wgpu::Texture texture = gpu.device().CreateTexture(&descriptor);
    for (std::uint32_t k = 0; k < reflection_levels; ++k) {
        std::vector<std::uint16_t> texels;
        texels.reserve(levels[k].texels.size() * 4);
        for (const Point3f& c : levels[k].texels) {
            texels.insert(texels.end(), {half(c.x), half(c.y), half(c.z), half(1.0F)});
        }
        write_level(gpu, texture, k, texels.data(), levels[k].width, levels[k].height,
                    4 * sizeof(std::uint16_t));
    }
    frame_group_ =
        group_of(gpu, frame_layout_,
                 std::array{bound(0, frame_uniforms_), bound(1, texture.CreateView()),
                            bound(2, around_), bound(3, shadow_map_), bound(4, compare_)});
}

void SceneRenderer::set_mesh(const Gpu& gpu, Layer layer, const MeshData& data) {
    Mesh& mesh = meshes_.at(static_cast<std::size_t>(layer));
    std::vector<Surface> surfaces = std::move(mesh.surfaces);
    mesh = {};
    mesh.surfaces = std::move(surfaces);
    if (data.positions.empty() || data.triangles.empty()) {
        return;
    }
    mesh.points = data.positions.size();
    mesh.triangles.assign(data.triangles.begin(), data.triangles.end());
    mesh.joined.assign(data.joined.begin(), data.joined.end());
    mesh.thickness.assign(data.thickness.begin(), data.thickness.end());
    const bool thick = !mesh.thickness.empty();
    const auto behind = static_cast<std::uint32_t>(mesh.points); // to a point's wrong side
    mesh.vertices.assign(mesh.points * (thick ? 2 : 1) * floats_per_vertex, 0.0F);
    for (std::size_t i = 0; i < data.print.size(); ++i) {
        for (std::size_t copy = 0; copy < (thick ? 2U : 1U); ++copy) {
            float* out = &mesh.vertices[(i + copy * mesh.points) * floats_per_vertex];
            out[print_offset] = data.print[i][0];
            out[print_offset + 1] = data.print[i][1];
        }
    }

    const std::array whole{Part{0, static_cast<std::uint32_t>(data.triangles.size()), 0}};
    const std::span<const Part> parts =
        data.parts.empty() ? std::span<const Part>(whole) : data.parts;
    std::vector<std::uint32_t> indices;
    for (std::uint32_t p = 0; p < parts.size(); ++p) {
        const auto triangles = data.triangles.subspan(parts[p].first, parts[p].count);
        Range range{.first = static_cast<std::uint32_t>(indices.size()),
                    .material = parts[p].material};
        for (const auto& t : triangles) {
            indices.insert(indices.end(), t.begin(), t.end());
        }
        range.surface = static_cast<std::uint32_t>(indices.size()) - range.first;
        if (thick) {
            for (const auto& t : triangles) {
                indices.insert(indices.end(), {t[0] + behind, t[1] + behind, t[2] + behind});
            }
            for (const FreeEdge& e : data.free_edges) {
                if (e.part == p) {
                    indices.insert(indices.end(), {e.b, e.a, e.a + behind, //
                                                   e.b, e.a + behind, e.b + behind});
                }
            }
        }
        range.all = static_cast<std::uint32_t>(indices.size()) - range.first;
        mesh.ranges.push_back(range);
    }
    mesh.index_count = static_cast<std::uint32_t>(indices.size());
    mesh.vertex_buffer = buffer(gpu, "fuail scene vertices", mesh.vertices.size() * sizeof(float),
                                wgpu::BufferUsage::Vertex);
    const std::uint64_t index_bytes = indices.size() * sizeof(indices[0]);
    mesh.index_buffer = buffer(gpu, "fuail scene indices", index_bytes, wgpu::BufferUsage::Index);
    gpu.queue().WriteBuffer(mesh.index_buffer, 0, indices.data(), index_bytes);
    upload(gpu, mesh, data.positions);
}

void SceneRenderer::update_positions(const Gpu& gpu, Layer layer,
                                     std::span<const Point3f> positions) {
    Mesh& mesh = meshes_.at(static_cast<std::size_t>(layer));
    if (mesh.vertex_buffer != nullptr && positions.size() == mesh.points) {
        upload(gpu, mesh, positions);
    }
}

void SceneRenderer::set_materials(const Gpu& gpu, Layer layer,
                                  std::span<const Material> materials) {
    std::vector<Surface>& surfaces = meshes_.at(static_cast<std::size_t>(layer)).surfaces;
    surfaces.clear();
    for (const Material& m : materials) {
        const auto aspect = [](const std::shared_ptr<const Image>& image) {
            return image ? static_cast<float>(image->width) / static_cast<float>(image->height)
                         : 0.0F;
        };
        const float roughness = std::clamp(m.roughness, 0.05F, 1.0F);
        const float fibres = std::clamp(m.sheen_roughness, 0.07F, 1.0F);
        const MaterialUniforms u{
            .front = linear(m.front, m.opacity),
            .back = linear(m.back, roughness),
            .sheen = linear(m.sheen, fibres),
            .maps = {aspect(m.texture), aspect(m.normal_map),
                     layer == Layer::garment ? garment_pull_m : 0.0F, 0.0F},
            .reflect = reflect_table(roughness, fibres),
        };
        Surface s;
        s.see_through = m.opacity < 1.0F;
        s.lit = m.lit;
        s.uniforms = buffer(gpu, "fuail material", sizeof(u), wgpu::BufferUsage::Uniform);
        gpu.queue().WriteBuffer(s.uniforms, 0, &u, sizeof(u));
        s.bind_group = group_of(
            gpu, material_layout_,
            std::array{bound(0, s.uniforms), bound(1, repeat_),
                       bound(2, m.texture ? image_view(gpu, *m.texture, true) : blank_),
                       bound(3, m.normal_map ? image_view(gpu, *m.normal_map, false) : blank_)});
        surfaces.push_back(std::move(s));
    }
}

void SceneRenderer::set_vertex_colours(const Gpu& gpu, Layer layer,
                                       std::span<const Colour> colours) {
    Mesh& mesh = meshes_.at(static_cast<std::size_t>(layer));
    mesh.per_vertex = !colours.empty() && colours.size() == mesh.points;
    if (!mesh.per_vertex) {
        return;
    }
    for (std::size_t i = 0; i < mesh.vertices.size() / floats_per_vertex; ++i) {
        const Colour& c = colours[i % mesh.points];
        float* out = &mesh.vertices[i * floats_per_vertex + colour_offset];
        out[0] = static_cast<float>(c.r);
        out[1] = static_cast<float>(c.g);
        out[2] = static_cast<float>(c.b);
    }
    gpu.queue().WriteBuffer(mesh.vertex_buffer, 0, mesh.vertices.data(),
                            mesh.vertices.size() * sizeof(float));
}

// Positions and area-weighted vertex normals, interleaved with the colours and print already there.
void SceneRenderer::upload(const Gpu& gpu, Mesh& mesh, std::span<const Point3f> positions) const {
    std::vector<Point3f> normals(positions.size());
    const auto shared = [&mesh](std::uint32_t v) {
        return mesh.joined.empty() ? v : mesh.joined[v];
    };
    for (const std::array<std::uint32_t, 3>& t : mesh.triangles) {
        const Point3f& a = positions[t[0]];
        const Point3f& b = positions[t[1]];
        const Point3f& c = positions[t[2]];
        const Point3f u{b.x - a.x, b.y - a.y, b.z - a.z};
        const Point3f w{c.x - a.x, c.y - a.y, c.z - a.z};
        for (const std::uint32_t corner : t) {
            Point3f& n = normals[shared(corner)];
            n.x += u.y * w.z - u.z * w.y;
            n.y += u.z * w.x - u.x * w.z;
            n.z += u.x * w.y - u.y * w.x;
        }
    }
    const bool thick = !mesh.thickness.empty();
    mesh.low = mesh.high = positions[0];
    for (std::uint32_t i = 0; i < positions.size(); ++i) {
        const Point3f& p = positions[i];
        Point3f n = normals[shared(i)];
        const float len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        const float s = len > 0.0F ? 1.0F / len : 0.0F;
        n = {s * n.x, s * n.y, s * n.z};
        const float out = thick ? 0.5F * mesh.thickness[i] : 0.0F;
        const auto put = [&](std::size_t vertex, float side) {
            float* v = &mesh.vertices[vertex * floats_per_vertex];
            v[0] = p.x + side * n.x;
            v[1] = p.y + side * n.y;
            v[2] = p.z + side * n.z;
            v[3] = n.x;
            v[4] = n.y;
            v[5] = n.z;
        };
        put(i, out);
        if (thick) {
            put(i + mesh.points, -out);
        }
        mesh.low = {std::min(mesh.low.x, p.x), std::min(mesh.low.y, p.y),
                    std::min(mesh.low.z, p.z)};
        mesh.high = {std::max(mesh.high.x, p.x), std::max(mesh.high.y, p.y),
                     std::max(mesh.high.z, p.z)};
    }
    gpu.queue().WriteBuffer(mesh.vertex_buffer, 0, mesh.vertices.data(),
                            mesh.vertices.size() * sizeof(float));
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

    // The key light, turned with the environment, and a box of the scene as it sees it.
    const float c = std::cos(view.environment_turn);
    const float s = std::sin(view.environment_turn);
    const Point3f l{key_.direction.x * c + key_.direction.z * s, key_.direction.y,
                    key_.direction.z * c - key_.direction.x * s};
    const float flat = std::hypot(l.x, l.z);
    const Point3f right =
        flat > 1e-3F ? Point3f{l.z / flat, 0.0F, -l.x / flat} : Point3f{1.0F, 0.0F, 0.0F};
    const Point3f up{l.y * right.z - l.z * right.y, l.z * right.x - l.x * right.z,
                     l.x * right.y - l.y * right.x};
    Point3f low{1e9F, 1e9F, 1e9F};
    Point3f high{-1e9F, -1e9F, -1e9F};
    const std::span<const Mesh> casting(meshes_.data(), static_cast<std::size_t>(Layer::floor));
    for (const Mesh& mesh : casting) {
        if (mesh.index_buffer != nullptr) {
            low = {std::min(low.x, mesh.low.x), std::min(low.y, mesh.low.y),
                   std::min(low.z, mesh.low.z)};
            high = {std::max(high.x, mesh.high.x), std::max(high.y, mesh.high.y),
                    std::max(high.z, mesh.high.z)};
        }
    }
    if (low.x > high.x) {
        low = high = {};
    }
    const Point3f middle{0.5F * (low.x + high.x), 0.5F * (low.y + high.y), 0.5F * (low.z + high.z)};
    const float reach = 0.5F * std::hypot(high.x - low.x, high.y - low.y, high.z - low.z) + 0.01F;
    const float k = 0.5F / reach;
    const auto along = [&middle](const Point3f& a) {
        return a.x * middle.x + a.y * middle.y + a.z * middle.z;
    };
    FrameUniforms u;
    u.view_projection = view.view_projection;
    u.light = {k * right.x,
               -k * up.x,
               -k * l.x,
               0.0F, //
               k * right.y,
               -k * up.y,
               -k * l.y,
               0.0F, //
               k * right.z,
               -k * up.z,
               -k * l.z,
               0.0F, //
               0.5F - k * along(right),
               0.5F + k * along(up),
               0.5F + k * along(l),
               1.0F};
    u.eye = {view.eye.x, view.eye.y, view.eye.z, 1.0F};
    u.key = {l.x, l.y, l.z, 2.0F * reach / static_cast<float>(shadow_size)};
    u.key_colour = {key_.colour.x, key_.colour.y, key_.colour.z, 0.0F};
    u.turn = {c, s, static_cast<float>(reflection_levels - 1), 0.0F};
    for (std::size_t i = 0; i < diffuse_.size(); ++i) {
        u.diffuse[i] = {diffuse_[i].x, diffuse_[i].y, diffuse_[i].z, 0.0F};
    }
    u.above = as_is(view.above);
    u.below = as_is(view.below);
    gpu.queue().WriteBuffer(frame_uniforms_, 0, &u, sizeof(u));
    gpu.queue().WriteBuffer(light_uniforms_, 0, u.light.data(), sizeof(u.light));
    for (const Mesh& mesh : meshes_) {
        for (const Surface& surface : mesh.surfaces) {
            const float own = mesh.per_vertex ? 1.0F : (surface.lit ? 0.0F : -1.0F);
            gpu.queue().WriteBuffer(surface.uniforms, vertex_colours_at, &own, sizeof(own));
        }
    }

    const wgpu::CommandEncoder encoder = gpu.device().CreateCommandEncoder();
    wgpu::RenderPassDepthStencilAttachment depth_attachment;
    depth_attachment.view = shadow_map_;
    depth_attachment.depthLoadOp = wgpu::LoadOp::Clear;
    depth_attachment.depthStoreOp = wgpu::StoreOp::Store;
    depth_attachment.depthClearValue = 1.0F;
    wgpu::RenderPassDescriptor shadow_descriptor;
    shadow_descriptor.depthStencilAttachment = &depth_attachment;
    const wgpu::RenderPassEncoder shadow_pass = encoder.BeginRenderPass(&shadow_descriptor);
    shadow_pass.SetPipeline(shadow_);
    shadow_pass.SetBindGroup(0, light_group_);
    for (const Mesh& mesh : casting) {
        if (mesh.index_buffer != nullptr) {
            shadow_pass.SetVertexBuffer(0, mesh.vertex_buffer);
            shadow_pass.SetIndexBuffer(mesh.index_buffer, wgpu::IndexFormat::Uint32);
            shadow_pass.DrawIndexed(mesh.index_count);
        }
    }
    shadow_pass.End();

    wgpu::RenderPassColorAttachment colour_attachment;
    colour_attachment.view = colour_.CreateView();
    colour_attachment.resolveTarget = target.view();
    colour_attachment.loadOp = wgpu::LoadOp::Clear;
    colour_attachment.storeOp = wgpu::StoreOp::Discard;
    colour_attachment.clearValue = {0.0, 0.0, 0.0, 0.0};
    depth_attachment.view = depth_.CreateView();
    depth_attachment.depthStoreOp = wgpu::StoreOp::Discard;
    wgpu::RenderPassDescriptor pass_descriptor;
    pass_descriptor.colorAttachmentCount = 1;
    pass_descriptor.colorAttachments = &colour_attachment;
    pass_descriptor.depthStencilAttachment = &depth_attachment;
    const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&pass_descriptor);
    pass.SetBindGroup(0, frame_group_);
    if (!view.transparent) {
        pass.SetPipeline(backdrop_);
        pass.Draw(3);
    }
    const auto draw_layers = [&](const wgpu::RenderPipeline& pipeline, bool see_through) {
        pass.SetPipeline(pipeline);
        for (const Mesh& mesh : meshes_) {
            if (mesh.index_buffer == nullptr || mesh.surfaces.empty()) {
                continue;
            }
            pass.SetVertexBuffer(0, mesh.vertex_buffer);
            pass.SetIndexBuffer(mesh.index_buffer, wgpu::IndexFormat::Uint32);
            for (const Range& range : mesh.ranges) {
                const Surface& surface =
                    mesh.surfaces[std::min<std::size_t>(range.material, mesh.surfaces.size() - 1)];
                if ((surface.see_through && !mesh.per_vertex) == see_through) {
                    pass.SetBindGroup(1, surface.bind_group);
                    pass.DrawIndexed(see_through ? range.surface : range.all, 1, range.first);
                }
            }
        }
    };
    draw_layers(opaque_, false);
    draw_layers(far_side_, true);
    draw_layers(near_side_, true);
    pass.End();
    const wgpu::CommandBuffer commands = encoder.Finish();
    gpu.queue().Submit(1, &commands);
}

} // namespace fuail::render
