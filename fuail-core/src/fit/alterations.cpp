#include <fuail/core/alterations.hpp>
#include <fuail/core/construction.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/sewing.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <span>
#include <utility>

namespace fuail::fit {

namespace {

using nlohmann::json;
using pattern::EdgePoint;
using pattern::Node;
using pattern::Piece;
using pattern::Project;
using pattern::SeamRun;
using pattern::Vec2;

constexpr double radians = std::numbers::pi / 180.0;
constexpr double near_node_mm = 20.0;  // an alteration this near a point moves the point
constexpr double least_mismatch = 5.0; // mm: below this a seam's sides count as equal
constexpr double near_hem_mm = 150.0;  // a hem this near a tight place is let out with it
constexpr double least_turn_deg = 1.5; // a grainline this straight is left alone
constexpr double snap_deg = 2.5;       // and one this near the piece's own upright goes to it
constexpr double patch_mm = 20.0;      // more round, where the report cannot say how much

double norm(Vec2 a) {
    return std::hypot(a.x, a.y);
}
json to_json(Vec2 v) {
    return json::array({v.x, v.y});
}

// The piece's own upright: its grain, or up the page. Heights are measured along it.
Vec2 upright(const Piece& piece) {
    if (piece.grainline) {
        const Vec2 d = piece.grainline->end - piece.grainline->start;
        if (norm(d) > 0.0) {
            // A grain that leans is a fault of its own; the piece still stands up the page.
            const double turned = std::abs(std::atan2(d.x, d.y));
            if (turned > 20.0 * radians) {
                return (1.0 / norm(d)) * d;
            }
        }
    }
    return {0.0, 1.0};
}

// A place on a piece's outline.
struct Spot {
    const Piece* piece = nullptr;
    std::size_t edge = 0;
    double fraction = 0.0;
    Vec2 at{};
};

bool in_dart(const Piece& piece, std::size_t edge) {
    const Uuid& id = piece.outline[edge].id;
    return std::ranges::any_of(
        piece.darts, [&](const pattern::Dart& d) { return d.leg_a == id || d.apex == id; });
}
bool on_fold(const Piece& piece, std::size_t edge) {
    return piece.fold_edge && *piece.fold_edge == piece.outline[edge].id;
}

// Where the outline meets the line across the piece at a height: its two ends, left one first.
std::optional<std::array<Spot, 2>> across(const Piece& piece, double height) {
    const Vec2 up = upright(piece);
    const Vec2 right{up.y, -up.x};
    std::optional<std::array<Spot, 2>> out;
    for (std::size_t e = 0; e < piece.outline.size(); ++e) {
        constexpr int samples = 64;
        const pattern::Cubic c = pattern::loop_segment(piece.outline, e);
        const double whole = pattern::length(c);
        Vec2 a = c.p0;
        for (int k = 1; k <= samples; ++k) {
            const double t = static_cast<double>(k) / samples;
            const Vec2 b = pattern::point_at(c, t);
            const double ha = dot(a, up) - height;
            const double hb = dot(b, up) - height;
            if ((ha >= 0.0) != (hb >= 0.0)) {
                const double s = ha / (ha - hb);
                const double at = (static_cast<double>(k - 1) + s) / samples;
                const Spot spot{&piece, e, pattern::length_to(c, at) / whole,
                                pattern::point_at(c, at)};
                if (!out) {
                    out = {spot, spot};
                } else if (dot(spot.at, right) < dot((*out)[0].at, right)) {
                    (*out)[0] = spot;
                } else if (dot(spot.at, right) > dot((*out)[1].at, right)) {
                    (*out)[1] = spot;
                }
            }
            a = b;
        }
    }
    return out;
}

struct SewnEdge {
    const pattern::Seam* seam = nullptr;
    bool on_a = true;
    double share = 0.0; // of the side's length, in sewing order
};

// The stretches of one side in sewing order.
struct Stretch {
    const Piece* piece = nullptr;
    pattern::SegmentSpan span{};
    bool reversed = false;
    double length = 0.0;
};
std::vector<Stretch> side_of(const Project& project, const std::vector<SeamRun>& runs) {
    std::vector<Stretch> out;
    for (const SeamRun& run : runs) {
        const Piece* piece = pattern::find_piece(project, run.piece);
        const auto spans = piece != nullptr ? pattern::covered_spans(*piece, run) : std::nullopt;
        const auto segment =
            piece != nullptr ? pattern::find_segment(*piece, run.from.edge) : std::nullopt;
        if (!spans || !segment || !segment->track.outline) {
            return {}; // sewn to an internal line: no edge to move
        }
        std::vector<Stretch> part;
        for (const pattern::SegmentSpan& s : *spans) {
            const double whole = pattern::length(pattern::loop_segment(piece->outline, s.segment));
            part.push_back({piece, s, run.reversed, whole * (s.to - s.from)});
        }
        if (run.reversed) {
            std::ranges::reverse(part);
        }
        out.insert(out.end(), part.begin(), part.end());
    }
    return out;
}
double total(const std::vector<Stretch>& side) {
    double sum = 0.0;
    for (const Stretch& s : side) {
        sum += s.length;
    }
    return sum;
}

std::optional<SewnEdge> sewn(const Project& project, const Spot& spot) {
    for (const pattern::Seam& seam : project.seams) {
        for (const bool on_a : {true, false}) {
            const std::vector<Stretch> side = side_of(project, on_a ? seam.a : seam.b);
            double before = 0.0;
            for (const Stretch& s : side) {
                if (s.piece == spot.piece && s.span.segment == spot.edge &&
                    spot.fraction >= s.span.from - 1e-9 && spot.fraction <= s.span.to + 1e-9) {
                    double along = (spot.fraction - s.span.from) / (s.span.to - s.span.from);
                    along = s.reversed ? 1.0 - along : along;
                    return SewnEdge{&seam, on_a, (before + along * s.length) / total(side)};
                }
                before += s.length;
            }
        }
    }
    return std::nullopt;
}

// The place sewn to this one.
std::optional<Spot> partner(const Project& project, const SewnEdge& here) {
    const std::vector<Stretch> side = side_of(project, here.on_a ? here.seam->b : here.seam->a);
    double left = here.share * total(side);
    for (const Stretch& s : side) {
        if (left <= s.length + 1e-6) {
            double along = std::clamp(left / s.length, 0.0, 1.0);
            along = s.reversed ? 1.0 - along : along;
            const double fraction = s.span.from + along * (s.span.to - s.span.from);
            const pattern::Cubic c = pattern::loop_segment(s.piece->outline, s.span.segment);
            return Spot{s.piece, s.span.segment, fraction,
                        pattern::point_at(c, pattern::parameter_at_fraction(c, fraction))};
        }
        left -= s.length;
    }
    return std::nullopt;
}

// A point of the outline on the other piece of a linked pair, where it lies mirrored.
struct Corner {
    const Piece* piece = nullptr;
    std::size_t node = 0;
};
std::optional<Corner> image(const Project& project, const Piece& piece, std::size_t node) {
    const Piece* other =
        piece.symmetry ? pattern::find_piece(project, piece.symmetry->partner) : nullptr;
    if (other == nullptr) {
        return std::nullopt;
    }
    const Uuid id =
        pattern::xor_uuid(piece.outline[node].id, pattern::xor_uuid(piece.id, other->id));
    const auto found = std::ranges::find(other->outline, id, &Node::id);
    if (found == other->outline.end()) {
        return std::nullopt;
    }
    return Corner{other, static_cast<std::size_t>(found - other->outline.begin())};
}
Vec2 across_pair(const Piece& piece, Vec2 at) {
    const std::optional<pattern::Symmetry>& pair = piece.symmetry;
    return pair ? pattern::reflect(at, pair->axis_start, pair->axis_end) : at;
}
// The mirrored outline runs the other way round, so its edge starts at this one's end.
std::optional<Spot> image(const Project& project, const Spot& spot) {
    const auto start = image(project, *spot.piece, (spot.edge + 1) % spot.piece->outline.size());
    if (!start) {
        return std::nullopt;
    }
    return Spot{start->piece, start->node, 1.0 - spot.fraction, across_pair(*spot.piece, spot.at)};
}

void add_once(std::vector<Uuid>& list, const Uuid& id) {
    if (std::ranges::find(list, id) == list.end()) {
        list.push_back(id);
    }
}

// Collects the commands of one alteration. Points move last, so that a point's place is worked
// out on the pattern as it was. Of a linked pair one piece is changed and the other follows it, so
// a change to either is made on the same one, mirrored.
class Edit {
public:
    Edit(const Project& project, UuidSource& ids) : project_(project), ids_(ids) {}

