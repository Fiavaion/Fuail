// FR-VIS-01, 02, 04 (M4 criterion C14, ADR 0011): the scene renderer, offscreen. Cloth shows its
// right side's colour from the front and its wrong side's from the back, over a body less than
// SceneRenderer::garment_pull_m in front of it and not over one further in front; a print lands
// where its coordinates say; see-through cloth shows what is behind it; a view with no background
// is transparent there; the key light casts a shadow; thick cloth has an edge; a normal map tilts
// the light the way it says. The environments' diffuse light and reflections are checked against
// sums of the light itself, without a GPU. Exits 77 (CTest skip) without one.
#include <fuail/render/environment.hpp>
#include <fuail/render/gpu.hpp>
#include <fuail/render/scene.hpp>
#include <fuail/render/target.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

namespace {

using namespace fuail::render;

constexpr int skip_exit_code = 77;
constexpr std::uint32_t size = 200;
bool passed = true;

void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    passed = passed && ok;
}

struct Pixel {
    int r = 0;
    int g = 0;
    int b = 0;
    int a = 0;
};

std::string text(Pixel p) {
    return "(" + std::to_string(p.r) + ", " + std::to_string(p.g) + ", " + std::to_string(p.b) +
           ", " + std::to_string(p.a) + ")";
}

// Looks along -Z at the square from -1 to 1 m, every point of it straight on.
SceneView straight_on() {
    SceneView view;
    view.view_projection = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -0.25F, 0, 0, 0, 0.5F, 1};
    view.eye = {0.0F, 0.0F, 1000.0F};
    view.above = {0.0, 1.0, 0.0, 1.0};
    view.below = {0.0, 1.0, 0.0, 1.0};
    return view;
}

struct Picture {
    std::vector<std::uint8_t> rgba;

    // At world (x, y).
    [[nodiscard]] Pixel at(float x, float y) const {
        const auto px = static_cast<std::uint32_t>((x + 1.0F) * 0.5F * size);
        const auto py = static_cast<std::uint32_t>((1.0F - y) * 0.5F * size);
        const std::size_t i =
            (std::size_t{std::min(py, size - 1)} * size + std::min(px, size - 1)) * 4;
        return {rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]};
    }
};

Picture draw(const Gpu& gpu, SceneRenderer& renderer, const SceneView& view) {
    RenderTarget target;
    target.resize(gpu, size, size);
    renderer.draw(gpu, target, view);
    Picture picture;
    std::string error;
    if (!read_rgba8(gpu, target.texture(), picture.rgba, error)) {
        check(false, "readback: " + error);
        picture.rgba.assign(std::size_t{size} * size * 4, 0);
    }
    return picture;
}

// A square of side 2 `half` at height z, facing the eye or away from it.
struct Square {
    std::vector<Point3f> positions;
    std::vector<std::array<std::uint32_t, 3>> triangles;

    Square(float half, float z, bool facing) {
        positions = {{-half, -half, z}, {half, -half, z}, {half, half, z}, {-half, half, z}};
        triangles = facing ? decltype(triangles){{0, 1, 2}, {0, 2, 3}}
                           : decltype(triangles){{0, 2, 1}, {0, 3, 2}};
    }
    [[nodiscard]] MeshData data() const {
        MeshData out;
        out.positions = positions;
        out.triangles = triangles;
        return out;
    }
};

Material two_sided() {
    Material m;
    m.front = {0.9, 0.0, 0.0, 1.0};
    m.back = {0.0, 0.0, 0.9, 1.0};
    m.roughness = 1.0F;
    return m;
}

bool red(Pixel p) {
    return p.r > 120 && p.g < 90 && p.b < 90;
}
bool blue(Pixel p) {
    return p.b > 120 && p.r < 90 && p.g < 90;
}
bool white(Pixel p) {
    return p.r > 150 && p.g > 150 && p.b > 150;
}
bool background(Pixel p) {
    return p.r < 8 && p.g > 247 && p.b < 8;
}

float value(Point3f p) {
    return (p.x + p.y + p.z) / 3.0F;
}

Point3f direction(double u, double v) {
    const double round = 2.0 * std::numbers::pi * u;
    const double y = 1.0 - 2.0 * v;
    const double r = std::sqrt(1.0 - y * y);
    return {static_cast<float>(r * std::sin(round)), static_cast<float>(y),
            static_cast<float>(r * std::cos(round))};
}

