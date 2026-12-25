#include "edit.hpp"

#include <fuail/core/construction.hpp>
#include <fuail/core/geometry.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace fuail::pattern {

std::optional<NodeRef> find_node(Piece& piece, const Uuid& id) {
    const auto in = [&id](std::vector<Node>& nodes, bool closed,
                          bool outline) -> std::optional<NodeRef> {
        const auto it = std::ranges::find(nodes, id, &Node::id);
        if (it == nodes.end()) {
            return std::nullopt;
        }
        return NodeRef{&nodes, static_cast<std::size_t>(it - nodes.begin()), closed, outline};
    };
    if (auto ref = in(piece.outline, true, true)) {
        return ref;
    }
    for (Hole& h : piece.holes) {
        if (auto ref = in(h.nodes, true, false)) {
            return ref;
        }
    }
    for (Path& p : piece.internals) {
        if (auto ref = in(p.nodes, p.closed, false)) {
            return ref;
        }
    }
    return std::nullopt;
}

bool in_dart(const Piece& piece, const Uuid& node) {
    return std::any_of(piece.darts.begin(), piece.darts.end(), [&node](const Dart& d) {
        return d.leg_a == node || d.apex == node || d.leg_b == node;
    });
}

bool dart_edge(const Piece& piece, const Uuid& node) {
    return std::any_of(piece.darts.begin(), piece.darts.end(),
                       [&node](const Dart& d) { return d.leg_a == node || d.apex == node; });
}

bool is_fold(const Piece& piece, const Uuid& edge) {
    return piece.fold_edge && *piece.fold_edge == edge;
}

void set_line(Node& n) {
    n.segment = SegmentKind::line;
    n.handle_out = {};
    n.handle_in = {};
}

std::vector<Node> line_nodes(const std::vector<Vec2>& points, const std::vector<Uuid>& ids) {
    std::vector<Node> nodes;
    for (std::size_t i = 0; i < points.size(); ++i) {
        Node n;
        n.id = ids[i];
        n.position = points[i];
        nodes.push_back(n);
    }
    return nodes;
}

void split_segment(Piece& piece, const NodeRef& ref, double f, const Uuid& added_id) {
    Node& from = ref.node();
    const Uuid edge = from.id;
    const Cubic curve = segment_curve(from, (*ref.nodes)[ref.next()]);
    const double t = parameter_at_fraction(curve, f);
    Node added;
    added.id = added_id;
    added.seam_allowance = from.seam_allowance;
    if (from.segment == SegmentKind::line) {
        added.position = point_at(curve, t);
    } else {
        const auto [first, second] = split(curve, t);
        from.handle_out = first.p1;
        from.handle_in = first.p2;
        added.position = second.p0;
        added.segment = SegmentKind::cubic;
        added.handle_out = second.p1;
        added.handle_in = second.p2;
    }
    if (ref.outline) {
        for (Notch& n : piece.notches) {
            if (n.edge == edge && n.fraction > f) {
                n.edge = added.id;
                n.fraction = (n.fraction - f) / (1.0 - f);
            } else if (n.edge == edge) {
                n.fraction /= f;
            }
        }
    }
    ref.nodes->insert(ref.nodes->begin() + static_cast<std::ptrdiff_t>(ref.index + 1), added);
}

void sync_symmetry(const Project& before, Project& next) {
    std::vector<Uuid> synced;
    for (std::size_t i = 0; i < next.pieces.size(); ++i) {
        Piece& p = next.pieces[i];
        if (!p.symmetry || std::find(synced.begin(), synced.end(), p.id) != synced.end()) {
            continue;
        }
        Piece* q = find_piece(next, p.symmetry->partner);
        if (q == nullptr) {
            p.symmetry.reset();
            continue;
        }
        const Piece* was = find_piece(before, p.id);
        if (was != nullptr && *was == p) {
            continue; // unchanged; if the partner changed, its own turn rebuilds this one
        }
        const Symmetry axis = *p.symmetry;
        Piece rebuilt = mirrored(p, axis.axis_start, axis.axis_end, xor_uuid(p.id, q->id));
        rebuilt.name = q->name;
        rebuilt.quantity = q->quantity;
        rebuilt.symmetry = Symmetry{p.id, axis.axis_start, axis.axis_end};
        synced.push_back(p.id);
        synced.push_back(q->id);
        *q = std::move(rebuilt);
    }
}

} // namespace fuail::pattern