    void run(const char* command, const json& arguments) {
        steps_.push_back({command, arguments.dump()});
    }

    // Moves the outline by `by` at a spot. A point near it moves; otherwise a new one is made, and
    // the edge runs in a smooth curve through it.
    void push(const Spot& asked, Vec2 by) {
        Spot spot = asked;
        if (const std::optional<Spot> other = image(project_, asked);
            other && other->piece->id < asked.piece->id) {
            by = turned(*asked.piece, by);
            spot = *other;
        }
        const std::vector<Node>& nodes = spot.piece->outline;
        const double whole = pattern::length(pattern::loop_segment(nodes, spot.edge));
        const std::size_t next = (spot.edge + 1) % nodes.size();
        if (spot.fraction * whole < near_node_mm) {
            move(*spot.piece, spot.edge, by);
        } else if ((1.0 - spot.fraction) * whole < near_node_mm) {
            move(*spot.piece, next, by);
        } else {
            std::vector<Point>& points = points_[{spot.piece, spot.edge}];
            const bool there = std::ranges::any_of(points, [&](const Point& p) {
                return std::abs(p.fraction - spot.fraction) * whole < near_node_mm;
            });
            if (!there) {
                points.push_back({spot.fraction, spot.at + by});
            }
        }
    }

    // Moves a point of the outline; a point asked to move twice takes the larger move.
    void move(const Piece& piece, std::size_t node, Vec2 by) {
        Corner corner{&piece, node};
        if (const std::optional<Corner> other = image(project_, piece, node);
            other && other->piece->id < piece.id) {
            by = turned(piece, by);
            corner = *other;
        }
        Vec2& total = moves_[{corner.piece, corner.node}];
        total = norm(by) > norm(total) ? by : total;
    }

