// Triangulation of pattern pieces for simulation (FR-SIM-01, NFR-PERF-04). The mesh is derived
// from the pattern and disposable (D8): anything a user authors stays on pattern geometry, and
// reaches the mesh through the track records below (the UUID of an outline, hole or internal-path
// segment and an arc-length fraction along it), never through stored vertex indices. Seams and
// darts come back as vertex pairs per mesh. Millimetres, in pattern space (D10).
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstdint>
#include <optional>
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

// A mesh vertex on an outline, hole or internal path segment. The segment is named by the UUID of
// its start node (ADR 0002); the fraction is by arc length, in [0, 1), except at the last node of
// an open internal path, which is fraction 1 of the last segment. Feature nodes (see
// mesh_project) are vertices with fraction 0 on the edge they start; other nodes need not be
// vertices, and a short edge inside a smooth run may hold no vertex at all.
struct TrackVertex {
    std::uint32_t vertex = 0;
    Uuid edge;
    double fraction = 0.0;
};

struct PieceMesh {
    Uuid piece;
    std::vector<pattern::Vec2> positions;                // pattern space, mm
    std::vector<std::array<std::uint32_t, 3>> triangles; // anticlockwise
    std::vector<TrackVertex> boundary;                   // outline loop, then each hole loop
    // The vertices each internal path passes through, path by path in order. Where a line meets
    // the outline, a hole or another line, its vertex there may be one it shares with them.
    std::vector<TrackVertex> lines;
    std::vector<Message> warnings; // problems that did not stop meshing, as string-table keys
};

// A vertex of one piece's mesh.
struct VertexRef {
    Uuid piece;
    std::uint32_t vertex = 0;
};

// Two vertices sewn together: one from side a, one from side b.
struct VertexPair {
    VertexRef a;
    VertexRef b;
};

// The vertex pairs of one seam or dart, in sewing order, from the first run end to the last.
struct SewnPairs {
    Uuid id; // the seam's UUID, or the dart's
    std::vector<VertexPair> pairs;
};

// A mesh vertex placed in 3D, mm: where the garment is, as opposed to where the vertex lies in the
// pattern.
struct Vec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    friend bool operator==(const Vec3&, const Vec3&) = default;
};

struct ProjectMesh {
    std::vector<PieceMesh> pieces; // in project order
    std::vector<SewnPairs> seams;  // in project order
    // Each dart's legs, leg_a -> apex paired with leg_b -> apex, piece by piece in dart order. The
    // last pair is the apex with itself.
    std::vector<SewnPairs> darts;
};

// Segments for an edge of this length at this particle distance: round(length / h), at least 1.
[[nodiscard]] std::uint32_t default_segments(double length_mm, double particle_distance_mm);

// One segment count for both sides of a seam: the default count for the mean of their
// lengths. So the longer side's segments come out a little longer than h and the shorter
// side's a little shorter.
[[nodiscard]] std::uint32_t match_counts(double length_a_mm, double length_b_mm,
                                         double particle_distance_mm);

// Meshes every piece of a valid project, in project order, with matching vertices along every
// seam and dart (FR-SIM-01, ADR 0003).
//
// Each outline and hole is split at its feature nodes: corners turning by more than 30 degrees,
// and on the outline the dart nodes, the fold edge's ends and nodes where the seam allowance
// changes. The runs between them are sampled at equal arc length, whatever nodes lie inside
// (dense polylines from DXF or tracing). Every closed loop gets at least three boundary vertices;
// internal lines (all kinds; regions closed) become conforming edges through a vertex at each of
// their nodes, and where one meets or ends within 0.3 h of an outline or hole edge, a boundary
// vertex is inserted there (spacing between such points on an edge is at least 0.2 h); internal
// points become vertices; holes stay empty. Interior vertices start on an equilateral lattice
// aligned to the grainline and are smoothed.
//
// Seams. Each seam gets one segment count N from its two sides' sewn lengths (match_counts, raised
// where a side runs along a part of the piece too narrow for h, and to at least one segment per
// interval below). Its breakpoints are, on each side in sewing order, the ends of its runs, the
// darts inside them, and the feature nodes, internal-line meetings and internal-path nodes inside
// them, as fractions of the side's length; breakpoints of the two sides closer than 0.2 h merge,
// each side keeping its own. N is split over the intervals between breakpoints in proportion to
// their length (largest remainder, at least one each), and each side gets N + 1 vertices at equal
// spacing within each interval, so the two sides pair one to one in sewing order, with a vertex
// at every run end of both sides. At a dart inside a run, the two leg ends are one point once the
// dart is closed; the pair names the leg end sewn first. Darts are sewn the same way, leg to leg.
//
// Layers: where two seams sew the same stretch (a pleat's folds and the band over them), the later
// one in the project takes over the vertices that the earlier one put there. A breakpoint of the
// later seam's other side may still add a vertex that the earlier seam does not pair.
//
// Limit: where another internal line crosses a sewn internal line, the triangulation adds a vertex
// at the crossing that no pair names.
//
// Same input, same output, byte for byte. On failure returns nullopt and sets `error` to a
// string-table key with its values (D17).
[[nodiscard]] std::optional<ProjectMesh> mesh_project(const pattern::Project& project,
                                                      const MeshSettings& settings, Message& error);

} // namespace fuail::mesh
