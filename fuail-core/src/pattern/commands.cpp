#include "../fabric/fabric_json.hpp"
#include "../sim/body.hpp"
#include "drafting.hpp"
#include "edit.hpp"

#include <fuail/core/assist.hpp>
#include <fuail/core/blocks.hpp>
#include <fuail/core/body_file.hpp>
#include <fuail/core/commands.hpp>
#include <fuail/core/construction.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/fabric_tests.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/motion.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/samples.hpp>
#include <fuail/core/sewing.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace fuail::pattern {

namespace {

using nlohmann::json;

// --- argument specifications ----------------------------------------------------------------

enum class Type : std::uint8_t {
    uuid,      // an existing object
    uuids,     // existing objects, at least one
    new_uuid,  // a new object; filled in when absent
    new_uuids, // new objects, as many as `count` says; filled in when absent
    number,
    integer,
    text,
    point,  // [x, y]
    points, // [[x, y], ...]
    boolean,
    choice, // one of `choices`
    fabric, // a fabric object as in project.json, without its id; read by the command
    runs,   // a seam side: [{piece, from: {edge, fraction}, to: {edge, fraction}, reversed}, ...]
    point3, // [x, y, z]; minimum and maximum apply to each value
    cloth_point, // {piece, point_mm: [u, v]} (ADR 0005)
    tack_end,    // a cloth point, or a body point {body_mm: [x, y, z]}
    run,         // one seam run, as in `runs`
    edge_point,  // {edge, fraction}: a place on an outline, the fraction below 1
    objects,     // [{...}, ...], at least `min_items`; read by the command
    numbers,     // {name: number, ...}: names from `choices`; minimum and maximum apply to each
    texts,       // {name: text, ...}: names from `choices`
    steps,       // [{command, arguments}, ...]: other commands, run in turn
};

using Count = std::size_t (*)(const json& args);

struct Arg {
    const char* name;
    Type type;
    bool required = true;
    std::vector<const char*> choices = {};
    std::optional<double> minimum = std::nullopt;
    std::optional<double> maximum = std::nullopt;
    bool exclusive = false; // minimum and maximum are exclusive
    std::size_t min_items = 0;
    Count count = nullptr;
};

constexpr std::size_t max_points = 100'000;
constexpr std::size_t max_runs = 1'000; // per seam side
constexpr std::size_t max_steps = 1'000;

// The arguments of one call, already checked against the command's specification, so reads
// cannot fail.
struct Call {
    std::string_view command;
    const json& args;
    Project& project;
    // The project before the command, which seams are compared with afterwards. A command that has
    // already carried the seams along puts its result here.
    Project& before;

    [[nodiscard]] Message fail(const char* key, std::string_view field) const {
        return Message{key, {{"command", std::string(command)}, {"field", std::string(field)}}};
    }
    [[nodiscard]] bool has(const char* f) const { return args.contains(f); }
    [[nodiscard]] Uuid id(const char* f) const {
        return Uuid::parse(args.at(f).get<std::string>()).value_or(Uuid{});
    }
    [[nodiscard]] std::vector<Uuid> ids(const char* f) const {
        std::vector<Uuid> out;
        for (const json& v : args.at(f)) {
            out.push_back(Uuid::parse(v.get<std::string>()).value_or(Uuid{}));
        }
        return out;
    }
    [[nodiscard]] double number(const char* f) const { return args.at(f).get<double>(); }
    [[nodiscard]] int integer(const char* f) const { return args.at(f).get<int>(); }
    [[nodiscard]] bool boolean(const char* f) const { return args.at(f).get<bool>(); }
    [[nodiscard]] std::string text(const char* f) const { return args.at(f).get<std::string>(); }
    [[nodiscard]] const json& raw(const char* f) const { return args.at(f); }
    [[nodiscard]] static Vec2 to_point(const json& v) {
        return {v[0].get<double>(), v[1].get<double>()};
    }
    [[nodiscard]] Vec2 point(const char* f) const { return to_point(args.at(f)); }
    [[nodiscard]] std::vector<Vec2> points(const char* f) const {
        std::vector<Vec2> out;
        for (const json& v : args.at(f)) {
            out.push_back(to_point(v));
        }
        return out;
    }
    [[nodiscard]] static EdgePoint to_edge_point(const json& v) {
        return {Uuid::parse(v.at("edge").get<std::string>()).value_or(Uuid{}),
                v.at("fraction").get<double>()};
    }
    [[nodiscard]] Point3 point3(const char* f) const {
        const json& v = args.at(f);
        return {v[0].get<double>(), v[1].get<double>(), v[2].get<double>()};
    }
    [[nodiscard]] static ClothPoint to_cloth_point(const json& v) {
        return {Uuid::parse(v.at("piece").get<std::string>()).value_or(Uuid{}),
                to_point(v.at("point_mm"))};
    }
    [[nodiscard]] ClothPoint cloth_point(const char* f) const { return to_cloth_point(args.at(f)); }
    [[nodiscard]] static SeamRun to_run(const json& v) {
        return {Uuid::parse(v.at("piece").get<std::string>()).value_or(Uuid{}),
                to_edge_point(v.at("from")), to_edge_point(v.at("to")),
                v.contains("reversed") && v.at("reversed").get<bool>()};
    }
    [[nodiscard]] SeamRun run(const char* f) const { return to_run(args.at(f)); }
    [[nodiscard]] std::vector<SeamRun> runs(const char* f) const {
        std::vector<SeamRun> out;
        for (const json& v : args.at(f)) {
            out.push_back(to_run(v));
        }
        return out;
    }
    [[nodiscard]] std::map<std::string, double> numbers(const char* f) const {
        std::map<std::string, double> out;
        for (const auto& [name, value] : args.at(f).items()) {
            out[name] = value.get<double>();
        }
        return out;
    }
    [[nodiscard]] std::map<std::string, std::string> texts(const char* f) const {
        std::map<std::string, std::string> out;
        for (const auto& [name, value] : args.at(f).items()) {
            out[name] = value.get<std::string>();
        }
        return out;
    }
    [[nodiscard]] std::optional<double> optional_number(const char* f) const {
        return has(f) ? std::optional<double>(number(f)) : std::nullopt;
    }
};

using Run = std::optional<Message> (*)(const Call&);

struct Command {
    const char* name;
    std::vector<Arg> args;
    Run run;
};

// --- helpers ---------------------------------------------------------------------------------

template <typename E>
struct Choice {
    E value;
    const char* name;
};

constexpr Choice<SegmentKind> segment_kinds[] = {{SegmentKind::line, "line"},
                                                 {SegmentKind::cubic, "cubic"}};
constexpr Choice<PathKind> path_kinds[] = {{PathKind::mark, "mark"},
                                           {PathKind::fold, "fold"},
                                           {PathKind::pleat, "pleat"},
                                           {PathKind::placement, "placement"},
                                           {PathKind::region, "region"}};
constexpr Choice<PointKind> point_kinds[] = {{PointKind::drill, "drill"},
                                             {PointKind::mark, "mark"}};
constexpr Choice<NotchKind> notch_kinds[] = {{NotchKind::slit, "slit"}, {NotchKind::v, "v"}};

template <typename E, std::size_t N>
std::vector<const char*> names(const Choice<E> (&list)[N]) {
    std::vector<const char*> out;
    for (const auto& c : list) {
        out.push_back(c.name);
    }
    return out;
}

template <typename E, std::size_t N>
E pick(const Choice<E> (&list)[N], const std::string& name) {
    for (const auto& c : list) {
        if (name == c.name) {
            return c.value;
        }
    }
    return list[0].value; // unreachable: the argument check allows only listed names
}

template <typename T>
auto find_by_id(std::vector<T>& list, const Uuid& id) {
    return std::find_if(list.begin(), list.end(), [&id](const T& item) { return item.id == id; });
}

Node* find_edge(Piece& piece, const Uuid& id) {
    const auto it = find_by_id(piece.outline, id);
    return it == piece.outline.end() ? nullptr : &*it;
}

template <typename F>
void map_nodes(std::vector<Node>& nodes, F f) {
    for (Node& n : nodes) {
        n.position = f(n.position);
        if (n.segment == SegmentKind::cubic) {
            n.handle_out = f(n.handle_out);
            n.handle_in = f(n.handle_in);
        }
    }
}

// Applies a rigid motion to everything in a piece.
template <typename F>
void map_piece(Piece& p, F f) {
    map_nodes(p.outline, f);
    for (Hole& h : p.holes) {
        map_nodes(h.nodes, f);
    }
    for (Path& path : p.internals) {
        map_nodes(path.nodes, f);
    }
    for (InternalPoint& pt : p.points) {
        pt.position = f(pt.position);
    }
    if (p.grainline) {
        p.grainline->start = f(p.grainline->start);
        p.grainline->end = f(p.grainline->end);
    }
}

// Applies the rigid motion `f` to what lies on the cloth of `piece`: the cloth points of pins and
// tacks (ADR 0005) and the painted maps (ADR 0009).
template <typename F>
void carry_cloth(Project& project, const Uuid& piece, F f) {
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
    for (PropertyMap& map : project.maps) {
        if (map.piece == piece) {
            map = fabric::moved(map, f);
        }
    }
}

// Moves a piece rigidly with the pins, tacks and paint on it. A linked partner is rebuilt as the
// piece's mirror image after the command (sync_symmetry), so what lies on it takes the mirrored
// motion.
template <typename F>
void move_rigidly(Project& project, Piece& p, F f) {
    map_piece(p, f);
    carry_cloth(project, p.id, f);
    if (p.symmetry) {
        const Symmetry s = *p.symmetry;
        carry_cloth(project, s.partner, [&](Vec2 v) {
            return reflect(f(reflect(v, s.axis_start, s.axis_end)), s.axis_start, s.axis_end);
        });
    }
}

double polygon_area(const std::vector<Vec2>& points) {
    double area = 0.0;
    for (std::size_t i = 0; i < points.size(); ++i) {
        area += cross(points[i], points[(i + 1) % points.size()]);
    }
    return 0.5 * area;
}

// Points in the winding asked for: anticlockwise when `anticlockwise`, else clockwise.
std::vector<Vec2> wound(std::vector<Vec2> points, bool anticlockwise) {
    if ((polygon_area(points) > 0.0) != anticlockwise) {
        std::reverse(points.begin(), points.end());
    }
    return points;
}

Piece new_piece(const Call& c, std::vector<Node> outline) {
    Piece p;
    p.id = c.id("id");
    p.name = c.text("name");
    p.outline = std::move(outline);
    return p;
}

// --- piece commands --------------------------------------------------------------------------

std::optional<Message> create_rectangle(const Call& c) {
    const Vec2 o = c.point("origin");
    const double w = c.number("width");
    const double h = c.number("height");
    c.project.pieces.push_back(new_piece(
        c, line_nodes({o, {o.x + w, o.y}, {o.x + w, o.y + h}, {o.x, o.y + h}}, c.ids("node_ids"))));
    return std::nullopt;
}

std::optional<Message> create_circle(const Call& c) {
    // Four cubic quarter arcs; the handle length 4/3 tan(pi/8) keeps the radius within 0.03%.
    const Vec2 centre = c.point("centre");
    const double r = c.number("radius");
    const double k = 4.0 / 3.0 * std::tan(std::numbers::pi / 8.0) * r;
    const std::vector<Uuid> ids = c.ids("node_ids");
    std::vector<Node> outline;
    for (std::size_t i = 0; i < 4; ++i) {
        const double a = static_cast<double>(i) * std::numbers::pi / 2.0;
        const double b = a + std::numbers::pi / 2.0;
        const Vec2 from{centre.x + r * std::cos(a), centre.y + r * std::sin(a)};
        const Vec2 to{centre.x + r * std::cos(b), centre.y + r * std::sin(b)};
        Node n;
        n.id = ids[i];
        n.position = from;
        n.segment = SegmentKind::cubic;
        n.handle_out = from + k * Vec2{-std::sin(a), std::cos(a)};
        n.handle_in = to - k * Vec2{-std::sin(b), std::cos(b)};
        outline.push_back(n);
    }
    c.project.pieces.push_back(new_piece(c, std::move(outline)));
    return std::nullopt;
}

std::optional<Message> create_polygon(const Call& c) {
    c.project.pieces.push_back(
        new_piece(c, line_nodes(wound(c.points("points"), true), c.ids("node_ids"))));
    return std::nullopt;
}

Piece* piece_of(const Call& c) {
    return find_piece(c.project, c.id("piece"));
}

std::optional<Message> delete_piece(const Call& c) {
    const auto it = find_by_id(c.project.pieces, c.id("piece"));
    if (it == c.project.pieces.end()) {
        return c.fail("command.error.not_found", "piece");
    }
    c.project.pieces.erase(it);
    return std::nullopt;
}

// Adds pieces, and the seams between them, written as in project.json: what an importer read.
std::optional<Message> add_pattern(const Call& c) {
    json text = json::parse(to_json(Project{}));
    text["pieces"] = c.raw("pieces");
    if (c.has("seams")) {
        text["seams"] = c.raw("seams");
    }
    if (c.has("backgrounds")) {
        text["backgrounds"] = c.raw("backgrounds");
    }
    Message error;
    std::optional<Project> read = from_json(text.dump(), error);
    if (!read) {
        return error;
    }
    std::ranges::move(read->pieces, std::back_inserter(c.project.pieces));
    std::ranges::move(read->seams, std::back_inserter(c.project.seams));
    std::ranges::move(read->backgrounds, std::back_inserter(c.project.backgrounds));
    return std::nullopt;
}

std::optional<Message> move_piece(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const Vec2 d = c.point("offset");
    move_rigidly(c.project, *p, [d](Vec2 v) { return v + d; });
    return std::nullopt;
}

std::optional<Message> rotate_piece(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const Vec2 o = c.point("centre");
    const double a = c.number("degrees") * std::numbers::pi / 180.0;
    const double cs = std::cos(a);
    const double sn = std::sin(a);
    move_rigidly(c.project, *p, [o, cs, sn](Vec2 v) {
        const Vec2 r = v - o;
        return o + Vec2{cs * r.x - sn * r.y, sn * r.x + cs * r.y};
    });
    return std::nullopt;
}

std::optional<Message> set_piece_name(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    p->name = c.text("name");
    return std::nullopt;
}

std::optional<Message> set_piece_quantity(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    p->quantity = c.integer("quantity");
    return std::nullopt;
}

std::optional<Message> set_piece_seam_allowance(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    for (Node& n : p->outline) {
        n.seam_allowance = c.number("seam_allowance");
    }
    return std::nullopt;
}

// --- node and segment commands ---------------------------------------------------------------

// Looks up the piece and the node named by the "node" argument.
struct Located {
    Piece* piece = nullptr;
    NodeRef ref;
};

std::variant<Located, Message> locate(const Call& c, const char* field) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const std::optional<NodeRef> ref = find_node(*p, c.id(field));
    if (!ref) {
        return c.fail("command.error.not_found", field);
    }
    return Located{p, *ref};
}

// Removes the node at `ref`, merging the segments either side into one from the previous node to
// the next (two lines give a line; otherwise one cubic, see below). On an outline,
// notches on either segment move onto the merged one at the same arc-length position.
void remove_node(Piece& piece, const NodeRef& ref) {
    std::vector<Node>& nodes = *ref.nodes;
    const Uuid id = ref.node().id;
    const std::optional<std::size_t> prev = ref.previous();
    if (prev && ref.has_segment()) {
        Node& p = nodes[*prev];
        const Node& x = nodes[ref.index];
        const Node& next = nodes[ref.next()];
        const Cubic in = segment_curve(p, x);
        const Cubic out = segment_curve(x, next);
        if (ref.outline) {
            const double l1 = length(in);
            const double l2 = length(out);
            const double total = l1 + l2;
            for (Notch& n : piece.notches) {
                if (n.edge == p.id) {
                    n.fraction = total > 0.0 ? n.fraction * l1 / total : 0.0;
                } else if (n.edge == id) {
                    n.edge = p.id;
                    n.fraction = total > 0.0 ? (l1 + n.fraction * l2) / total : 0.0;
                }
            }
        }
        if (p.segment == SegmentKind::line && x.segment == SegmentKind::line) {
            set_line(p);
        } else {
            // Two halves of one curve, split by de Casteljau at t, merge back exactly, which keeps
            // seams and notches on them in place (ADR 0003): in.p2, x and out.p1 lie at ratio t
            // along a line, and each outer handle is the original one pulled in by t (or 1 - t).
            // The candidate is used only if splitting it at t gives back both halves; any other
            // join keeps its outer handles.
            const Vec2 across = out.p1 - in.p2;
            const double span = dot(across, across);
            const double t = span > 0.0 ? dot(x.position - in.p2, across) / span : 0.5;
            p.segment = SegmentKind::cubic;
            p.handle_out = in.p1;
            p.handle_in = out.p2;
            if (t > 0.0 && t < 1.0) {
                const Cubic whole{in.p0, in.p0 + (1.0 / t) * (in.p1 - in.p0),
                                  out.p3 + (1.0 / (1.0 - t)) * (out.p2 - out.p3), out.p3};
                const auto [left, right] = split(whole, t);
                const auto near = [](Vec2 a, Vec2 b) {
                    constexpr double tolerance_mm = 1e-6;
                    return dot(a - b, a - b) <= tolerance_mm * tolerance_mm;
                };
                if (near(left.p2, in.p2) && near(left.p3, x.position) && near(right.p1, out.p1)) {
                    p.handle_out = whole.p1;
                    p.handle_in = whole.p2;
                }
            }
        }
    } else if (prev) {
        set_line(nodes[*prev]); // the last node of an open path: its predecessor becomes last
    }
    nodes.erase(nodes.begin() + static_cast<std::ptrdiff_t>(ref.index));
}