    [[nodiscard]] std::vector<pattern::CommandRecord> take() {
        for (auto& [edge, points] : points_) {
            bend(*edge.first, edge.second, points);
        }
        for (const auto& [node, by] : moves_) {
            const Node& n = node.first->outline[node.second];
            run("node.move", {{"piece", node.first->id.to_string()},
                              {"node", n.id.to_string()},
                              {"position", to_json(n.position + by)}});
        }
        return std::move(steps_);
    }

private:
    struct Point {
        double fraction = 0.0;
        Vec2 to{};
    };

    // A direction as the linked piece has it.
    [[nodiscard]] static Vec2 turned(const Piece& piece, Vec2 by) {
        return across_pair(piece, by) - across_pair(piece, {0.0, 0.0});
    }

    void bend(const Piece& piece, std::size_t edge, std::vector<Point>& points) {
        std::ranges::sort(points, {}, &Point::fraction);
        const std::string id = piece.id.to_string();
        const Node& first = piece.outline[edge];
        const Node& last = piece.outline[(edge + 1) % piece.outline.size()];
        std::vector<Uuid> made(points.size());
        double rest = 1.0; // of the edge, from its start to the point made last
        for (std::size_t i = points.size(); i-- > 0;) {
            made[i] = ids_.next();
            run("node.insert", {{"piece", id},
                                {"id", made[i].to_string()},
                                {"node", first.id.to_string()},
                                {"fraction", points[i].fraction / rest}});
            rest = points[i].fraction;
        }
        for (std::size_t i = 0; i < points.size(); ++i) {
            run("node.move", {{"piece", id},
                              {"node", made[i].to_string()},
                              {"position", to_json(points[i].to)}});
        }
        if (first.segment == pattern::SegmentKind::cubic) {
            return; // a curve stays smooth through a point put on it
        }
        std::vector<Vec2> through{first.position};
        for (const Point& p : points) {
            through.push_back(p.to);
        }
        through.push_back(last.position);
        const auto direction = [&](std::size_t i) {
            const Vec2 d =
                through[std::min(i + 1, through.size() - 1)] - through[i == 0 ? 0 : i - 1];
            return (1.0 / norm(d)) * d;
        };
        for (std::size_t i = 0; i + 1 < through.size(); ++i) {
            const std::string node = (i == 0 ? first.id : made[i - 1]).to_string();
            const double reach = norm(through[i + 1] - through[i]) / 3.0;
            run("segment.set_kind", {{"piece", id}, {"node", node}, {"kind", "cubic"}});
            run("segment.set_handles",
                {{"piece", id},
                 {"node", node},
                 {"handle_out", to_json(through[i] + reach * direction(i))},
                 {"handle_in", to_json(through[i + 1] - reach * direction(i + 1))}});
        }
    }

    const Project& project_;
    UuidSource& ids_;
    std::vector<pattern::CommandRecord> steps_;
    std::map<std::pair<const Piece*, std::size_t>, std::vector<Point>> points_;
    std::map<std::pair<const Piece*, std::size_t>, Vec2> moves_;
};

class Fitter {
public:
    Fitter(const Project& project, const Report& report, UuidSource& ids)
        : project_(project), report_(report), ids_(ids) {}

