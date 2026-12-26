// Cloth simulation (D5, D6, ADR 0004; PRD §6.2 and §6.3). The solver works in SI and in float32,
// in a garment-local frame whose origin is the centre of the starting garment's bounding box, and
// reports world positions (Spike A2: float32 one metre from the origin is too coarse for a stiff
// membrane). build_simulation() is the only place pattern millimetres and the fabric's display
// units become SI (D10). User data reaches the solver through pattern geometry, never through
// mesh vertex indices (D8): pins and tacks are bound to the triangle that contains their pattern
// point when the simulation is built. Units and presets: docs/formats/simulation.md.
#pragma once

#include <fuail/core/mesh.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace fuail::avatar {
class BodyModel;
} // namespace fuail::avatar

namespace fuail::sim {

struct Vec3f {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;

    friend bool operator==(const Vec3f&, const Vec3f&) = default;
};

struct Vec3d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    friend bool operator==(const Vec3d&, const Vec3d&) = default;
};

inline constexpr std::uint32_t no_index = std::numeric_limits<std::uint32_t>::max();

// A bending element on an interior edge (v[2], v[3]); v[0] and v[1] are the vertices opposite it.
// A hinge across a welded seam or a dart (FR-SEW-05) takes its edge from one side and names the
// two sewing pairs (indices into ConstraintSet::sewing) that join that edge to the other side; it
// bends only once both pairs have closed. Hinges inside a piece name no pairs.
struct Hinge {
    std::array<std::uint32_t, 4> v{};
    std::array<std::uint32_t, 2> seam_pairs{no_index, no_index};

    friend bool operator==(const Hinge&, const Hinge&) = default;
};

// The simulation mesh: derived and disposable (D8). Vertices are grouped by piece, in the order
// of ProjectMesh::pieces.
struct SimMesh {
    Vec3d origin{};                 // world position of the garment-local frame's origin, m
    std::vector<Vec3f> positions{}; // starting positions, garment-local, m
    std::vector<std::array<std::uint32_t, 3>> triangles{};
    std::vector<Hinge> hinges{};
    std::vector<Uuid> pieces{};                         // in ProjectMesh order
    std::vector<std::uint32_t> piece_vertex_offset{};   // piece i owns [offset[i], offset[i + 1])
    std::vector<std::uint32_t> piece_triangle_offset{}; // likewise for triangles
    std::vector<pattern::Vec2> pattern_mm{};            // each vertex's place in its pattern piece
    // Per piece, its layer (FR-SEW-10): a higher layer stays outside a lower one (ADR 0008).
    // Empty: every piece on layer 0.
    std::vector<std::uint8_t> layers{};
};

// One triangle's material (D6), in SI. `rest` holds the rows of the inverse rest-shape matrix in
// the piece's grain frame (u warp, v weft, m): the deformation gradient is
// F = sum_i x_i (b_i,u, b_i,v), with b_1 = (rest[0], rest[1]), b_2 = (rest[2], rest[3]) and
// b_0 = -(b_1 + b_2).
struct TriangleParams {
    std::array<float, 4> rest{};
    float area = 0.0F;            // rest area, m²
    float stretch_warp = 0.0F;    // N/m
    float stretch_weft = 0.0F;    // N/m
    float shear = 0.0F;           // N/m
    float compression = 1.0F;     // share of the stretch stiffness kept in compression, 0 to 1
    float strain_limit = 0.0F;    // largest principal stretch before the limit acts (1.1 = 10%)
    float limit_stiffness = 0.0F; // N/m, of the strain-limit energy (FR-SIM-09)
    float damping = 0.0F;         // Rayleigh stiffness-proportional damping, s
    float drag = 0.0F;            // air drag coefficient on the normal velocity, dimensionless

    friend bool operator==(const TriangleParams&, const TriangleParams&) = default;
};

