// Spike A (M0): cloth model shared by the CPU and GPU solvers. Throwaway: M2 replaces it.
// Units are SI throughout (D10: this spike has no pattern boundary).
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace spike {

struct Vec3 {
    float x = 0, y = 0, z = 0;
};
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(float s, Vec3 a) { return {s * a.x, s * a.y, s * a.z}; }
inline Vec3 operator-(Vec3 a) { return {-a.x, -a.y, -a.z}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }

// Symmetric 3x3: xx, yy, zz, xy, xz, yz.
struct Sym3 {
    float xx = 0, yy = 0, zz = 0, xy = 0, xz = 0, yz = 0;
};
inline void add_outer(Sym3& h, float s, Vec3 a) {
    h.xx += s * a.x * a.x;
    h.yy += s * a.y * a.y;
    h.zz += s * a.z * a.z;
    h.xy += s * a.x * a.y;
    h.xz += s * a.x * a.z;
    h.yz += s * a.y * a.z;
}
inline void add_diagonal(Sym3& h, float s) {
    h.xx += s;
    h.yy += s;
    h.zz += s;
}
// Solves h * d = f. False if h is (near) singular.
bool solve(const Sym3& h, Vec3 f, Vec3& d);

// Calico, PRD §4.5.1 row 1 (provisional), in SI. Stretch is Spike B's provisional firm-woven
// default; shear uses the same value, compression is not softened (ratio 1).
struct Fabric {
    float density = 0.150F;     // kg/m²
    float stretch_warp = 5000;  // N/m
    float stretch_weft = 5000;  // N/m
    float shear = 1923;         // N/m (Spike B's isotropic mu)
    float compression = 1.0F;   // fraction of stretch stiffness applied in compression
    float bending_warp = 15e-6F; // N·m
    float bending_weft = 12e-6F; // N·m
};

struct Sphere {
    Vec3 centre;
    float radius = 0;
};
struct Capsule {
    Vec3 a, b;
    float radius = 0;
};

// Rest grid in the pattern plane: warp along +u. `positions` is the initial world shape.
struct Grid {
    int nu = 0, nv = 0; // vertices per row and column
    float cell = 0;     // m
    std::vector<std::array<float, 2>> uv;
    std::vector<Vec3> positions;
};
Grid make_grid(int nu, int nv, float cell);

struct Triangle {
    std::array<std::uint32_t, 3> v{};
    // Rows of Dm^-1 for vertices 1 and 2 (vertex 0's is minus their sum): F = sum_i x_i b_i^T.
    std::array<float, 4> b{}; // b1.u, b1.v, b2.u, b2.v
    std::array<float, 4> k{}; // area * stretch_warp, area * stretch_weft, area * shear, compression
};

// Vertices 0 and 1 are opposite the edge (2, 3). Energy 0.5 * k * theta^2, flat at rest.
struct Hinge {
    std::array<std::uint32_t, 4> v{};
    float k = 0; // N·m
};

// One adjacency entry per (vertex, element): element id, whether it is a hinge, and the vertex's
// local index in it.
struct Incidence {
    std::uint32_t element = 0;
    std::uint32_t local = 0;
    bool hinge = false;
};

struct Model {
    std::vector<Vec3> rest_positions;
    std::vector<float> mass; // kg; 0 = pinned
    std::vector<Triangle> triangles;
    std::vector<Hinge> hinges;
    std::vector<std::uint32_t> incidence_offset; // size vertices + 1
    std::vector<Incidence> incidence;
    std::vector<std::uint32_t> color_offset; // size colors + 1, into color_vertices
    std::vector<std::uint32_t> color_vertices;
    std::vector<Sphere> spheres;
    std::vector<Capsule> capsules;
    float thickness = 2.5e-3F;       // m, cloth particle radius against colliders
    float contact_stiffness = 1000;  // N/m
    float damping = 2.0F;            // 1/s, mass-proportional
    float gravity = 9.81F;           // m/s², along -z

    [[nodiscard]] std::size_t vertex_count() const { return mass.size(); }
};

// Builds triangles, hinges, masses, incidence and a vertex colouring. `pinned[i]` fixes vertex i.
Model build_model(const Grid& grid, const Fabric& fabric, const std::vector<bool>& pinned);

// How the solve is started each substep.
enum class Init : std::uint8_t { inertia, previous, adaptive };

struct StepSettings {
    float frame_dt = 1.0F / 30.0F;
    int substeps = 5;
    int iterations = 10;
    Init init = Init::adaptive;
    // Backtracking on each vertex's local energy (CPU only): halve the Newton step until the
    // energy falls, up to 8 times, else keep the vertex where it is.
    bool line_search = false;
};

// State both solvers share.
struct State {
    std::vector<Vec3> x, v, a_prev;
};
State initial_state(const Model& model);

// Per-vertex gradient and Gauss–Newton Hessian of the elastic and contact energies.
void accumulate_vertex(const Model& model, const std::vector<Vec3>& x, std::uint32_t vertex,
                       Vec3& gradient, Sym3& hessian);

// Total membrane and bending energy (J), for finite-difference checks of accumulate_vertex.
double elastic_energy(const Model& model, const std::vector<Vec3>& x);
// Energy of the elements and contacts touching one vertex (J): moving only that vertex changes
// the total energy by exactly the change in this. For the line search.
double vertex_energy(const Model& model, const std::vector<Vec3>& x, std::uint32_t vertex);

// Hinge angle and its gradient with respect to the four vertices.
float hinge_angle(const std::array<Vec3, 4>& p, std::array<Vec3, 4>* gradient);

} // namespace spike