    std::vector<Alteration> all() {
        for (std::size_t i = 0; i < report_.findings.size(); ++i) {
            const Finding& f = report_.findings[i];
            switch (f.kind) {
            case FindingKind::tight:
            case FindingKind::strain:
            case FindingKind::pressure:
                let_out(i);
                break;
            case FindingKind::drag_lines:
                keep({.kind = AlterationKind::release, .findings = {i}, .pieces = f.pieces});
                break;
            case FindingKind::extra_length:
                shorten(i);
                break;
            case FindingKind::side_seam:
                balance(i);
                break;
            case FindingKind::hem:
                level_hem(i);
                break;
            case FindingKind::plumb:
                straighten(i);
                break;
            case FindingKind::collapse:
                interface(i);
                break;
            }
        }
        return std::move(out_);
    }

private:
    // An edit that changes nothing, or that the project refuses, is not offered.
    void keep(Alteration a) {
        if (a.kind != AlterationKind::release) {
            pattern::Document trial(project_);
            if (a.steps.empty() || trial.run("pattern.steps", steps_json(a))) {
                return;
            }
        }
        out_.push_back(std::move(a));
    }

    // The pieces an edit of this one changes: it and the one linked to it.
    static void add_pair(Alteration& a, const Piece& piece) {
        add_once(a.pieces, piece.id);
        if (piece.symmetry) {
            add_once(a.pieces, piece.symmetry->partner);
        }
    }

    [[nodiscard]] const Piece* piece_at(const Finding& f) const {
        return pattern::find_piece(project_, f.at_piece);
    }

    // ---- Width ----------------------------------------------------------------------------------

    // Where width can be added round the body at the height of a finding: both edges of its pieces
    // there and the edges sewn to them, each once. An edge of a linked piece brings its image and
    // what that is sewn to, for they move together.
    [[nodiscard]] std::vector<std::pair<Spot, const pattern::Seam*>>
    sides(const std::vector<std::pair<const Piece*, double>>& levels) const {
        std::vector<std::pair<Spot, const pattern::Seam*>> out;
        const auto known = [&](const Spot& s) {
            return std::ranges::any_of(out, [&](const auto& o) {
                return o.first.piece == s.piece && norm(o.first.at - s.at) < 60.0;
            });
        };
        std::vector<Spot> next;
        for (const auto& [piece, height] : levels) {
            if (const auto ends = across(*piece, height)) {
                next.assign(ends->rbegin(), ends->rend());
            }
            while (!next.empty()) {
                const Spot spot = next.back();
                next.pop_back();
                const std::optional<SewnEdge> edge = sewn(project_, spot);
                if (!edge || known(spot) || in_dart(*spot.piece, spot.edge) ||
                    on_fold(*spot.piece, spot.edge)) {
                    continue;
                }
                const std::optional<Spot> other = partner(project_, *edge);
                if (!other || in_dart(*other->piece, other->edge)) {
                    continue;
                }
                out.emplace_back(spot, edge->seam);
                std::vector<Spot> moved{spot};
                if (!known(*other)) {
                    out.emplace_back(*other, edge->seam);
                    moved.push_back(*other);
                }
                for (const Spot& s : moved) {
                    if (const std::optional<Spot> mirrored = image(project_, s)) {
                        next.push_back(*mirrored);
                    }
                }
            }
        }
        return out;
    }

    // Away from the middle of the piece, level with its height.
    [[nodiscard]] static Vec2 outward(const Spot& spot) {
        const Vec2 up = upright(*spot.piece);
        const Vec2 right{up.y, -up.x};
        const Vec2 from = spot.at - pattern::outline_centre(*spot.piece);
        return dot(from, right) < 0.0 ? -1.0 * right : right;
    }

    // The points from a place to the hem its seam ends at, when that is near, as below the bicep of
    // a short sleeve: width added only at the place would be gone again at the hem.
    [[nodiscard]] std::vector<std::size_t> to_hem(const Spot& spot) const {
        const std::vector<Node>& nodes = spot.piece->outline;
        const std::size_t n = nodes.size();
        const auto free = [&](std::size_t e) {
            return !on_fold(*spot.piece, e) && !sewn(project_, Spot{spot.piece, e, 0.5, {}});
        };
        const double whole = pattern::length(pattern::loop_segment(nodes, spot.edge));
        for (const bool onwards : {true, false}) {
            std::vector<std::size_t> found;
            double way = (onwards ? 1.0 - spot.fraction : spot.fraction) * whole;
            std::size_t edge = spot.edge;
            while (way < near_hem_mm && found.size() < n) {
                found.push_back(onwards ? (edge + 1) % n : edge);
                edge = onwards ? (edge + 1) % n : (edge + n - 1) % n;
                if (free(edge)) {
                    return found;
                }
                way += pattern::length(pattern::loop_segment(nodes, edge));
            }
        }
        return {};
    }