std::optional<Message> insert_node(const Call& c) {
    auto found = locate(c, "node");
    if (auto* m = std::get_if<Message>(&found)) {
        return *m;
    }
    auto& [piece, ref] = std::get<Located>(found);
    if (!ref.has_segment()) {
        return c.fail("command.error.bad_value", "node");
    }
    const Uuid edge = ref.node().id;
    if (ref.outline && dart_edge(*piece, edge)) {
        return c.fail("command.error.dart", "node");
    }
    if (ref.outline && is_fold(*piece, edge)) {
        return c.fail("command.error.fold", "node");
    }
    split_segment(*piece, ref, c.number("fraction"), c.id("id"));
    return std::nullopt;
}

// Moves a node by `d`. The handles either side of it travel with it, so the curves keep their
// shape.
void translate_node(const NodeRef& ref, Vec2 d) {
    Node& n = ref.node();
    n.position = n.position + d;
    if (n.segment == SegmentKind::cubic) {
        n.handle_out = n.handle_out + d;
    }
    if (const auto prev = ref.previous()) {
        Node& p = (*ref.nodes)[*prev];
        if (p.segment == SegmentKind::cubic) {
            p.handle_in = p.handle_in + d;
        }
    }
}

std::optional<Message> move_node(const Call& c) {
    auto found = locate(c, "node");
    if (auto* m = std::get_if<Message>(&found)) {
        return *m;
    }
    const auto& [piece, ref] = std::get<Located>(found);
    translate_node(ref, c.point("position") - ref.node().position);
    return std::nullopt;
}

std::optional<Message> delete_node(const Call& c) {
    auto found = locate(c, "node");
    if (auto* m = std::get_if<Message>(&found)) {
        return *m;
    }
    auto& [piece, ref] = std::get<Located>(found);
    std::vector<Node>& nodes = *ref.nodes;
    const Uuid id = ref.node().id;
    if (ref.outline && in_dart(*piece, id)) {
        return c.fail("command.error.dart", "node");
    }
    const std::optional<std::size_t> prev = ref.previous();
    if (ref.outline && (is_fold(*piece, id) || (prev && is_fold(*piece, nodes[*prev].id)))) {
        return c.fail("command.error.fold", "node");
    }
    remove_node(*piece, ref);
    return std::nullopt;
}

std::optional<Message> set_segment_kind(const Call& c) {
    auto found = locate(c, "node");
    if (auto* m = std::get_if<Message>(&found)) {
        return *m;
    }
    const auto& [piece, ref] = std::get<Located>(found);
    if (!ref.has_segment()) {
        return c.fail("command.error.bad_value", "node");
    }
    Node& n = ref.node();
    const SegmentKind kind = pick(segment_kinds, c.text("kind"));
    if (kind == n.segment) {
        return std::nullopt;
    }
    if (kind == SegmentKind::line) {
        set_line(n);
        return std::nullopt;
    }
    if (ref.outline && is_fold(*piece, n.id)) {
        return c.fail("command.error.fold", "node");
    }
    // The straight segment as a cubic, handles at thirds: the shape does not change.
    const Cubic curve = segment_curve(n, (*ref.nodes)[ref.next()]);
    n.segment = SegmentKind::cubic;
    n.handle_out = curve.p1;
    n.handle_in = curve.p2;
    return std::nullopt;
}

std::optional<Message> set_segment_handles(const Call& c) {
    auto found = locate(c, "node");
    if (auto* m = std::get_if<Message>(&found)) {
        return *m;
    }
    const auto& [piece, ref] = std::get<Located>(found);
    Node& n = ref.node();
    if (!ref.has_segment() || n.segment != SegmentKind::cubic) {
        return c.fail("command.error.not_cubic", "node");
    }
    n.handle_out = c.point("handle_out");
    n.handle_in = c.point("handle_in");
    return std::nullopt;
}

std::optional<Message> set_edge_length(const Call& c) {
    // Scales the segment about its start node (FR-PAT-02 numeric entry). A similarity keeps the
    // segment's shape, so its length changes by exactly the scale factor; the end node moves and
    // the next segment follows it.
    auto found = locate(c, "node");
    if (auto* m = std::get_if<Message>(&found)) {
        return *m;
    }
    const auto& [piece, ref] = std::get<Located>(found);
    if (!ref.has_segment()) {
        return c.fail("command.error.bad_value", "node");
    }
    Node& n = ref.node();
    Node& end = (*ref.nodes)[ref.next()];
    if (&n == &end) {
        return c.fail("command.error.bad_value", "node");
    }
    const double current =
        n.segment == SegmentKind::line
            ? std::hypot(end.position.x - n.position.x, end.position.y - n.position.y)
            : length(segment_curve(n, end));
    if (current <= 0.0) {
        return c.fail("command.error.bad_value", "node");
    }
    const double s = c.number("length") / current;
    const Vec2 o = n.position;
    const auto scale = [o, s](Vec2 v) { return o + s * (v - o); };
    if (n.segment == SegmentKind::cubic) {
        n.handle_out = scale(n.handle_out);
        n.handle_in = scale(n.handle_in);
    }
    const Vec2 d = scale(end.position) - end.position;
    end.position = end.position + d;
    if (end.segment == SegmentKind::cubic) {
        end.handle_out = end.handle_out + d;
    }
    return std::nullopt;
}

std::optional<Message> set_edge_seam_allowance(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    Node* edge = find_edge(*p, c.id("edge"));
    if (edge == nullptr) {
        return c.fail("command.error.not_found", "edge");
    }
    edge->seam_allowance = c.number("seam_allowance");
    return std::nullopt;
}

// --- notches, grainline, fold ----------------------------------------------------------------

std::optional<Message> add_notch(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    if (find_edge(*p, c.id("edge")) == nullptr) {
        return c.fail("command.error.not_found", "edge");
    }
    p->notches.push_back(
        Notch{c.id("id"), c.id("edge"), c.number("fraction"), pick(notch_kinds, c.text("kind"))});
    return std::nullopt;
}

std::optional<Message> move_notch(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const auto it = find_by_id(p->notches, c.id("notch"));
    if (it == p->notches.end()) {
        return c.fail("command.error.not_found", "notch");
    }
    if (find_edge(*p, c.id("edge")) == nullptr) {
        return c.fail("command.error.not_found", "edge");
    }
    it->edge = c.id("edge");
    it->fraction = c.number("fraction");
    return std::nullopt;
}

template <typename T, std::vector<T> Piece::* List>
std::optional<Message> delete_from_piece(const Call& c, const char* field) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    std::vector<T>& list = p->*List;
    const auto it = find_by_id(list, c.id(field));
    if (it == list.end()) {
        return c.fail("command.error.not_found", field);
    }
    list.erase(it);
    return std::nullopt;
}

std::optional<Message> delete_notch(const Call& c) {
    return delete_from_piece<Notch, &Piece::notches>(c, "notch");
}

std::optional<Message> set_grainline(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    p->grainline = Grainline{c.point("start"), c.point("end")};
    return std::nullopt;
}

std::optional<Message> clear_grainline(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    p->grainline.reset();
    return std::nullopt;
}

std::optional<Message> set_fold(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const Node* edge = find_edge(*p, c.id("edge"));
    if (edge == nullptr) {
        return c.fail("command.error.not_found", "edge");
    }
    if (edge->segment != SegmentKind::line) {
        return c.fail("command.error.bad_value", "edge"); // a fold line is straight
    }
    p->fold_edge = edge->id;
    return std::nullopt;
}

std::optional<Message> clear_fold(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    p->fold_edge.reset();
    return std::nullopt;
}

// --- internal lines, points, holes -----------------------------------------------------------

std::optional<Message> add_internal(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const PathKind kind = pick(path_kinds, c.text("kind"));
    const std::vector<Vec2> points = c.points("points");
    if (kind == PathKind::region && points.size() < 3) {
        return c.fail("command.error.bad_value", "points");
    }
    p->internals.push_back(
        Path{c.id("id"), kind, kind == PathKind::region, line_nodes(points, c.ids("node_ids"))});
    return std::nullopt;
}

std::optional<Message> delete_internal(const Call& c) {
    return delete_from_piece<Path, &Piece::internals>(c, "internal");
}

std::optional<Message> add_point(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    p->points.push_back(
        InternalPoint{c.id("id"), c.point("position"), pick(point_kinds, c.text("kind"))});
    return std::nullopt;
}

std::optional<Message> move_point(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const auto it = find_by_id(p->points, c.id("point"));
    if (it == p->points.end()) {
        return c.fail("command.error.not_found", "point");
    }
    it->position = c.point("position");
    return std::nullopt;
}

std::optional<Message> delete_point(const Call& c) {
    return delete_from_piece<InternalPoint, &Piece::points>(c, "point");
}

std::optional<Message> add_hole(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    p->holes.push_back(
        Hole{c.id("id"), line_nodes(wound(c.points("points"), false), c.ids("node_ids"))});
    return std::nullopt;
}

std::optional<Message> delete_hole(const Call& c) {
    return delete_from_piece<Hole, &Piece::holes>(c, "hole");
}

// --- darts and symmetry ----------------------------------------------------------------------

std::optional<Message> add_dart(const Call& c) {
    // A dart of `width` (measured along the edge) centred at `fraction`, its point at `apex`
    // (FR-PAT-04). The legs run from the edge to the apex in straight lines.
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const auto it = find_by_id(p->outline, c.id("edge"));
    if (it == p->outline.end()) {
        return c.fail("command.error.not_found", "edge");
    }
    const Uuid edge = it->id;
    if (dart_edge(*p, edge)) {
        return c.fail("command.error.dart", "edge");
    }
    if (is_fold(*p, edge)) {
        return c.fail("command.error.fold", "edge");
    }
    const NodeRef ref{&p->outline, static_cast<std::size_t>(it - p->outline.begin()), true, true};
    const double total = length(segment_curve(ref.node(), p->outline[ref.next()]));
    const double f = c.number("fraction");
    const double half = 0.5 * c.number("width") / total;
    const double fa = f - half;
    const double fb = f + half;
    if (!(fa > 0.0 && fb < 1.0)) {
        return c.fail("command.error.bad_value", "width"); // the dart must fit on the edge
    }
    if (std::any_of(p->notches.begin(), p->notches.end(), [&](const Notch& n) {
            return n.edge == edge && n.fraction >= fa && n.fraction <= fb;
        })) {
        return c.fail("command.error.bad_value", "fraction"); // a notch inside the dart opening
    }
    const std::vector<Uuid> ids = c.ids("node_ids");
    split_segment(*p, ref, fb, ids[2]);      // leg_b
    split_segment(*p, ref, fa / fb, ids[0]); // leg_a, on the first part [0, fb]
    Node& leg_a = p->outline[ref.index + 1];
    set_line(leg_a);
    Node apex;
    apex.id = ids[1];
    apex.position = c.point("apex");
    apex.seam_allowance = leg_a.seam_allowance;
    p->outline.insert(p->outline.begin() + static_cast<std::ptrdiff_t>(ref.index + 2), apex);
    p->darts.push_back(Dart{c.id("id"), ids[0], ids[1], ids[2]});
    return std::nullopt;
}

std::optional<Message> delete_dart(const Call& c) {
    // Removes the dart's point and its second leg node, closing the opening into one edge.
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const auto it = find_by_id(p->darts, c.id("dart"));
    if (it == p->darts.end()) {
        return c.fail("command.error.not_found", "dart");
    }
    const Dart dart = *it;
    if (is_fold(*p, dart.leg_b)) {
        return c.fail("command.error.fold", "dart");
    }
    p->darts.erase(it);
    for (const Uuid& id : {dart.apex, dart.leg_b}) {
        if (in_dart(*p, id)) {
            return c.fail("command.error.dart", "dart"); // shared with another dart
        }
        if (const std::optional<NodeRef> ref = find_node(*p, id)) {
            remove_node(*p, *ref);
        }
    }
    return std::nullopt;
}

// Opens or closes a dart to `width_mm`, the distance between its leg nodes (FR-PAT-04, ADR 0007).
// Both legs turn about the apex, symmetrically about the dart's axis (the bisector of the legs),
// and keep their lengths.
std::optional<Message> set_dart_width(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const auto it = find_by_id(p->darts, c.id("dart"));
    if (it == p->darts.end()) {
        return c.fail("command.error.not_found", "dart");
    }
    const Dart dart = *it;
    const std::optional<NodeRef> a = find_node(*p, dart.leg_a);
    const std::optional<NodeRef> b = find_node(*p, dart.leg_b);
    const std::optional<NodeRef> apex = find_node(*p, dart.apex);
    if (!a || !b || !apex) {
        return c.fail("command.error.not_found", "dart"); // unreachable in a valid project
    }
    const Vec2 o = apex->node().position;
    const Vec2 u = a->node().position - o;
    const Vec2 v = b->node().position - o;
    const double ra = std::hypot(u.x, u.y);
    const double rb = std::hypot(v.x, v.y);
    const double w = c.number("width_mm");
    // The angle between the legs that puts their ends w apart (law of cosines); a dart whose legs
    // would close up, lie opposite or have no length cannot be set.
    const double cos_angle =
        ra > 0.0 && rb > 0.0 ? (ra * ra + rb * rb - w * w) / (2.0 * ra * rb) : std::nan("");
    const Vec2 bisector = (1.0 / ra) * u + (1.0 / rb) * v;
    const double bisector_length = std::hypot(bisector.x, bisector.y);
    if (!(cos_angle > -1.0 && cos_angle < 1.0) || !(bisector_length > 1e-9)) {
        return c.fail("command.error.dart_width", "width_mm");
    }
    const Vec2 axis = (1.0 / bisector_length) * bisector;
    const double half = 0.5 * std::acos(cos_angle);
    const double side = cross(axis, u) >= 0.0 ? 1.0 : -1.0; // leg a's side of the axis
    const auto turned = [&axis](double angle) {
        return Vec2{std::cos(angle) * axis.x - std::sin(angle) * axis.y,
                    std::sin(angle) * axis.x + std::cos(angle) * axis.y};
    };
    const Vec2 new_a = o + ra * turned(side * half);
    const Vec2 new_b = o + rb * turned(-side * half);
    translate_node(*a, new_a - a->node().position);
    translate_node(*b, new_b - b->node().position);
    return std::nullopt;
}

// Interfacing copied onto the mirror image of its piece, or the mirrored half of an unfolded one.
Interfacing mirrored_interfacing(const Interfacing& f, const Uuid& piece, const Uuid& mask) {
    Interfacing out = f;
    out.id = xor_uuid(f.id, mask);
    out.piece = piece;
    if (f.region) {
        out.region = xor_uuid(*f.region, mask);
    }
    return out;
}

std::optional<Message> mirror_piece(const Call& c) {
    // A mirror image of the piece in the axis line, optionally linked so that editing either
    // piece changes the other (FR-PAT-05).
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const Vec2 a = c.point("axis_start");
    const Vec2 b = c.point("axis_end");
    if (a == b) {
        return c.fail("command.error.bad_value", "axis_end");
    }
    const Uuid mask = xor_uuid(p->id, c.id("id"));
    if (uuid_mask(mask) != mask) {
        return c.fail("command.error.bad_value", "id"); // not a version 4 UUID
    }
    const bool linked = c.boolean("linked");
    if (linked && p->symmetry) {
        return c.fail("command.error.bad_value", "piece"); // already one of a pair
    }
    Piece copy = mirrored(*p, a, b, mask);
    copy.symmetry.reset();
    if (linked) {
        copy.symmetry = Symmetry{p->id, a, b};
        p->symmetry = Symmetry{copy.id, a, b};
    }
    const std::vector<PropertyMap> maps = c.project.maps;
    for (const PropertyMap& map : maps) {
        if (map.piece == p->id) {
            c.project.maps.push_back(fabric::mirrored(map, a, b));
            c.project.maps.back().piece = copy.id;
        }
    }
    const std::vector<Interfacing> interfacing = c.project.interfacing;
    for (const Interfacing& f : interfacing) {
        if (f.piece == p->id) {
            c.project.interfacing.push_back(mirrored_interfacing(f, copy.id, mask));
        }
    }
    if (const auto print = std::ranges::find(c.project.prints, p->id, &Print::piece);
        print != c.project.prints.end()) {
        // Its place on the cloth turns over with the piece; the print itself never does.
        Print turned = *print;
        turned.piece = copy.id;
        turned.offset_mm.x = -turned.offset_mm.x;
        turned.rotation_degrees = -turned.rotation_degrees;
        c.project.prints.push_back(turned);
    }
    c.project.pieces.push_back(std::move(copy)); // invalidates p
    return std::nullopt;
}