// One hinge's bending: energy 0.5 k (d² + 0.5 s d⁴) with d = angle - rest_angle, so the moment
// k (d + s d³) grows by a factor 1 + s at a one-radian fold (bend-angle stiffening).
struct HingeParams {
    float stiffness = 0.0F;  // k, N·m per radian²
    float stiffening = 0.0F; // s, 0 to 1
    float rest_angle = 0.0F; // radians; 0 is flat
    float damping = 0.0F;    // Rayleigh, s

    friend bool operator==(const HingeParams&, const HingeParams&) = default;
};

struct VertexParams {
    float mass = 0.0F;      // lumped mass, kg
    float thickness = 0.0F; // collision offset, m
    float friction = 0.0F;  // Coulomb friction against the colliders, µ (the fabric's cloth-body)
    float friction_cloth = 0.0F; // Coulomb friction against cloth, µ (the fabric's cloth-cloth)

    friend bool operator==(const VertexParams&, const VertexParams&) = default;
};

// Plain arrays, one entry per triangle, hinge and vertex of the SimMesh, so a painted map
// (FR-PNT-07) patches values without a rebuild.
struct ElementParams {
    std::vector<TriangleParams> triangles{};
    std::vector<HingeParams> hinges{};
    std::vector<VertexParams> vertices{};

    friend bool operator==(const ElementParams&, const ElementParams&) = default;
};

struct TrianglePatch {
    std::uint32_t index = 0;
    TriangleParams params{};
};
struct HingePatch {
    std::uint32_t index = 0;
    HingeParams params{};
};
struct VertexPatch {
    std::uint32_t index = 0;
    VertexParams params{};
};
using ElementParamPatch = std::variant<TrianglePatch, HingePatch, VertexPatch>;

// Two vertices sewn together by a zero-rest-length spring (FR-SEW-05). A welded pair stiffens
// once it has closed to within closed_distance_m, and stays stiff. `seam` numbers the seam or dart
// that made the pair: the cloth along one seam does not collide with itself (ADR 0008).
struct SewingPair {
    std::uint32_t a = 0;
    std::uint32_t b = 0;
    bool welded = false;
    std::uint32_t seam = 0;

    friend bool operator==(const SewingPair&, const SewingPair&) = default;
};

inline constexpr float closed_distance_m = 1e-4F;
// A closed pair is only ever this far apart when it has been put there (writePositions).
inline constexpr float parted_distance_m = 1e-3F;

// A point of the cloth: barycentric weights in one triangle.
struct BaryPoint {
    std::uint32_t triangle = 0;
    std::array<float, 3> weights{};

    friend bool operator==(const BaryPoint&, const BaryPoint&) = default;
};

// A point carried by a body mesh, however the body moves: a point of one of its triangles, and an
// offset from it along the triangle's first edge, square to that in its plane, and off its face.
struct BodyHold {
    std::uint32_t triangle = no_index;
    std::array<double, 3> weights{};
    Vec3d offset{}; // m

    friend bool operator==(const BodyHold&, const BodyHold&) = default;
};

// Holds a cloth point to a world point: a pin, or a tack to the body (FR-SEW-09).
struct Pin {
    BaryPoint at{};
    Vec3d target{};       // world, m
    bool to_body = false; // a tack to the body
    // Set by hold_to_body: the solver then holds the cloth here on its body, not at `target`.
    BodyHold carried{};

    friend bool operator==(const Pin&, const Pin&) = default;
};

// Joins two cloth points (FR-SEW-09).
struct Tack {
    BaryPoint a{};
    BaryPoint b{};

    friend bool operator==(const Tack&, const Tack&) = default;
};

// A stretch of elastic between two vertices along its run (FR-SEW-08): energy
// 0.5 stiffness (|x_a - x_b| - rest_length)².
struct ElasticLink {
    std::uint32_t a = 0;
    std::uint32_t b = 0;
    float rest_length = 0.0F; // m
    float stiffness = 0.0F;   // N/m