    void let_out(std::size_t finding) {
        const Finding& f = report_.findings[finding];
        // Two sleeves or two legs too tight at the same place are one fault.
        std::vector<std::size_t> both{finding};
        for (std::size_t i = 0; f.kind == FindingKind::tight && i < report_.findings.size(); ++i) {
            const Finding& g = report_.findings[i];
            if (i != finding && g.kind == f.kind && g.place == f.place) {
                if (i < finding) {
                    return; // in the first one's alteration
                }
                both.push_back(i);
            }
        }
        Alteration a{.kind = AlterationKind::let_out, .findings = both};
        Edit edit(project_, ids_);
        for (const std::size_t i : both) {
            a.amount = std::max(a.amount, widen(report_.findings[i], a, edit));
        }
        a.steps = edit.take();
        if (!a.steps.empty()) {
            keep(std::move(a));
        }
    }

    // Adds the width one finding asks for. Returns how much, mm; 0 where there is no edge to move.
    double widen(const Finding& f, Alteration& a, Edit& edit) const {
        // A tape round the body meets each piece at the height of its own pattern; a patch of
        // stretched cloth is on one.
        std::vector<std::pair<const Piece*, double>> levels;
        if (f.kind == FindingKind::tight) {
            for (const pattern::ClothPoint& on : f.round) {
                if (const Piece* piece = pattern::find_piece(project_, on.piece)) {
                    levels.emplace_back(piece, dot(on.point_mm, upright(*piece)));
                }
            }
        } else if (const Piece* piece = piece_at(f)) {
            levels.emplace_back(piece, dot(f.at_mm, upright(*piece)));
        }
        const auto edges = sides(levels);
        if (edges.empty()) {
            return 0.0;
        }
        const double more = f.kind == FindingKind::tight ? f.amount : patch_mm;
        // A piece cut on the fold gives twice what its one edge moves.
        double shares = 0.0;
        for (const auto& [spot, seam] : edges) {
            shares += spot.piece->fold_edge ? 2.0 : 1.0;
        }
        const double each = std::ceil(more / shares);
        for (const auto& [spot, seam] : edges) {
            const Vec2 out = each * outward(spot);
            edit.push(spot, out);
            for (const std::size_t node : to_hem(spot)) {
                edit.move(*spot.piece, node, out);
            }
            add_pair(a, *spot.piece);
            add_once(a.seams, seam->id);
        }
        return each * shares;
    }

    // ---- Length ---------------------------------------------------------------------------------

    // How much longer this piece is than what it is sewn to along the seam at a place, mm.
    [[nodiscard]] double longer(const Spot& spot, Alteration& a) const {
        const std::optional<SewnEdge> edge = sewn(project_, spot);
        const auto measure = edge ? pattern::measure_seam(project_, *edge->seam) : std::nullopt;
        if (!measure) {
            return 0.0;
        }
        add_once(a.seams, edge->seam->id);
        return edge->on_a ? measure->mismatch : -measure->mismatch;
    }

    void shorten(std::size_t finding) {
        const Finding& f = report_.findings[finding];
        const Piece* piece = piece_at(f);
        if (piece == nullptr) {
            return;
        }
        Alteration a{.kind = AlterationKind::shorten, .findings = {finding}};
        const double height = dot(f.at_mm, upright(*piece));
        const auto ends = across(*piece, height);
        if (!ends) {
            return;
        }
        // Eased onto a shorter piece, the difference is what to take out. Otherwise the piece and
        // its neighbours are all too long.
        const double eased = std::min(longer((*ends)[0], a), longer((*ends)[1], a));
        std::vector<std::pair<const Piece*, double>> levels{{piece, height}};
        if (eased >= least_mismatch) {
            a.amount = std::round(eased);
        } else {
            a.amount = std::max(least_mismatch, std::round(f.amount));
            // All the way round: a neighbour left as it was would not fit the next one.
            for (std::size_t i = 0; i < levels.size(); ++i) {
                for (const auto& [spot, seam] : sides({levels[i]})) {
                    if (std::ranges::find(levels, spot.piece,
                                          &std::pair<const Piece*, double>::first) ==
                        levels.end()) {
                        levels.emplace_back(spot.piece, dot(spot.at, upright(*spot.piece)));
                    }
                }
            }
        }
        Edit edit(project_, ids_);
        for (const auto& [p, h] : levels) {
            const bool follows = std::ranges::find(a.pieces, p->id) != a.pieces.end();
            if (!follows) {
                fold_out(edit, *p, h, a.amount);
            }
            add_pair(a, *p);
        }
        a.steps = edit.take();
        keep(std::move(a));
    }