std::optional<Message> unlink_piece(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    if (p->symmetry) {
        if (Piece* partner = find_piece(c.project, p->symmetry->partner)) {
            partner->symmetry.reset();
        }
        p->symmetry.reset();
    }
    return std::nullopt;
}

std::optional<Message> unfold_piece(const Call& c) {
    // Opens a piece cut on the fold into the whole piece: the outline continues past the fold
    // line into its mirror image, and everything on the piece is copied across (FR-PAT-05). The
    // old fold line stays as an internal mark; notches on it become marked points.
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    if (!p->fold_edge || p->symmetry) {
        return c.fail("command.error.bad_value", "piece");
    }
    const Uuid mask = uuid_mask(c.id("id"));
    const std::vector<Node>& old = p->outline;
    const std::size_t n = old.size();
    const auto fold_at =
        static_cast<std::size_t>(find_by_id(p->outline, *p->fold_edge) - p->outline.begin());
    const std::size_t after = (fold_at + 1) % n;
    const Vec2 a = old[fold_at].position;
    const Vec2 b = old[after].position;
    const auto m = [a, b](Vec2 v) { return reflect(v, a, b); };
    const auto image = [&](const Uuid& id) {
        return id == old[fold_at].id || id == old[after].id ? id : xor_uuid(id, mask);
    };

    // The original from the node after the fold round to the fold's start node...
    std::vector<Node> outline;
    for (std::size_t k = 1; k <= n; ++k) {
        outline.push_back(old[(fold_at + k) % n]);
    }
    // ...whose segment now runs on round the mirror image, backwards: the image of each edge
    // (k-1 -> k) starts at the image of node k.
    for (std::size_t k = n; k >= 2; --k) {
        const Node& prev = old[(fold_at + k - 1) % n]; // the edge prev -> node
        Node& start = k == n ? outline.back() : outline.emplace_back();
        if (k != n) {
            const Node& node = old[(fold_at + k) % n];
            start.id = xor_uuid(node.id, mask);
            start.position = m(node.position);
        }
        start.segment = prev.segment;
        start.seam_allowance = prev.seam_allowance;
        start.handle_out = prev.segment == SegmentKind::cubic ? m(prev.handle_in) : Vec2{};
        start.handle_in = prev.segment == SegmentKind::cubic ? m(prev.handle_out) : Vec2{};
    }

    Piece out = *p;
    out.outline = std::move(outline);
    out.fold_edge.reset();
    out.notches.clear();
    for (const Notch& notch : p->notches) {
        if (notch.edge == *p->fold_edge) {
            const Cubic cv = segment_curve(old[fold_at], old[after]);
            out.points.push_back(
                InternalPoint{notch.id, point_at(cv, parameter_at_fraction(cv, notch.fraction)),
                              PointKind::mark});
            continue;
        }
        out.notches.push_back(notch);
        // The image of edge (k -> k+1) starts at the image of node k+1.
        const auto at = find_by_id(p->outline, notch.edge);
        const Uuid next = old[(static_cast<std::size_t>(at - p->outline.begin()) + 1) % n].id;
        out.notches.push_back(
            Notch{xor_uuid(notch.id, mask), image(next), 1.0 - notch.fraction, notch.kind});
    }
    for (const Dart& d : p->darts) {
        out.darts.push_back(
            Dart{xor_uuid(d.id, mask), image(d.leg_b), image(d.apex), image(d.leg_a)});
    }
    const Piece copy = mirrored(*p, a, b, mask);
    out.holes.insert(out.holes.end(), copy.holes.begin(), copy.holes.end());
    out.internals.insert(out.internals.end(), copy.internals.begin(), copy.internals.end());
    out.points.insert(out.points.end(), copy.points.begin(), copy.points.end());
    Path centre;
    centre.id = xor_uuid(p->id, mask);
    centre.nodes =
        line_nodes({a, b}, {xor_uuid(old[fold_at].id, mask), xor_uuid(old[after].id, mask)});
    out.internals.push_back(centre);
    *p = std::move(out);
    // The mirrored half takes the paint and the interfacing regions of the other; interfacing on
    // the whole piece now covers both.
    const std::vector<Interfacing> interfacing = c.project.interfacing;
    for (const Interfacing& f : interfacing) {
        if (f.piece == p->id && f.region) {
            c.project.interfacing.push_back(mirrored_interfacing(f, p->id, mask));
        }
    }
    // The outline runs anticlockwise, so the cloth lay to the left of the fold edge.
    const Vec2 inside = a + Vec2{a.y - b.y, b.x - a.x};
    if (!fabric::unfold_maps(c.project, p->id, a, b, inside)) {
        return Message{"map.error.too_large", {}};
    }
    return std::nullopt;
}

// Drops what belonged to deleted pieces: assignments, pins, tacks, placements and frozen entries
// (ADR 0005), maps, and interfacing, also of deleted regions (ADR 0009); and keeps seams and
// elastics on their stretch (ADRs 0003, 0007).
void prune_references(const Project& before, Project& next) {
    const auto gone = [&next](const Uuid& piece) { return find_piece(next, piece) == nullptr; };
    std::erase_if(next.assignments, [&](const auto& entry) { return gone(entry.first); });
    std::erase_if(next.pins, [&](const Pin& pin) { return gone(pin.at.piece); });
    std::erase_if(next.tacks, [&](const Tack& tack) {
        const auto* b = std::get_if<ClothPoint>(&tack.b);
        return gone(tack.a.piece) || (b != nullptr && gone(b->piece));
    });
    std::erase_if(next.scene.placements, [&](const Placement& p) { return gone(p.piece); });
    std::erase_if(next.scene.frozen, gone);
    std::erase_if(next.maps, [&](const PropertyMap& map) { return gone(map.piece); });
    std::erase_if(next.prints, [&](const Print& p) { return gone(p.piece); });
    std::erase_if(next.interfacing, [&](const Interfacing& f) {
        const Piece* piece = find_piece(next, f.piece);
        return piece == nullptr ||
               (f.region && std::none_of(piece->internals.begin(), piece->internals.end(),
                                         [&f](const Path& p) { return p.id == *f.region; }));
    });
    reanchor_seams(before, next); // and elastics (ADR 0007)
}

// --- background layers -----------------------------------------------------------------------
std::optional<Message> add_background(const Call& c) {
    Background b;
    b.id = c.id("id");
    b.image = c.text("image");
    b.origin = c.point("origin");
    b.mm_per_pixel = c.number("mm_per_pixel");
    if (c.has("rotation_degrees")) {
        b.rotation_degrees = c.number("rotation_degrees");
    }
    if (c.has("opacity")) {
        b.opacity = c.number("opacity");
    }
    c.project.backgrounds.push_back(b);
    return std::nullopt;
}

std::optional<Message> set_background(const Call& c) {
    const auto it = find_by_id(c.project.backgrounds, c.id("background"));
    if (it == c.project.backgrounds.end()) {
        return c.fail("command.error.not_found", "background");
    }
    if (c.has("origin")) {
        it->origin = c.point("origin");
    }
    if (c.has("mm_per_pixel")) {
        it->mm_per_pixel = c.number("mm_per_pixel");
    }
    if (c.has("rotation_degrees")) {
        it->rotation_degrees = c.number("rotation_degrees");
    }
    if (c.has("opacity")) {
        it->opacity = c.number("opacity");
    }
    if (c.has("locked")) {
        it->locked = c.boolean("locked");
    }
    if (c.has("visible")) {
        it->visible = c.boolean("visible");
    }
    return std::nullopt;
}

std::optional<Message> delete_background(const Call& c) {
    const auto it = find_by_id(c.project.backgrounds, c.id("background"));
    if (it == c.project.backgrounds.end()) {
        return c.fail("command.error.not_found", "background");
    }
    c.project.backgrounds.erase(it);
    return std::nullopt;
}

// --- fabrics (FR-FAB-02, FR-FAB-03; docs/formats/fabric.md) ---------------------------------

std::vector<ProjectFabric>::iterator find_fabric(const Call& c) {
    return find_by_id(c.project.fabrics, c.id("fabric"));
}

std::optional<Message> add_fabric(const Call& c) {
    Message error;
    std::optional<fabric::Fabric> f =
        fabric::detail::from_json(c.raw("fabric"), "command", "fabric", {}, false, true, error);
    if (!f) {
        // The reader names the place as {path}; command messages call it {field}.
        return c.fail(error.key.c_str(), error.args.empty() ? "fabric" : error.args[0].second);
    }
    c.project.fabrics.push_back({c.id("id"), std::move(*f)});
    return std::nullopt;
}

std::optional<Message> add_preset_fabric(const Call& c) {
    const fabric::Preset* preset = fabric::find_preset(c.text("preset"));
    if (preset == nullptr) {
        return c.fail("command.error.not_found", "preset");
    }
    fabric::Fabric f = preset->fabric;
    if (c.has("name")) {
        f.name = c.text("name");
    }
    c.project.fabrics.push_back({c.id("id"), std::move(f)});
    return std::nullopt;
}

std::vector<const char*> fabric_parameter_names() {
    std::vector<const char*> out;
    for (const fabric::ParameterInfo& p : fabric::parameter_table()) {
        out.push_back(p.key);
    }
    out.push_back(fabric::bias_key);
    return out;
}

std::optional<Message> set_fabric_parameter(const Call& c) {
    const auto it = find_fabric(c);
    if (it == c.project.fabrics.end()) {
        return c.fail("command.error.not_found", "fabric");
    }
    fabric::Parameters& p = it->fabric.parameters;
    const std::string key = c.text("parameter");
    const double value = c.number("value");
    bool changed = false;
    if (key == fabric::bias_key) {
        changed = p.bending_bias_un_m != value;
        p.bending_bias_un_m = value;
    }
    for (const fabric::ParameterInfo& info : fabric::parameter_table()) {
        if (key == info.key) {
            changed = p.*info.value != value;
            p.*info.value = value;
        }
    }
    if (changed) { // no longer the value that was measured
        it->fabric.measured.erase(key);
    }
    return std::nullopt;
}

std::optional<Message> clear_fabric_bias(const Call& c) {
    const auto it = find_fabric(c);
    if (it == c.project.fabrics.end()) {
        return c.fail("command.error.not_found", "fabric");
    }
    if (it->fabric.parameters.bending_bias_un_m) {
        it->fabric.parameters.bending_bias_un_m.reset();
        it->fabric.measured.erase(fabric::bias_key);
    }
    return std::nullopt;
}

std::optional<Message> set_fabric_appearance(const Call& c) {
    const auto it = find_fabric(c);
    if (it == c.project.fabrics.end()) {
        return c.fail("command.error.not_found", "fabric");
    }
    fabric::Appearance& a = it->fabric.appearance;
    for (const auto& [key, colour] : {std::pair{"front", &fabric::Appearance::front},
                                      std::pair{"back", &fabric::Appearance::back},
                                      std::pair{"sheen", &fabric::Appearance::sheen}}) {
        if (c.has(key)) {
            const Point3 p = c.point3(key);
            a.*colour = {p.x, p.y, p.z};
        }
    }
    for (const fabric::AppearanceNumber& n : fabric::appearance_numbers()) {
        if (c.has(n.key)) {
            a.*n.value = c.number(n.key);
        }
    }
    if (c.has("texture")) {
        a.texture = c.text("texture");
    }
    if (c.has("normal_map")) {
        a.normal_map = c.text("normal_map");
    }
    return std::nullopt;
}

std::vector<Arg> appearance_args() {
    std::vector<Arg> args{{.name = "fabric", .type = Type::uuid}};
    for (const char* colour : {"front", "back", "sheen"}) {
        args.push_back({.name = colour,
                        .type = Type::point3,
                        .required = false,
                        .minimum = 0.0,
                        .maximum = 1.0});
    }
    for (const fabric::AppearanceNumber& n : fabric::appearance_numbers()) {
        args.push_back({.name = n.key,
                        .type = Type::number,
                        .required = false,
                        .minimum = n.minimum,
                        .maximum = n.maximum});
    }
    args.push_back({.name = "texture", .type = Type::text, .required = false});
    args.push_back({.name = "normal_map", .type = Type::text, .required = false});
    return args;
}