    friend bool operator==(const ElasticLink&, const ElasticLink&) = default;
};

// Holds one vertex to a world point with its own stiffness: painted pin weight (FR-PNT-01).
struct Anchor {
    std::uint32_t vertex = 0;
    float stiffness = 0.0F; // N/m
    Vec3d target{};         // world, m

    friend bool operator==(const Anchor&, const Anchor&) = default;
};

struct ConstraintSet {
    // Changing the order of `sewing` needs a rebuild: welded hinges name their pairs by index.
    std::vector<SewingPair> sewing{};
    std::vector<Pin> pins{};
    std::vector<Tack> tacks{};
    std::vector<ElasticLink> elastics{};
    std::vector<Anchor> anchors{};
    std::vector<std::uint8_t> frozen{}; // per vertex, 1 = held still (FR-SIM-06); empty = none
    float sewing_stiffness = 1e4F;      // N/m, while draping
    // N, the most an open sewing pair pulls: past sewing_force / sewing_stiffness the spring pulls
    // no harder, so cloth contact (k_c r, 5 N at r = 0.5 mm) always holds against it. Uncapped,
    // a seam 120 mm open pulled 120 N and pressed the cloth between to zero gap (ADR 0008).
    float sewing_force = 3.0F;
    float closed_stiffness = 1e5F; // N/m, a welded pair once closed
    // N/m. At 1e5 a pin outweighed a vertex's inertia over a Normal step so far that ten
    // Gauss-Seidel iterations could not settle the cloth next to it (constraints_test.cpp).
    float pin_stiffness = 1e4F;
    float tack_stiffness = 1e4F; // N/m

    friend bool operator==(const ConstraintSet&, const ConstraintSet&) = default;
};

// An infinite plane, world frame: points x with dot(normal, x) >= offset are outside. `normal`
// has unit length.
struct Plane {
    Vec3f normal{0.0F, 1.0F, 0.0F};
    double offset = 0.0; // m

    friend bool operator==(const Plane&, const Plane&) = default;
};

// A solid ball, world frame: signed distance |x - centre| - radius.
struct Sphere {
    Vec3d centre{};      // m
    double radius = 0.0; // m

    friend bool operator==(const Sphere&, const Sphere&) = default;
};

// A triangle mesh in the world frame, m: a body to drape on (FR-SIM-03). It need not be closed;
// its triangles wind anticlockwise seen from outside.
struct BodyMesh {
    std::vector<Vec3f> positions{};
    std::vector<std::array<std::uint32_t, 3>> triangles{};

    friend bool operator==(const BodyMesh&, const BodyMesh&) = default;
};

// The signed distance to a body, sampled on a regular grid in the world frame: negative inside.
// Sample (i, j, k) lies at origin + spacing (i, j, k) and is distance[i + size[0] (j + size[1] k)].
struct DistanceGrid {
    Vec3d origin{};                      // m
    double spacing = 0.0;                // m
    std::array<std::uint32_t, 3> size{}; // samples along x, y, z
    std::vector<float> distance{};       // m

    friend bool operator==(const DistanceGrid&, const DistanceGrid&) = default;
};

// The default grid spacing, m, and the margin of samples kept round the body's bounding box.
inline constexpr double default_grid_spacing_m = 0.005;
inline constexpr std::uint32_t grid_margin_samples = 3;
// The most samples a grid may hold (256 MB of distances).
inline constexpr std::size_t max_grid_samples = std::size_t{64} << 20U;

// The distance field of a body: at each sample, the distance to the nearest triangle, negative
// where the generalised winding number of the mesh (Jacobson et al. 2013, evaluated
// hierarchically as in Barill et al. 2018) is at least 1/2 in magnitude, so holes and open seams
// do not turn the inside out and either winding works. On failure (no triangles, an index past
// the positions, a point that is not finite, more than max_grid_samples samples) returns nullopt
// and sets `error` to a "sim.error.body_*" string-table key.
[[nodiscard]] std::optional<DistanceGrid>
build_distance_grid(const BodyMesh& body, Message& error,
                    double spacing_m = default_grid_spacing_m);