    // Brings everything above a height down by `mm`. The cloth taken out comes evenly from a band
    // round that height three times as deep, so that no point passes another.
    static void fold_out(Edit& edit, const Piece& piece, double height, double mm) {
        const Vec2 up = upright(piece);
        const auto down = [&](Vec2 v) {
            const double in = std::clamp((dot(v, up) - (height - 1.5 * mm)) / (3.0 * mm), 0.0, 1.0);
            return v - (in * mm) * up;
        };
        const std::string id = piece.id.to_string();
        const auto track = [&](std::span<const Node> nodes, bool closed) {
            std::vector<const Node*> order;
            for (const Node& n : nodes) {
                order.push_back(&n);
            }
            std::ranges::sort(order, {}, [&](const Node* n) { return dot(n->position, up); });
            for (const Node* n : order) {
                if (down(n->position) != n->position) {
                    edit.run("node.move", {{"piece", id},
                                           {"node", n->id.to_string()},
                                           {"position", to_json(down(n->position))}});
                }
            }
            for (std::size_t i = 0; i + (closed ? 0 : 1) < nodes.size(); ++i) {
                const Node& n = nodes[i];
                if (n.segment == pattern::SegmentKind::cubic) {
                    edit.run("segment.set_handles", {{"piece", id},
                                                     {"node", n.id.to_string()},
                                                     {"handle_out", to_json(down(n.handle_out))},
                                                     {"handle_in", to_json(down(n.handle_in))}});
                }
            }
        };
        track(piece.outline, true);
        for (const pattern::Hole& h : piece.holes) {
            track(h.nodes, true);
        }
        for (const pattern::Path& p : piece.internals) {
            track(p.nodes, p.closed);
        }
        for (const pattern::InternalPoint& p : piece.points) {
            if (down(p.position) != p.position) {
                edit.run("point.move", {{"piece", id},
                                        {"point", p.id.to_string()},
                                        {"position", to_json(down(p.position))}});
            }
        }
    }

    // ---- The hem --------------------------------------------------------------------------------

    void level_hem(std::size_t finding) {
        const Finding& f = report_.findings[finding];
        const Piece* piece = piece_at(f);
        if (piece == nullptr) {
            return;
        }
        // The edge nearest to the lowest place, and the unsewn edges that run on from it.
        const std::size_t n = piece->outline.size();
        const auto free = [&](std::size_t e) {
            return !on_fold(*piece, e) && !in_dart(*piece, e) &&
                   !sewn(project_, Spot{piece, e, 0.5, {}});
        };
        std::optional<std::size_t> lowest;
        double least = std::numeric_limits<double>::infinity();
        for (std::size_t e = 0; e < n; ++e) {
            const pattern::Cubic c = pattern::loop_segment(piece->outline, e);
            const double d = pattern::nearest_point(c, piece->outline[e].segment, f.at_mm).distance;
            if (free(e) && d < least) {
                least = d;
                lowest = e;
            }
        }
        if (!lowest) {
            return;
        }
        std::size_t first = *lowest;
        std::size_t count = 1;
        while (count < n && free((first + n - 1) % n)) {
            first = (first + n - 1) % n;
            ++count;
        }
        while (count < n && free((first + count) % n)) {
            ++count;
        }
        Alteration a{.kind = AlterationKind::level_hem,
                     .findings = {finding},
                     .pieces = {},
                     .seams = {},
                     .amount = std::round(f.amount)};
        add_pair(a, *piece);
        // Each end comes up by what its side seam is longer than the seam's other side. Where both
        // ends are, the piece was cut too long: the middle comes up with them, further than the hem
        // is seen to tilt, for the seams ease some of the length in. Otherwise by what is seen.
        const std::size_t before = (first + n - 1) % n;
        const std::size_t after = (first + count) % n;
        const auto end = [&](std::size_t edge, double fraction) {
            return std::clamp(longer(Spot{piece, edge, fraction, {}}, a), 0.0, 2.5 * f.amount);
        };
        const double left = end(before, 1.0);
        const double right = end(after, 0.0);
        if (std::min(left, right) >= least_mismatch) {
            a.amount = std::max(a.amount, std::round(0.5 * (left + right)));
        }
        const Vec2 up = upright(*piece);
        const Vec2 from = piece->outline[first].position;
        const Vec2 to = piece->outline[after].position;
        const auto rise = [&](Vec2 p) {
            const double s =
                std::clamp(dot(p - from, to - from) / dot(to - from, to - from), 0.0, 1.0);
            // A smooth hump over the line between the two ends.
            const double line = left + s * (right - left);
            const double hump = std::sin(std::numbers::pi * s);
            return line + hump * hump * (a.amount - 0.5 * (left + right));
        };
        Edit edit(project_, ids_);
        for (std::size_t i = 0; i <= count; ++i) {
            const std::size_t node = (first + i) % n;
            edit.move(*piece, node, rise(piece->outline[node].position) * up);
        }
        if (count == 1 && a.amount - 0.5 * (left + right) > 1.0) {
            const pattern::Cubic c = pattern::loop_segment(piece->outline, first);
            const Vec2 middle = pattern::point_at(c, pattern::parameter_at_fraction(c, 0.5));
            edit.push(Spot{piece, first, 0.5, middle}, a.amount * up);
        }
        a.steps = edit.take();
        keep(std::move(a));
    }

