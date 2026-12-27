// OBJ export of the garment mesh (FR-EXP-01): welded or unwelded at seams, thin or thick, with
// the pattern layout as UVs. What the file holds: docs/formats/obj-export.md. And OBJ import of a
// static body mesh to drape on (FR-SIM-03).
#pragma once

#include <fuail/core/export_frame.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::io {

// What the positions are: the pattern laid flat (pattern x and y, z along its normal), or the
// draped garment in the world frame of ADR 0005 (+Y up, +Z the body's front, +X its left).
enum class ObjAxes : std::uint8_t { pattern, world };

struct ObjOptions {
    ObjUnits units = ObjUnits::mm;
    // Merge every seam and dart vertex pair into one vertex, at the mean of the positions merged.
    bool welded = false;
    // Offset each vertex by half the fabric's thickness both ways along its normal and close the
    // two surfaces with walls along the open edges, so each piece (or the welded garment) is a
    // closed shell.
    bool thick = false;
    ObjAxes axes = ObjAxes::pattern; // what the positions given are; the header says so
    UpAxis up = UpAxis::y;           // which way ObjAxes::world stands in the file
};

// Each piece's mesh laid flat as the student arranged it: pattern x and y, z = 0, mm.
[[nodiscard]] std::vector<std::vector<mesh::Vec3>> flat_positions(const mesh::ProjectMesh& mesh);

// The garment as OBJ text. `positions` holds, piece by piece, a 3D position in mm for every
// vertex of that piece's mesh, indexed like PieceMesh::positions. The project must pass
// pattern::validate and the mesh must be mesh_project's for it. UVs are the pattern layout
// scaled uniformly into 0 to 1. Same input, same bytes. On failure returns nullopt and sets
// `error` to a string-table key with its values (D17).
[[nodiscard]] std::optional<std::string>
export_obj(const pattern::Project& project, const mesh::ProjectMesh& mesh,
           std::span<const std::vector<mesh::Vec3>> positions, const ObjOptions& options,
           Message& error);

// A body mesh from OBJ text: every `v` position times scale_to_m (0.001 for a file in
// millimetres), and every `f` face, fanned into triangles from its first corner. Corners may be
// `v`, `v/vt`, `v//vn` or `v/vt/vn`, and negative indices count back from the last vertex read.
// Every other statement is skipped. Never throws on bad text. On failure returns nullopt and sets
// `error` to an "obj.error.*" string-table key: a scale that is not above 0, a line that cannot
// be read (with its number), a face naming a vertex not yet read, a position beyond 10 km, more
// than 2^25 vertices or triangles, or no faces at all.
[[nodiscard]] std::optional<sim::BodyMesh> import_obj_mesh(std::string_view text, double scale_to_m,
                                                           Message& error);

} // namespace fuail::io