// The grid's signed distance at a world point, m: trilinear between samples; beyond the grid, the
// value at the nearest point of the grid plus the distance to it.
[[nodiscard]] double signed_distance(const DistanceGrid& grid, Vec3d world);

// What the cloth collides with. Each vertex closer to a plane or sphere than its thickness t takes
// the penalty energy 0.5 k_c (t - phi)², phi the collider's signed distance, and Coulomb friction
// (StepSettings; docs/formats/simulation.md). The body is a kinematic triangle mesh (ADR 0008):
// cloth vertices against its triangles and its vertices against cloth triangles. Setting a body
// with the same triangles again moves it: the solver carries it from where it was to the new
// positions over the next step, so the cloth feels its velocity. The body is shared, not copied.
struct ColliderSet {
    std::vector<Plane> planes{};
    std::vector<Sphere> spheres{};
    std::shared_ptr<const BodyMesh> body{};

    friend bool operator==(const ColliderSet&, const ColliderSet&) = default;
};

// The colliders for draping on `body`. On failure (no triangles, an index past the positions, a
// point that is not finite) returns nullopt and sets `error` to a "sim.error.body_*" key.
[[nodiscard]] std::optional<ColliderSet> body_colliders(const BodyMesh& body, Message& error);

// Exact distances to a body mesh (FR-SIM-05, ADR 0008): the distance to its nearest triangle,
// negative inside, where its generalised winding number is at least 1/2, so holes and open seams
// do not turn the inside out. The mesh must be valid as body_colliders requires.
class BodyDistance {
public:
    explicit BodyDistance(const BodyMesh& body);
    BodyDistance(BodyDistance&&) noexcept;
    BodyDistance& operator=(BodyDistance&&) noexcept;
    ~BodyDistance();

    [[nodiscard]] double signed_distance(Vec3d world) const; // m
    [[nodiscard]] Vec3d closest_point(Vec3d world) const;
    // Whether a point inside could be outside: just beyond the nearest skin there is room. There
    // is none where the body is folded on itself, as an arm hanging against the chest is at the
    // armpit: the skins overlap there, and cloth held between them is inside whichever way it goes.
    [[nodiscard]] bool has_way_out(Vec3d inside) const;

private:
    struct Impl;
    std::unique_ptr<const Impl> impl_;
};

// Fixes every tack to the body to the nearest point of `body`, the body the garment was made for,
// so that it goes where that body then moves (FR-MOT-06). A body with other triangles must not
// follow.
void hold_to_body(ConstraintSet& constraints, const BodyMesh& body);

// The built-in body (D11) at its default parameters in its rest pose. The body's own frame is the
// world frame. Empty (refused by build_distance_grid) if the model cannot shape its defaults.
[[nodiscard]] BodyMesh rest_body_mesh(const avatar::BodyModel& model);

// A project's body (scene.body, ADRs 0005 and 0007) as a mesh, the one place the CLI and the app
// read it: for BodySource::builtin the built-in body compiled into the library
// (avatar::BodyModel::builtin) shaped by body.parameters and posed by body.pose (FR-AVA-05; the A
// pose is its rest pose); for BodySource::mesh the container entry named by body.file, read by its
// extension (any case) as OBJ (io::import_obj_mesh), glTF (.gltf or .glb, io::import_gltf_mesh,
// whose external buffers are other entries) or FBX (io::import_fbx_mesh), a skinned mesh in its
// bind pose (FR-AVA-07), scaled by body.scale and placed by body.transform. `files` are the
// container's other entries (pattern::ProjectFile::files). The body's own frame is the world
// frame. On failure returns nullopt and sets `error`: "sim.error.body_builtin" if the built-in
// body cannot be read, "container.error.missing_file" if the entry is absent,
// "sim.error.body_format" for any other extension, or an "obj.error.*", "gltf.error.*" or
// "fbx.error.*" key from the import.
[[nodiscard]] std::optional<BodyMesh>
scene_body_mesh(const pattern::Body& body,
                const std::map<std::string, std::vector<std::uint8_t>>& files, Message& error);