    // ---- Balance --------------------------------------------------------------------------------

    void balance(std::size_t finding) {
        const Finding& f = report_.findings[finding];
        // Both side seams that swing the same way are one fault.
        std::vector<std::size_t> both{finding};
        for (std::size_t i = 0; i < report_.findings.size(); ++i) {
            const Finding& g = report_.findings[i];
            if (i != finding && g.kind == FindingKind::side_seam &&
                (g.amount > 0.0) == (f.amount > 0.0)) {
                if (i < finding) {
                    return; // in the first one's alteration
                }
                both.push_back(i);
            }
        }
        Alteration a{.kind = AlterationKind::balance, .findings = both};
        Edit edit(project_, ids_);
        for (const std::size_t i : both) {
            const Finding& g = report_.findings[i];
            const Piece* piece = piece_at(g);
            if (piece == nullptr || g.pieces.size() != 2) {
                return;
            }
            const auto ends = across(*piece, dot(g.at_mm, upright(*piece)));
            if (!ends) {
                return;
            }
            const Spot& spot = norm((*ends)[0].at - g.at_mm) < norm((*ends)[1].at - g.at_mm)
                                   ? (*ends)[0]
                                   : (*ends)[1];
            // Swinging to the front, the seam wants width in the front that the back has.
            const bool gains = (g.pieces[0] == piece->id) == (g.amount > 0.0);
            std::vector<const pattern::Seam*> done;
            swing(a, edit, spot, gains, std::abs(g.amount), done);
            if (done.empty()) {
                return;
            }
        }
        a.steps = edit.take();
        keep(std::move(a));
    }

    // Moves width across the seam at a place, to the place's own side when that gains. Where a side
    // is one of a linked pair, the seam of the other moves with it.
    void swing(Alteration& a, Edit& edit, const Spot& spot, bool gains, double degrees,
               std::vector<const pattern::Seam*>& done) {
        const std::optional<SewnEdge> edge = sewn(project_, spot);
        const std::optional<Spot> other = edge ? partner(project_, *edge) : std::nullopt;
        if (!other || std::ranges::find(done, edge->seam) != done.end()) {
            return;
        }
        done.push_back(edge->seam);
        add_once(a.seams, edge->seam->id);
        a.pieces.push_back((gains ? *other : spot).piece->id);
        a.pieces.push_back((gains ? spot : *other).piece->id);
        for (const bool on_a : {true, false}) {
            const bool wider = (on_a == edge->on_a) == gains;
            a.amount = std::max(a.amount,
                                taper(edit, on_a ? edge->seam->a : edge->seam->b, wider, degrees));
        }
        if (const std::optional<Spot> mirrored = image(project_, spot)) {
            swing(a, edit, *mirrored, gains, degrees, done);
        }
        if (const std::optional<Spot> mirrored = image(project_, *other)) {
            swing(a, edit, *mirrored, !gains, degrees, done);
        }
    }

    // Swings one side of a seam about its top, outwards when it is to be wider. Returns how far it
    // moves at the bottom, mm.
    double taper(Edit& edit, const std::vector<SeamRun>& side, bool wider, double degrees) {
        double low = std::numeric_limits<double>::infinity();
        double high = -low;
        std::vector<std::pair<const Piece*, std::size_t>> nodes;
        for (const Stretch& s : side_of(project_, side)) {
            const std::size_t n = s.piece->outline.size();
            for (const std::size_t node : {s.span.segment, (s.span.segment + 1) % n}) {
                nodes.emplace_back(s.piece, node);
                const double h = dot(s.piece->outline[node].position, upright(*s.piece));
                low = std::min(low, h);
                high = std::max(high, h);
            }
        }
        const double most = std::round((high - low) * std::tan(degrees * radians));
        for (const auto& [piece, node] : nodes) {
            const Vec2 at = piece->outline[node].position;
            const double share = (high - dot(at, upright(*piece))) / (high - low);
            const Vec2 out = outward(Spot{piece, node, 0.0, at});
            edit.move(*piece, node, ((wider ? 1.0 : -1.0) * share * most) * out);
        }
        return most;
    }

