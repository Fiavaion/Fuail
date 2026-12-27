// The garment's cloth as the renderer takes it (FR-FAB-07, FR-VIS-01, FR-VIS-02; ADR 0011): the
// surface of the simulation mesh (fuail::cloth) and its fabrics as materials. The garment window
// and the pattern window's print share one, so they show the same cloth.
#pragma once

#include <fuail/core/cloth.hpp>
#include <fuail/core/image.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/print.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/render/scene.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fuail::app {

class ClothLook {
public:
    // Follows the project and the model built from it; `mesh_revision` changes when the model's
    // mesh does. Cheap when nothing that shows has changed.
    void update(const pattern::Project& project, const sim::Model& model, const cloth::Files& files,
                std::uint32_t mesh_revision);
    // Changes with anything below.
    [[nodiscard]] std::uint32_t revision() const { return revision_; }

    [[nodiscard]] const cloth::Surface& surface() const { return surface_; }
    [[nodiscard]] const std::vector<render::Part>& parts() const { return parts_; } // one a piece
    [[nodiscard]] const std::vector<render::FreeEdge>& free_edges() const { return free_edges_; }
    [[nodiscard]] const std::vector<render::Material>& materials() const { return materials_; }

private:
    // What the look is made from.
    struct Source {
        std::uint32_t mesh_revision = 0;
        std::vector<fabric::Fabric> fabrics{}; // by piece, as the mesh has them
        std::vector<fabric::PrintFrame> frames{};
        std::vector<sim::VertexParams> vertices{};

        [[nodiscard]] bool same(const Source& other) const;
    };
    struct Picture {
        std::vector<std::uint8_t> file{};
        std::shared_ptr<const Image> image{}; // nullptr when it cannot be read
    };

    [[nodiscard]] std::shared_ptr<const Image> image(const std::string& name,
                                                     const cloth::Files& files);

    std::optional<Source> source_{};
    std::uint32_t revision_ = 0;
    cloth::Surface surface_{};
    std::vector<render::Part> parts_{};
    std::vector<render::FreeEdge> free_edges_{};
    std::vector<render::Material> materials_{};
    std::map<std::string, Picture> pictures_{};
};

} // namespace fuail::app