// Places a piece's print; what is not given stays as it is.
std::optional<Message> set_print(const Call& c) {
    const Uuid piece = c.id("piece");
    if (find_piece(c.project, piece) == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    auto it = std::ranges::find(c.project.prints, piece, &Print::piece);
    if (it == c.project.prints.end()) {
        it = c.project.prints.insert(it, Print{.piece = piece, .offset_mm = {}});
    }
    if (c.has("offset_mm")) {
        it->offset_mm = c.point("offset_mm");
    }
    if (c.has("rotation_degrees")) {
        it->rotation_degrees = c.number("rotation_degrees");
    }
    if (c.has("scale")) {
        it->scale = c.number("scale");
    }
    return std::nullopt;
}

std::optional<Message> reset_print(const Call& c) {
    std::erase_if(c.project.prints, [&](const Print& p) { return p.piece == c.id("piece"); });
    return std::nullopt;
}

std::vector<const char*> reading_names() {
    std::vector<const char*> out;
    for (const fabric::ReadingInfo& r : fabric::reading_table()) {
        out.push_back(r.key);
    }
    return out;
}

std::optional<Message> measure_fabric(const Call& c) {
    const auto it = find_fabric(c);
    if (it == c.project.fabrics.end()) {
        return c.fail("command.error.not_found", "fabric");
    }
    const std::map<std::string, double> given = c.numbers("readings");
    fabric::Readings readings;
    for (const fabric::ReadingInfo& r : fabric::reading_table()) {
        if (const auto value = given.find(r.key); value != given.end()) {
            readings.*r.value = value->second;
        }
    }
    Message error;
    if (fabric::needs_weighing(it->fabric, readings)) {
        return Message{"fabric.measure.error.weigh_first", {}};
    }
    std::optional<fabric::Measured> measured =
        fabric::measure(it->fabric.parameters, readings, error);
    if (!measured) {
        return error;
    }
    it->fabric.parameters = measured->parameters;
    for (std::string& key : measured->keys) {
        it->fabric.measured[std::move(key)] = {c.text("date"), c.text("swatch"), std::nullopt};
    }
    return std::nullopt;
}

// What an estimate from a photo gives (FR-AI-01): the values, µN·m, with the range of each, and
// what was typed in for it.
constexpr std::array<const char*, 9> photo_values{"warp",      "warp_low",        "warp_high",
                                                  "weft",      "weft_low",        "weft_high",
                                                  "misfit_mm", "swatch_weight_g", "thickness_mm"};

std::optional<Message> measure_fabric_by_photo(const Call& c) {
    const auto it = find_fabric(c);
    if (it == c.project.fabrics.end()) {
        return c.fail("command.error.not_found", "fabric");
    }
    const std::map<std::string, double> given = c.numbers("estimate");
    for (const char* key : photo_values) {
        if (!given.contains(key)) {
            return c.fail("command.error.missing", "estimate");
        }
    }
    fabric::Fabric& f = it->fabric;
    const auto set = [&](const char* key, double value,
                         std::optional<fabric::PhotoEvidence> photo) {
        for (const fabric::ParameterInfo& p : fabric::parameter_table()) {
            if (std::string_view(p.key) == key) {
                f.parameters.*p.value = value;
            }
        }
        f.measured[key] = {c.text("date"), c.text("swatch"), std::move(photo)};
    };
    set("density_g_m2", assist::density_of_swatch(given.at("swatch_weight_g")), std::nullopt);
    set("thickness_mm", given.at("thickness_mm"), std::nullopt);
    for (const auto& [key, name] : {std::pair{"bending_warp_un_m", std::string("warp")},
                                    std::pair{"bending_weft_un_m", std::string("weft")}}) {
        set(key, given.at(name),
            fabric::PhotoEvidence{.image = c.has("image") ? c.text("image") : "",
                                  .misfit_mm = given.at("misfit_mm"),
                                  .low = given.at(name + "_low"),
                                  .high = given.at(name + "_high")});
    }
    // The bias lies between the two again: a photo does not show it on its own.
    f.parameters.bending_bias_un_m.reset();
    f.measured.erase(fabric::bias_key);
    return std::nullopt;
}

std::optional<Message> rename_fabric(const Call& c) {
    const auto it = find_fabric(c);
    if (it == c.project.fabrics.end()) {
        return c.fail("command.error.not_found", "fabric");
    }
    it->fabric.name = c.text("name");
    return std::nullopt;
}

// Pieces cut from the deleted fabric fall back to the default fabric.
std::optional<Message> delete_fabric(const Call& c) {
    const auto it = find_fabric(c);
    if (it == c.project.fabrics.end()) {
        return c.fail("command.error.not_found", "fabric");
    }
    const Uuid id = it->id;
    c.project.fabrics.erase(it);
    std::erase_if(c.project.assignments, [&id](const auto& entry) { return entry.second == id; });
    return std::nullopt;
}

// The pieces named by the "pieces" argument, which must all exist.
std::optional<std::vector<Uuid>> existing_pieces(const Call& c) {
    std::vector<Uuid> pieces = c.ids("pieces");
    if (!std::all_of(pieces.begin(), pieces.end(),
                     [&c](const Uuid& id) { return find_piece(c.project, id) != nullptr; })) {
        return std::nullopt;
    }
    return pieces;
}

std::optional<Message> assign_fabric(const Call& c) {
    const std::optional<std::vector<Uuid>> pieces = existing_pieces(c);
    if (!pieces) {
        return c.fail("command.error.not_found", "pieces");
    }
    if (find_fabric(c) == c.project.fabrics.end()) {
        return c.fail("command.error.not_found", "fabric");
    }
    for (const Uuid& piece : *pieces) {
        c.project.assignments[piece] = c.id("fabric");
    }
    return std::nullopt;
}

std::optional<Message> unassign_fabric(const Call& c) {
    const std::optional<std::vector<Uuid>> pieces = existing_pieces(c);
    if (!pieces) {
        return c.fail("command.error.not_found", "pieces");
    }
    for (const Uuid& piece : *pieces) {
        c.project.assignments.erase(piece);
    }
    return std::nullopt;
}

std::vector<const char*> preset_ids() {
    std::vector<const char*> out;
    for (const fabric::Preset& p : fabric::presets()) {
        out.push_back(p.id);
    }
    return out;
}

// --- seams (FR-SEW-01 to 04, ADR 0003) --------------------------------------------------------
// The commands check the shape of their runs; whether the runs lie on the pattern is validate()'s
// to judge, so a seam that does not fit is refused like any other invalid result.

std::optional<Message> create_seam(const Call& c) {
    c.project.seams.push_back(Seam{c.id("id"), c.runs("a"), c.runs("b")});
    return std::nullopt;
}

// Replaces both sides of a seam: how a seam is edited.
std::optional<Message> set_seam_runs(const Call& c) {
    const auto it = find_by_id(c.project.seams, c.id("seam"));
    if (it == c.project.seams.end()) {
        return c.fail("command.error.not_found", "seam");
    }
    it->a = c.runs("a");
    it->b = c.runs("b");
    return std::nullopt;
}

// Sews side b the other way round (FR-SEW-04): its runs in reverse order, each reversed.
std::optional<Message> reverse_seam(const Call& c) {
    const auto it = find_by_id(c.project.seams, c.id("seam"));
    if (it == c.project.seams.end()) {
        return c.fail("command.error.not_found", "seam");
    }
    std::reverse(it->b.begin(), it->b.end());
    for (SeamRun& run : it->b) {
        run.reversed = !run.reversed;
    }
    return std::nullopt;
}

// FR-SEW-05.
std::optional<Message> set_seam_welded(const Call& c) {
    const auto it = find_by_id(c.project.seams, c.id("seam"));
    if (it == c.project.seams.end()) {
        return c.fail("command.error.not_found", "seam");
    }
    it->welded = c.boolean("welded");
    return std::nullopt;
}

// FR-SEW-06: the seam's stiffness and, on a welded seam, its fold, replaced as a whole: a value
// left out goes back to its default (stiffness 1, no fold).
std::optional<Message> set_seam_properties(const Call& c) {
    const auto it = find_by_id(c.project.seams, c.id("seam"));
    if (it == c.project.seams.end()) {
        return c.fail("command.error.not_found", "seam");
    }
    it->stiffness = c.has("stiffness") ? c.number("stiffness") : 1.0;
    it->fold_angle_deg = c.optional_number("fold_angle_deg");
    it->fold_strength = c.optional_number("fold_strength");
    return std::nullopt;
}

std::optional<Message> delete_seam(const Call& c) {
    const auto it = find_by_id(c.project.seams, c.id("seam"));
    if (it == c.project.seams.end()) {
        return c.fail("command.error.not_found", "seam");
    }
    c.project.seams.erase(it);
    return std::nullopt;
}

Arg runs_arg(const char* name) {
    return {.name = name, .type = Type::runs, .min_items = 1};
}

Arg multiplier(const char* name) {
    return {.name = name,
            .type = Type::number,
            .required = false,
            .minimum = min_multiplier,
            .maximum = max_multiplier};
}

Arg fold_angle() {
    return {.name = "fold_angle_deg",
            .type = Type::number,
            .required = false,
            .minimum = -max_fold_angle_deg,
            .maximum = max_fold_angle_deg};
}

std::vector<Command> seam_commands() {
    const Arg seam{.name = "seam", .type = Type::uuid};
    return {
        {"seam.create",
         {{.name = "id", .type = Type::new_uuid, .required = false}, runs_arg("a"), runs_arg("b")},
         create_seam},
        {"seam.delete", {seam}, delete_seam},
        {"seam.reverse", {seam}, reverse_seam},
        {"seam.set_properties",
         {seam, multiplier("stiffness"), fold_angle(), multiplier("fold_strength")},
         set_seam_properties},
        {"seam.set_runs", {seam, runs_arg("a"), runs_arg("b")}, set_seam_runs},
        {"seam.set_welded", {seam, {.name = "welded", .type = Type::boolean}}, set_seam_welded},
    };
}

// --- pins, tacks and the scene (ADR 0005) ----------------------------------------------------
// Whether a cloth point lies on its piece is validate()'s to judge, as for seam runs.

std::optional<Message> add_pin(const Call& c) {
    Pin pin;
    pin.id = c.id("id");
    pin.at = c.cloth_point("at");
    if (find_piece(c.project, pin.at.piece) == nullptr) {
        return c.fail("command.error.not_found", "at");
    }
    if (c.has("world_mm")) {
        pin.world_mm = c.point3("world_mm");
    }
    c.project.pins.push_back(pin);
    return std::nullopt;
}

std::optional<Message> delete_pin(const Call& c) {
    const auto it = find_by_id(c.project.pins, c.id("pin"));
    if (it == c.project.pins.end()) {
        return c.fail("command.error.not_found", "pin");
    }
    c.project.pins.erase(it);
    return std::nullopt;
}

std::optional<Message> add_tack(const Call& c) {
    Tack tack;
    tack.id = c.id("id");
    tack.a = c.cloth_point("a");
    if (find_piece(c.project, tack.a.piece) == nullptr) {
        return c.fail("command.error.not_found", "a");
    }
    const json& b = c.raw("b");
    if (b.contains("body_mm")) {
        const json& v = b.at("body_mm");
        tack.b = BodyPoint{{v[0].get<double>(), v[1].get<double>(), v[2].get<double>()}};
    } else {
        const ClothPoint other = Call::to_cloth_point(b);
        if (find_piece(c.project, other.piece) == nullptr) {
            return c.fail("command.error.not_found", "b");
        }
        tack.b = other;
    }
    c.project.tacks.push_back(tack);
    return std::nullopt;
}

std::optional<Message> delete_tack(const Call& c) {
    const auto it = find_by_id(c.project.tacks, c.id("tack"));
    if (it == c.project.tacks.end()) {
        return c.fail("command.error.not_found", "tack");
    }
    c.project.tacks.erase(it);
    return std::nullopt;
}

// Sets where a piece starts in 3D, replacing its placement if it has one.
std::optional<Message> place_piece(const Call& c) {
    const Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    Placement placement{p->id, c.point3("position_mm"), c.point3("rotation_deg"),
                        c.optional_number("wrap_radius_mm")};
    // A bend needs both its height and its radius.
    if (c.has("bend_height_mm") != c.has("bend_radius_mm")) {
        return c.fail("command.error.missing",
                      c.has("bend_height_mm") ? "bend_radius_mm" : "bend_height_mm");
    }
    if (c.has("bend_height_mm")) {
        placement.bend = Bend{c.number("bend_height_mm"), c.number("bend_radius_mm")};
    }
    if (c.has("arrangement")) {
        placement.arrangement = c.text("arrangement");
    }
    if (c.has("layer")) {
        placement.layer = c.integer("layer");
    }
    std::vector<Placement>& list = c.project.scene.placements;
    const auto it = std::find_if(list.begin(), list.end(),
                                 [&p](const Placement& q) { return q.piece == p->id; });
    if (it == list.end()) {
        list.push_back(placement);
    } else {
        *it = std::move(placement);
    }
    return std::nullopt;
}

// Holds a piece still while draping, or lets it go (FR-SIM-06).
std::optional<Message> freeze_piece(const Call& c) {
    const Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    std::vector<Uuid>& frozen = c.project.scene.frozen;
    const auto it = std::find(frozen.begin(), frozen.end(), p->id);
    if (c.boolean("frozen") && it == frozen.end()) {
        frozen.push_back(p->id);
    } else if (!c.boolean("frozen") && it != frozen.end()) {
        frozen.erase(it);
    }
    return std::nullopt;
}

// --- the body (FR-AVA-01, 02, 05, 07; ADR 0007) ---------------------------------------------

// The built-in body as it is now, or at its defaults if the project drapes on an imported body:
// the body commands that shape it also bring it back.
Body builtin_body(const Call& c) {
    const Body& body = c.project.scene.body;
    return body.source == BodySource::builtin ? body : Body{};
}

// Sets the parameters given, keeping the others (FR-AVA-01).
std::optional<Message> set_body_parameters(const Call& c) {
    Body body = builtin_body(c);
    for (const auto& [name, value] : c.numbers("parameters")) {
        body.parameters[name] = value;
    }
    c.project.scene.body = std::move(body);
    return std::nullopt;
}

// Fits the built-in body to measurements and stores the fit as one step (FR-AVA-02): the
// measurements it aimed at and every parameter it found, both replacing the old ones. The
// `parameters` given are held at their values; the rest are fitted from their defaults, so the
// same arguments always give the same body. Measurements the fit cannot meet are kept as targets
// and shown against the body's own measurements; they are not an error. A `pose`, if given, is
// set in the same step, so loading a preset (FR-AVA-04) is one undo.
std::optional<Message> fit_body(const Call& c);

constexpr Choice<Pose> poses[] = {{Pose::a, "a"}, {Pose::t, "t"}, {Pose::relaxed, "relaxed"}};

std::optional<Message> fit_body(const Call& c) {
    const std::map<std::string, double> measurements = c.numbers("measurements");
    const std::optional<BodyFit> fitted =
        fit_builtin_body(measurements, c.has("parameters") ? c.numbers("parameters")
                                                           : std::map<std::string, double>{});
    if (!fitted) {
        return c.fail("command.error.body_fit", "measurements");
    }
    Body body = builtin_body(c);
    body.parameters = fitted->parameters;
    body.measurements = measurements;
    if (c.has("pose")) {
        body.pose = pick(poses, c.text("pose"));
    }
    c.project.scene.body = std::move(body);
    return std::nullopt;
}

// FR-AVA-05.
std::optional<Message> set_body_pose(const Call& c) {
    Body& body = c.project.scene.body;
    if (body.source != BodySource::builtin) {
        return c.fail("command.error.builtin_body", "pose");
    }
    body.pose = pick(poses, c.text("pose"));
    return std::nullopt;
}

// Arrangement points belong to the built-in body, so before it goes each piece placed at one
// keeps the same start as a plain placement (FR-AVA-06, 07).
std::optional<Message> settle_arrangements(Scene& scene) {
    constexpr double mm_per_m = 1000.0;
    Message error;
    const auto frames = sim::detail::arrangement_frames(scene, error);
    if (!frames) {
        return error;
    }
    for (Placement& p : scene.placements) {
        const auto found = frames->find(p.piece);
        if (found == frames->end()) {
            continue;
        }
        const avatar::ArrangementFrame& f = found->second;
        const auto turned = [&f](Point3 v) {
            return Point3{f.x.x * v.x + f.y.x * v.y + f.z.x * v.z,
                          f.x.y * v.x + f.y.y * v.y + f.z.y * v.z,
                          f.x.z * v.x + f.y.z * v.y + f.z.z * v.z};
        };
        const Point3 offset = turned(p.position_mm);
        p.position_mm = {f.origin.x * mm_per_m + offset.x, f.origin.y * mm_per_m + offset.y,
                         f.origin.z * mm_per_m + offset.z};
        const auto axis = [&](Point3 v) { return turned(rotate_xyz(v, p.rotation_deg)); };
        p.rotation_deg =
            turn_of(axis({1.0, 0.0, 0.0}), axis({0.0, 1.0, 0.0}), axis({0.0, 0.0, 1.0}));
        if (!p.wrap_radius_mm) {
            p.wrap_radius_mm = f.wrap_radius * mm_per_m; // the point's own
        }
        p.arrangement.reset();
    }
    return std::nullopt;
}

// Drapes on an imported avatar (FR-AVA-07): the container member `file`, whose bytes the caller
// adds to the container as for background images. It starts untransformed.
// Without a scale, glTF and FBX files, which declare their units and are read in metres, take 1;
// an OBJ, which declares none, is taken to be in millimetres.
std::optional<Message> import_body(const Call& c) {
    Body body;
    body.source = BodySource::mesh;
    body.file = c.text("file");
    if (c.has("scale")) {
        body.scale = c.number("scale");
    } else {
        std::string lower = body.file;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        for (const char* metres : {".gltf", ".glb", ".fbx"}) {
            if (lower.ends_with(metres)) {
                body.scale = 1.0;
            }
        }
    }
    if (c.project.scene.body.source == BodySource::builtin) {
        if (std::optional<Message> problem = settle_arrangements(c.project.scene)) {
            return problem;
        }
    }
    c.project.scene.body = std::move(body);
    return std::nullopt;
}

// The placement gizmo's result for an imported avatar (FR-AVA-07).
std::optional<Message> set_body_transform(const Call& c) {
    Body& body = c.project.scene.body;
    if (body.source != BodySource::mesh) {
        return c.fail("command.error.imported_body", "position_mm");
    }
    body.transform =
        BodyTransform{c.point3("position_mm"), c.point3("rotation_deg"), c.number("scale")};
    return std::nullopt;
}

std::vector<const char*> parameter_choices() {
    std::vector<const char*> out;
    for (const std::string& name : body_parameter_names()) {
        out.push_back(name.c_str()); // the list lives as long as the program
    }
    return out;
}

template <std::size_t N>
std::vector<const char*> name_choices(const std::array<std::string_view, N>& list) {
    std::vector<const char*> out;
    out.reserve(N);
    for (const std::string_view name : list) {
        out.push_back(name.data()); // string literals: null-terminated
    }
    return out;
}

Arg rotation_arg() {
    return {.name = "rotation_deg",
            .type = Type::point3,
            .minimum = -max_rotation_deg,
            .maximum = max_rotation_deg};
}

std::vector<Command> body_commands() {
    const Arg parameters{.name = "parameters",
                         .type = Type::numbers,
                         .choices = parameter_choices(),
                         .minimum = -max_body_parameter,
                         .maximum = max_body_parameter};
    return {
        {"body.fit",
         {{.name = "parameters",
           .type = Type::numbers,
           .required = false,
           .choices = parameter_choices(),
           .minimum = -max_body_parameter,
           .maximum = max_body_parameter},
          {.name = "measurements",
           .type = Type::numbers,
           .choices = name_choices(measurement_names),
           .minimum = min_measurement_mm,
           .maximum = max_measurement_mm},
          {.name = "pose", .type = Type::choice, .required = false, .choices = names(poses)}},
         fit_body},
        {"body.import",
         {{.name = "file", .type = Type::text},
          {.name = "scale",
           .type = Type::number,
           .required = false,
           .minimum = 0.0,
           .maximum = max_body_scale,
           .exclusive = true}},
         import_body},
        {"body.set_parameters", {parameters}, set_body_parameters},
        {"body.set_pose",
         {{.name = "pose", .type = Type::choice, .choices = names(poses)}},
         set_body_pose},
        {"body.set_transform",
         {{.name = "position_mm", .type = Type::point3},
          rotation_arg(),
          {.name = "scale",
           .type = Type::number,
           .minimum = min_body_transform_scale,
           .maximum = max_body_transform_scale}},
         set_body_transform},
    };
}

// --- movement (FR-MOT-01 to 04, 07; docs/formats/motion.md) ---------------------------------

constexpr double walk_out_s = 4.0;
constexpr double hold_pose_s = 2.0;

const motion::LibraryClip* library_entry(const std::string& id) {
    const auto it = std::ranges::find(motion::library(), id, &motion::LibraryClip::id);
    return it == motion::library().end() ? nullptr : &*it;
}

// How long a clip of the library plays unless asked: a turn to its end.
double usual_seconds(const motion::LibraryClip& clip) {
    switch (clip.kind) {
    case motion::ClipKind::walk:
        return walk_out_s;
    case motion::ClipKind::stand:
        return hold_pose_s;
    case motion::ClipKind::turn:
        break;
    }
    const std::optional<motion::Clip> read = motion::library_clip(clip.id);
    return read ? read->length() : walk_out_s;
}

// Walk out, half a turn, a pose, and the walk back, in place of the steps there are (FR-MOT-04).
std::optional<Message> set_runway(const Call& c) {
    const std::string character = c.text("character");
    const std::string walk = "walk_" + character;
    const std::array clips{walk, "turn_" + character,
                           c.has("pose") ? c.text("pose") : std::string("stand_hands_on_hips"),
                           walk};
    const std::vector<Uuid> ids = c.ids("step_ids");
    std::vector<MotionStep> steps;
    for (std::size_t i = 0; i < clips.size(); ++i) {
        const motion::LibraryClip* clip = library_entry(clips.at(i));
        if (clip == nullptr) {
            return c.fail("command.error.not_found", "character");
        }
        steps.push_back({.id = ids.at(i), .clip = clip->id, .seconds = usual_seconds(*clip)});
    }
    c.project.motion.steps = std::move(steps);
    return std::nullopt;
}

std::optional<Message> add_step(const Call& c) {
    if (c.has("clip") == c.has("recording")) {
        return c.fail(c.has("clip") ? "command.error.bad_value" : "command.error.missing", "clip");
    }
    MotionStep step{.id = c.id("id"), .clip = {}};
    if (c.has("clip")) {
        const motion::LibraryClip* clip = library_entry(c.text("clip"));
        if (clip == nullptr) {
            return c.fail("command.error.not_found", "clip");
        }
        step.clip = clip->id;
        step.seconds = c.has("seconds") ? c.number("seconds") : usual_seconds(*clip);
    } else {
        // How long it is stands in its file, which commands do not read.
        if (!c.has("seconds")) {
            return c.fail("command.error.missing", "seconds");
        }
        step.recording = c.id("recording");
        step.seconds = c.number("seconds");
    }
    std::vector<MotionStep>& steps = c.project.motion.steps;
    const std::size_t at =
        c.has("position") ? static_cast<std::size_t>(c.integer("position")) : steps.size();
    if (at > steps.size()) {
        return c.fail("command.error.bad_value", "position");
    }
    steps.insert(steps.begin() + static_cast<std::ptrdiff_t>(at), std::move(step));
    return std::nullopt;
}

std::optional<Message> set_step(const Call& c) {
    std::vector<MotionStep>& steps = c.project.motion.steps;
    const auto it = find_by_id(steps, c.id("step"));
    if (it == steps.end()) {
        return c.fail("command.error.not_found", "step");
    }
    for (const char* own : {"from_s", "repeats"}) { // a clip of the library knows its own
        if (c.has(own) && !it->recording) {
            return c.fail("command.error.bad_value", own);
        }
    }
    it->seconds = c.optional_number("seconds").value_or(it->seconds);
    it->from_s = c.optional_number("from_s").value_or(it->from_s);
    if (c.has("repeats")) {
        it->repeats = c.boolean("repeats");
    }
    if (c.has("position")) {
        const auto to = static_cast<std::size_t>(c.integer("position"));
        if (to >= steps.size()) {
            return c.fail("command.error.bad_value", "position");
        }
        MotionStep moved = std::move(*it);
        steps.erase(it);
        steps.insert(steps.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));
    }
    return std::nullopt;
}

