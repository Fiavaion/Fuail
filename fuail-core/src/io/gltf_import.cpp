// glTF 2.0 import of an avatar's body mesh (FR-AVA-07, NFR-QUAL-05), through cgltf. cgltf parses
// the JSON or GLB container and loads the buffers, which come from the file itself or from the
// project's container through the file callbacks below, never from disk or the network (D16);
// cgltf_validate then checks every accessor against its buffer before any is read.
#include "body_builder.hpp"

#include <fuail/core/mesh_import.hpp>

#include <array>
#include <cgltf.h>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace fuail::io {
namespace {

using detail::BodyBuilder;
using detail::BuildResult;

// The container's entries, through which cgltf reads a buffer named by a relative URI.
struct Entries {
    const std::map<std::string, std::vector<std::uint8_t>>* files = nullptr;
    std::string missing; // the entry asked for and not found
};

cgltf_result read_entry(const cgltf_memory_options* /*memory*/, const cgltf_file_options* options,
                        const char* path, cgltf_size* size, void** data) {
    auto* entries = static_cast<Entries*>(options->user_data);
    const auto found = entries->files->find(path);
    if (found == entries->files->end()) {
        entries->missing = path;
        return cgltf_result_file_not_found;
    }
    // cgltf asks for the length the JSON declares, and trusts it from then on.
    if (*size > found->second.size()) {
        return cgltf_result_data_too_short;
    }
    // cgltf only reads a loaded buffer, and release_entry does not free it.
    *size = found->second.size();
    *data = const_cast<std::uint8_t*>(found->second.data());
    return cgltf_result_success;
}

void release_entry(const cgltf_memory_options* /*memory*/, const cgltf_file_options* /*options*/,
                   void* /*data*/) {
}

bool compressed_extension(const char* name) {
    return std::strcmp(name, "KHR_draco_mesh_compression") == 0 ||
           std::strcmp(name, "EXT_meshopt_compression") == 0 ||
           std::strcmp(name, "KHR_meshopt_compression") == 0;
}

class Reader {
public:
    Reader(double scale_to_m, Message& error) : builder_(scale_to_m), error_(error) {}

    // Adds the node's mesh, placed by the node's world transform; false after a problem.
    bool add(const cgltf_node& node) {
        std::array<float, 16> m{};
        cgltf_node_transform_world(&node, m.data());
        detail::Matrix world{};
        for (std::size_t i = 0; i < world.size(); ++i) {
            world[i] = m[i];
        }
        for (cgltf_size i = 0; i < node.mesh->primitives_count; ++i) {
            if (!add(node.mesh->primitives[i], world)) {
                return false;
            }
        }
        return true;
    }

    std::optional<sim::BodyMesh> finish() {
        if (builder_.mesh().triangles.empty()) {
            return fail("gltf.error.no_triangles");
        }
        return std::move(builder_.mesh());
    }

    std::nullopt_t fail(const char* key) {
        error_ = Message{key, {}};
        return std::nullopt;
    }

private:
    bool failed(BuildResult r) {
        if (r == BuildResult::too_large) {
            fail("gltf.error.too_large");
        } else if (r == BuildResult::bad_position) {
            fail("gltf.error.bad_position");
        }
        return r != BuildResult::ok;
    }

    bool add(const cgltf_primitive& p, const detail::Matrix& world) {
        if (p.type != cgltf_primitive_type_triangles &&
            p.type != cgltf_primitive_type_triangle_strip &&
            p.type != cgltf_primitive_type_triangle_fan) {
            return true; // points and lines hold no surface
        }
        if (p.has_draco_mesh_compression) {
            fail("gltf.error.compressed");
            return false;
        }
        const cgltf_accessor* pos = cgltf_find_accessor(&p, cgltf_attribute_type_position, 0);
        if (pos == nullptr || pos->type != cgltf_type_vec3 ||
            (pos->buffer_view == nullptr && !pos->is_sparse)) {
            fail("gltf.error.unreadable");
            return false;
        }
        if (pos->count > detail::max_body_vertices) {
            fail("gltf.error.too_large");
            return false;
        }
        std::vector<float> xyz(pos->count * 3);
        if (cgltf_accessor_unpack_floats(pos, xyz.data(), xyz.size()) != xyz.size()) {
            fail("gltf.error.unreadable");
            return false;
        }
        std::vector<std::uint32_t> index;
        if (p.indices != nullptr) {
            if (p.indices->count > 3 * detail::max_body_triangles + 2) {
                fail("gltf.error.too_large");
                return false;
            }
            index.resize(p.indices->count);
            if (cgltf_accessor_unpack_indices(p.indices, index.data(), sizeof(std::uint32_t),
                                              index.size()) != index.size()) {
                fail("gltf.error.unreadable");
                return false;
            }
            for (const std::uint32_t i : index) {
                if (i >= pos->count) {
                    fail("gltf.error.unreadable");
                    return false;
                }
            }
        } else {
            index.resize(pos->count);
            for (std::size_t i = 0; i < index.size(); ++i) {
                index[i] = static_cast<std::uint32_t>(i);
            }
        }
        builder_.begin(world);
        for (std::size_t v = 0; v < pos->count; ++v) {
            if (failed(builder_.vertex(xyz[3 * v], xyz[3 * v + 1], xyz[3 * v + 2]))) {
                return false;
            }
        }
        const std::size_t n = index.size();
        if (p.type == cgltf_primitive_type_triangles) {
            for (std::size_t i = 0; i + 2 < n; i += 3) {
                if (failed(builder_.triangle(index[i], index[i + 1], index[i + 2]))) {
                    return false;
                }
            }
        } else if (p.type == cgltf_primitive_type_triangle_strip) {
            // Every other triangle of a strip is turned over to keep the strip's winding.
            for (std::size_t i = 0; i + 2 < n; ++i) {
                const bool odd = i % 2 == 1;
                if (failed(builder_.triangle(index[odd ? i + 1 : i], index[odd ? i : i + 1],
                                             index[i + 2]))) {
                    return false;
                }
            }
        } else {
            for (std::size_t i = 1; i + 1 < n; ++i) {
                if (failed(builder_.triangle(index[0], index[i], index[i + 1]))) {
                    return false;
                }
            }
        }
        return true;
    }

