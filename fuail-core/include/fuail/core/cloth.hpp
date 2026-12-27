// The garment as cloth to look at (FR-VIS-01, FR-EXP-02; ADR 0011): what the 3D window and the
// exports add to the simulation mesh, so that both show the same garment.
#pragma once

#include <fuail/core/image.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fuail::cloth {

using Files = std::map<std::string, std::vector<std::uint8_t>>;

// Per vertex, the first vertex of those sewn to it, itself included.
[[nodiscard]] std::vector<std::uint32_t> joined_vertices(const sim::Model& model);

// An edge of one triangle only once the seams are sewn, from a to b as that triangle winds.
struct FreeEdge {
    std::uint32_t a = 0;
    std::uint32_t b = 0;
    std::uint32_t piece = 0; // its index in SimMesh::pieces

    friend bool operator==(const FreeEdge&, const FreeEdge&) = default;
};

struct Surface {
    std::vector<std::uint32_t> joined{};       // joined_vertices
    std::vector<std::array<float, 2>> print{}; // per vertex, fabric::print_point
    std::vector<float> thickness{};            // per vertex, m: as painted, with any interfacing
    std::vector<FreeEdge> free_edges{};
};

// The surface of a model built from `project`.
[[nodiscard]] Surface surface(const pattern::Project& project, const sim::Model& model);

// The garment as a binary glTF 2.0 file (.glb), in metres and +Y up as glTF has them: one node per
// piece, named after it. `thick`: its right and wrong sides apart by the cloth's thickness, each in
// its own material, and its free edges closed. Otherwise one surface, seen from both sides in the
// right side's material. `positions` are the garment's, world, m, one for each vertex of the model
// built from `project`; `files` holds the project's images. What the file holds:
// docs/formats/gltf-export.md. Same input, same bytes. On failure returns nullopt and sets `error`
// to a "gltf.export.*" key.
[[nodiscard]] std::optional<std::vector<std::uint8_t>>
export_glb(const pattern::Project& project, const sim::Model& model,
           std::span<const sim::Vec3f> positions, const Files& files, bool thick, Message& error);

} // namespace fuail::cloth
