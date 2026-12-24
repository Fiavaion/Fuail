// The solver's view of a mesh and its constraints (ADR 0004): pins and tacks as springs over
// their vertices, each vertex's incident elements, the nodes of sewn vertices, the colouring of
// the nodes for Gauss-Seidel, and the connected bodies of cloth for the rigid step. The CPU and
// GPU solvers both use it, so they colour and group the cloth the same way (NFR-QUAL-04).
#pragma once

#include "elements.hpp"

#include <fuail/core/sim.hpp>

#include <cstdint>
#include <vector>

namespace fuail::sim::detail {

enum class Kind : std::uint8_t { triangle, hinge, sewing, spring };

struct Incidence {
    std::uint32_t element = 0;
    std::uint32_t local = 0; // the vertex's place in the element
    Kind kind = Kind::triangle;
};

// A pin, a tack, an elastic link or an anchor: 0.5 k (|sum_j c_j x_j - target| - rest_length)² over
// its terms (spring_energy).
struct Term {
    std::uint32_t vertex = 0;
    double coefficient = 0.0;
};
struct PointSpring {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    double stiffness = 0.0;
    V3<double> target{};      // garment-local, m
    double rest_length = 0.0; // m; 0 but for elastic links
};

// A connected piece of cloth: its vertices and the elements whose energy it carries.
struct Body {
    std::uint32_t first_vertex = 0;
    std::uint32_t last_vertex = 0;
    std::uint32_t first_element = 0;
    std::uint32_t last_element = 0;
    std::uint32_t first_spring = 0; // its pins and tacks, in Topology::body_springs
    std::uint32_t last_spring = 0;
    bool movable = true; // false when it holds a frozen vertex
};

struct Topology {
    std::vector<PointSpring> springs{};
    std::vector<Term> terms{};
    std::vector<std::uint32_t> incidence_offset{}; // vertex i's are [offset[i], offset[i + 1])
    std::vector<Incidence> incidence{};
    std::vector<std::uint32_t> node_of{}; // per vertex
    std::vector<std::uint32_t> node_offset{};
    std::vector<std::uint32_t> node_vertices{};
    std::vector<std::uint32_t> colour_offset{0}; // colour c's nodes are [offset[c], offset[c + 1])
    std::vector<std::uint32_t> colour_nodes{};
    std::vector<Body> bodies{};
    std::vector<std::uint32_t> body_vertices{};
    // Every triangle, hinge and sewing pair once, under the body of its first vertex; a spring
    // under each body it touches.
    std::vector<Incidence> body_elements{};
    std::vector<std::uint32_t> body_springs{}; // the springs each body carries, in element order
    std::vector<std::uint32_t> body_of{};      // per vertex
};

// `frozen` has one flag per vertex of the mesh.
[[nodiscard]] Topology build_topology(const SimMesh& mesh, const ConstraintSet& constraints,
                                      const std::vector<std::uint8_t>& frozen);

} // namespace fuail::sim::detail