// The colliders for a project's body: body_colliders() of scene_body_mesh(). On failure, as
// scene_body_mesh, or a "sim.error.body_*" key from build_distance_grid.
[[nodiscard]] std::optional<ColliderSet>
scene_colliders(const pattern::Body& body,
                const std::map<std::string, std::vector<std::uint8_t>>& files, Message& error);

// How one frame is integrated (FR-SIM-02): implicit Euler in `substeps` steps, each minimised by
// `iterations` Gauss-Seidel sweeps over the vertex colouring, started from where the velocity
// carries the cloth, with Chebyshev acceleration (Spike A2) when chebyshev_rho > 0.
struct StepSettings {
    int substeps = 10;  // at least: a body that moves fast near the cloth takes more (ADR 0008)
    int body_steps = 1; // and then this many times as many again, for cloth it still goes through
    int iterations = 20;
    float chebyshev_rho = 0.9F;
    Vec3f gravity{0.0F, -9.81F, 0.0F}; // m/s², world (+Y up)
    float global_damping = 2.0F;       // mass-proportional, 1/s
    float air_damping = 1.0F;          // multiplies every fabric's air drag; 0 is a vacuum
    float contact_stiffness = 1e4F;    // k_c of the collider contact, N/m per vertex
    // eps_v: below this sliding speed friction is smoothed from rest to its full value, m/s.
    float friction_speed = 1e-4F;
    // Cloth-cloth and self-collision (FR-SIM-04, ADR 0008).
    bool self_collision = true;
    // Iterations between contact detections within a substep; 0 detects once per substep.
    int collision_period = 0;
    // The smallest contact distance between cloth and cloth or body, m (ADR 0008).
    float min_contact_distance = 5e-4F;

    friend bool operator==(const StepSettings&, const StepSettings&) = default;
};

// Simulation quality presets (FR-SIM-08). Fine is the accurate setting of ADR 0004 (10 substeps
// x 20 iterations) and the one the virtual swatch tests use, with Chebyshev rho 0.9 rather than
// 0.95: at 0.95 a 20 mm mesh of satin diverged within two frames.
// Draft and Normal are provisional starting values, to be tuned for interactive draping in M2
// round 4.
struct QualityPreset {
    double particle_distance_mm = 10.0;
    StepSettings step{};
};

[[nodiscard]] QualityPreset quality_preset(pattern::Quality quality);

// A project's simulation settings (FR-SIM-02): the preset of settings.quality with each override
// the settings give in its place. Gravity points down -Y.
[[nodiscard]] QualityPreset simulation_settings(const pattern::Simulation& settings);

struct SolverStats {
    std::uint32_t vertices = 0;
    std::uint32_t colours = 0;
    std::uint32_t threads = 0;
    double last_step_ms = 0.0;  // wall time of the last step()
    float max_speed_m_s = 0.0F; // fastest free vertex at the end of the last step
    double simulated_s = 0.0;   // simulated time since build()
    // Contact pairs of the last detection (ADR 0008): cloth vertex-triangle, edge-edge, cloth
    // vertex-body triangle and body vertex-cloth triangle.
    std::uint32_t vertex_triangle_pairs = 0;
    std::uint32_t edge_edge_pairs = 0;
    std::uint32_t vertex_body_pairs = 0;
    std::uint32_t body_vertex_pairs = 0;
    std::uint32_t detections = 0; // contact detections in the last step
    // Contact pairs of the last step that found no room in the GPU solver's fixed-capacity lists
    // (ADR 0008); always 0 on the CPU solver.
    std::uint32_t pair_overflow = 0;
    int substeps = 0; // of the last step: more than asked for where the body moved fast
};

