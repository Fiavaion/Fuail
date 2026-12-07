// Spike A (M0): cloth model shared by the CPU and GPU solvers. Throwaway: M2 replaces it.
// Units are SI throughout (D10: this spike has no pattern boundary).
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace spike {

// The scalar type is a template parameter so the CPU solver can also run in double precision
// (Spike A2: float32 positions limit how finely a stiff membrane is resolved). The GPU and
// everything else use float.
template <typename T> struct V3 {
    T x = 0, y = 0, z = 0;
};
using Vec3 = V3<float>;
using Vec3d = V3<double>;
template <typename T> V3<T> operator+(V3<T> a, V3<T> b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
template <typename T> V3<T> operator-(V3<T> a, V3<T> b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
template <typename T, typename S>
    requires std::is_arithmetic_v<S>
V3<T> operator*(S s, V3<T> a) {
    const T t = static_cast<T>(s);
    return {t * a.x, t * a.y, t * a.z};
}
template <typename T> V3<T> operator-(V3<T> a) { return {-a.x, -a.y, -a.z}; }
template <typename T> T dot(V3<T> a, V3<T> b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
template <typename T> V3<T> cross(V3<T> a, V3<T> b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
template <typename T> T length(V3<T> a) { return std::sqrt(dot(a, a)); }
template <typename To, typename From> V3<To> convert(V3<From> a) {
    return {static_cast<To>(a.x), static_cast<To>(a.y), static_cast<To>(a.z)};
}

// Symmetric 3x3: xx, yy, zz, xy, xz, yz.
template <typename T> struct S3 {
    T xx = 0, yy = 0, zz = 0, xy = 0, xz = 0, yz = 0;
};
using Sym3 = S3<float>;
template <typename T> void add_outer(S3<T>& h, T s, V3<T> a) {
    h.xx += s * a.x * a.x;
    h.yy += s * a.y * a.y;
    h.zz += s * a.z * a.z;
    h.xy += s * a.x * a.y;
    h.xz += s * a.x * a.z;
    h.yz += s * a.y * a.z;
}
template <typename T> void add_diagonal(S3<T>& h, T s) {
    h.xx += s;
    h.yy += s;
    h.zz += s;
}
// Solves h * d = f. False if h is (near) singular.
template <typename T> bool solve(const S3<T>& h, V3<T> f, V3<T>& d);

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
    // Chebyshev semi-iterative acceleration (Spike A2): assumed spectral radius of one VBD
    // iteration; 0 turns it off.
    float chebyshev_rho = 0;
    // Spike A3: Jacobi iterations (every vertex steps from the previous iterate) instead of
    // Gauss–Seidel by colour, with the Newton step scaled by `gamma`.
    bool jacobi = false;
    float gamma = 1;
    // Spike A4: patch Gauss–Seidel with about this many vertices per patch (0 = off): colour by
    // colour inside a patch, the previous iterate across patches. The step is scaled by `gamma`.
    int patch = 0;
};

// Spike A4: square tiles of round(sqrt(target)) grid cells in the rest x-y plane, aligned with
// the origin (the spike's cloth is flat at rest; the product would tile pattern space, D8).
struct Patches {
    std::uint32_t count = 0;
    std::uint32_t colors = 0;
    std::vector<std::uint32_t> patch_of; // per vertex
    std::vector<std::uint32_t> offset;   // size count * colors + 1, into vertices: patch-major
    std::vector<std::uint32_t> vertices; // each patch's vertices, grouped by the model's colours
    std::uint32_t largest_color = 0;     // most vertices of one colour in one patch
};
Patches make_patches(const Model& model, int target);

// Chebyshev weight for iteration k (1-based), given the previous weight.
inline float chebyshev_omega(int k, float rho, float previous) {
    if (k == 1) {
        return 1.0F;
    }
    if (k == 2) {
        return 2.0F / (2.0F - rho * rho);
    }
    return 4.0F / (4.0F - rho * rho * previous);
}

// State both solvers share.
template <typename T> struct StateT {
    std::vector<V3<T>> x, v, a_prev;
};
using State = StateT<float>;
State initial_state(const Model& model);

// Per-vertex gradient and Gauss–Newton Hessian of the elastic and contact energies.
template <typename T>
void accumulate_vertex(const Model& model, const std::vector<V3<T>>& x, std::uint32_t vertex,
                       V3<T>& gradient, S3<T>& hessian);

// Total membrane and bending energy (J), for finite-difference checks of accumulate_vertex.
template <typename T> double elastic_energy(const Model& model, const std::vector<V3<T>>& x);
// Energy of the elements and contacts touching one vertex (J): moving only that vertex changes
// the total energy by exactly the change in this. For the line search.
template <typename T>
double vertex_energy(const Model& model, const std::vector<V3<T>>& x, std::uint32_t vertex);

// Hinge angle and its gradient with respect to the four vertices.
template <typename T> T hinge_angle(const std::array<V3<T>, 4>& p, std::array<V3<T>, 4>* gradient);

} // namespace spike