std::optional<Message> delete_step(const Call& c) {
    std::vector<MotionStep>& steps = c.project.motion.steps;
    const auto it = find_by_id(steps, c.id("step"));
    if (it == steps.end()) {
        return c.fail("command.error.not_found", "step");
    }
    steps.erase(it);
    return std::nullopt;
}

std::optional<Message> set_motion(const Call& c) {
    Movement& motion = c.project.motion;
    motion.fade_s = c.optional_number("fade_s").value_or(motion.fade_s);
    if (c.has("fps")) {
        motion.fps = c.integer("fps");
    }
    return std::nullopt;
}

// The recording's bytes are added to the container by the caller, as an imported body's are.
std::optional<Message> import_recording(const Call& c) {
    c.project.motion.recordings.push_back(
        {c.id("id"), c.text("name"), c.text("file"),
         c.has("bones") ? c.texts("bones") : std::map<std::string, std::string>{}});
    return std::nullopt;
}

std::optional<Message> set_recording(const Call& c) {
    std::vector<Recording>& recordings = c.project.motion.recordings;
    const auto it = find_by_id(recordings, c.id("recording"));
    if (it == recordings.end()) {
        return c.fail("command.error.not_found", "recording");
    }
    if (c.has("name")) {
        it->name = c.text("name");
    }
    if (c.has("bones")) {
        it->bones = c.texts("bones");
    }
    return std::nullopt;
}

// With the steps that play it.
std::optional<Message> delete_recording(const Call& c) {
    Movement& motion = c.project.motion;
    const auto it = find_by_id(motion.recordings, c.id("recording"));
    if (it == motion.recordings.end()) {
        return c.fail("command.error.not_found", "recording");
    }
    std::erase_if(motion.steps, [&](const MotionStep& s) { return s.recording == it->id; });
    motion.recordings.erase(it);
    return std::nullopt;
}

std::vector<Command> motion_commands() {
    // The names live as long as the program: the library's, and string literals.
    std::vector<const char*> clips;
    std::vector<const char*> characters;
    std::vector<const char*> poses_held;
    for (const motion::LibraryClip& clip : motion::library()) {
        clips.push_back(clip.id.c_str());
        if (clip.kind == motion::ClipKind::walk) {
            characters.push_back(clip.character.c_str());
        } else if (clip.kind == motion::ClipKind::stand) {
            poses_held.push_back(clip.id.c_str());
        }
    }
    std::vector<const char*> parts;
    parts.reserve(motion::part_count);
    for (std::size_t k = 0; k < motion::part_count; ++k) {
        parts.push_back(motion::part_name(static_cast<motion::Part>(k)).data());
    }
    const Arg seconds{.name = "seconds",
                      .type = Type::number,
                      .required = false,
                      .minimum = min_step_s,
                      .maximum = max_step_s};
    const Arg position{.name = "position",
                       .type = Type::integer,
                       .required = false,
                       .minimum = 0.0,
                       .maximum = static_cast<double>(max_motion_steps)};
    const Arg bones{.name = "bones", .type = Type::texts, .required = false, .choices = parts};
    return {
        {"motion.add_step",
         {{.name = "id", .type = Type::new_uuid},
          {.name = "clip", .type = Type::choice, .required = false, .choices = clips},
          {.name = "recording", .type = Type::uuid, .required = false},
          seconds,
          position},
         add_step},
        {"motion.delete_recording", {{.name = "recording", .type = Type::uuid}}, delete_recording},
        {"motion.delete_step", {{.name = "step", .type = Type::uuid}}, delete_step},
        {"motion.import",
         {{.name = "id", .type = Type::new_uuid},
          {.name = "name", .type = Type::text},
          {.name = "file", .type = Type::text},
          bones},
         import_recording},
        {"motion.set",
         {{.name = "fade_s",
           .type = Type::number,
           .required = false,
           .minimum = 0.0,
           .maximum = max_fade_s},
          {.name = "fps",
           .type = Type::integer,
           .required = false,
           .minimum = frame_rates.front(),
           .maximum = frame_rates.back()}},
         set_motion},
        {"motion.set_recording",
         {{.name = "recording", .type = Type::uuid},
          {.name = "name", .type = Type::text, .required = false},
          bones},
         set_recording},
        {"motion.set_runway",
         {{.name = "character", .type = Type::choice, .choices = characters},
          {.name = "pose", .type = Type::choice, .required = false, .choices = poses_held},
          {.name = "step_ids",
           .type = Type::new_uuids,
           .count = [](const json&) -> std::size_t { return 4; }}},
         set_runway},
        {"motion.set_step",
         {{.name = "step", .type = Type::uuid},
          seconds,
          {.name = "from_s",
           .type = Type::number,
           .required = false,
           .minimum = 0.0,
           .maximum = max_from_s},
          {.name = "repeats", .type = Type::boolean, .required = false},
          position},
         set_step},
    };
}

// --- construction (FR-SEW-07, 08; ADR 0007) -------------------------------------------------

// A fold line's rest angle and strength, replaced as a whole (FR-SEW-07).
std::optional<Message> set_path_fold(const Call& c) {
    Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const auto it = find_by_id(p->internals, c.id("path"));
    if (it == p->internals.end()) {
        return c.fail("command.error.not_found", "path");
    }
    if (it->kind != PathKind::fold) {
        return c.fail("command.error.bad_value", "path");
    }
    it->fold_angle_deg = c.optional_number("fold_angle_deg");
    it->fold_strength = c.optional_number("fold_strength");
    return std::nullopt;
}

// Whether a run lies on its piece is validate()'s to judge, as for seams; a run on a piece that
// does not exist is refused here, since pruning would drop it silently.
std::optional<Message> add_elastic(const Call& c) {
    Elastic e;
    e.id = c.id("id");
    e.run = c.run("run");
    if (find_piece(c.project, e.run.piece) == nullptr) {
        return c.fail("command.error.not_found", "run");
    }
    e.ratio = c.number("ratio");
    if (c.has("strength_n")) {
        e.strength_n = c.number("strength_n");
    }
    c.project.elastics.push_back(e);
    return std::nullopt;
}

std::optional<Message> delete_elastic(const Call& c) {
    const auto it = find_by_id(c.project.elastics, c.id("elastic"));
    if (it == c.project.elastics.end()) {
        return c.fail("command.error.not_found", "elastic");
    }
    c.project.elastics.erase(it);
    return std::nullopt;
}

// Changes the values given, keeping the others.
std::optional<Message> set_elastic(const Call& c) {
    const auto it = find_by_id(c.project.elastics, c.id("elastic"));
    if (it == c.project.elastics.end()) {
        return c.fail("command.error.not_found", "elastic");
    }
    if (c.has("run")) {
        it->run = c.run("run");
        if (find_piece(c.project, it->run.piece) == nullptr) {
            return c.fail("command.error.not_found", "run");
        }
    }
    if (c.has("ratio")) {
        it->ratio = c.number("ratio");
    }
    if (c.has("strength_n")) {
        it->strength_n = c.number("strength_n");
    }
    return std::nullopt;
}

// --- starter blocks (FR-PAT-10) ----------------------------------------------------------------

constexpr Choice<BlockKind> block_kinds[] = {{BlockKind::bodice, "bodice"},
                                             {BlockKind::bodice_sleeves, "bodice_sleeves"},
                                             {BlockKind::skirt, "skirt"},
                                             {BlockKind::trousers, "trousers"}};