// The solver interface of PRD §6.3. Positions passed in and out are world positions, m.
class ISolver {
public:
    // Starts from the mesh's positions at rest. The sizes of params and constraints must match
    // the mesh.
    virtual void build(const SimMesh& mesh, const ElementParams& params,
                       const ConstraintSet& constraints) = 0;
    virtual void updateParams(std::span<const ElementParamPatch> patches) = 0; // live paint
    // Pins, tacks, frozen vertices and stiffnesses; the sewing list must keep build()'s order.
    virtual void updateConstraints(const ConstraintSet& constraints) = 0;
    virtual void setColliders(const ColliderSet& colliders) = 0;
    virtual void step(float dt, const StepSettings& settings) = 0; // one frame of dt seconds
    virtual void readPositions(std::span<Vec3f> out) = 0;
    // Drag, state transfer. A welded pair written more than parted_distance_m apart is open again
    // and has to close anew.
    virtual void writePositions(std::span<const Vec3f> positions) = 0;
    // Everything a run carries from one step to the next except the body and the parameters: a
    // solver of the same kind, built from the same mesh and seams, goes on from it as this one
    // does (FR-MOT-06). To go on, set the body as it was at the save, restore, and then set the
    // next step's body. restoreState() throws std::invalid_argument for a state that does not fit.
    [[nodiscard]] virtual std::vector<std::uint8_t> saveState() const = 0;
    virtual void restoreState(std::span<const std::uint8_t> state) = 0;
    [[nodiscard]] virtual SolverStats stats() const = 0;
    virtual ~ISolver() = default;
};

// The deterministic CPU solver (NFR-QUAL-03, FR-SIM-11). Each colour is split over a fixed number
// of threads in fixed vertex ranges, and a vertex's update reads only vertices of other colours,
// so the result does not depend on thread timing or on the thread count. threads = 0 picks a
// count from the machine and the mesh size.
struct CpuSolverOptions {
    unsigned threads = 0;
};

[[nodiscard]] std::unique_ptr<ISolver> make_cpu_solver(const CpuSolverOptions& options = {});

// A built simulation: the mesh, its element parameters and its constraints, ready for
// ISolver::build. Derived from the project and disposable (D8).
struct Model {
    SimMesh mesh{};
    ElementParams params{};
    ConstraintSet constraints{};
};