void environments() {
    for (std::size_t e = 0; e < environment_names.size(); ++e) {
        const auto environment = static_cast<Environment>(e);
        const std::string name(environment_names[e]);
        const KeyLight key = key_light(environment);
        check(std::abs(std::hypot(key.direction.x, key.direction.y, key.direction.z) - 1.0F) <
                  1e-5F,
              name + ": the key light's direction is a unit vector");
        // A white matt surface facing n sends back the mean of the light by the cosine.
        const std::array<Point3f, 9> c = diffuse_light(environment);
        double worst = 0.0;
        for (const Point3f n : {Point3f{0, 0, 1}, Point3f{0, 1, 0}, Point3f{-0.6F, 0, 0.8F}}) {
            constexpr int across = 400;
            constexpr int down = 200;
            double sum = 0.0;
            for (int i = 0; i < across; ++i) {
                for (int j = 0; j < down; ++j) {
                    const Point3f d = direction((i + 0.5) / across, (j + 0.5) / down);
                    const double cosine = double{d.x} * n.x + double{d.y} * n.y + double{d.z} * n.z;
                    sum += std::max(cosine, 0.0) * value(radiance(environment, d)) * 4.0 /
                           (across * down);
                }
            }
            const float sh =
                0.282095F * value(c[0]) +
                0.488603F * (n.y * value(c[1]) + n.z * value(c[2]) + n.x * value(c[3])) +
                1.092548F *
                    (n.x * n.y * value(c[4]) + n.y * n.z * value(c[5]) + n.x * n.z * value(c[7])) +
                0.315392F * (3.0F * n.z * n.z - 1.0F) * value(c[6]) +
                0.546274F * (n.x * n.x - n.y * n.y) * value(c[8]);
            worst = std::max(worst, std::abs(static_cast<double>(sh) - sum) / sum);
        }
        check(worst < 0.12, name + ": the diffuse light is within 12% of the sum over the light (" +
                                std::to_string(100.0 * worst) + "%)");
        const std::vector<ReflectionLevel> levels = reflections(environment);
        const float sharp = value(levels.front().texels[32 * 128 + 64]);
        const auto spread = [](const ReflectionLevel& level) {
            float low = 1e9F;
            float high = 0.0F;
            for (const Point3f& p : level.texels) {
                low = std::min(low, value(p));
                high = std::max(high, value(p));
            }
            return high - low;
        };
        const Point3f ahead{0.02454F, -0.02454F, 1.0F};
        check(levels.size() == reflection_levels &&
                  std::abs(sharp - value(radiance(environment, ahead))) < 0.02F * sharp,
              name + ": the sharpest reflection is the light itself");
        check(spread(levels.back()) < 0.8F * spread(levels.front()),
              name + ": the roughest reflection is smoother");
    }
}

} // namespace

