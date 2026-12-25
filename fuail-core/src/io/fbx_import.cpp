// FBX import of an avatar's body mesh (FR-AVA-07, NFR-QUAL-05), through ufbx, which reads binary
// and ASCII FBX from memory and converts the scene to metres, +Y up, right-handed. Each node
// holding a mesh contributes the mesh's vertices placed by the node's geometry-to-world matrix and
// its faces triangulated. Skinning is not evaluated, so a skinned mesh keeps its bind pose.
#include "body_builder.hpp"

#include <fuail/core/mesh_import.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <ufbx.h>
#include <utility>
#include <vector>

namespace fuail::io {
namespace {

using detail::BuildResult;

// A file that needs more than this to read is refused, however small it is itself.
constexpr std::size_t max_memory = std::size_t{4} << 30U;

std::optional<sim::BodyMesh> fail(Message& error, const char* key) {
    error = Message{key, {}};
    return std::nullopt;
}

std::optional<sim::BodyMesh> fail(Message& error, BuildResult r) {
    return fail(error,
                r == BuildResult::too_large ? "fbx.error.too_large" : "fbx.error.bad_position");
}

} // namespace

std::optional<sim::BodyMesh> import_fbx_mesh(std::span<const std::uint8_t> bytes, double scale_to_m,
                                             Message& error) {
    if (!(scale_to_m > 0.0) || !std::isfinite(scale_to_m)) {
        return fail(error, "obj.error.bad_scale");
    }
    if (bytes.empty()) {
        return fail(error, "fbx.error.unreadable");
    }
    ufbx_load_opts options{};
    options.ignore_animation = true;
    options.ignore_embedded = true;
    options.target_axes = ufbx_axes_right_handed_y_up;
    options.target_unit_meters = 1.0;
    options.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
    options.temp_allocator.memory_limit = max_memory;
    options.result_allocator.memory_limit = max_memory;
    ufbx_error load_error{};
    const std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> scene(
        ufbx_load_memory(bytes.data(), bytes.size(), &options, &load_error), ufbx_free_scene);
    if (!scene) {
        return fail(error, "fbx.error.unreadable");
    }
    detail::BodyBuilder builder(scale_to_m);
    std::vector<std::uint32_t> corners;
    for (std::size_t n = 0; n < scene->nodes.count; ++n) {
        const ufbx_node& node = *scene->nodes.data[n];
        if (node.mesh == nullptr) {
            continue;
        }
        const ufbx_mesh& mesh = *node.mesh;
        detail::Matrix world{};
        for (std::size_t c = 0; c < 4; ++c) {
            for (std::size_t r = 0; r < 3; ++r) {
                world[4 * c + r] = node.geometry_to_world.v[3 * c + r];
            }
        }
        world[15] = 1.0;
        builder.begin(world);
        for (std::size_t v = 0; v < mesh.vertices.count; ++v) {
            const ufbx_vec3 p = mesh.vertices.data[v];
            if (const BuildResult r = builder.vertex(p.x, p.y, p.z); r != BuildResult::ok) {
                return fail(error, r);
            }
        }
        corners.resize(3 * mesh.max_face_triangles);
        for (std::size_t f = 0; f < mesh.faces.count; ++f) {
            const std::uint32_t count =
                ufbx_triangulate_face(corners.data(), corners.size(), &mesh, mesh.faces.data[f]);
            for (std::uint32_t t = 0; t < count; ++t) {
                std::array<std::uint32_t, 3> v{};
                for (std::size_t k = 0; k < 3; ++k) {
                    const std::uint32_t corner = corners[std::size_t{3} * t + k];
                    if (corner >= mesh.vertex_indices.count ||
                        mesh.vertex_indices.data[corner] >= mesh.vertices.count) {
                        return fail(error, "fbx.error.unreadable");
                    }
                    v[k] = mesh.vertex_indices.data[corner];
                }
                if (const BuildResult r = builder.triangle(v[0], v[1], v[2]);
                    r != BuildResult::ok) {
                    return fail(error, r);
                }
            }
        }
    }
    if (builder.mesh().triangles.empty()) {
        return fail(error, "fbx.error.no_triangles");
    }
    return std::move(builder.mesh());
}

} // namespace fuail::io
