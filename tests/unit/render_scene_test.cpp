// FR-VIS-01 (basic lit view, M2 criterion C13): the scene renderer draws a lit, double-sided mesh
// offscreen. A triangle seen from its front takes the front colour, lit by the key light; seen from
// its back, the back colour, lit the same way; outside it, the background. The garment is drawn
// over a body that is less than SceneRenderer::garment_pull_m in front of it, not over one further
// in front. Exits 77 (CTest skip) without a GPU.
#include <fuail/render/gpu.hpp>
#include <fuail/render/scene.hpp>
#include <fuail/render/target.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace {

using fuail::render::Colour;
using fuail::render::Layer;
using fuail::render::Point3f;

constexpr int skip_exit_code = 77;
constexpr std::uint32_t size = 64;

struct Pixel {
    int r = 0;
    int g = 0;
    int b = 0;
};

// Draws one garment triangle covering the middle of the view, its corners in clip space (the
// identity view-projection, the eye towards -Z), anticlockwise or not, and returns the middle and
// corner pixels. With `body_in_front`, also a white body triangle that far nearer the eye.
bool draw(const fuail::render::Gpu& gpu, bool anticlockwise, std::optional<float> body_in_front,
          Pixel& middle, Pixel& corner, std::string& failure) {
    fuail::render::SceneRenderer renderer;
    if (!renderer.init(gpu, failure)) {
        failure = "pipeline: " + failure;
        return false;
    }
    const std::array<Point3f, 3> corners{
        {{-0.8F, -0.8F, 0.5F}, {0.8F, -0.8F, 0.5F}, {0.0F, 0.8F, 0.5F}}};
    const std::array<std::array<std::uint32_t, 3>, 1> triangle{
        {anticlockwise ? std::array<std::uint32_t, 3>{0, 1, 2}
                       : std::array<std::uint32_t, 3>{0, 2, 1}}};
    renderer.set_mesh(gpu, Layer::garment, corners, triangle);
    renderer.set_colours(Layer::garment, Colour{1.0, 0.0, 0.0, 1.0}, Colour{0.0, 0.0, 1.0, 1.0});
    if (body_in_front) {
        std::array<Point3f, 3> body = corners;
        for (Point3f& p : body) {
            p.z -= *body_in_front;
        }
        renderer.set_mesh(gpu, Layer::body, body, triangle);
        renderer.set_colours(Layer::body, Colour{1.0, 1.0, 1.0, 1.0}, Colour{1.0, 1.0, 1.0, 1.0});
    }

    fuail::render::SceneView view;
    view.view_projection = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    view.eye = {0.0F, 0.0F, -1.0F};
    // Clip space is left-handed, so the anticlockwise triangle's normal is +Z.
    view.key = {{0.0F, 0.0F, 1.0F}, 0.5F};
    view.ambient = 0.5F;
    view.background = {0.0, 1.0, 0.0, 1.0};

    fuail::render::RenderTarget target;
    target.resize(gpu, size, size);
    renderer.draw(gpu, target, view);
    std::vector<std::uint8_t> pixels;
    if (!fuail::render::read_rgba8(gpu, target.texture(), pixels, failure)) {
        return false;
    }
    const auto at = [&pixels](std::uint32_t x, std::uint32_t y) {
        const std::size_t i = (std::size_t{y} * size + x) * 4;
        return Pixel{pixels[i], pixels[i + 1], pixels[i + 2]};
    };
    middle = at(size / 2, size / 2);
    corner = at(1, 1);
    return true;
}

} // namespace

int main() {
    fuail::render::Gpu gpu;
    std::string error;
    fuail::render::GpuOptions options;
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

    bool passed = true;
    for (const bool anticlockwise : {true, false}) {
        Pixel middle;
        Pixel corner;
        std::string failure;
        if (!draw(gpu, anticlockwise, std::nullopt, middle, corner, failure)) {
            std::fprintf(stderr, "FAIL: %s\n", failure.c_str());
            return EXIT_FAILURE;
        }
        std::printf("%s: middle (%d, %d, %d), corner (%d, %d, %d)\n",
                    anticlockwise ? "front" : "back", middle.r, middle.g, middle.b, corner.r,
                    corner.g, corner.b);
        // Either side seen: lit fully (0.5 ambient + 0.5 key, the normal flipped to face the
        // viewer on the wrong side), in its own colour.
        const bool background = corner.r < 8 && corner.g > 247 && corner.b < 8;
        const bool front_ok = middle.r > 247 && middle.g < 8 && middle.b < 8;
        const bool back_ok = middle.r < 8 && middle.g < 8 && middle.b > 247;
        passed = passed && background && (anticlockwise ? front_ok : back_ok);
    }
    // A body half the pull in front of the garment stays behind it; one twice the pull in front
    // hides it.
    const float pull = fuail::render::SceneRenderer::garment_pull_m;
    for (const float gap : {0.5F * pull, 2.0F * pull}) {
        Pixel middle;
        Pixel corner;
        std::string failure;
        if (!draw(gpu, true, gap, middle, corner, failure)) {
            std::fprintf(stderr, "FAIL: %s\n", failure.c_str());
            return EXIT_FAILURE;
        }
        std::printf("body %.4f in front: middle (%d, %d, %d)\n", static_cast<double>(gap), middle.r,
                    middle.g, middle.b);
        const bool garment = middle.r > 247 && middle.g < 8 && middle.b < 8;
        const bool body = middle.r > 247 && middle.g > 247 && middle.b > 247;
        passed = passed && (gap < pull ? garment : body);
    }
    if (const std::vector<std::string> device_errors = gpu.take_errors(); !device_errors.empty()) {
        std::fprintf(stderr, "FAIL: device reported: %s\n", device_errors.front().c_str());
        return EXIT_FAILURE;
    }
    if (!passed) {
        std::fprintf(stderr, "FAIL: unexpected colours\n");
        return EXIT_FAILURE;
    }
    std::printf("PASS: front lit, back in its own colour, background clear, garment over a body "
                "just in front of it\n");
    return EXIT_SUCCESS;
}
