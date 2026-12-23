#include "topology.hpp"

#include <algorithm>
#include <numeric>
#include <utility>

namespace fuail::sim::detail {

Topology build_topology(const SimMesh& mesh, const ConstraintSet& constraints,
                        const std::vector<std::uint8_t>& frozen) {
    Topology topo;
    const std::size_t n = mesh.positions.size();

    // Pins and tacks as springs over their vertices, coefficients merged per vertex.
    const auto add_terms = [&](const BaryPoint& p, double sign) {
        const auto& t = mesh.triangles.at(p.triangle);
        for (std::size_t j = 0; j < 3; ++j) {
            const auto first = topo.terms.begin() + topo.springs.back().first;
            const auto found = std::find_if(first, topo.terms.end(),
                                            [&](const Term& term) { return term.vertex == t[j]; });
            if (found != topo.terms.end()) {
                found->coefficient += sign * p.weights[j];
            } else {
                topo.terms.push_back({t[j], sign * p.weights[j]});
            }
        }
        topo.springs.back().count =
            static_cast<std::uint32_t>(topo.terms.size()) - topo.springs.back().first;
    };
    for (const Pin& pin : constraints.pins) {
        topo.springs.push_back({static_cast<std::uint32_t>(topo.terms.size()),
                                0,
                                constraints.pin_stiffness,
                                {pin.target.x - mesh.origin.x, pin.target.y - mesh.origin.y,
                                 pin.target.z - mesh.origin.z}});
        add_terms(pin.at, 1.0);
    }
    for (const Tack& tack : constraints.tacks) {
        topo.springs.push_back({static_cast<std::uint32_t>(topo.terms.size()), 0,
                                constraints.tack_stiffness, V3<double>{}});
        add_terms(tack.a, 1.0);
        add_terms(tack.b, -1.0);
    }
    for (const ElasticLink& link : constraints.elastics) {
        topo.springs.push_back({static_cast<std::uint32_t>(topo.terms.size()), 2, link.stiffness,
                                V3<double>{}, link.rest_length});
        topo.terms.push_back({link.a, 1.0});
        topo.terms.push_back({link.b, -1.0});
    }
    for (const Anchor& anchor : constraints.anchors) {
        topo.springs.push_back({static_cast<std::uint32_t>(topo.terms.size()),
                                1,
                                anchor.stiffness,
                                {anchor.target.x - mesh.origin.x, anchor.target.y - mesh.origin.y,
                                 anchor.target.z - mesh.origin.z}});
        topo.terms.push_back({anchor.vertex, 1.0});
    }

    // Incidence lists.
    std::vector<std::vector<Incidence>> lists(n);
    for (std::uint32_t t = 0; t < mesh.triangles.size(); ++t) {
        for (std::uint32_t l = 0; l < 3; ++l) {
            lists.at(mesh.triangles[t][l]).push_back({t, l, Kind::triangle});
        }
    }
    for (std::uint32_t h = 0; h < mesh.hinges.size(); ++h) {
        for (std::uint32_t l = 0; l < 4; ++l) {
            lists.at(mesh.hinges[h].v[l]).push_back({h, l, Kind::hinge});
        }
    }
    for (std::uint32_t p = 0; p < constraints.sewing.size(); ++p) {
        lists.at(constraints.sewing[p].a).push_back({p, 0, Kind::sewing});
        lists.at(constraints.sewing[p].b).push_back({p, 1, Kind::sewing});
    }
    for (std::uint32_t s = 0; s < topo.springs.size(); ++s) {
        for (std::uint32_t l = 0; l < topo.springs[s].count; ++l) {
            lists.at(topo.terms[topo.springs[s].first + l].vertex).push_back({s, l, Kind::spring});
        }
    }
    topo.incidence_offset.assign(1, 0);
    for (const auto& list : lists) {
        topo.incidence.insert(topo.incidence.end(), list.begin(), list.end());
        topo.incidence_offset.push_back(static_cast<std::uint32_t>(topo.incidence.size()));
    }

    // Nodes: the connected sets of sewn vertices, numbered by their first vertex.
    std::vector<std::uint32_t> parent(n);
    std::iota(parent.begin(), parent.end(), 0U);
    const auto root = [&](std::uint32_t v) {
        while (parent[v] != v) {
            parent[v] = parent[parent[v]];
            v = parent[v];
        }
        return v;
    };
    for (const SewingPair& p : constraints.sewing) {
        const std::uint32_t a = root(p.a);
        const std::uint32_t b = root(p.b);
        parent[std::max(a, b)] = std::min(a, b);
    }
    topo.node_of.assign(n, no_index);
    std::vector<std::vector<std::uint32_t>> members;
    for (std::uint32_t v = 0; v < n; ++v) {
        const std::uint32_t r = root(v);
        if (topo.node_of[r] == no_index) {
            topo.node_of[r] = static_cast<std::uint32_t>(members.size());
            members.emplace_back();
        }
        topo.node_of[v] = topo.node_of[r];
        members[topo.node_of[v]].push_back(v);
    }
    topo.node_offset.assign(1, 0);
    for (const auto& m : members) {
        topo.node_vertices.insert(topo.node_vertices.end(), m.begin(), m.end());
        topo.node_offset.push_back(static_cast<std::uint32_t>(topo.node_vertices.size()));
    }

    // Greedy colouring of the nodes: two nodes sharing an element differ.
    const std::size_t nodes = members.size();
    std::vector<std::uint32_t> colour(nodes, no_index);
    std::vector<std::uint32_t> used; // used[c] == node: colour c is taken by a neighbour
    std::uint32_t colours = 0;
    const auto mark = [&](std::uint32_t node, std::uint32_t vertex) {
        const std::uint32_t c = colour[topo.node_of[vertex]];
        if (topo.node_of[vertex] != node && c != no_index) {
            used[c] = node;
        }
    };
    for (std::uint32_t node = 0; node < nodes; ++node) {
        used.assign(colours + 1, no_index);
        for (const std::uint32_t v : members[node]) {
            for (std::uint32_t k = topo.incidence_offset[v]; k < topo.incidence_offset[v + 1];
                 ++k) {
                const Incidence& inc = topo.incidence[k];
                switch (inc.kind) {
                case Kind::triangle:
                    for (const std::uint32_t u : mesh.triangles[inc.element]) {
                        mark(node, u);
                    }
                    break;
                case Kind::hinge:
                    for (const std::uint32_t u : mesh.hinges[inc.element].v) {
                        mark(node, u);
                    }
                    break;
                case Kind::sewing:
                    break; // inside the node
                case Kind::spring:
                    for (std::uint32_t l = 0; l < topo.springs[inc.element].count; ++l) {
                        mark(node, topo.terms[topo.springs[inc.element].first + l].vertex);
                    }
                    break;
                }
            }
        }
        std::uint32_t c = 0;
        while (used[c] == node) {
            ++c;
        }
        colour[node] = c;
        colours = std::max(colours, c + 1);
    }
    topo.colour_offset.assign(colours + 1, 0);
    for (std::uint32_t node = 0; node < nodes; ++node) {
        ++topo.colour_offset[colour[node] + 1];
    }
    std::partial_sum(topo.colour_offset.begin(), topo.colour_offset.end(),
                     topo.colour_offset.begin());
    topo.colour_nodes.assign(nodes, 0);
    std::vector<std::uint32_t> fill(topo.colour_offset.begin(), topo.colour_offset.end() - 1);
    for (std::uint32_t node = 0; node < nodes; ++node) {
        topo.colour_nodes[fill[colour[node]]++] = node;
    }

    // Bodies: the connected sets of cloth (triangles and sewing). Each moves rigidly in a body
    // step unless it holds a frozen vertex.
    std::iota(parent.begin(), parent.end(), 0U);
    const auto join = [&](std::uint32_t a, std::uint32_t b) {
        a = root(a);
        b = root(b);
        parent[std::max(a, b)] = std::min(a, b);
    };
    for (const auto& t : mesh.triangles) {
        join(t[0], t[1]);
        join(t[0], t[2]);
    }
    for (const SewingPair& p : constraints.sewing) {
        join(p.a, p.b);
    }
    std::vector<std::uint32_t> body_of(n, no_index);
    std::vector<std::vector<std::uint32_t>> body_members;
    for (std::uint32_t v = 0; v < n; ++v) {
        const std::uint32_t r = root(v);
        if (body_of[r] == no_index) {
            body_of[r] = static_cast<std::uint32_t>(body_members.size());
            body_members.emplace_back();
        }
        body_of[v] = body_of[r];
        body_members[body_of[v]].push_back(v);
    }
    for (const auto& m : body_members) {
        Body b;
        b.first_vertex = static_cast<std::uint32_t>(topo.body_vertices.size());
        b.movable =
            std::none_of(m.begin(), m.end(), [&](std::uint32_t v) { return frozen[v] != 0; });
        topo.body_vertices.insert(topo.body_vertices.end(), m.begin(), m.end());
        b.last_vertex = static_cast<std::uint32_t>(topo.body_vertices.size());
        topo.bodies.push_back(b);
    }
    // Every element once, under the body of its first vertex; a spring under each body it
    // touches.
    std::vector<std::vector<Incidence>> owned(topo.bodies.size());
    for (std::uint32_t t = 0; t < mesh.triangles.size(); ++t) {
        owned[body_of[mesh.triangles[t][0]]].push_back({t, 0, Kind::triangle});
    }
    for (std::uint32_t h = 0; h < mesh.hinges.size(); ++h) {
        owned[body_of[mesh.hinges[h].v[0]]].push_back({h, 0, Kind::hinge});
    }
    for (std::uint32_t p = 0; p < constraints.sewing.size(); ++p) {
        owned[body_of[constraints.sewing[p].a]].push_back({p, 0, Kind::sewing});
    }
    for (std::uint32_t sp = 0; sp < topo.springs.size(); ++sp) {
        for (std::size_t b = 0; b < topo.bodies.size(); ++b) {
            for (std::uint32_t l = 0; l < topo.springs[sp].count; ++l) {
                if (body_of[topo.terms[topo.springs[sp].first + l].vertex] == b) {
                    owned[b].push_back({sp, 0, Kind::spring});
                    break;
                }
            }
        }
    }
    for (std::size_t b = 0; b < topo.bodies.size(); ++b) {
        topo.bodies[b].first_element = static_cast<std::uint32_t>(topo.body_elements.size());
        topo.body_elements.insert(topo.body_elements.end(), owned[b].begin(), owned[b].end());
        topo.bodies[b].last_element = static_cast<std::uint32_t>(topo.body_elements.size());
        topo.bodies[b].first_spring = static_cast<std::uint32_t>(topo.body_springs.size());
        for (const Incidence& inc : owned[b]) {
            if (inc.kind == Kind::spring) {
                topo.body_springs.push_back(inc.element);
            }
        }
        topo.bodies[b].last_spring = static_cast<std::uint32_t>(topo.body_springs.size());
    }
    topo.body_of = std::move(body_of);
    return topo;
}

} // namespace fuail::sim::detail
