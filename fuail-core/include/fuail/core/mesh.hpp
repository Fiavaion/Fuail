// Triangulation of pattern pieces for simulation (FR-SIM-01, NFR-PERF-04). The mesh is derived
// from the pattern and disposable (D8): anything a user authors stays on pattern geometry, and
// reaches the mesh through the boundary records below (outline edge UUID and arc-length
// fraction), never through stored vertex indices. Millimetres, in pattern space (D10).
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace fuail::mesh {

inline constexpr double min_particle_distance_mm = 3.0;
inline constexpr double max_particle_distance_mm = 30.0;

struct MeshSettings {
    // Target triangle edge length, mm (FR-SIM-01: default 10, range 3 to 30).
    double particle_distance_mm = 10.0;
    // How far a flattened curve may stray from the true curve, mm, where the mesher tests
    // internal lines and points against the piece's outline and holes. Above 0.
    double flatness_mm = 0.05;
};

// A mesh vertex on an outline or hole edge. The edge is named by the UUID of its start node
// (ADR 0002); the fraction is by arc length, in [0, 1). Feature nodes (see mesh_project) are
// vertices with fraction 0 on the edge they start; other nodes need not be vertices, and a short
// edge inside a smooth run may hold no vertex at all.
struct BoundaryVertex {
    std::uint32_t vertex = 0;
    Uuid edge;
    double fraction = 0.0;
};

struct PieceMesh {
    Uuid piece;
    std::vector<pattern::Vec2> positions;                // pattern space, mm
    std::vector<std::array<std::uint32_t, 3>> triangles; // anticlockwise
    std::vector<BoundaryVertex> boundary;                // outline loop, then each hole loop
    std::vector<Message> warnings; // problems that did not stop meshing, as string-table keys
};

// Forces the number of mesh segments along one outline or hole edge, so two edges that will
// be sewn together get the same number of vertices (PRD §7 M1). Seams arrive in M2.
struct EdgeCount {
    Uuid piece;
    Uuid edge;
    std::uint32_t segments = 1;
};

// Segments for an edge of this length at this particle distance: round(length / h), at least 1.
[[nodiscard]] std::uint32_t default_segments(double length_mm, double particle_distance_mm);

// One segment count for both edges of a sewn pair: the default count for the mean of their
// lengths. So the longer edge's segments come out a little longer than h and the shorter
// one's a little shorter.
[[nodiscard]] std::uint32_t match_counts(double length_a_mm, double length_b_mm,
                                         double particle_distance_mm);

// Meshes every piece of a valid project, in project order. Each outline and hole is split at its
// feature nodes: corners turning by more than 30 degrees, the ends of an edge in forced_counts,
// and on the outline the dart nodes, the fold edge's ends and nodes where the seam allowance
// changes. The runs between them are sampled at equal arc length, whatever nodes lie inside
// (dense polylines from DXF or tracing). A forced edge gets exactly its count. Every closed loop
// gets at least three boundary vertices; internal lines (all kinds;
// regions closed) become conforming edges, and where one meets or ends within 0.3 h of an
// outline or hole edge, a boundary vertex is inserted there (spacing between such points on an
// edge is at least 0.2 h); internal points become vertices; holes stay empty. Interior vertices
// start on an equilateral lattice aligned to the grainline and are smoothed. Same input, same
// output, byte for byte. On failure returns nullopt and sets `error` to a string-table key with its
// values (D17).
[[nodiscard]] std::optional<std::vector<PieceMesh>>
mesh_project(const pattern::Project& project, const MeshSettings& settings,
             std::span<const EdgeCount> forced_counts, Message& error);

} // namespace fuail::mesh
