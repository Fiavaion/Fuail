// glTF and FBX import of an avatar's body mesh to drape on (FR-AVA-07). OBJ import is in obj.hpp.
//
// Each reader merges every triangle mesh in the file into one sim::BodyMesh in the file's world
// frame: each mesh is placed by its node's transforms, then every position is multiplied by
// scale_to_m. Skinned meshes are read in their bind pose: skins, morph targets and animation are
// not applied. Never throws on bad input: on failure returns nullopt and sets `error` to a
// string-table key (D17).
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/sim.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fuail::io {

// A glTF 2.0 file, binary (.glb) or JSON (.gltf), whose units are metres and +Y up by the
// specification. `name` is the file's container entry name; a buffer the file names by a relative
// URI is the entry of that name in the same folder of `files` (pattern::ProjectFile::files), and
// data: URIs and the .glb binary chunk are read from the file itself. Nothing is read from disk.
// Primitives of mode triangles, triangle strip and triangle fan are read; points and lines are
// skipped. Errors: "obj.error.bad_scale" for a scale that is not above 0; "gltf.error.unreadable"
// for a damaged file or one that is not glTF 2.0; "gltf.error.missing_buffer" (with the buffer's
// entry name) for a buffer not in `files`; "gltf.error.compressed" for Draco or meshopt geometry;
// "gltf.error.bad_position" for a position beyond 10 km once scaled; "gltf.error.too_large" for
// more than 2^25 vertices or triangles; "gltf.error.no_triangles" for none at all.
[[nodiscard]] std::optional<sim::BodyMesh>
import_gltf_mesh(std::span<const std::uint8_t> bytes, const std::string& name,
                 const std::map<std::string, std::vector<std::uint8_t>>& files, double scale_to_m,
                 Message& error);

// The container entries a glTF file's external buffers are read from by import_gltf_mesh(): each
// relative URI, in the folder of `name`. Empty for a file that has none or is damaged.
[[nodiscard]] std::vector<std::string> gltf_buffer_entries(std::span<const std::uint8_t> bytes,
                                                           const std::string& name);

// An FBX file, binary or ASCII, converted to metres, +Y up and right-handed from the units and axes
// the file declares. Embedded media and animation are not read. Errors: "obj.error.bad_scale";
// "fbx.error.unreadable" for a damaged file or one that is not FBX; "fbx.error.bad_position",
// "fbx.error.too_large" and "fbx.error.no_triangles" as for glTF.
[[nodiscard]] std::optional<sim::BodyMesh> import_fbx_mesh(std::span<const std::uint8_t> bytes,
                                                           double scale_to_m, Message& error);

} // namespace fuail::io
