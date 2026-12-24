#include "pattern_print.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace fuail::app {

namespace {

// The pieces lie on planes this far apart (mm), a later one over an earlier one, within a depth
// that holds every pattern.
constexpr float layer_mm = 1.0F;
constexpr float depth_mm = 1e4F;
// The eye: so far off that the renderer's rays are parallel.
constexpr float eye_mm = 1e7F;

} // namespace

const wgpu::TextureView* PatternPrint::draw(const render::Gpu& gpu, const ClothLook& look,
                                            const editor::Drape& drape,
                                            const pattern::Project& shown, const editor::View& view,
                                            float pixels_per_unit, const render::Colour& paper) {
    const sim::SimMesh& mesh = drape.model().mesh;
    std::vector<bool> pieces;
    for (std::size_t p = 0; p < look.parts().size(); ++p) {
        const pattern::Piece& meshed = drape.meshed_pieces()[p];
        const pattern::Piece* now = pattern::find_piece(shown, meshed.id);
        pieces.push_back(look.materials()[look.parts()[p].material].texture != nullptr &&
                         now != nullptr && *now == meshed);
    }
    if (failed_ || std::ranges::find(pieces, true) == pieces.end()) {
        return nullptr;
    }
    if (!ready_) {
        std::string error;
        ready_ = renderer_.init(gpu, error);
        failed_ = !ready_;
        if (failed_) {
            return nullptr;
        }
    }
    if (look_revision_ != look.revision() || pieces_ != pieces) {
        look_revision_ = look.revision();
        pieces_ = pieces;
        std::vector<render::Point3f> points;
        points.reserve(mesh.pattern_mm.size());
        std::vector<render::Part> parts;
        for (std::size_t p = 0; p < pieces.size(); ++p) {
            for (std::uint32_t v = mesh.piece_vertex_offset[p]; v < mesh.piece_vertex_offset[p + 1];
                 ++v) {
                points.push_back({static_cast<float>(mesh.pattern_mm[v].x),
                                  static_cast<float>(mesh.pattern_mm[v].y),
                                  layer_mm * static_cast<float>(p)});
            }
            if (pieces[p]) {
                parts.push_back(look.parts()[p]);
            }
        }
        std::vector<render::Material> materials = look.materials();
        for (render::Material& m : materials) {
            m.lit = false;
            m.opacity = 1.0F;
            m.normal_map = nullptr;
        }
        renderer_.set_mesh(gpu, render::Layer::garment,
                           {.positions = points,
                            .triangles = mesh.triangles,
                            .parts = parts,
                            .print = look.surface().print,
                            .joined = {},
                            .thickness = {},
                            .free_edges = {}});
        renderer_.set_materials(gpu, render::Layer::garment, materials);
    }
    const auto pixels = [pixels_per_unit](double units) {
        return static_cast<std::uint32_t>(std::max(1.0, std::round(units * pixels_per_unit)));
    };
    target_.resize(gpu, pixels(view.canvas_size().x), pixels(view.canvas_size().y));
    if (!target_.valid()) {
        return nullptr;
    }
    // Pattern millimetres to the canvas, straight on.
    const auto across = static_cast<float>(2.0 * view.scale() / view.canvas_size().x);
    const auto up = static_cast<float>(2.0 * view.scale() / view.canvas_size().y);
    const auto x = static_cast<float>(view.centre().x);
    const auto y = static_cast<float>(view.centre().y);
    render::SceneView scene;
    scene.view_projection = {
        across,           0.0F, 0.0F,        0.0F,    0.0F, up,  0.0F, 0.0F, 0.0F, 0.0F,
        -0.5F / depth_mm, 0.0F, -across * x, -up * y, 0.5F, 1.0F};
    scene.eye = {x, y, eye_mm};
    scene.above = paper;
    scene.below = paper;
    renderer_.draw(gpu, target_, scene);
    return &target_.view();
}

} // namespace fuail::app
