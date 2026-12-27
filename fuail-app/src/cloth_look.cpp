#include "cloth_look.hpp"

#include <fuail/core/fabric.hpp>

#include <algorithm>
#include <utility>

namespace fuail::app {

namespace {

render::Colour colour(const fabric::Rgb& c) {
    return {c[0], c[1], c[2], 1.0};
}

bool same_frame(const fabric::PrintFrame& a, const fabric::PrintFrame& b) {
    return a.origin == b.origin && a.across == b.across && a.along == b.along &&
           a.width_mm == b.width_mm;
}

} // namespace

bool ClothLook::Source::same(const Source& other) const {
    return mesh_revision == other.mesh_revision && fabrics == other.fabrics &&
           std::ranges::equal(frames, other.frames, same_frame) &&
           std::ranges::equal(vertices, other.vertices, {}, &sim::VertexParams::thickness,
                              &sim::VertexParams::thickness);
}

std::shared_ptr<const Image> ClothLook::image(const std::string& name, const cloth::Files& files) {
    const auto file = files.find(name);
    if (name.empty() || file == files.end()) {
        return nullptr;
    }
    Picture& known = pictures_[name];
    if (known.file != file->second) {
        known.file = file->second;
        std::optional<Image> read = io::decode_png(file->second);
        known.image = read ? std::make_shared<const Image>(std::move(*read)) : nullptr;
    }
    return known.image;
}

void ClothLook::update(const pattern::Project& project, const sim::Model& model,
                       const cloth::Files& files, std::uint32_t mesh_revision) {
    const sim::SimMesh& mesh = model.mesh;
    Source now;
    now.mesh_revision = mesh_revision;
    now.vertices = model.params.vertices;
    for (const Uuid& id : mesh.pieces) {
        const pattern::Piece* piece = pattern::find_piece(project, id);
        now.fabrics.push_back(fabric::fabric_of(project, id));
        now.frames.push_back(piece != nullptr ? fabric::print_frame(project, *piece)
                                              : fabric::PrintFrame{});
    }
    if (source_ && source_->same(now)) {
        return;
    }
    ++revision_;
    surface_ = cloth::surface(project, model);
    parts_.clear();
    materials_.clear();
    std::vector<const fabric::Fabric*> made; // the fabric of each material
    for (std::size_t p = 0; p < mesh.pieces.size(); ++p) {
        const fabric::Fabric& fabric = now.fabrics[p];
        const auto known = std::ranges::find_if(
            made, [&](const fabric::Fabric* f) { return f->appearance == fabric.appearance; });
        const auto material = static_cast<std::uint32_t>(known - made.begin());
        if (known == made.end()) {
            made.push_back(&fabric);
            const fabric::Appearance& look = fabric.appearance;
            render::Material m;
            m.front = colour(look.front);
            m.back = colour(look.back);
            m.sheen = colour(look.sheen);
            m.sheen_roughness = static_cast<float>(look.sheen_roughness);
            m.roughness = static_cast<float>(look.roughness);
            m.opacity = static_cast<float>(look.opacity);
            m.texture = image(look.texture, files);
            m.normal_map = image(look.normal_map, files);
            materials_.push_back(std::move(m));
        }
        parts_.push_back({mesh.piece_triangle_offset[p],
                          mesh.piece_triangle_offset[p + 1] - mesh.piece_triangle_offset[p],
                          material});
    }
    free_edges_.clear();
    free_edges_.reserve(surface_.free_edges.size());
    for (const cloth::FreeEdge& e : surface_.free_edges) {
        free_edges_.push_back({e.a, e.b, e.piece});
    }
    source_ = std::move(now);
}

} // namespace fuail::app