    // ---- The grain and the stand ----------------------------------------------------------------

    void straighten(std::size_t finding) {
        const Finding& f = report_.findings[finding];
        const Piece* piece = piece_at(f);
        if (piece == nullptr || !piece->grainline) {
            return;
        }
        const Vec2 start = piece->grainline->start;
        const Vec2 end = piece->grainline->end;
        Vec2 to = f.plumb;
        if (std::abs(std::atan2(to.x, to.y)) < snap_deg * radians) {
            to = {0.0, 1.0};
        }
        const Vec2 along = end - start;
        to = dot(to, along) < 0.0 ? -1.0 * to : to;
        const double turn = std::atan2(along.x * to.y - along.y * to.x, dot(along, to)) / radians;
        if (std::abs(turn) < least_turn_deg) {
            return; // the grain is where it should be: the two sides differ
        }
        const Vec2 middle = 0.5 * (start + end);
        const Vec2 half = (0.5 * norm(along)) * to;
        Alteration a{
            .kind = AlterationKind::straighten, .findings = {finding}, .amount = std::abs(turn)};
        add_pair(a, *piece);
        Edit edit(project_, ids_);
        edit.run("grainline.set", {{"piece", piece->id.to_string()},
                                   {"start", to_json(middle - half)},
                                   {"end", to_json(middle + half)}});
        a.steps = edit.take();
        keep(std::move(a));
    }

    void interface(std::size_t finding) {
        const Finding& f = report_.findings[finding];
        const Piece* piece = piece_at(f);
        if (piece == nullptr) {
            return;
        }
        Alteration a{
            .kind = AlterationKind::interface, .findings = {finding}, .pieces = {piece->id}};
        // Medium, or the next firmer one than what is there.
        const auto presets = fabric::interfacing_presets();
        const auto named = [&](std::string_view id) {
            return std::ranges::find(presets, id,
                                     [](const auto& p) { return std::string_view(p.id); });
        };
        auto chosen = named("medium_fusible");
        Edit edit(project_, ids_);
        for (const pattern::Interfacing& i : project_.interfacing) {
            if (i.piece != piece->id || i.region) {
                continue;
            }
            while (chosen != presets.end() &&
                   chosen->values.bending_warp <= i.values.bending_warp) {
                ++chosen;
            }
            edit.run("interfacing.delete", {{"interfacing", i.id.to_string()}});
        }
        if (chosen == presets.end()) {
            return; // the firmest is there already
        }
        a.interfacing = chosen->id;
        edit.run("interfacing.add", {{"piece", piece->id.to_string()},
                                     {"id", ids_.next().to_string()},
                                     {"preset", chosen->id}});
        a.steps = edit.take();
        keep(std::move(a));
    }

    const Project& project_;
    const Report& report_;
    UuidSource& ids_;
    std::vector<Alteration> out_;
};

} // namespace

std::vector<Alteration> alterations(const Project& project, const Report& report, UuidSource ids) {
    return Fitter(project, report, ids).all();
}

const pattern::Seam* seam_near(const Project& project, const pattern::ClothPoint& at) {
    const Piece* piece = pattern::find_piece(project, at.piece);
    const pattern::Seam* nearest = nullptr;
    double least = std::numeric_limits<double>::infinity();
    for (std::size_t e = 0; piece != nullptr && e < piece->outline.size(); ++e) {
        const pattern::Cubic c = pattern::loop_segment(piece->outline, e);
        const auto near = pattern::nearest_point(c, piece->outline[e].segment, at.point_mm);
        if (near.distance >= least) {
            continue;
        }
        const double fraction = pattern::length_to(c, near.t) / pattern::length(c);
        if (const std::optional<SewnEdge> edge = sewn(project, Spot{piece, e, fraction, {}})) {
            least = near.distance;
            nearest = edge->seam;
        }
    }
    return nearest;
}

std::string steps_json(const Alteration& alteration) {
    json steps = json::array();
    for (const pattern::CommandRecord& s : alteration.steps) {
        steps.push_back({{"command", s.name}, {"arguments", json::parse(s.args_json)}});
    }
    return json{{"steps", std::move(steps)}}.dump();
}

} // namespace fuail::fit
