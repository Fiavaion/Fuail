// The steps that pattern edits are built from, shared by the commands (commands.cpp) and the
// drafting tools (drafting.cpp).
#pragma once

#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <cstddef>
#include <optional>
#include <vector>

namespace fuail::pattern {

// A node inside an outline, hole or internal path.
struct NodeRef {
    std::vector<Node>* nodes;
    std::size_t index;
    bool closed;
    bool outline;

    [[nodiscard]] Node& node() const { return (*nodes)[index]; }
    // Whether a segment starts at this node (the last node of an open path has none).
    [[nodiscard]] bool has_segment() const { return closed || index + 1 < nodes->size(); }
    [[nodiscard]] std::size_t next() const { return (index + 1) % nodes->size(); }
    [[nodiscard]] std::optional<std::size_t> previous() const {
        if (index > 0) {
            return index - 1;
        }
        return closed ? std::optional<std::size_t>(nodes->size() - 1) : std::nullopt;
    }
};

[[nodiscard]] std::optional<NodeRef> find_node(Piece& piece, const Uuid& id);
[[nodiscard]] bool in_dart(const Piece& piece, const Uuid& node);
// The edge starting at `node` is a dart leg.
[[nodiscard]] bool dart_edge(const Piece& piece, const Uuid& node);

[[nodiscard]] bool is_fold(const Piece& piece, const Uuid& edge);
void set_line(Node& n);
[[nodiscard]] std::vector<Node> line_nodes(const std::vector<Vec2>& points,
                                           const std::vector<Uuid>& ids);
// Splits the segment that starts at `ref` at an arc-length fraction f in (0, 1), inserting a node
// with id `added_id` after it. The two halves retrace the segment exactly; on an outline, notches
// keep their place on the curve, their fractions rescaled onto the halves.
void split_segment(Piece& piece, const NodeRef& ref, double f, const Uuid& added_id);

// Keeps linked symmetric pairs in step after a command (FR-PAT-05): when one piece of a pair has
// changed, its partner is rebuilt as its mirror image, keeping the partner's own name and
// quantity. A pair whose partner was deleted is unlinked.
void sync_symmetry(const Project& before, Project& next);

} // namespace fuail::pattern