// Where the lower left corner of a garment added to these pieces goes: beside them, level with
// their foot.
Vec2 beside(const std::vector<Piece>& pieces) {
    constexpr double gap = 60.0;
    if (pieces.empty()) {
        return {};
    }
    Vec2 corner{-std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    for (const Piece& p : pieces) {
        const Extent box = outline_bounds(p);
        corner = {std::max(corner.x, box.high.x + gap), std::min(corner.y, box.low.y)};
    }
    return corner;
}

std::optional<Message> add_block(const Call& c) {
    if (c.project.scene.body.source != BodySource::builtin) {
        return c.fail("command.error.builtin_body", "kind");
    }
    const Vec2 corner = beside(c.project.pieces);
    BlockNames called;
    for (const auto& [field, name] :
         {std::pair{"front", &called.front}, std::pair{"back", &called.back},
          std::pair{"sleeve", &called.sleeve}}) {
        if (c.has(field)) {
            *name = c.text(field);
        }
    }
    std::optional<Block> block = draft_block(
        c.project.scene.body, pick(block_kinds, c.text("kind")), c.id("id"), called, corner);
    if (!block) {
        return c.fail("command.error.block_body", "kind");
    }
    std::ranges::move(block->pieces, std::back_inserter(c.project.pieces));
    std::ranges::move(block->seams, std::back_inserter(c.project.seams));
    std::ranges::move(block->elastics, std::back_inserter(c.project.elastics));
    std::ranges::move(block->placements, std::back_inserter(c.project.scene.placements));
    return std::nullopt;
}

// --- sample garments (FR-APP-06) ---------------------------------------------------------------

// The whole garment, placed as it is in its own project, so that one can go on over another. The
// body stays as it is, except that the first garment brings the pose it is arranged for.
std::optional<Message> add_sample(const Call& c) {
    Project garment = with_new_ids(sample(c.text("sample")), c.id("id"));
    if (c.project.pieces.empty() && c.project.scene.body.source == BodySource::builtin) {
        c.project.scene.body.pose = garment.scene.body.pose;
    }
    Vec2 low{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity()};
    for (const Piece& p : garment.pieces) {
        const Extent box = outline_bounds(p);
        low = {std::min(low.x, box.low.x), std::min(low.y, box.low.y)};
    }
    const Vec2 shift = beside(c.project.pieces) - low;
    for (Piece& p : garment.pieces) {
        move_rigidly(garment, p, [shift](Vec2 v) { return v + shift; });
    }
    std::ranges::move(garment.pieces, std::back_inserter(c.project.pieces));
    std::ranges::move(garment.seams, std::back_inserter(c.project.seams));
    std::ranges::move(garment.fabrics, std::back_inserter(c.project.fabrics));
    c.project.assignments.merge(garment.assignments);
    std::ranges::move(garment.pins, std::back_inserter(c.project.pins));
    std::ranges::move(garment.tacks, std::back_inserter(c.project.tacks));
    std::ranges::move(garment.elastics, std::back_inserter(c.project.elastics));
    std::ranges::move(garment.interfacing, std::back_inserter(c.project.interfacing));
    std::ranges::move(garment.scene.placements, std::back_inserter(c.project.scene.placements));
    return std::nullopt;
}

// --- drafting (FR-PAT-09, FR-SEW-11) ---------------------------------------------------------

constexpr Choice<PleatKind> pleat_kinds[] = {{PleatKind::knife, "knife"},
                                             {PleatKind::box, "box"},
                                             {PleatKind::inverted, "inverted"},
                                             {PleatKind::tuck, "tuck"}};

std::optional<Message> drafted(const Call& c, DraftFault fault, const char* width) {
    switch (fault) {
    case DraftFault::none:
        return std::nullopt;
    case DraftFault::from:
        return c.fail("command.error.cut_end", "from");
    case DraftFault::to:
        return c.fail("command.error.cut_end", "to");
    case DraftFault::line:
        return c.fail("command.error.cut_line", "to");
    case DraftFault::width:
        return c.fail("command.error.cut_width", width);
    case DraftFault::paint:
        return Message{"map.error.too_large", {}};
    }
    return std::nullopt;
}

std::optional<Message> slash_piece(const Call& c) {
    if (piece_of(c) == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const std::vector<Uuid> ids = c.ids("node_ids");
    return drafted(c,
                   slash(c.before, c.project, c.id("piece"),
                         {.from = Call::to_edge_point(c.raw("from")),
                          .to = Call::to_edge_point(c.raw("to")),
                          .open_from = c.number("open_from_mm"),
                          .open_to = c.number("open_to_mm"),
                          .ids = {ids[0], ids[1], ids[2], ids[3]}}),
                   "open_from_mm");
}

std::optional<Message> widen_piece(const Call& c) {
    if (piece_of(c) == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    return drafted(c,
                   add_fullness(c.before, c.project, c.id("piece"), c.id("from"), c.id("to"),
                                c.integer("count"), c.number("open_from_mm"),
                                c.number("open_to_mm"), c.ids("node_ids")),
                   "open_from_mm");
}

std::optional<Message> pleat_piece(const Call& c) {
    if (piece_of(c) == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    Pleats p{.kind = pick(pleat_kinds, c.text("kind")),
             .from = Call::to_edge_point(c.raw("from")),
             .to = Call::to_edge_point(c.raw("to")),
             .count = c.integer("count"),
             .depth_mm = c.number("depth_mm"),
             .spacing_mm = c.number("spacing_mm"),
             .turned = c.has("turned") && c.boolean("turned"),
             .stitched_mm = c.optional_number("stitched_mm")};
    if (c.has("fold_strength")) {
        p.strength = c.number("fold_strength");
    }
    return drafted(c, add_pleats(c.before, c.project, c.id("piece"), p, c.ids("ids")), "depth_mm");
}

constexpr int most_cuts = 200; // of one command

std::vector<Command> drafting_commands() {
    const auto place = [](const char* name) { return Arg{.name = name, .type = Type::edge_point}; };
    const auto opening = [](const char* name) {
        return Arg{.name = name, .type = Type::number, .minimum = 0.0, .maximum = 10'000.0};
    };
    const Arg count{
        .name = "count", .type = Type::integer, .minimum = 1.0, .maximum = double{most_cuts}};
    const Arg piece{.name = "piece", .type = Type::uuid};
    const auto length = [](const char* name, bool required) {
        return Arg{.name = name,
                   .type = Type::number,
                   .required = required,
                   .minimum = 0.0,
                   .maximum = 10'000.0,
                   .exclusive = true};
    };
    return {
        {"piece.add_fullness",
         {piece,
          {.name = "from", .type = Type::uuid},
          {.name = "to", .type = Type::uuid},
          count,
          opening("open_from_mm"),
          opening("open_to_mm"),
          {.name = "node_ids",
           .type = Type::new_uuids,
           .required = false,
           .count = [](const json& args) { return 4 * args.at("count").get<std::size_t>(); }}},
         widen_piece},
        {"piece.add_pleats",
         {piece,
          {.name = "kind", .type = Type::choice, .choices = names(pleat_kinds)},
          place("from"),
          place("to"),
          count,
          length("depth_mm", true),
          length("spacing_mm", true),
          {.name = "turned", .type = Type::boolean, .required = false},
          multiplier("fold_strength"),
          length("stitched_mm", false),
          {.name = "ids",
           .type = Type::new_uuids,
           .required = false,
           .count =
               [](const json& args) {
                   return ids_per_pleat(pick(pleat_kinds, args.at("kind").get<std::string>())) *
                          args.at("count").get<std::size_t>();
               }}},
         pleat_piece},
        {"piece.slash",
         {piece,
          place("from"),
          place("to"),
          opening("open_from_mm"),
          opening("open_to_mm"),
          {.name = "node_ids",
           .type = Type::new_uuids,
           .required = false,
           .count = [](const json&) { return std::size_t{4}; }}},
         slash_piece},
    };
}

std::vector<Command> construction_commands() {
    const Arg ratio{.name = "ratio",
                    .type = Type::number,
                    .minimum = min_elastic_ratio,
                    .maximum = max_elastic_ratio};
    // Above 0; validate() holds it to max_elastic_strength_n.
    const Arg strength{.name = "strength_n",
                       .type = Type::number,
                       .required = false,
                       .minimum = 0.0,
                       .exclusive = true};
    const Arg elastic{.name = "elastic", .type = Type::uuid};
    Arg optional_ratio = ratio;
    optional_ratio.required = false;
    return {
        {"elastic.add",
         {{.name = "id", .type = Type::new_uuid, .required = false},
          {.name = "run", .type = Type::run},
          ratio,
          strength},
         add_elastic},
        {"elastic.delete", {elastic}, delete_elastic},
        {"elastic.set",
         {elastic, {.name = "run", .type = Type::run, .required = false}, optional_ratio, strength},
         set_elastic},
        {"path.set_fold",
         {{.name = "piece", .type = Type::uuid},
          {.name = "path", .type = Type::uuid},
          fold_angle(),
          multiplier("fold_strength")},
         set_path_fold},
    };
}

// --- painting and interfacing (FR-PNT, ADR 0009) --------------------------------------------

constexpr const char* all_stiffness = "stiffness"; // paints stiffness_channels together

constexpr Choice<fabric::BrushOperation> brush_operations[] = {
    {fabric::BrushOperation::add, "add"},
    {fabric::BrushOperation::subtract, "subtract"},
    {fabric::BrushOperation::set, "set"},
    {fabric::BrushOperation::smooth, "smooth"}};

std::vector<Channel> channels_of(const Call& c) {
    const std::string name = c.text("channel");
    if (name == all_stiffness) {
        return {fabric::stiffness_channels.begin(), fabric::stiffness_channels.end()};
    }
    return {fabric::channel_of(name).value_or(Channel::stretch_warp)}; // the check allows no other
}

// The closed region named by `field`, if one is given. False when it is not one of the piece's.
bool region_of(const Call& c, const Piece& piece, const Path*& region) {
    region = nullptr;
    if (!c.has("region")) {
        return true;
    }
    const Uuid id = c.id("region");
    for (const Path& path : piece.internals) {
        if (path.id == id && path.kind == PathKind::region) {
            region = &path;
        }
    }
    return region != nullptr;
}

std::optional<Message> stroke_map(const Call& c) {
    const Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    fabric::Stroke stroke;
    stroke.operation = pick(brush_operations, c.text("operation"));
    stroke.lines.push_back(c.points("points"));
    stroke.radius_mm = c.number("radius_mm");
    stroke.hardness = c.number("hardness");
    stroke.strength = c.number("strength");
    if (stroke.operation != fabric::BrushOperation::smooth) {
        if (!c.has("value")) {
            return c.fail("command.error.missing", "value");
        }
        stroke.value = c.number("value");
    }
    const auto reflected = [](const std::vector<Vec2>& line, Vec2 a, Vec2 b) {
        std::vector<Vec2> out;
        out.reserve(line.size());
        for (const Vec2 v : line) {
            out.push_back(reflect(v, a, b));
        }
        return out;
    };
    if (c.has("mirror_line")) {
        const std::vector<Vec2> axis = c.points("mirror_line");
        if (axis.size() != 2 || axis[0] == axis[1]) {
            return c.fail("command.error.bad_value", "mirror_line");
        }
        stroke.lines.push_back(reflected(stroke.lines[0], axis[0], axis[1]));
    }
    const std::optional<Symmetry> pair =
        c.has("partner") && c.boolean("partner") ? p->symmetry : std::nullopt;
    for (const Channel channel : channels_of(c)) {
        bool ok = fabric::paint_stroke(c.project, p->id, channel, stroke);
        if (ok && pair) {
            fabric::Stroke other = stroke;
            for (std::vector<Vec2>& line : other.lines) {
                line = reflected(line, pair->axis_start, pair->axis_end);
            }
            ok = fabric::paint_stroke(c.project, pair->partner, channel, other);
        }
        if (!ok) {
            return Message{"map.error.too_large", {}};
        }
    }
    return std::nullopt;
}

std::optional<Message> fill_map(const Call& c) {
    const Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const Path* region = nullptr;
    if (!region_of(c, *p, region)) {
        return c.fail("command.error.not_found", "region");
    }
    for (const Channel channel : channels_of(c)) {
        if (!fabric::paint_fill(c.project, p->id, channel, c.number("value"), region)) {
            return Message{"map.error.too_large", {}};
        }
    }
    return std::nullopt;
}

std::optional<Message> gradient_map(const Call& c) {
    const Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const Path* region = nullptr;
    if (!region_of(c, *p, region)) {
        return c.fail("command.error.not_found", "region");
    }
    if (c.point("from") == c.point("to")) {
        return c.fail("command.error.bad_value", "to");
    }
    for (const Channel channel : channels_of(c)) {
        if (!fabric::paint_gradient(c.project, p->id, channel, c.point("from"), c.point("to"),
                                    c.number("from_value"), c.number("to_value"), region)) {
            return Message{"map.error.too_large", {}};
        }
    }
    return std::nullopt;
}

std::optional<Message> clear_map(const Call& c) {
    const Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    const std::vector<Channel> channels = channels_of(c);
    std::erase_if(c.project.maps, [&](const PropertyMap& map) {
        return map.piece == p->id &&
               std::find(channels.begin(), channels.end(), map.channel) != channels.end();
    });
    return std::nullopt;
}

std::optional<Message> add_interfacing(const Call& c) {
    const Piece* p = piece_of(c);
    if (p == nullptr) {
        return c.fail("command.error.not_found", "piece");
    }
    Interfacing f;
    f.id = c.id("id");
    f.piece = p->id;
    const Path* region = nullptr;
    if (!region_of(c, *p, region)) {
        return c.fail("command.error.not_found", "region");
    }
    if (region != nullptr) {
        f.region = region->id;
    }
    for (const fabric::InterfacingPreset& preset : fabric::interfacing_presets()) {
        if (c.text("preset") == preset.id) {
            f.name = preset.name;
            f.values = preset.values;
        }
    }
    c.project.interfacing.push_back(std::move(f));
    return std::nullopt;
}

// Changes the name and values given, keeping the others.
std::optional<Message> set_interfacing(const Call& c) {
    const auto it = find_by_id(c.project.interfacing, c.id("interfacing"));
    if (it == c.project.interfacing.end()) {
        return c.fail("command.error.not_found", "interfacing");
    }
    if (c.has("name")) {
        it->name = c.text("name");
    }
    for (const fabric::InterfacingField& field : fabric::interfacing_fields()) {
        if (c.has(field.key)) {
            it->values.*field.value = c.number(field.key);
        }
    }
    return std::nullopt;
}

std::optional<Message> delete_interfacing(const Call& c) {
    const auto it = find_by_id(c.project.interfacing, c.id("interfacing"));
    if (it == c.project.interfacing.end()) {
        return c.fail("command.error.not_found", "interfacing");
    }
    c.project.interfacing.erase(it);
    return std::nullopt;
}

std::vector<Command> painting_commands() {
    const Arg piece{.name = "piece", .type = Type::uuid};
    std::vector<const char*> channel_choices;
    channel_choices.reserve(channel_names.size() + 1);
    for (const std::string_view name : channel_names) {
        channel_choices.push_back(name.data()); // string literals, so null-terminated
    }
    channel_choices.push_back(all_stiffness);
    const Arg channel{.name = "channel", .type = Type::choice, .choices = channel_choices};
    const Arg region{.name = "region", .type = Type::uuid, .required = false};
    const auto painted = [](const char* name) {
        return Arg{.name = name,
                   .type = Type::number,
                   .minimum = min_multiplier,
                   .maximum = max_multiplier};
    };
    const auto share = [](const char* name) {
        return Arg{.name = name, .type = Type::number, .minimum = 0.0, .maximum = 1.0};
    };
    Arg stroke_value = painted("value");
    stroke_value.required = false; // `smooth` takes none
    std::vector<const char*> presets;
    for (const fabric::InterfacingPreset& preset : fabric::interfacing_presets()) {
        presets.push_back(preset.id);
    }
    const Arg interfacing{.name = "interfacing", .type = Type::uuid};
    std::vector<Arg> set_args{interfacing, {.name = "name", .type = Type::text, .required = false}};
    for (const fabric::InterfacingField& field : fabric::interfacing_fields()) {
        set_args.push_back({.name = field.key,
                            .type = Type::number,
                            .required = false,
                            .minimum = field.minimum,
                            .maximum = field.maximum});
    }
    return {
        {"interfacing.add",
         {{.name = "id", .type = Type::new_uuid, .required = false},
          piece,
          region,
          {.name = "preset", .type = Type::choice, .choices = presets}},
         add_interfacing},
        {"interfacing.delete", {interfacing}, delete_interfacing},
        {"interfacing.set", set_args, set_interfacing},
        {"map.clear", {piece, channel}, clear_map},
        {"map.fill", {piece, channel, painted("value"), region}, fill_map},
        {"map.gradient",
         {piece,
          channel,
          {.name = "from", .type = Type::point},
          {.name = "to", .type = Type::point},
          painted("from_value"),
          painted("to_value"),
          region},
         gradient_map},
        {"map.stroke",
         {piece,
          channel,
          {.name = "operation", .type = Type::choice, .choices = names(brush_operations)},
          {.name = "points", .type = Type::points, .min_items = 1},
          {.name = "radius_mm", .type = Type::number, .minimum = 0.5, .maximum = 2000.0},
          share("hardness"),
          share("strength"),
          stroke_value,
          {.name = "mirror_line", .type = Type::points, .required = false, .min_items = 2},
          {.name = "partner", .type = Type::boolean, .required = false}},
         stroke_map},
    };
}

constexpr Choice<Quality> qualities[] = {
    {Quality::draft, "draft"}, {Quality::normal, "normal"}, {Quality::fine, "fine"}};
constexpr Choice<SolverChoice> solvers[] = {{SolverChoice::automatic, "auto"},
                                            {SolverChoice::cpu, "cpu"}};

// Replaces the simulation settings: the quality preset, the solver, and any overrides given
// (FR-SIM-02, 08, 11). An override left out takes the preset's value.
std::optional<Message> set_simulation(const Call& c) {
    Simulation sim;
    sim.quality = pick(qualities, c.text("quality"));
    sim.solver = pick(solvers, c.text("solver"));
    const auto number = [&c](const char* f) {
        return c.has(f) ? std::optional<double>(c.number(f)) : std::nullopt;
    };
    const auto integer = [&c](const char* f) {
        return c.has(f) ? std::optional<int>(c.integer(f)) : std::nullopt;
    };
    sim.overrides = {.particle_distance_mm = number("particle_distance_mm"),
                     .substeps = integer("substeps"),
                     .iterations = integer("iterations"),
                     .gravity_m_s2 = number("gravity_m_s2"),
                     .air_damping = number("air_damping"),
                     .global_damping = number("global_damping")};
    c.project.scene.simulation = sim;
    return std::nullopt;
}

Arg bounded(const char* name, Type type, double minimum, double maximum) {
    return {.name = name, .type = type, .required = false, .minimum = minimum, .maximum = maximum};
}

std::vector<Command> scene_commands() {
    const Arg piece{.name = "piece", .type = Type::uuid};
    const Arg id{.name = "id", .type = Type::new_uuid, .required = false};
    return {
        {"pin.add",
         {id,
          {.name = "at", .type = Type::cloth_point},
          {.name = "world_mm", .type = Type::point3, .required = false}},
         add_pin},
        {"pin.delete", {{.name = "pin", .type = Type::uuid}}, delete_pin},
        {"tack.add",
         {id, {.name = "a", .type = Type::cloth_point}, {.name = "b", .type = Type::tack_end}},
         add_tack},
        {"tack.delete", {{.name = "tack", .type = Type::uuid}}, delete_tack},
        {"piece.place",
         {piece,
          {.name = "position_mm", .type = Type::point3},
          rotation_arg(),
          {.name = "wrap_radius_mm",
           .type = Type::number,
           .required = false,
           .minimum = 0.0,
           .maximum = max_wrap_radius_mm,
           .exclusive = true},
          {.name = "bend_height_mm",
           .type = Type::number,
           .required = false,
           .minimum = -max_bend_mm,
           .maximum = max_bend_mm},
          {.name = "bend_radius_mm",
           .type = Type::number,
           .required = false,
           .minimum = 0.0,
           .maximum = max_bend_mm,
           .exclusive = true},
          {.name = "arrangement",
           .type = Type::choice,
           .required = false,
           .choices = name_choices(arrangement_names)},
          {.name = "layer",
           .type = Type::integer,
           .required = false,
           .minimum = 0.0,
           .maximum = max_layer}},
         place_piece},
        {"piece.freeze", {piece, {.name = "frozen", .type = Type::boolean}}, freeze_piece},
        {"scene.set_simulation",
         {{.name = "quality", .type = Type::choice, .choices = names(qualities)},
          {.name = "solver", .type = Type::choice, .choices = names(solvers)},
          bounded("particle_distance_mm", Type::number, mesh::min_particle_distance_mm,
                  mesh::max_particle_distance_mm),
          bounded("substeps", Type::integer, 1.0, max_substeps),
          bounded("iterations", Type::integer, 1.0, max_iterations),
          bounded("gravity_m_s2", Type::number, 0.0, max_gravity_m_s2),
          bounded("air_damping", Type::number, 0.0, max_air_damping),
          bounded("global_damping", Type::number, 0.0, max_global_damping_per_s)},
         set_simulation},
    };
}

// --- several commands as one -----------------------------------------------------------------

std::optional<Message> run_steps(const Call& c);

// --- the registry ----------------------------------------------------------------------------

std::size_t three(const json& /*args*/) {
    return 3;
}
std::size_t four(const json& /*args*/) {
    return 4;
}
std::size_t one_per_point(const json& args) {
    return args.at("points").size();
}

Arg piece_arg() {
    return {.name = "piece", .type = Type::uuid};
}
Arg new_id() {
    return {.name = "id", .type = Type::new_uuid, .required = false};
}
Arg node_ids(Count count) {
    return {.name = "node_ids", .type = Type::new_uuids, .required = false, .count = count};
}
Arg positive(const char* name) {
    return {.name = name,
            .type = Type::number,
            .minimum = 0.0,
            .maximum = max_coordinate,
            .exclusive = true};
}
Arg seam_allowance() {
    return {.name = "seam_allowance", .type = Type::number, .minimum = 0.0, .maximum = 100.0};
}

const std::vector<Command>& registry() {
    static const std::vector<Command> commands = [] {
        std::vector<Command> list{
            {"background.add",
             {new_id(),
              {.name = "image", .type = Type::text},
              {.name = "origin", .type = Type::point},
              positive("mm_per_pixel"),
              {.name = "rotation_degrees", .type = Type::number, .required = false},
              {.name = "opacity",
               .type = Type::number,
               .required = false,
               .minimum = 0.0,
               .maximum = 1.0}},
             add_background},
            {"background.delete", {{.name = "background", .type = Type::uuid}}, delete_background},
            {"background.set",
             {{.name = "background", .type = Type::uuid},
              {.name = "origin", .type = Type::point, .required = false},
              {.name = "mm_per_pixel",
               .type = Type::number,
               .required = false,
               .minimum = 0.0,
               .exclusive = true},
              {.name = "rotation_degrees", .type = Type::number, .required = false},
              {.name = "opacity",
               .type = Type::number,
               .required = false,
               .minimum = 0.0,
               .maximum = 1.0},
              {.name = "locked", .type = Type::boolean, .required = false},
              {.name = "visible", .type = Type::boolean, .required = false}},
             set_background},
            {"dart.add",
             {piece_arg(),
              new_id(),
              node_ids(three),
              {.name = "edge", .type = Type::uuid},
              {.name = "fraction",
               .type = Type::number,
               .minimum = 0.0,
               .maximum = 1.0,
               .exclusive = true},
              positive("width"),
              {.name = "apex", .type = Type::point}},
             add_dart},
            {"dart.delete", {piece_arg(), {.name = "dart", .type = Type::uuid}}, delete_dart},
            {"dart.set_width",
             {piece_arg(), {.name = "dart", .type = Type::uuid}, positive("width_mm")},
             set_dart_width},
            {"edge.set_length",
             {piece_arg(), {.name = "node", .type = Type::uuid}, positive("length")},
             set_edge_length},
            {"edge.set_seam_allowance",
             {piece_arg(), {.name = "edge", .type = Type::uuid}, seam_allowance()},
             set_edge_seam_allowance},
            // Fabrics (FR-FAB-02, FR-FAB-03).
            {"fabric.add", {new_id(), {.name = "fabric", .type = Type::fabric}}, add_fabric},
            {"fabric.add_preset",
             {new_id(),
              {.name = "preset", .type = Type::choice, .choices = preset_ids()},
              {.name = "name", .type = Type::text, .required = false}},
             add_preset_fabric},
            {"fabric.assign",
             {{.name = "pieces", .type = Type::uuids}, {.name = "fabric", .type = Type::uuid}},
             assign_fabric},
            {"fabric.clear_bias", {{.name = "fabric", .type = Type::uuid}}, clear_fabric_bias},
            {"fabric.delete", {{.name = "fabric", .type = Type::uuid}}, delete_fabric},
            {"fabric.measure",
             {{.name = "fabric", .type = Type::uuid},
              {.name = "date", .type = Type::text},
              {.name = "swatch", .type = Type::text},
              {.name = "readings", .type = Type::numbers, .choices = reading_names()}},
             measure_fabric},
            {"fabric.measure_by_photo",
             {{.name = "fabric", .type = Type::uuid},
              {.name = "date", .type = Type::text},
              {.name = "swatch", .type = Type::text},
              {.name = "image", .type = Type::text, .required = false},
              {.name = "estimate",
               .type = Type::numbers,
               .choices = {photo_values.begin(), photo_values.end()},
               .minimum = 0.0}},
             measure_fabric_by_photo},
            {"fabric.rename",
             {{.name = "fabric", .type = Type::uuid}, {.name = "name", .type = Type::text}},
             rename_fabric},
            {"fabric.set",
             {{.name = "fabric", .type = Type::uuid},
              {.name = "parameter", .type = Type::choice, .choices = fabric_parameter_names()},
              {.name = "value", .type = Type::number}},
             set_fabric_parameter},
            {"fabric.set_appearance", appearance_args(), set_fabric_appearance},
            {"fabric.unassign", {{.name = "pieces", .type = Type::uuids}}, unassign_fabric},
            {"fold.clear", {piece_arg()}, clear_fold},
            {"fold.set", {piece_arg(), {.name = "edge", .type = Type::uuid}}, set_fold},
            {"grainline.clear", {piece_arg()}, clear_grainline},
            {"grainline.set",
             {piece_arg(),
              {.name = "start", .type = Type::point},
              {.name = "end", .type = Type::point}},
             set_grainline},
            {"hole.add",
             {piece_arg(),
              new_id(),
              node_ids(one_per_point),
              {.name = "points", .type = Type::points, .min_items = 3}},
             add_hole},
            {"hole.delete", {piece_arg(), {.name = "hole", .type = Type::uuid}}, delete_hole},
            {"internal.add",
             {piece_arg(),
              new_id(),
              node_ids(one_per_point),
              {.name = "kind", .type = Type::choice, .choices = names(path_kinds)},
              {.name = "points", .type = Type::points, .min_items = 2}},
             add_internal},
            {"internal.delete",
             {piece_arg(), {.name = "internal", .type = Type::uuid}},
             delete_internal},
            {"node.delete", {piece_arg(), {.name = "node", .type = Type::uuid}}, delete_node},
            {"node.insert",
             {piece_arg(),
              new_id(),
              {.name = "node", .type = Type::uuid},
              {.name = "fraction",
               .type = Type::number,
               .minimum = 0.0,
               .maximum = 1.0,
               .exclusive = true}},
             insert_node},
            {"node.move",
             {piece_arg(),
              {.name = "node", .type = Type::uuid},
              {.name = "position", .type = Type::point}},
             move_node},
            {"notch.add",
             {piece_arg(),
              new_id(),
              {.name = "edge", .type = Type::uuid},
              {.name = "fraction", .type = Type::number, .minimum = 0.0, .maximum = 1.0},
              {.name = "kind", .type = Type::choice, .choices = names(notch_kinds)}},
             add_notch},
            {"block.add",
             {{.name = "kind", .type = Type::choice, .choices = names(block_kinds)},
              new_id(),
              {.name = "front", .type = Type::text, .required = false},
              {.name = "back", .type = Type::text, .required = false},
              {.name = "sleeve", .type = Type::text, .required = false}},
             add_block},
            {"notch.delete", {piece_arg(), {.name = "notch", .type = Type::uuid}}, delete_notch},
            {"notch.move",
             {piece_arg(),
              {.name = "notch", .type = Type::uuid},
              {.name = "edge", .type = Type::uuid},
              {.name = "fraction", .type = Type::number, .minimum = 0.0, .maximum = 1.0}},
             move_notch},
            {"piece.create_circle",
             {new_id(),
              node_ids(four),
              {.name = "name", .type = Type::text},
              {.name = "centre", .type = Type::point},
              positive("radius")},
             create_circle},
            {"piece.create_polygon",
             {new_id(),
              node_ids(one_per_point),
              {.name = "name", .type = Type::text},
              {.name = "points", .type = Type::points, .min_items = 3}},
             create_polygon},
            {"piece.create_rectangle",
             {new_id(),
              node_ids(four),
              {.name = "name", .type = Type::text},
              {.name = "origin", .type = Type::point},
              positive("width"),
              positive("height")},
             create_rectangle},
            {"piece.delete", {piece_arg()}, delete_piece},
            {"piece.mirror",
             {piece_arg(),
              new_id(),
              {.name = "axis_start", .type = Type::point},
              {.name = "axis_end", .type = Type::point},
              {.name = "linked", .type = Type::boolean}},
             mirror_piece},
            {"pattern.add",
             {{.name = "pieces", .type = Type::objects, .min_items = 1},
              {.name = "seams", .type = Type::objects, .required = false},
              {.name = "backgrounds", .type = Type::objects, .required = false}},
             add_pattern},
            {"piece.move", {piece_arg(), {.name = "offset", .type = Type::point}}, move_piece},
            {"piece.rotate",
             {piece_arg(),
              {.name = "centre", .type = Type::point},
              {.name = "degrees", .type = Type::number}},
             rotate_piece},
            {"piece.set_name", {piece_arg(), {.name = "name", .type = Type::text}}, set_piece_name},
            {"piece.set_quantity",
             {piece_arg(),
              {.name = "quantity", .type = Type::integer, .minimum = 1.0, .maximum = 1000.0}},
             set_piece_quantity},
            {"piece.set_seam_allowance", {piece_arg(), seam_allowance()}, set_piece_seam_allowance},
            {"piece.unfold", {piece_arg(), new_id()}, unfold_piece},
            {"piece.unlink", {piece_arg()}, unlink_piece},
            {"print.reset", {piece_arg()}, reset_print},
            {"print.set",
             {piece_arg(),
              {.name = "offset_mm", .type = Type::point, .required = false},
              {.name = "rotation_degrees", .type = Type::number, .required = false},
              {.name = "scale",
               .type = Type::number,
               .required = false,
               .minimum = min_print_scale,
               .maximum = max_print_scale}},
             set_print},
            {"point.add",
             {piece_arg(),
              new_id(),
              {.name = "position", .type = Type::point},
              {.name = "kind", .type = Type::choice, .choices = names(point_kinds)}},
             add_point},
            {"point.delete", {piece_arg(), {.name = "point", .type = Type::uuid}}, delete_point},
            {"point.move",
             {piece_arg(),
              {.name = "point", .type = Type::uuid},
              {.name = "position", .type = Type::point}},
             move_point},
            {"pattern.steps", {{.name = "steps", .type = Type::steps}}, run_steps},
            {"sample.add",
             {new_id(),
              {.name = "sample",
               .type = Type::choice,
               .choices = {sample_ids().begin(), sample_ids().end()}}},
             add_sample},
            {"segment.set_handles",
             {piece_arg(),
              {.name = "node", .type = Type::uuid},
              {.name = "handle_out", .type = Type::point},
              {.name = "handle_in", .type = Type::point}},
             set_segment_handles},
            {"segment.set_kind",
             {piece_arg(),
              {.name = "node", .type = Type::uuid},
              {.name = "kind", .type = Type::choice, .choices = names(segment_kinds)}},
             set_segment_kind},
        };
        for (Command& c : seam_commands()) {
            list.push_back(std::move(c));
        }
        for (Command& c : scene_commands()) {
            list.push_back(std::move(c));
        }
        for (Command& c : body_commands()) {
            list.push_back(std::move(c));
        }
        for (Command& c : motion_commands()) {
            list.push_back(std::move(c));
        }
        for (Command& c : construction_commands()) {
            list.push_back(std::move(c));
        }
        for (Command& c : drafting_commands()) {
            list.push_back(std::move(c));
        }
        for (Command& c : painting_commands()) {
            list.push_back(std::move(c));
        }
        std::sort(list.begin(), list.end(), [](const Command& a, const Command& b) {
            return std::string_view(a.name) < std::string_view(b.name);
        });
        return list;
    }();
    return commands;
}

const Command* find_command(std::string_view name) {
    for (const Command& c : registry()) {
        if (name == c.name) {
            return &c;
        }
    }
    return nullptr;
}

// Leaves the project as if the steps were run one by one; the first that fails ends it.
std::optional<Message> run_steps(const Call& c) {
    for (const json& step : c.args.at("steps")) {
        const Command& inner = *find_command(step.at("command").get<std::string>());
        const Call call{inner.name, step.at("arguments"), c.project, c.before};
        if (std::optional<Message> failed = inner.run(call)) {
            return failed;
        }
        sync_symmetry(c.before, c.project);
        prune_references(c.before, c.project);
        if (std::optional<Message> invalid = validate(c.project)) {
            return invalid;
        }
        c.before = c.project;
    }
    return std::nullopt;
}

// --- argument checking and schemas -----------------------------------------------------------

bool finite_coordinate(const json& v) {
    return v.is_number() && std::isfinite(v.get<double>()) &&
           std::abs(v.get<double>()) <= max_coordinate;
}

bool is_point(const json& v) {
    return v.is_array() && v.size() == 2 && finite_coordinate(v[0]) && finite_coordinate(v[1]);
}

bool is_uuid(const json& v) {
    if (!v.is_string()) {
        return false;
    }
    const std::optional<Uuid> id = Uuid::parse(v.get<std::string>());
    return id && !id->is_nil();
}

// An edge point: {edge, fraction}, the fraction in [0, 1) for a run's start (`from`) and in
// (0, 1] for its end.
bool is_edge_point(const json& v, bool from) {
    if (!v.is_object() || v.size() != 2 || !v.contains("edge") || !v.contains("fraction") ||
        !is_uuid(v["edge"]) || !v["fraction"].is_number()) {
        return false;
    }
    const double f = v["fraction"].get<double>();
    return from ? (f >= 0.0 && f < 1.0) : (f > 0.0 && f <= 1.0);
}

bool is_run(const json& v) {
    if (!v.is_object() || !v.contains("piece") || !v.contains("from") || !v.contains("to")) {
        return false;
    }
    for (const auto& [key, value] : v.items()) {
        if (key != "piece" && key != "from" && key != "to" &&
            !(key == "reversed" && value.is_boolean())) {
            return false;
        }
    }
    return is_uuid(v["piece"]) && is_edge_point(v["from"], true) && is_edge_point(v["to"], false);
}

bool is_point3(const json& v) {
    return v.is_array() && v.size() == 3 && finite_coordinate(v[0]) && finite_coordinate(v[1]) &&
           finite_coordinate(v[2]);
}

bool is_cloth_point(const json& v) {
    return v.is_object() && v.size() == 2 && v.contains("piece") && v.contains("point_mm") &&
           is_uuid(v["piece"]) && is_point(v["point_mm"]);
}

bool in_range(const Arg& a, double v) {
    if (a.minimum && (a.exclusive ? v <= *a.minimum : v < *a.minimum)) {
        return false;
    }
    return !a.maximum || (a.exclusive ? v < *a.maximum : v <= *a.maximum);
}

// Checks one present argument: "" if it is fine, else the message key.
const char* check_value(const Arg& a, const json& v, const json& args) {
    switch (a.type) {
    case Type::uuid:
    case Type::new_uuid:
        return is_uuid(v)
                   ? ""
                   : (v.is_string() ? "command.error.bad_value" : "command.error.wrong_type");
    case Type::uuids:
        if (!v.is_array()) {
            return "command.error.wrong_type";
        }
        return !v.empty() && v.size() <= max_points && std::all_of(v.begin(), v.end(), is_uuid)
                   ? ""
                   : "command.error.bad_value";
    case Type::new_uuids: {
        if (!v.is_array()) {
            return "command.error.wrong_type";
        }
        if (v.size() != a.count(args) || !std::all_of(v.begin(), v.end(), is_uuid)) {
            return "command.error.bad_value";
        }
        return "";
    }
    case Type::number:
        if (!v.is_number()) {
            return "command.error.wrong_type";
        }
        return std::isfinite(v.get<double>()) && in_range(a, v.get<double>())
                   ? ""
                   : "command.error.bad_value";
    case Type::integer:
        if (!v.is_number_integer()) {
            return "command.error.wrong_type";
        }
        return in_range(a, v.get<double>()) ? "" : "command.error.bad_value";
    case Type::text:
        return v.is_string() ? "" : "command.error.wrong_type";
    case Type::point:
        if (!v.is_array()) {
            return "command.error.wrong_type";
        }
        return is_point(v) ? "" : "command.error.bad_value";
    case Type::points:
        if (!v.is_array()) {
            return "command.error.wrong_type";
        }
        if (v.size() < a.min_items || v.size() > max_points ||
            !std::all_of(v.begin(), v.end(), is_point)) {
            return "command.error.bad_value";
        }
        return "";
    case Type::boolean:
        return v.is_boolean() ? "" : "command.error.wrong_type";
    case Type::runs:
        if (!v.is_array()) {
            return "command.error.wrong_type";
        }
        if (v.size() < a.min_items || v.size() > max_runs ||
            !std::all_of(v.begin(), v.end(), is_run)) {
            return "command.error.bad_value";
        }
        return "";
    case Type::choice:
        if (!v.is_string()) {
            return "command.error.wrong_type";
        }
        return std::any_of(a.choices.begin(), a.choices.end(),
                           [&v](const char* c) { return v.get<std::string>() == c; })
                   ? ""
                   : "command.error.bad_value";
    case Type::objects:
        if (!v.is_array()) {
            return "command.error.wrong_type";
        }
        return v.size() >= a.min_items &&
                       std::ranges::all_of(v, [](const json& o) { return o.is_object(); })
                   ? ""
                   : "command.error.bad_value";
    case Type::fabric:
        return v.is_object() ? "" : "command.error.wrong_type";
    case Type::point3:
        if (!v.is_array()) {
            return "command.error.wrong_type";
        }
        return is_point3(v) &&
                       std::all_of(v.begin(), v.end(),
                                   [&a](const json& x) { return in_range(a, x.get<double>()); })
                   ? ""
                   : "command.error.bad_value";
    case Type::cloth_point:
        if (!v.is_object()) {
            return "command.error.wrong_type";
        }
        return is_cloth_point(v) ? "" : "command.error.bad_value";
    case Type::tack_end:
        if (!v.is_object()) {
            return "command.error.wrong_type";
        }
        return is_cloth_point(v) ||
                       (v.size() == 1 && v.contains("body_mm") && is_point3(v["body_mm"]))
                   ? ""
                   : "command.error.bad_value";
    case Type::run:
        if (!v.is_object()) {
            return "command.error.wrong_type";
        }
        return is_run(v) ? "" : "command.error.bad_value";
    case Type::edge_point:
        if (!v.is_object()) {
            return "command.error.wrong_type";
        }
        return is_edge_point(v, true) ? "" : "command.error.bad_value";
    case Type::numbers:
        if (!v.is_object()) {
            return "command.error.wrong_type";
        }
        for (const auto& [name, value] : v.items()) {
            if (!value.is_number()) {
                return "command.error.wrong_type";
            }
            if (!std::isfinite(value.get<double>()) || !in_range(a, value.get<double>()) ||
                std::none_of(a.choices.begin(), a.choices.end(),
                             [&name](const char* c) { return name == c; })) {
                return "command.error.bad_value";
            }
        }
        return "";
    case Type::texts:
        if (!v.is_object()) {
            return "command.error.wrong_type";
        }
        for (const auto& [name, value] : v.items()) {
            if (!value.is_string()) {
                return "command.error.wrong_type";
            }
            if (std::ranges::none_of(a.choices, [&name](const char* c) { return name == c; })) {
                return "command.error.bad_value";
            }
        }
        return "";
    case Type::steps: // check_steps()
        break;
    }
    return "command.error.wrong_type";
}

// Checks `args` against the command and fills in UUIDs for new objects. New-UUID lists come
// last, because their length depends on the other arguments.
std::optional<Message> check_args(const Command& cmd, json& args, UuidSource& ids);

// Each step is a command like any other, except one that runs steps itself. Its arguments are
// checked, and its new UUIDs filled in, as if it was run alone.
std::optional<Message> check_steps(const Command& cmd, const Arg& arg, json& steps,
                                   UuidSource& ids) {
    const Message malformed{"command.error.wrong_type",
                            {{"command", cmd.name}, {"field", arg.name}}};
    if (!steps.is_array() || steps.empty() || steps.size() > max_steps) {
        return malformed;
    }
    for (json& step : steps) {
        if (!step.is_object() || step.size() != 2 || !step.contains("command") ||
            !step["command"].is_string() || !step.contains("arguments")) {
            return malformed;
        }
        const std::string name = step["command"].get<std::string>();
        const Command* const inner = find_command(name);
        if (inner == nullptr || inner == &cmd) {
            return Message{"command.error.unknown", {{"command", name}}};
        }
        if (std::optional<Message> bad = check_args(*inner, step["arguments"], ids)) {
            return bad;
        }
    }
    return std::nullopt;
}

std::optional<Message> check_args(const Command& cmd, json& args, UuidSource& ids) {
    const auto fail = [&cmd](const char* key, std::string_view field) {
        return Message{key, {{"command", cmd.name}, {"field", std::string(field)}}};
    };
    if (!args.is_object()) {
        return fail("command.error.wrong_type", "");
    }
    for (const auto& [key, value] : args.items()) {
        if (std::none_of(cmd.args.begin(), cmd.args.end(),
                         [&key](const Arg& a) { return key == a.name; })) {
            return fail("command.error.unknown_field", key);
        }
    }
    for (const bool lists : {false, true}) {
        for (const Arg& a : cmd.args) {
            if ((a.type == Type::new_uuids) != lists) {
                continue;
            }
            if (!args.contains(a.name)) {
                if (a.type == Type::new_uuid) {
                    args[a.name] = ids.next().to_string();
                } else if (a.type == Type::new_uuids) {
                    json list = json::array();
                    for (std::size_t i = 0; i < a.count(args); ++i) {
                        list.push_back(ids.next().to_string());
                    }
                    args[a.name] = std::move(list);
                } else if (a.required) {
                    return fail("command.error.missing", a.name);
                }
                continue;
            }
            if (a.type == Type::steps) {
                if (std::optional<Message> bad = check_steps(cmd, a, args[a.name], ids)) {
                    return bad;
                }
                continue;
            }
            const char* problem = check_value(a, args[a.name], args);
            if (*problem != '\0') {
                return fail(problem, a.name);
            }
        }
    }
    return std::nullopt;
}

json uuid_schema() {
    return {{"type", "string"}, {"format", "uuid"}};
}
json point_schema() {
    return {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 2}, {"maxItems", 2}};
}

// A fabric as in project.json without its id (docs/formats/fabric.md).
json fabric_schema() {
    const auto number = [](double minimum, double maximum) {
        return json{{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}};
    };
    json parameters = json::object();
    json required = json::array();
    for (const fabric::ParameterInfo& p : fabric::parameter_table()) {
        parameters[p.key] = number(p.minimum, p.maximum);
        required.push_back(p.key);
    }
    parameters[fabric::bias_key] = number(fabric::min_bending_un_m, fabric::max_bending_un_m);
    const json test{{"type", "object"},
                    {"properties",
                     {{"date", {{"type", "string"}, {"format", "date"}}},
                      {"swatch", {{"type", "string"}, {"minLength", 1}}}}},
                    {"required", {"date", "swatch"}},
                    {"additionalProperties", false}};
    json measured = json::object();
    for (const char* key : fabric_parameter_names()) {
        measured[key] = test;
    }
    json look = json::object();
    json look_required = json::array();
    for (const fabric::AppearanceNumber& n : fabric::appearance_numbers()) {
        look[n.key] = number(n.minimum, n.maximum);
        look_required.push_back(n.key);
    }
    for (const char* colour : {"back", "front", "sheen"}) {
        look[colour] = {
            {"type", "array"}, {"items", number(0.0, 1.0)}, {"minItems", 3}, {"maxItems", 3}};
        look_required.push_back(colour);
    }
    for (const char* image : {"normal_map", "texture"}) {
        look[image] = {{"type", "string"}, {"minLength", 1}};
    }
    return {{"type", "object"},
            {"properties",
             {{"name", {{"type", "string"}, {"minLength", 1}}},
              {"appearance",
               {{"type", "object"},
                {"properties", std::move(look)},
                {"required", std::move(look_required)},
                {"additionalProperties", false}}},
              {"measured",
               {{"type", "object"},
                {"properties", std::move(measured)},
                {"additionalProperties", false}}},
              {"parameters",
               {{"type", "object"},
                {"properties", std::move(parameters)},
                {"required", std::move(required)},
                {"additionalProperties", false}}}}},
            {"required", {"name", "measured", "parameters"}},
            {"additionalProperties", false}};
}

json edge_point_schema(bool from) {
    json fraction{{"type", "number"}};
    if (from) {
        fraction["minimum"] = 0.0;
        fraction["exclusiveMaximum"] = 1.0;
    } else {
        fraction["exclusiveMinimum"] = 0.0;
        fraction["maximum"] = 1.0;
    }
    return {{"type", "object"},
            {"properties", {{"edge", uuid_schema()}, {"fraction", std::move(fraction)}}},
            {"required", {"edge", "fraction"}},
            {"additionalProperties", false}};
}

json run_schema() {
    return {{"type", "object"},
            {"properties",
             {{"piece", uuid_schema()},
              {"from", edge_point_schema(true)},
              {"to", edge_point_schema(false)},
              {"reversed", {{"type", "boolean"}}}}},
            {"required", {"piece", "from", "to"}},
            {"additionalProperties", false}};
}

json point3_schema() {
    return {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3}};
}

json cloth_point_schema() {
    return {{"type", "object"},
            {"properties", {{"piece", uuid_schema()}, {"point_mm", point_schema()}}},
            {"required", {"piece", "point_mm"}},
            {"additionalProperties", false}};
}

json arg_schema(const Arg& a) {
    json s;
    switch (a.type) {
    case Type::uuid:
    case Type::new_uuid:
        s = uuid_schema();
        break;
    case Type::uuids:
        s = {
            {"type", "array"}, {"items", uuid_schema()}, {"minItems", 1}, {"maxItems", max_points}};
        break;
    case Type::new_uuids:
        s = {{"type", "array"}, {"items", uuid_schema()}};
        break;
    case Type::number:
    case Type::integer:
        s = {{"type", a.type == Type::number ? "number" : "integer"}};
        if (a.minimum) {
            s[a.exclusive ? "exclusiveMinimum" : "minimum"] = *a.minimum;
        }
        if (a.maximum) {
            s[a.exclusive ? "exclusiveMaximum" : "maximum"] = *a.maximum;
        }
        break;
    case Type::text:
        s = {{"type", "string"}};
        break;
    case Type::point:
        s = point_schema();
        break;
    case Type::points:
        s = {{"type", "array"},
             {"items", point_schema()},
             {"minItems", a.min_items},
             {"maxItems", max_points}};
        break;
    case Type::boolean:
        s = {{"type", "boolean"}};
        break;
    case Type::runs:
        s = {{"type", "array"},
             {"items", run_schema()},
             {"minItems", a.min_items},
             {"maxItems", max_runs}};
        break;
    case Type::choice:
        s = {{"type", "string"}, {"enum", a.choices}};
        break;
    case Type::objects:
        s = {{"type", "array"},
             {"items", {{"type", "object"}}},
             {"minItems", a.min_items},
             {"description", "Objects as in project.json (docs/formats/project.md)."}};
        break;
    case Type::fabric:
        s = fabric_schema();
        break;
    case Type::point3:
        s = point3_schema();
        if (a.minimum) {
            s["items"]["minimum"] = *a.minimum;
        }
        if (a.maximum) {
            s["items"]["maximum"] = *a.maximum;
        }
        break;
    case Type::cloth_point:
        s = cloth_point_schema();
        break;
    case Type::run:
        s = run_schema();
        break;
    case Type::edge_point:
        s = edge_point_schema(true);
        break;
    case Type::numbers: {
        json value{{"type", "number"}};
        if (a.minimum) {
            value["minimum"] = *a.minimum;
        }
        if (a.maximum) {
            value["maximum"] = *a.maximum;
        }
        s = {{"type", "object"},
             {"propertyNames", {{"enum", a.choices}}},
             {"additionalProperties", std::move(value)}};
        break;
    }
    case Type::steps:
        s = {{"type", "array"},
             {"items",
              {{"type", "object"},
               {"properties",
                {{"command", {{"type", "string"}}}, {"arguments", {{"type", "object"}}}}},
               {"required", {"command", "arguments"}},
               {"additionalProperties", false}}},
             {"minItems", 1},
             {"maxItems", max_steps},
             {"description", "Commands run in turn, as one step of the history."}};
        break;
    case Type::texts:
        s = {{"type", "object"},
             {"propertyNames", {{"enum", a.choices}}},
             {"additionalProperties", {{"type", "string"}, {"minLength", 1}}}};
        break;
    case Type::tack_end:
        s = {{"oneOf",
              {cloth_point_schema(),
               {{"type", "object"},
                {"properties", {{"body_mm", point3_schema()}}},
                {"required", {"body_mm"}},
                {"additionalProperties", false}}}}};
        break;
    }
    return s;
}

} // namespace

std::vector<CommandInfo> list_commands() {
    std::vector<CommandInfo> out;
    for (const Command& cmd : registry()) {
        json properties = json::object();
        json required = json::array();
        for (const Arg& a : cmd.args) {
            properties[a.name] = arg_schema(a);
            if (a.required) {
                required.push_back(a.name);
            }
        }
        const json schema{{"$schema", "https://json-schema.org/draft/2020-12/schema"},
                          {"title", cmd.name},
                          {"type", "object"},
                          {"properties", std::move(properties)},
                          {"required", std::move(required)},
                          {"additionalProperties", false}};
        out.push_back({cmd.name, schema.dump()});
    }
    return out;
}

namespace {

// What a snapshot holds besides its pieces, roughly.
std::size_t footprint_rest(const Project& p) {
    std::size_t bytes = p.backgrounds.size() * sizeof(Background) +
                        p.fabrics.size() * sizeof(ProjectFabric) +
                        p.assignments.size() * 2 * sizeof(Uuid);
    for (const Seam& seam : p.seams) {
        bytes += sizeof(Seam) + (seam.a.size() + seam.b.size()) * sizeof(SeamRun);
    }
    const Body& body = p.scene.body;
    bytes += p.pins.size() * sizeof(Pin) + p.tacks.size() * sizeof(Tack) + sizeof(Scene) +
             p.scene.placements.size() * sizeof(Placement) + body.file.size() +
             (body.parameters.size() + body.measurements.size()) * 64 +
             p.scene.frozen.size() * sizeof(Uuid) + p.elastics.size() * sizeof(Elastic) +
             p.maps.size() * sizeof(PropertyMap) + p.interfacing.size() * sizeof(Interfacing) +
             p.prints.size() * sizeof(Print) + p.motion.steps.size() * sizeof(MotionStep);
    for (const Recording& r : p.motion.recordings) {
        bytes += sizeof(Recording) + r.bones.size() * 128;
    }
    return bytes;
}

// The memory a piece's copy takes, roughly: enough to keep the history within its budget.
std::size_t footprint(const Piece& p) {
    std::size_t bytes = sizeof(Piece) + p.name.size() + p.outline.size() * sizeof(Node) +
                        p.points.size() * sizeof(InternalPoint) + p.notches.size() * sizeof(Notch) +
                        p.darts.size() * sizeof(Dart);
    for (const Hole& h : p.holes) {
        bytes += sizeof(Hole) + h.nodes.size() * sizeof(Node);
    }
    for (const Path& path : p.internals) {
        bytes += sizeof(Path) + path.nodes.size() * sizeof(Node);
    }
    return bytes;
}

} // namespace

Document::Snapshot Document::share(const Project& project, const Snapshot& previous,
                                   std::size_t& added) {
    std::map<Uuid, const std::shared_ptr<const Piece>*> before;
    for (const std::shared_ptr<const Piece>& p : previous.pieces) {
        before.emplace(p->id, &p);
    }
    Snapshot out;
    out.backgrounds = project.backgrounds;
    out.seams = project.seams;
    out.fabrics = project.fabrics;
    out.assignments = project.assignments;
    out.pins = project.pins;
    out.tacks = project.tacks;
    out.scene = project.scene;
    out.elastics = project.elastics;
    out.maps = project.maps;
    out.interfacing = project.interfacing;
    out.prints = project.prints;
    out.motion = project.motion;
    added += footprint_rest(project);
    for (const PropertyMap& map : project.maps) {
        const bool held = std::any_of(
            previous.maps.begin(), previous.maps.end(),
            [&map](const PropertyMap& earlier) { return earlier.texels == map.texels; });
        if (!held) {
            added += map.texels->values.size() * sizeof(std::uint16_t);
        }
    }
    out.pieces.reserve(project.pieces.size());
    for (const Piece& piece : project.pieces) {
        const auto it = before.find(piece.id);
        if (it != before.end() && **it->second == piece) {
            out.pieces.push_back(*it->second);
        } else {
            out.pieces.push_back(std::make_shared<const Piece>(piece));
            added += footprint(piece);
        }
    }
    return out;
}

Project Document::restore(const Snapshot& snapshot) {
    Project p;
    p.pieces.reserve(snapshot.pieces.size());
    for (const std::shared_ptr<const Piece>& piece : snapshot.pieces) {
        p.pieces.push_back(*piece);
    }
    p.backgrounds = snapshot.backgrounds;
    p.seams = snapshot.seams;
    p.fabrics = snapshot.fabrics;
    p.assignments = snapshot.assignments;
    p.pins = snapshot.pins;
    p.tacks = snapshot.tacks;
    p.scene = snapshot.scene;
    p.elastics = snapshot.elastics;
    p.maps = snapshot.maps;
    p.interfacing = snapshot.interfacing;
    p.prints = snapshot.prints;
    p.motion = snapshot.motion;
    return p;
}

void Document::replace_project(Project next) {
    replaced_.at(next_replaced_) = std::exchange(project_, std::move(next));
    next_replaced_ = (next_replaced_ + 1) % kept_projects;
}

Document::Document(Project project, UuidSource ids, std::size_t history_budget)
    : project_(std::move(project)), ids_(ids), history_budget_(history_budget) {
    std::size_t ignored = 0;
    base_ = share(project_, {}, ignored);
}

std::optional<Message> Document::run(std::string_view name, std::string_view args_json) {
    const Command* cmd = find_command(name);
    if (cmd == nullptr) {
        return Message{"command.error.unknown", {{"command", std::string(name)}}};
    }
    json args = json::parse(args_json.begin(), args_json.end(), nullptr, false);
    if (args.is_discarded()) {
        return Message{"command.error.not_json", {{"command", cmd->name}}};
    }
    UuidSource ids = ids_; // consumed only if the command succeeds
    if (std::optional<Message> bad = check_args(*cmd, args, ids)) {
        return bad;
    }
    Project next = project_;
    Project before = project_;
    const Call call{cmd->name, args, next, before};
    if (std::optional<Message> failed = cmd->run(call)) {
        return failed;
    }
    sync_symmetry(before, next);
    prune_references(before, next);
    if (std::optional<Message> invalid = validate(next)) {
        return invalid;
    }
    for (std::size_t i = position_; i < history_.size(); ++i) {
        history_bytes_ -= history_[i].bytes; // the steps that could have been redone
    }
    history_.resize(position_);
    std::size_t added = 0;
    Snapshot after = share(next, position_ == 0 ? base_ : history_.back().after, added);
    history_.push_back({{cmd->name, args.dump()}, std::move(after), added});
    history_bytes_ += added;
    replace_project(std::move(next));
    ids_ = ids;
    ++position_;
    // Over budget: forget the oldest steps, keeping the one just run.
    while (history_bytes_ > history_budget_ && history_.size() > 1) {
        history_bytes_ -= history_.front().bytes;
        base_ = std::move(history_.front().after);
        history_.erase(history_.begin());
        --position_;
    }
    return std::nullopt;
}

bool Document::undo() {
    if (!can_undo()) {
        return false;
    }
    --position_;
    replace_project(restore(position_ == 0 ? base_ : history_[position_ - 1].after));
    return true;
}

bool Document::redo() {
    if (!can_redo()) {
        return false;
    }
    replace_project(restore(history_[position_].after));
    ++position_;
    return true;
}

std::vector<CommandRecord> Document::history() const {
    std::vector<CommandRecord> out;
    out.reserve(history_.size());
    for (const Entry& e : history_) {
        out.push_back(e.record);
    }
    return out;
}

} // namespace fuail::pattern