// Turns a project and its mesh (mesh_project's, for this project) into solver input. Everything
// comes from the project (ADR 0005): each piece's fabric through the assignments (the default
// fabric when it has none), its warp from its grainline (pattern +x without one), where it starts
// from its placement (flat at the origin without one; pattern::place_point; with an arrangement
// point, an offset in that point's frame on the scene's built-in body, avatar::arrangement_frame,
// whose wrap radius applies when the placement gives none: FR-AVA-06), and the frozen
// pieces, welded seams, pins and tacks. It places every piece, converts to SI, samples each
// fabric onto the triangles and hinges (the property sampler), sews every seam and dart vertex
// pair, adds hinges across welded seams and darts, and binds pins and tacks to triangles. A tack
// to a body point holds its cloth point to that point like a pin (FR-SEW-09): the body's own
// frame is the world frame. For a body that will move, see hold_to_body.
//
// Construction (ADR 0007): each piece's layer comes from its placement (FR-SEW-10). A seam's
// stiffness multiplies the membrane and strain-limit stiffness of every triangle, and the bending
// of every hinge, with a vertex on its seam line; where seams meet, the multiplier that changes
// the stiffness more applies (FR-SEW-06). A welded seam's fold angle and strength set the rest
// angle and multiply the bending of the hinges across it, flat being one piece continuing the
// other's plane; a fold path's do the same for the hinges along it (FR-SEW-07). A fold angle
// above 0 turns the cloth towards its wrong side (the pattern's -z side; the right side faces +z
// as the pattern is drawn). An elastic becomes a link between each two consecutive mesh vertices
// along its run, of rest length ratio times their pattern distance and stiffness
// strength_n / rest length, so the whole elastic pulls with strength_n at 100% stretch
// (FR-SEW-08).
//
// Bending: each hinge of edge e between triangles of rest areas A1 and A2 gets
// k = 3 |e|² / (A1 + A2) * beta(psi), where psi is the angle from the warp of the edge's in-plane
// normal and beta(psi) = (3 Bw + Bf) / 12 + ((Bw - Bf) / 6 + b4) cos 2psi +
// ((Bf - Bw) / 12 + b4) cos 4psi, with b4 = (Bw + Bf - 2 Bb) / 4 (zero when the bias is
// interpolated). On the mesher's grain-aligned equilateral lattice the hinges along the grain get
// Bf / 3 and the diagonals (9 Bw - Bf) / 24, which makes the discrete energy of a cylindrical bend
// along the warp or the weft converge to the plate energy 0.5 B kappa² per area under refinement
// (the dihedral of a flat triangle pair on a curved surface is h K_mm - |e|² K_tt / 4h, not the
// centroid distance times the curvature). A hinge across the grain (a seam or outline edge along
// the weft) gets Bw / 3: with the earlier (3 Bw - Bf) / 6 a cantilever's root hinge was too soft
// whenever Bf > Bw (cotton jersey warp, 15% short at 10 mm). On irregular regions the cos 4psi
// term carries the bias. beta is kept above a twentieth of the
// smaller of Bw and Bf. A hinge between a frozen piece and a free one counts only the free
// triangle's area, since the frozen side cannot bend (Spike A2: the clamp hinge carries half a
// cell).
//
// On failure returns nullopt and sets `error` to a "sim.error.*" string-table key with its values.
[[nodiscard]] std::optional<Model> build_simulation(const pattern::Project& project,
                                                    const mesh::ProjectMesh& mesh, Message& error);

// The force (N, world axes) the colliders must supply at each vertex for the cloth of `model` to
// rest at `positions` (world, m): minus gravity and every elastic force there (membrane, strain
// limit, bending, seams, pins, tacks and elastics), as the CPU solver computes them; seams already
// within the solver's closing distance count as closed. Zero at frozen vertices. Whatever holds
// the cloth (penalty or the contact bounds of ADR 0008), this is its reaction once the cloth is at
// rest; while it moves, inertia and damping are left out. The pressure overlay reads it
// (FR-VIS-03).
[[nodiscard]] std::vector<Vec3d>
static_support(const Model& model, std::span<const Vec3f> positions, const StepSettings& step);

// Pull out of the body (FR-SIM-05, ADR 0008), run when a simulation starts, not on a live update
// that keeps the garment's state. `points` are the world positions (m) of the vertices of `model`.
// Each vertex has an offset from the body: its cloth-body contact distance, max(thickness,
// `min_contact_m`), plus its piece's layer (FR-SEW-10) times a layer gap of twice the garment's
// largest contact distance. Its height h is its signed distance from the body less its offset,
// and D is the largest of -h. While D > 0, in passes: every vertex with h < D has a lift of
// (D - h) / 2 along the direction from its nearest surface point (outwards), which squeezes
// heights from -D to D into 0 to D, and every vertex moves by the lifts averaged over a ball of
// radius 8 D round it. The averaged move changes slowly over the cloth, so the cloth keeps its
// order, a higher layer over a lower one and a piece over another of its layer. The passes end
// when every vertex is within 1 um of its offset or above it, or after 32. Returns how many
// moved. Throws
// std::invalid_argument when `points` does not match the model.
std::size_t pull_out_of_body(const BodyDistance& body, const Model& model, double min_contact_m,
                             std::span<Vec3f> points);