int main() {
    environments();

    Gpu gpu;
    std::string error;
    GpuOptions options;
    options.allow_fallback_adapter = true;
    const GpuStatus status = gpu.init(options, error);
    if (status == GpuStatus::no_adapter) {
        std::printf("SKIP: no GPU adapter: %s\n", error.c_str());
        return passed ? skip_exit_code : EXIT_FAILURE;
    }
    if (status != GpuStatus::ok) {
        std::fprintf(stderr, "FAIL: device creation: %s\n", error.c_str());
        return EXIT_FAILURE;
    }
    std::printf("adapter: %s\n", gpu.adapter_name().c_str());
    SceneRenderer renderer;
    if (!renderer.init(gpu, error)) {
        std::fprintf(stderr, "FAIL: pipeline: %s\n", error.c_str());
        return EXIT_FAILURE;
    }
    const SceneView view = straight_on();
    Material body;
    body.front = body.back = {1.0, 1.0, 1.0, 1.0};
    renderer.set_materials(gpu, Layer::body, std::array{body});

    // The two sides, in every environment.
    renderer.set_materials(gpu, Layer::garment, std::array{two_sided()});
    for (std::size_t e = 0; e < environment_names.size(); ++e) {
        renderer.set_environment(gpu, static_cast<Environment>(e));
        for (const bool facing : {true, false}) {
            const Square cloth(0.8F, 0.0F, facing);
            renderer.set_mesh(gpu, Layer::garment, cloth.data());
            const Picture p = draw(gpu, renderer, view);
            const Pixel middle = p.at(0.0F, 0.0F);
            check(facing ? red(middle) : blue(middle),
                  std::string(environment_names[e]) + (facing ? ": right" : ": wrong") +
                      " side in its own colour " + text(middle));
            check(background(p.at(-0.95F, 0.95F)), "the background round it");
        }
    }
    renderer.set_environment(gpu, Environment::studio);

    // A body just in front of the cloth stays behind it; one further in front hides it.
    const Square cloth(0.8F, 0.0F, true);
    renderer.set_mesh(gpu, Layer::garment, cloth.data());
    for (const float share : {0.5F, 2.0F}) {
        const Square skin(0.8F, share * SceneRenderer::garment_pull_m, true);
        renderer.set_mesh(gpu, Layer::body, skin.data());
        const Pixel middle = draw(gpu, renderer, view).at(0.0F, 0.0F);
        check(share < 1.0F ? red(middle) : white(middle),
              "body " + std::to_string(share) + " of the pull in front " + text(middle));
    }

    // See-through cloth over the body, and over nothing in a view with no background.
    Material sheer = two_sided();
    sheer.opacity = 0.5F;
    renderer.set_materials(gpu, Layer::garment, std::array{sheer});
    const Square skin(0.4F, -0.1F, true);
    renderer.set_mesh(gpu, Layer::body, skin.data());
    SceneView clear = view;
    clear.transparent = true;
    const Picture through = draw(gpu, renderer, clear);
    const Pixel over = through.at(0.0F, 0.0F);
    const Pixel alone = through.at(0.6F, 0.6F);
    const Pixel nothing = through.at(0.95F, 0.95F);
    check(over.a == 255 && over.r > over.g + 40 && over.g > 60,
          "see-through cloth lets the body show " + text(over));
    check(std::abs(alone.a - 128) <= 1 && alone.r <= alone.a, "half opaque alone " + text(alone));
    check(nothing.r + nothing.g + nothing.b + nothing.a == 0, "nothing where nothing is");

    // The cloth's shadow on a body behind it, straight away from the light.
    renderer.set_materials(gpu, Layer::garment, std::array{two_sided()});
    const Square patch(0.15F, 0.0F, true);
    const Square wall(0.95F, -0.3F, true);
    renderer.set_mesh(gpu, Layer::body, wall.data());
    renderer.set_mesh(gpu, Layer::garment, {});
    const Picture open = draw(gpu, renderer, view);
    renderer.set_mesh(gpu, Layer::garment, patch.data());
    const Picture shaded = draw(gpu, renderer, view);
    const Point3f l = key_light(Environment::studio).direction;
    const float x = -0.3F * l.x / l.z;
    const float y = -0.3F * l.y / l.z;
    check(shaded.at(x, y).g < open.at(x, y).g - 25 && shaded.at(-x, -y).g >= open.at(-x, -y).g - 2,
          "the key light's shadow " + text(shaded.at(x, y)) + " against " + text(open.at(x, y)));

    // The floor takes the same shadow, just as sharp however far the floor goes, and casts none.
    renderer.set_materials(gpu, Layer::floor, std::array{body});
    renderer.set_mesh(gpu, Layer::body, {});
    const Square ground(40.0F, -0.3F, true);
    renderer.set_mesh(gpu, Layer::floor, ground.data());
    const Picture stood = draw(gpu, renderer, view);
    const float edge_of_shadow = x + 0.15F;
    check(stood.at(x, y).g < stood.at(-x, -y).g - 25 &&
              stood.at(edge_of_shadow - 0.05F, y).g < stood.at(edge_of_shadow + 0.05F, y).g - 20,
          "the shadow on the floor " + text(stood.at(x, y)) + " against " + text(stood.at(-x, -y)));
    renderer.set_mesh(gpu, Layer::garment, {});
    renderer.set_mesh(gpu, Layer::body, wall.data());
    renderer.set_mesh(gpu, Layer::floor, patch.data());
    const Pixel below = draw(gpu, renderer, view).at(x, y);
    check(std::abs(below.g - open.at(x, y).g) <= 2, "no shadow from the floor " + text(below));
    renderer.set_mesh(gpu, Layer::floor, {});
    renderer.set_mesh(gpu, Layer::body, {});

    // A print: 4 texels across the image, each its own colour, the image twice as wide as high.
    const auto print = std::make_shared<fuail::Image>(
        fuail::Image{4, 2, {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255,
                            0,   0, 0, 255, 0, 0,   0, 255, 0, 0, 0,   255, 0,   0,   0,   255}});
    Material printed;
    printed.front = {1.0, 1.0, 1.0, 1.0};
    printed.roughness = 1.0F;
    printed.texture = print;
    renderer.set_materials(gpu, Layer::garment, std::array{printed});
    MeshData data = cloth.data();
    const std::array<std::array<float, 2>, 4> at{
        {{0.0F, 0.0F}, {1.0F, 0.0F}, {1.0F, 1.0F}, {0.0F, 1.0F}}}; // one image across, two up
    data.print = at;
    renderer.set_mesh(gpu, Layer::garment, data);
    const Picture prints = draw(gpu, renderer, view);
    // Texel centres of the image's top row: the image spans 1.6 m by 0.8 m from the bottom left.
    const auto across = [&prints](float u) { return prints.at(-0.8F + 1.6F * u, -0.2F); };
    check(red(across(0.125F)) && across(0.375F).g > across(0.375F).r + 60 && blue(across(0.625F)) &&
              white(across(0.875F)),
          "the print's top row, left to right " + text(across(0.125F)) + text(across(0.375F)) +
              text(across(0.625F)) + text(across(0.875F)));
    const Pixel under = prints.at(-0.6F, -0.6F);
    const Pixel again = prints.at(-0.6F, 0.6F);
    check(under.r < 90 && red(again), "its bottom row below, and the image again above");

    // A normal map leaning every point to the image's right turns the light as a cloth turned
    // that way would: brighter with the light on its right than on its left. Seen from behind,
    // the lean is mirrored in depth.
    Material bumpy;
    bumpy.front = bumpy.back = {0.6, 0.6, 0.6, 1.0};
    bumpy.roughness = 1.0F;
    bumpy.normal_map = std::make_shared<fuail::Image>(fuail::Image{1, 1, {218, 128, 218, 255}});
    renderer.set_materials(gpu, Layer::garment, std::array{bumpy});
    SceneView lit = view;
    std::array<int, 4> seen{};
    std::size_t k = 0;
    for (const bool facing : {true, false}) {
        const Square turned(0.8F, 0.0F, facing);
        MeshData mapped = turned.data();
        mapped.print = at;
        renderer.set_mesh(gpu, Layer::garment, mapped);
        const float home = std::atan2(l.x, l.z);
        for (const float side : {1.0F, -1.0F}) {
            lit.environment_turn = side - home;
            seen.at(k++) = draw(gpu, renderer, lit).at(0.0F, 0.0F).g;
        }
    }
    check(seen[0] > seen[1] + 20 && seen[3] > seen[2] + 20,
          "a normal map leans the light: " + std::to_string(seen[0]) + " > " +
              std::to_string(seen[1]) + ", behind " + std::to_string(seen[2]) + " < " +
              std::to_string(seen[3]));

    // Cloth 100 mm thick seen edge on is a band that wide; without thickness it is a line.
    SceneView side = view;
    side.view_projection = {0, 0, -0.25F, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 0.5F, 1};
    side.eye = {1000.0F, 0.0F, 0.0F};
    renderer.set_materials(gpu, Layer::garment, std::array{two_sided()});
    const std::array<float, 4> thickness{0.1F, 0.1F, 0.1F, 0.1F};
    const std::array<FreeEdge, 4> edges{{{0, 1, 0}, {1, 2, 0}, {2, 3, 0}, {3, 0, 0}}};
    MeshData thick = cloth.data();
    thick.thickness = thickness;
    thick.free_edges = edges;
    renderer.set_mesh(gpu, Layer::garment, thick);
    const Picture edge = draw(gpu, renderer, side);
    check(!background(edge.at(0.03F, 0.0F)) && !background(edge.at(-0.03F, 0.0F)) &&
              background(edge.at(0.07F, 0.0F)) && background(edge.at(-0.07F, 0.0F)),
          "thick cloth has an edge its thickness wide");

    for (const std::string& e : gpu.take_errors()) {
        check(false, "device: " + e);
    }
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
