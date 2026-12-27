#include "drafting.hpp"

#include "edit.hpp"

#include <fuail/core/construction.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/sewing.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>
#include <variant>

namespace fuail::pattern {

namespace {

constexpr double on_line_mm = 1e-6;
constexpr double flatness_mm = 0.05;

// A rigid motion: turned about the origin, then moved.
struct Motion {
    Vec2 along{1.0, 0.0}; // where the x axis points
    Vec2 shift;

    [[nodiscard]] Vec2 operator()(Vec2 p) const {
        return Vec2{along.x * p.x - along.y * p.y, along.y * p.x + along.x * p.y} + shift;
    }
    [[nodiscard]] Vec2 back(Vec2 p) const {
        const Vec2 q = p - shift;
        return {along.x * q.x + along.y * q.y, along.x * q.y - along.y * q.x};
    }
};

// The motion that takes a to a1, and the direction of b with it.
Motion motion(Vec2 a, Vec2 b, Vec2 a1, Vec2 b1) {
    const Vec2 u = b - a;
    const Vec2 v = b1 - a1;
    const double scale = 1.0 / (std::sqrt(dot(u, u)) * std::sqrt(dot(v, v)));
    Motion out{{scale * dot(u, v), scale * cross(u, v)}, {}};
    out.shift = a1 - out(a);
    return out;
}

// Whether a piece may be cut at `at`: on its outline, clear of darts and of the fold.
bool may_cut(const Piece& piece, const EdgePoint& at) {
    const auto node = std::ranges::find(piece.outline, at.edge, &Node::id);
    if (node == piece.outline.end() || !(at.fraction >= 0.0 && at.fraction < 1.0)) {
        return false;
    }
    return at.fraction > 0.0 ? !dart_edge(piece, at.edge) && !is_fold(piece, at.edge)
                             : !in_dart(piece, at.edge);
}

// The node at `at`, splitting its edge when the place lies between nodes.
Uuid node_at(Piece& piece, const EdgePoint& at, const Uuid& id) {
    if (at.fraction <= 0.0) {
        return at.edge;
    }
    if (const std::optional<NodeRef> ref = find_node(piece, at.edge)) {
        split_segment(piece, *ref, at.fraction, id);
    }
    return id;
}

// Whether the straight line from a to b stays on the cloth.
bool on_cloth(const Piece& piece, Vec2 a, Vec2 b) {
    constexpr int samples = 64;
    for (int i = 1; i < samples; ++i) {
        const double t = static_cast<double>(i) / samples;
        if (!piece_contains(piece, a + t * (b - a), 1e-3)) {
            return false;
        }
    }
    return true;
}

void move_node(Node& n, const Motion& f) {
    n.position = f(n.position);
    if (n.segment == SegmentKind::cubic) {
        n.handle_out = f(n.handle_out);
        n.handle_in = f(n.handle_in);
    }
}

// Every use of the edge that starts at `was` on `piece` now starts at `is`.
void rename_edge(Project& project, Piece& piece, const Uuid& was, const Uuid& is) {
    for (Notch& n : piece.notches) {
        if (n.edge == was) {
            n.edge = is;
        }
    }
    if (is_fold(piece, was)) {
        piece.fold_edge = is;
    }
    const auto rename = [&](SeamRun& run) {
        for (EdgePoint* end : {&run.from, &run.to}) {
            if (run.piece == piece.id && end->edge == was) {
                end->edge = is;
            }
        }
    };
    for (Seam& seam : project.seams) {
        std::ranges::for_each(seam.a, rename);
        std::ranges::for_each(seam.b, rename);
    }
    for (Elastic& e : project.elastics) {
        rename(e.run);
    }
}

// A run that ends at `node` ends with the edge before it and one that starts there starts with the
// edge after, however the seam says it: once an opening parts the two, only so does the run not
// take it in.
void settle_at(Project& project, const Piece& piece, const Uuid& node) {
    constexpr double at_node = 1e-9; // of an edge
    const std::vector<Node>& nodes = piece.outline;
    const auto at = std::ranges::find(nodes, node, &Node::id);
    const Uuid& before = at == nodes.begin() ? nodes.back().id : std::prev(at)->id;
    const auto settle = [&](SeamRun& run) {
        if (run.piece != piece.id) {
            return;
        }
        if (run.to.edge == node && run.to.fraction <= at_node) {
            run.to = {before, 1.0};
        }
        if (run.from.edge == before && run.from.fraction >= 1.0 - at_node) {
            run.from = {node, 0.0};
        }
    };
    for (Seam& seam : project.seams) {
        std::ranges::for_each(seam.a, settle);
        std::ranges::for_each(seam.b, settle);
    }
    for (Elastic& e : project.elastics) {
        settle(e.run);
    }
}

// Moves the pins and tacks of `piece` that `f` moves.
template <typename F>
void carry_points(Project& project, const Uuid& piece, F f) {
    const auto carry = [&](ClothPoint& p) {
        if (p.piece == piece) {
            p.point_mm = f(p.point_mm);
        }
    };
    for (Pin& pin : project.pins) {
        carry(pin.at);
    }
    for (Tack& tack : project.tacks) {
        carry(tack.a);
        if (auto* b = std::get_if<ClothPoint>(&tack.b)) {
            carry(*b);
        }
    }
}

Vec2 position_of(const Piece& piece, const Uuid& node) {
    return std::ranges::find(piece.outline, node, &Node::id)->position;
}

} // namespace

DraftFault slash(Project& before, Project& project, const Uuid& id, const Slash& cut,
                 Opening* opening) {
    Piece* piece = find_piece(project, id);
    if (piece == nullptr || !may_cut(*piece, cut.from)) {
        return DraftFault::from;
    }
    if (!may_cut(*piece, cut.to) || cut.to.edge == cut.from.edge) {
        return DraftFault::to;
    }
    const Uuid a_id = node_at(*piece, cut.from, cut.ids[0]);
    const Uuid b_id = node_at(*piece, cut.to, cut.ids[1]);
    const Vec2 a = position_of(*piece, a_id);
    const Vec2 b = position_of(*piece, b_id);
    const double length = std::sqrt(dot(b - a, b - a));
    if (!(length > on_line_mm) || !on_cloth(*piece, a, b)) {
        return DraftFault::line;
    }
    // The line and its far side stand like the sides of an isosceles trapezium on the openings.
    const double lean = (cut.open_to - cut.open_from) / (2.0 * length);
    if (!(std::abs(lean) < 0.5) || !(cut.open_from + cut.open_to > 0.0)) {
        return DraftFault::width;
    }
    // Seams settle on the split edges first, while nothing has moved.
    sync_symmetry(before, project);
    reanchor_seams(before, project);
    settle_at(project, *piece, a_id);
    settle_at(project, *piece, b_id);

    const Vec2 u = (1.0 / length) * (b - a);
    const Vec2 right{u.y, -u.x};
    const Vec2 across = std::sqrt(1.0 - lean * lean) * right - lean * u;
    const Vec2 a1 = a + cut.open_from * across;
    const Vec2 b1 = b + cut.open_to * across;
    const Motion f = motion(a, b, a1, b1);

    // The outline runs anticlockwise, so from a to b it bounds the cloth on the right.
    std::vector<Node>& nodes = piece->outline;
    const auto at = [&](const Uuid& node) {
        return static_cast<std::size_t>(std::ranges::find(nodes, node, &Node::id) - nodes.begin());
    };
    const std::size_t n = nodes.size();
    const std::size_t first = at(a_id);
    std::vector<Node> moving;
    for (std::size_t k = first; k != at(b_id); k = (k + 1) % n) {
        moving.push_back(nodes[k]);
    }
    std::vector<Node> staying;
    for (std::size_t k = at(b_id); k != first; k = (k + 1) % n) {
        staying.push_back(nodes[k]);
    }
    std::vector<Node> loop = moving;
    loop.push_back(nodes[at(b_id)]);
    set_line(loop.back());
    const std::vector<Vec2> polygon = flatten_loop(loop, flatness_mm);
    const auto moves = [&](Vec2 p) {
        // What lies on the outline goes with its edge; the last side of the polygon is the cut.
        bool inside = false;
        double nearest = flatness_mm + on_line_mm;
        for (std::size_t i = 0; i < polygon.size(); ++i) {
            const Vec2 v = polygon[i];
            const Vec2 w = polygon[(i + 1) % polygon.size()];
            if ((v.y > p.y) != (w.y > p.y) && p.x < v.x + (w.x - v.x) * (p.y - v.y) / (w.y - v.y)) {
                inside = !inside;
            }
            const double t = std::clamp(dot(p - v, w - v) / dot(w - v, w - v), 0.0, 1.0);
            const Vec2 off = p - (v + t * (w - v));
            if (i + 1 < polygon.size()) {
                nearest = std::min(nearest, std::sqrt(dot(off, off)));
            }
        }
        const double side = cross(u, p - a);
        if (nearest <= flatness_mm && std::abs(side) < flatness_mm) {
            return side < -on_line_mm; // at an end of the cut
        }
        return inside || nearest <= flatness_mm;
    };
    const auto carried = [&](Vec2 p) { return moves(p) ? f(p) : p; };

    // Node b stays at the end of the edge that moves, and node a of the edge that does not; the
    // edges that start there are renamed where another node now starts them.
    const Node old_a = moving.front();
    const Node old_b = staying.front();
    for (Node& node : moving) {
        move_node(node, f);
    }
    std::vector<Node> outline;
    const bool open_a = cut.open_from > 0.0;
    const bool open_b = cut.open_to > 0.0;
    if (open_a) {
        Node near;
        near.id = a_id;
        near.position = a;
        near.seam_allowance = old_a.seam_allowance;
        outline.push_back(near);
        moving.front().id = cut.ids[2];
        rename_edge(project, *piece, a_id, cut.ids[2]);
    }
    outline.insert(outline.end(), moving.begin(), moving.end());
    if (open_b) {
        Node far;
        far.id = b_id;
        far.position = b1;
        far.seam_allowance = old_b.seam_allowance;
        outline.push_back(far);
        staying.front().id = cut.ids[3];
        rename_edge(project, *piece, b_id, cut.ids[3]);
    }
    outline.insert(outline.end(), staying.begin(), staying.end());
    // Starting where it did.
    std::ranges::rotate(outline, std::ranges::find(outline, nodes.front().id, &Node::id));
    nodes = std::move(outline);

    const auto carry_nodes = [&](std::vector<Node>& list) {
        for (Node& node : list) {
            if (moves(node.position)) {
                move_node(node, f);
            }
        }
    };
    for (Hole& hole : piece->holes) {
        carry_nodes(hole.nodes);
    }
    for (Path& path : piece->internals) {
        carry_nodes(path.nodes);
    }
    for (InternalPoint& point : piece->points) {
        point.position = carried(point.position);
    }
    if (piece->grainline && moves(0.5 * (piece->grainline->start + piece->grainline->end))) {
        // The grain keeps its direction, or the cloth of the whole piece would turn with it.
        const Vec2 middle = 0.5 * (piece->grainline->start + piece->grainline->end);
        const Vec2 shift = f(middle) - middle;
        piece->grainline->start = piece->grainline->start + shift;
        piece->grainline->end = piece->grainline->end + shift;
    }
    carry_points(project, id, carried);

    // Paint: across the opening it carries on from the line.
    const auto was_at = [&](Vec2 p) {
        if (cross(b - a, p - a) >= 0.0) {
            return p;
        }
        if (cross(b1 - a1, p - a1) < 0.0) {
            return f.back(p);
        }
        return a + std::clamp(dot(p - a, u) / length, 0.0, 1.0) * (b - a);
    };
    const std::optional<Symmetry> symmetry = piece->symmetry;
    sync_symmetry(before, project); // may move the pieces about in memory
    if (!fabric::remap(project, id, was_at)) {
        return DraftFault::paint;
    }
    if (symmetry) {
        const auto image = [&symmetry](Vec2 p) {
            return reflect(p, symmetry->axis_start, symmetry->axis_end);
        };
        carry_points(project, symmetry->partner, [&](Vec2 p) { return image(carried(image(p))); });
        if (!fabric::remap(project, symmetry->partner,
                           [&](Vec2 p) { return image(was_at(image(p))); })) {
            return DraftFault::paint;
        }
    }
    before = project;
    if (opening != nullptr) {
        *opening = {.near_from = a,
                    .near_to = b,
                    .far_from = a1,
                    .far_to = b1,
                    .gap_from = open_a ? a_id : Uuid{},
                    .gap_to = open_b ? b_id : Uuid{}};
    }
    return DraftFault::none;
}

DraftFault add_fullness(Project& before, Project& project, const Uuid& piece, const Uuid& from,
                        const Uuid& to, int count, double open_from, double open_to,
                        std::span<const Uuid> ids) {
    // From the far end of `from` back, so that the cloth still to be cut stays where it is. The
    // edges face each other, so `to` runs the other way.
    Uuid to_edge = to;
    double rest = 1.0; // of both edges, still uncut
    for (int i = count - 1; i >= 0; --i) {
        const double f = (i + 0.5) / count;
        const std::span<const Uuid> own = ids.subspan(4 * static_cast<std::size_t>(i), 4);
        const DraftFault fault = slash(before, project, piece,
                                       {.from = {from, f / rest},
                                        .to = {to_edge, 1.0 - f / rest},
                                        .open_from = open_from / count,
                                        .open_to = open_to / count,
                                        .ids = {own[0], own[1], own[2], own[3]}});
        if (fault != DraftFault::none) {
            return fault;
        }
        to_edge = open_to > 0.0 ? own[3] : own[1];
        rest = f;
    }
    return DraftFault::none;
}

namespace {

// The folds of one pleat, from the line where the piece is opened: how many depths along, and
// whether the cloth folds towards its wrong side there.
struct Crease {
    double at;
    bool under;
};

std::vector<Crease> creases(PleatKind kind, bool turned) {
    switch (kind) {
    case PleatKind::knife:
        return turned ? std::vector<Crease>{{1.0, false}, {2.0, true}}
                      : std::vector<Crease>{{0.0, true}, {1.0, false}};
    case PleatKind::inverted:
        return {{0.0, true}, {1.0, false}, {3.0, false}, {4.0, true}};
    case PleatKind::box:
        return {{0.0, false}, {1.0, true}, {3.0, true}, {4.0, false}};
    case PleatKind::tuck:
        return {{1.0, true}, {2.0, false}};
    }
    return {};
}

double opened_depths(PleatKind kind) {
    return kind == PleatKind::box || kind == PleatKind::inverted ? 4.0 : 2.0;
}

// How much of the finished width either side of its line a pleat covers, in depths.
double reach_depths(PleatKind kind) {
    return kind == PleatKind::box || kind == PleatKind::inverted ? 2.0 : 1.0;
}

// Where the outline crosses the line through p along u, nearest to p.
std::optional<EdgePoint> crossing(const Piece& piece, Vec2 p, Vec2 u) {
    std::optional<EdgePoint> best;
    double nearest = 0.0;
    for (std::size_t i = 0; i < piece.outline.size(); ++i) {
        const Cubic curve = loop_segment(piece.outline, i);
        constexpr int steps = 64;
        const auto side = [&](double t) { return cross(u, point_at(curve, t) - p); };
        double s0 = side(0.0);
        for (int k = 1; k <= steps; ++k) {
            double lo = static_cast<double>(k - 1) / steps;
            double hi = static_cast<double>(k) / steps;
            const double s1 = side(hi);
            if ((s0 < 0.0) != (s1 < 0.0)) {
                for (int round = 0; round < 60; ++round) {
                    const double mid = 0.5 * (lo + hi);
                    ((side(mid) < 0.0) == (s0 < 0.0) ? lo : hi) = mid;
                }
                const Vec2 q = point_at(curve, hi);
                const double distance = std::sqrt(dot(q - p, q - p));
                if (!best || distance < nearest) {
                    nearest = distance;
                    const double total = length(curve);
                    double fraction = length_to(curve, hi) / total;
                    std::size_t edge = i;
                    if (fraction * total < on_line_mm) {
                        fraction = 0.0;
                    } else if ((1.0 - fraction) * total < on_line_mm) {
                        fraction = 0.0;
                        edge = (i + 1) % piece.outline.size();
                    }
                    best = EdgePoint{piece.outline[edge].id, fraction};
                }
            }
            s0 = s1;
        }
    }
    return best;
}

// The place `distance` along the outline from the start of edge `edge`; behind it when negative.
std::optional<EdgePoint> along_outline(const Piece& piece, const Uuid& edge, double distance,
                                       bool is_from) {
    const std::size_t n = piece.outline.size();
    auto i = static_cast<std::size_t>(std::ranges::find(piece.outline, edge, &Node::id) -
                                      piece.outline.begin());
    for (std::size_t guard = 0; guard <= n; ++guard) {
        if (distance < -on_line_mm || (!is_from && distance <= on_line_mm)) {
            i = (i + n - 1) % n;
            distance += length(loop_segment(piece.outline, i));
            continue;
        }
        const double total = length(loop_segment(piece.outline, i));
        if (distance > total + on_line_mm || (is_from && distance >= total - on_line_mm)) {
            distance -= total;
            i = (i + 1) % n;
            continue;
        }
        if (dart_edge(piece, piece.outline[i].id) || is_fold(piece, piece.outline[i].id)) {
            return std::nullopt;
        }
        return EdgePoint{piece.outline[i].id, std::clamp(distance / total, 0.0, 1.0)};
    }
    return std::nullopt;
}

// The sewing that holds two creases `depth` apart: both layers under the cloth before the first
// crease onto it, first what lies between the two and then what follows the second. The stitching
// of a waistband catches all three. (Left out, the layer between was caught across the sewn edges
// of the other two.)
std::optional<std::array<Seam, 2>> hold(const Piece& piece, const Uuid& gap, double crease,
                                        double depth, std::span<const Uuid> ids) {
    const auto run = [&](double from, bool reversed) -> std::optional<SeamRun> {
        const auto a = along_outline(piece, gap, from, true);
        const auto b = along_outline(piece, gap, from + depth, false);
        return a && b ? std::optional<SeamRun>({piece.id, *a, *b, reversed}) : std::nullopt;
    };
    const auto before = run(crease - depth, false);
    const auto between = run(crease, true);
    const auto after = run(crease + depth, false);
    if (!before || !between || !after) {
        return std::nullopt;
    }
    std::array<Seam, 2> seams;
    seams[0].id = ids[0];
    seams[0].a = {*before};
    seams[0].b = {*between};
    seams[1].id = ids[1];
    seams[1].a = {*before};
    seams[1].b = {*after};
    return seams;
}

// The edge of a linked partner that is the image of an edge of `piece`: its outline runs the
// other way round.
Uuid image_edge(const Piece& piece, const Uuid& edge, const Uuid& mask) {
    const auto at = std::ranges::find(piece.outline, edge, &Node::id);
    const auto next = std::next(at) == piece.outline.end() ? piece.outline.begin() : std::next(at);
    return xor_uuid(next->id, mask);
}

// A stretch of `piece` on its linked partner.
SeamRun image_run(const Piece& piece, const SeamRun& run, const Uuid& mask) {
    const auto on_outline = [&](const Uuid& edge) {
        return std::ranges::find(piece.outline, edge, &Node::id) != piece.outline.end();
    };
    SeamRun out = run;
    out.piece = xor_uuid(run.piece, mask);
    if (on_outline(run.from.edge)) {
        const auto image = [&](const EdgePoint& p) {
            return EdgePoint{image_edge(piece, p.edge, mask), 1.0 - p.fraction};
        };
        out.from = image(run.to);
        out.to = image(run.from);
        out.reversed = !run.reversed;
    } else {
        out.from.edge = xor_uuid(run.from.edge, mask);
        out.to.edge = xor_uuid(run.to.edge, mask);
    }
    return out;
}

// Sewing that ran on over a pleat now passes from one side of its opening, `gap`, to the other:
// what folds under is left out, and the lengths that were sewn stay.
void skip_opening(Project& project, const Uuid& id, const Uuid& gap) {
    const Piece& piece = *find_piece(project, id);
    const std::size_t n = piece.outline.size();
    const auto at = static_cast<std::size_t>(std::ranges::find(piece.outline, gap, &Node::id) -
                                             piece.outline.begin());
    const EdgePoint start{piece.outline[(at + n - 1) % n].id, 1.0};
    const EdgePoint end{piece.outline[(at + 1) % n].id, 0.0};
    const auto skip = [&](std::vector<SeamRun>& runs) {
        std::vector<SeamRun> out;
        for (const SeamRun& run : runs) {
            const auto spans =
                run.piece == id ? covered_spans(piece, run) : std::vector<SegmentSpan>{};
            const auto over = std::ranges::find(*spans, at, &SegmentSpan::segment);
            if (over == spans->end() || !find_segment(piece, run.from.edge)->track.outline) {
                out.push_back(run);
                continue;
            }
            std::vector<SeamRun> parts;
            if (over != spans->begin()) {
                parts.push_back({id, run.from, start, run.reversed});
            }
            if (std::next(over) != spans->end()) {
                parts.push_back({id, end, run.to, run.reversed});
            }
            if (run.reversed) {
                std::ranges::reverse(parts);
            }
            out.insert(out.end(), parts.begin(), parts.end());
        }
        runs = std::move(out);
    };
    for (Seam& seam : project.seams) {
        skip(seam.a);
        skip(seam.b);
    }
}

} // namespace

std::size_t ids_per_pleat(PleatKind kind) {
    // The cut, three for each line drawn, and the seams.
    switch (kind) {
    case PleatKind::knife:
        return 4 + 3 * 3 + 2;
    case PleatKind::tuck:
        return 4 + 3 * 3 + 1;
    case PleatKind::box:
    case PleatKind::inverted:
        break;
    }
    return 4 + 3 * 4 + 4;
}

DraftFault add_pleats(Project& before, Project& project, const Uuid& id, const Pleats& pleats,
                      std::span<const Uuid> ids) {
    const Piece* piece = find_piece(project, id);
    if (piece == nullptr || !may_cut(*piece, pleats.from)) {
        return DraftFault::from;
    }
    if (!may_cut(*piece, pleats.to) || pleats.to.edge == pleats.from.edge) {
        return DraftFault::to;
    }
    const auto place = [&](const EdgePoint& at) {
        const std::optional<TrackSegment> s = find_segment(*piece, at.edge);
        const Cubic curve = loop_segment(s->track.nodes, s->segment);
        return point_at(curve, parameter_at_fraction(curve, at.fraction));
    };
    const Vec2 a = place(pleats.from);
    const Vec2 b = place(pleats.to);
    const double long_mm = std::sqrt(dot(b - a, b - a));
    if (!(long_mm > on_line_mm)) {
        return DraftFault::line;
    }
    if (pleats.count > 1 &&
        pleats.spacing_mm < reach_depths(pleats.kind) * pleats.depth_mm - on_line_mm) {
        return DraftFault::width; // the folds of one pleat would lie on the next one's
    }
    const Vec2 u = (1.0 / long_mm) * (b - a);
    const Vec2 right{u.y, -u.x};
    const double open = opened_depths(pleats.kind) * pleats.depth_mm;
    const std::size_t per_pleat = ids_per_pleat(pleats.kind);

    struct Sewn {
        Uuid gap;
        std::span<const Uuid> ids;
    };
    std::vector<Sewn> openings;
    std::vector<Uuid> added; // seams
    // What turns an id of this piece into the matching one of its linked partner.
    std::optional<Uuid> mask;
    if (piece->symmetry) {
        mask = xor_uuid(id, piece->symmetry->partner);
    }
    // From the last back to the first, so that the lines still to be cut stay where they are.
    for (int i = pleats.count - 1; i >= 0; --i) {
        const Vec2 shift = i * pleats.spacing_mm * right;
        const Piece& now = *find_piece(project, id);
        const std::optional<EdgePoint> from = crossing(now, a + shift, u);
        const std::optional<EdgePoint> to = crossing(now, b + shift, u);
        if (!from || !to || !may_cut(now, *from) || !may_cut(now, *to)) {
            return DraftFault::line;
        }
        std::span<const Uuid> own = ids.subspan(per_pleat * static_cast<std::size_t>(i), per_pleat);
        Opening o;
        const DraftFault fault = slash(before, project, id,
                                       {.from = *from,
                                        .to = *to,
                                        .open_from = open,
                                        .open_to = open,
                                        .ids = {own[0], own[1], own[2], own[3]}},
                                       &o);
        if (fault != DraftFault::none) {
            return fault;
        }
        own = own.subspan(4);
        Piece& cut = *find_piece(project, id);
        bool flat_below = false; // sewn down to the far edge
        const auto draw = [&](double depths, PathKind kind, std::optional<double> angle) {
            const Vec2 out = depths * pleats.depth_mm * right;
            Path path;
            path.id = own[0];
            path.kind = kind;
            path.nodes = line_nodes({o.near_from + out, o.near_to + out}, {own[1], own[2]});
            if (angle) {
                path.fold_angle_deg = angle;
                path.fold_strength = pleats.strength;
            }
            cut.internals.push_back(std::move(path));
            own = own.subspan(3);
        };
        if (pleats.kind == PleatKind::tuck) {
            draw(0.0, PathKind::pleat, std::nullopt); // sewn to the second fold
        } else if (pleats.kind == PleatKind::knife) {
            draw(pleats.turned ? 0.0 : 2.0, PathKind::pleat, std::nullopt); // where the fold lies
        }
        for (const Crease& crease : creases(pleats.kind, pleats.turned)) {
            draw(crease.at, PathKind::fold, crease.under ? 180.0 : -180.0);
        }
        if (pleats.kind == PleatKind::tuck) {
            const std::size_t lines = cut.internals.size() - 3;
            const double share =
                std::min(1.0, pleats.stitched_mm.value_or(long_mm) /
                                  std::sqrt(dot(o.near_to - o.near_from, o.near_to - o.near_from)));
            const auto run = [&](const Path& path) {
                const Uuid edge = path.nodes[0].id;
                return SeamRun{id, {edge, 0.0}, {edge, share}, false};
            };
            Seam seam;
            seam.id = own[0];
            seam.a = {run(cut.internals[lines])};
            seam.b = {run(cut.internals[lines + 2])};
            added.push_back(seam.id);
            project.seams.push_back(std::move(seam));
            flat_below = share >= 1.0;
        } else {
            openings.push_back({o.gap_from, own});
        }
        sync_symmetry(before, project);
        for (const auto& [gap, flat] :
             {std::pair{o.gap_from, true}, std::pair{o.gap_to, flat_below}}) {
            if (flat) {
                skip_opening(project, id, gap);
                if (mask) {
                    skip_opening(project, xor_uuid(id, *mask), image_edge(cut, gap, *mask));
                }
            }
        }
        before = project;
    }
    // Sewn last: a fold's sewing reaches past its own opening into cloth that later cuts change.
    const Piece& done = *find_piece(project, id);
    for (const Sewn& s : openings) {
        const std::vector<Crease> folds = creases(pleats.kind, pleats.turned);
        for (std::size_t k = 0; 2 * k < folds.size(); ++k) {
            const std::optional<std::array<Seam, 2>> seams =
                hold(done, s.gap, folds[2 * k].at * pleats.depth_mm, pleats.depth_mm,
                     s.ids.subspan(2 * k, 2));
            if (!seams) {
                return DraftFault::width; // no cloth beside the pleat for it to lie on
            }
            for (const Seam& seam : *seams) {
                added.push_back(seam.id);
                project.seams.push_back(seam);
            }
        }
    }
    if (mask) {
        for (const Uuid& seam : added) {
            Seam image = *std::ranges::find(project.seams, seam, &Seam::id);
            image.id = xor_uuid(seam, *mask);
            for (SeamRun* run : {&image.a.front(), &image.b.front()}) {
                *run = image_run(done, *run, *mask);
            }
            project.seams.push_back(std::move(image));
        }
    }
    before = project;
    return DraftFault::none;
}

} // namespace fuail::pattern