// Live update (FR-SIM-07, D8). An edit made while the simulation runs is rebuilt into a new Model.
// When the two models have the same topology, the running solver takes the new one as it is:
// param_patches() through ISolver::updateParams and the new constraints through
// ISolver::updateConstraints, so welded pairs that have closed stay closed. Otherwise the solver
// is built anew from the new model and transfer_positions() carries the garment's state across.

// True when a solver built from `a` can take `b` through updateParams and updateConstraints: the
// same pieces, vertices (with the same pattern points), triangles, hinges, layers and sewing pairs
// in the same order. Start positions, element parameters, pins, tacks, elastics and frozen
// vertices may differ.
[[nodiscard]] bool same_topology(const Model& a, const Model& b);

// The patches that turn `from` into `to`: one for each triangle, hinge and vertex whose parameters
// differ, in that order and by index. Throws std::invalid_argument when the two have different
// numbers of triangles, hinges or vertices.
[[nodiscard]] std::vector<ElementParamPatch> param_patches(const ElementParams& from,
                                                           const ElementParams& to);

// Carries a garment's state across a remesh through pattern coordinates (D8). `positions` are the
// current world positions (m) of the vertices of `from`; the result holds world positions for the
// vertices of `to`, piece by piece, the pieces matched by UUID:
// - a piece whose vertices have the same pattern points as before, in the same order, keeps its
//   positions exactly;
// - otherwise each vertex takes the position of its pattern point in the old mesh of the same
//   piece: barycentric in the old triangle that contains it or, for a point outside the old piece
//   (a dart made narrower, an outline moved out), the position of the nearest point of the old
//   piece. Not extrapolated: the legs of a narrower dart would cross over each other, past its
//   closed seam, and contact would then hold them crossed;
// - a piece that is new takes its start position in `to`.
// Throws std::invalid_argument when `positions` does not match `from`.
[[nodiscard]] std::vector<Vec3f>
transfer_positions(const SimMesh& from, std::span<const Vec3f> positions, const SimMesh& to);

// Strengthen and Solidify (FR-SIM-06): aids for one piece while draping. They change a copy of the
// model's parameters, given to the running solver as param_patches(), and are never project data.
// `piece` is an index into SimMesh::pieces.

// Strengthen's multiplier.
inline constexpr double strengthen_factor = 10.0;
// Multiplies the membrane, strain-limit and bending stiffness of the pieces marked 1 in `on` (one
// entry per piece). The bending across a welded seam with one of them is multiplied too, once.
void strengthen(const SimMesh& mesh, std::span<const std::uint8_t> on, double factor,
                ElementParams& params);

// Solidify's strength, a multiplier on the piece's bending stiffness.
inline constexpr double min_solidify_strength = 1.0;
inline constexpr double max_solidify_strength = 10000.0;
inline constexpr double default_solidify_strength = 1000.0;
// The shape a piece has: for each of its triangles its stretch from the cloth's own rest shape,
// and for each of its hinges its angle.
struct PieceShape {
    std::vector<std::array<double, 3>> unstretch{}; // inverse of the stretch: uu, uv, vv
    std::vector<float> angles{};                    // radians
};
// `positions` as readPositions() gives them. A triangle squeezed to nothing keeps its own rest.
[[nodiscard]] PieceShape piece_shape(const Model& model, std::span<const Vec3f> positions,
                                     std::size_t piece);
// Makes `shape` the piece's rest shape, bending `strength` times as stiff and as stiff in
// compression as in tension. The membrane keeps its stiffness: it is far stiffer than bending
// already, and raising it made the solver converge worse and the shape hold less. Throws
// std::invalid_argument when the shape is not of this piece.
void solidify(const SimMesh& mesh, std::size_t piece, const PieceShape& shape, double strength,
              ElementParams& params);

} // namespace fuail::sim