    BodyBuilder builder_;
    Message& error_;
};

} // namespace

std::vector<std::string> gltf_buffer_entries(std::span<const std::uint8_t> bytes,
                                             const std::string& name) {
    std::vector<std::string> out;
    const cgltf_options options{};
    cgltf_data* parsed = nullptr;
    if (bytes.empty() ||
        cgltf_parse(&options, bytes.data(), bytes.size(), &parsed) != cgltf_result_success) {
        return out;
    }
    const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, cgltf_free);
    const std::string folder = name.substr(0, name.find_last_of('/') + 1);
    for (cgltf_size i = 0; i < data->buffers_count; ++i) {
        const char* uri = data->buffers[i].uri;
        if (uri == nullptr || std::strncmp(uri, "data:", 5) == 0 ||
            std::strstr(uri, "://") != nullptr) {
            continue;
        }
        std::string path(uri);
        path.resize(cgltf_decode_uri(path.data()));
        out.push_back(folder + path);
    }
    return out;
}

std::optional<sim::BodyMesh>
import_gltf_mesh(std::span<const std::uint8_t> bytes, const std::string& name,
                 const std::map<std::string, std::vector<std::uint8_t>>& files, double scale_to_m,
                 Message& error) {
    if (!(scale_to_m > 0.0) || !std::isfinite(scale_to_m)) {
        error = Message{"obj.error.bad_scale", {}};
        return std::nullopt;
    }
    Reader reader(scale_to_m, error);
    Entries entries{&files, {}};
    cgltf_options options{};
    options.file.read = read_entry;
    options.file.release = release_entry;
    options.file.user_data = &entries;
    cgltf_data* parsed = nullptr;
    if (bytes.empty() ||
        cgltf_parse(&options, bytes.data(), bytes.size(), &parsed) != cgltf_result_success) {
        return reader.fail("gltf.error.unreadable");
    }
    const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, cgltf_free);
    for (cgltf_size i = 0; i < data->extensions_required_count; ++i) {
        if (compressed_extension(data->extensions_required[i])) {
            return reader.fail("gltf.error.compressed");
        }
    }
    for (cgltf_size i = 0; i < data->buffer_views_count; ++i) {
        if (data->buffer_views[i].has_meshopt_compression) {
            return reader.fail("gltf.error.compressed");
        }
    }
    const cgltf_result loaded = cgltf_load_buffers(&options, data.get(), name.c_str());
    if (loaded == cgltf_result_file_not_found && !entries.missing.empty()) {
        error = Message{"gltf.error.missing_buffer", {{"name", entries.missing}}};
        return std::nullopt;
    }
    if (loaded != cgltf_result_success || cgltf_validate(data.get()) != cgltf_result_success) {
        return reader.fail("gltf.error.unreadable");
    }
    // The default scene's node trees (cgltf_validate refuses cycles and nodes with two parents),
    // or every root node if the file names no scene. Skins are not applied: the bind pose.
    std::vector<const cgltf_node*> todo;
    const cgltf_scene* scene =
        data->scene != nullptr ? data->scene : (data->scenes_count > 0 ? data->scenes : nullptr);
    if (scene != nullptr) {
        for (cgltf_size i = scene->nodes_count; i-- > 0;) {
            todo.push_back(scene->nodes[i]);
        }
    } else {
        for (cgltf_size i = data->nodes_count; i-- > 0;) {
            if (data->nodes[i].parent == nullptr) {
                todo.push_back(&data->nodes[i]);
            }
        }
    }
    while (!todo.empty()) {
        const cgltf_node* node = todo.back();
        todo.pop_back();
        if (node->mesh != nullptr && !reader.add(*node)) {
            return std::nullopt;
        }
        for (cgltf_size i = node->children_count; i-- > 0;) {
            todo.push_back(node->children[i]);
        }
    }
    return reader.finish();
}

} // namespace fuail::io
