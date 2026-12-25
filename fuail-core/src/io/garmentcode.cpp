#include <fuail/core/garmentcode.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/svg.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <numbers>
#include <string>
#include <utility>

namespace fuail::pattern {

namespace {

using nlohmann::json;

constexpr std::size_t most_panels = 2000;
constexpr std::size_t most_edges = 1000; // of one panel
constexpr double most_mm = 1e6;          // from the origin, as the other importers

const json* member(const json& object, const char* name) {
    if (!object.is_object()) {
        return nullptr;
    }
    const auto it = object.find(name);
    return it == object.end() ? nullptr : &*it;
}

std::optional<Vec2> point(const json* at) {
    if (at == nullptr || !at->is_array() || at->size() != 2 || !(*at)[0].is_number() ||
        !(*at)[1].is_number()) {
        return std::nullopt;
    }
    const Vec2 out{(*at)[0].get<double>(), (*at)[1].get<double>()};
    return std::isfinite(out.x) && std::isfinite(out.y) ? std::optional(out) : std::nullopt;
}

double distance(Vec2 a, Vec2 b) {
    return std::hypot(b.x - a.x, b.y - a.y);
}

std::optional<std::size_t> index(const json* at) {
    return at != nullptr && at->is_number_unsigned() ? std::optional(at->get<std::size_t>())
                                                     : std::nullopt;
}

// A circular arc from a to b as cubics of at most an eighth of a turn each, which keep within
// 5e-6 radii of it. `right`: it bulges to the right of the way from a to b.
std::vector<Cubic> arc(Vec2 a, Vec2 b, double radius, bool large, bool right) {
    const Vec2 chord = b - a;
    const double half = 0.5 * std::hypot(chord.x, chord.y);
    const double r = std::max(std::abs(radius), half); // too small a radius: half a circle
    const double way = right ? 1.0 : -1.0;             // anticlockwise, or clockwise
    // The centre is to the left of an anticlockwise arc of less than half a turn.
    const double off = std::sqrt(std::max(0.0, r * r - half * half)) * (large ? -way : way);
    const Vec2 left{-chord.y / (2.0 * half), chord.x / (2.0 * half)};
    const Vec2 centre = a + 0.5 * chord + off * left;
    const double small_turn = 2.0 * std::asin(std::min(1.0, half / r));
    const double turn = way * (large ? 2.0 * std::numbers::pi - small_turn : small_turn);
    const auto count = static_cast<std::size_t>(
        std::clamp(std::ceil(std::abs(turn) / (0.25 * std::numbers::pi)), 1.0, 8.0));
    const double step = turn / static_cast<double>(count);
    const double reach = 4.0 / 3.0 * std::tan(0.25 * step);
    const double start = std::atan2(a.y - centre.y, a.x - centre.x);
    const auto on = [&](double angle) {
        return Vec2{centre.x + r * std::cos(angle), centre.y + r * std::sin(angle)};
    };
    const auto along = [&](double angle) {
        return Vec2{-r * std::sin(angle) * reach, r * std::cos(angle) * reach};
    };
    std::vector<Cubic> out;
    for (std::size_t i = 0; i < count; ++i) {
        const double from = start + static_cast<double>(i) * step;
        const Vec2 p = i == 0 ? a : on(from);
        const Vec2 q = i + 1 == count ? b : on(from + step);
        out.push_back({p, p + along(from), q - along(from + step), q});
    }
    return out;
}

// The segments of an edge from a to b: one straight line (empty) or cubics. Nullopt if the curve
// is not one this reads.
std::optional<std::vector<Cubic>> curve(const json* curvature, Vec2 a, Vec2 b, bool relative) {
    if (curvature == nullptr || curvature->is_null()) {
        return std::vector<Cubic>{};
    }
    const auto control = [&](const json* at) -> std::optional<Vec2> {
        const std::optional<Vec2> c = point(at);
        if (!c || !relative) {
            return c;
        }
        // Shares of the edge's length, along it and to its left.
        const Vec2 e = b - a;
        return Vec2{a.x + c->x * e.x - c->y * e.y, a.y + c->x * e.y + c->y * e.x};
    };
    const auto quadratic = [&](const json* at) -> std::optional<std::vector<Cubic>> {
        const std::optional<Vec2> c = control(at);
        if (!c) {
            return std::nullopt;
        }
        return std::vector{Cubic{a, a + (2.0 / 3.0) * (*c - a), b + (2.0 / 3.0) * (*c - b), b}};
    };
    if (curvature->is_array()) { // the older form
        return quadratic(curvature);
    }
    const json* type = member(*curvature, "type");
    const json* params = member(*curvature, "params");
    if (type == nullptr || !type->is_string() || params == nullptr || !params->is_array()) {
        return std::nullopt;
    }
    if (*type == "quadratic" && params->size() == 1) {
        return quadratic(&(*params)[0]);
    }
    if (*type == "cubic" && params->size() == 2) {
        const std::optional<Vec2> c1 = control(&(*params)[0]);
        const std::optional<Vec2> c2 = control(&(*params)[1]);
        if (!c1 || !c2) {
            return std::nullopt;
        }
        return std::vector{Cubic{a, *c1, *c2, b}};
    }
    if (*type == "circle" && params->size() == 3) {
        const auto flag = [&](std::size_t i) {
            const json& f = (*params)[i];
            return f.is_boolean() ? f.get<bool>() : f.is_number() && f.get<double>() != 0.0;
        };
        if (!(*params)[0].is_number() || !std::isfinite((*params)[0].get<double>()) ||
            distance(a, b) == 0.0) {
            return std::nullopt;
        }
        return arc(a, b, (*params)[0].get<double>(), flag(1), flag(2));
    }
    return std::nullopt;
}

// A panel read as a piece, and which nodes of its outline each edge of the file runs between.
struct Panel {
    Piece piece;
    struct Edge {
        std::size_t first = 0; // its first segment in the outline
        std::size_t count = 0; // of segments
        bool sewn = false;
    };
    std::vector<Edge> edges;
};

std::optional<Panel> read_panel(const std::string& name, const json& panel, double mm,
                                bool relative, UuidSource& ids) {
    const json* vertices = member(panel, "vertices");
    const json* edges = member(panel, "edges");
    if (vertices == nullptr || !vertices->is_array() || edges == nullptr || !edges->is_array() ||
        edges->size() < 2 || edges->size() > most_edges) {
        return std::nullopt;
    }
    // The segments all the way round, and whose they are.
    std::vector<Cubic> loop;
    std::vector<bool> curved;
    Panel out;
    std::optional<std::size_t> first;
    std::optional<std::size_t> last;
    for (const json& edge : *edges) {
        const json* ends = member(edge, "endpoints");
        if (ends == nullptr || !ends->is_array() || ends->size() != 2) {
            return std::nullopt;
        }
        const auto from = index(&(*ends)[0]);
        const auto to = index(&(*ends)[1]);
        if (!from || !to || *from >= vertices->size() || *to >= vertices->size() ||
            (last && *from != *last)) { // the edges must follow on
            return std::nullopt;
        }
        first = first ? first : from;
        last = to;
        const auto a = point(&(*vertices)[*from]);
        const auto b = point(&(*vertices)[*to]);
        const auto parts =
            a && b ? curve(member(edge, "curvature"), *a, *b, relative) : std::nullopt;
        if (!parts) {
            return std::nullopt;
        }
        out.edges.push_back({loop.size(), std::max<std::size_t>(1, parts->size())});
        if (parts->empty()) {
            loop.push_back({*a, *a, *b, *b});
            curved.push_back(false);
        }
        for (const Cubic& c : *parts) {
            loop.push_back(c);
            curved.push_back(true);
        }
    }
    if (first != last) {
        return std::nullopt;
    }
    out.piece.id = ids.next();
    out.piece.name = name;
    std::ranges::replace(out.piece.name, '_', ' ');
    const auto node = [&](Vec2 at, bool is_curve, Vec2 h1, Vec2 h2) {
        Node n;
        n.id = ids.next();
        n.position = mm * at;
        if (is_curve) {
            n.segment = SegmentKind::cubic;
            n.handle_out = mm * h1;
            n.handle_in = mm * h2;
        }
        for (const Vec2 p : {n.position, mm * h1, mm * h2}) {
            if (!(std::abs(p.x) < most_mm && std::abs(p.y) < most_mm)) {
                return false;
            }
        }
        out.piece.outline.push_back(n);
        return true;
    };
    for (std::size_t i = 0; i < loop.size(); ++i) {
        if (!node(loop[i].p0, curved[i], loop[i].p1, loop[i].p2)) {
            return std::nullopt;
        }
    }
    if (signed_area(out.piece.outline) < 0.0) {
        // Drawn from its wrong side, as the back of a garment is when seen from the front.
        for (Node& n : out.piece.outline) {
            for (Vec2* p : {&n.position, &n.handle_in, &n.handle_out}) {
                p->x = -p->x;
            }
        }
    }
    return out;
}

// Two straight edges that meet at a point inside the cloth and are sewn together are a dart.
std::optional<Dart> as_dart(const Panel& panel, std::size_t a, std::size_t b, UuidSource& ids) {
    const std::vector<Node>& nodes = panel.piece.outline;
    const auto end = [&](std::size_t e) {
        return (panel.edges[e].first + panel.edges[e].count) % nodes.size();
    };
    if (end(b) == panel.edges[a].first) {
        std::swap(a, b);
    }
    const Panel::Edge& one = panel.edges[a];
    const Panel::Edge& two = panel.edges[b];
    if (end(a) != two.first || nodes[one.first].segment != SegmentKind::line ||
        nodes[two.first].segment != SegmentKind::line) {
        return std::nullopt;
    }
    const Vec2 p = nodes[one.first].position;
    const Vec2 tip = nodes[two.first].position;
    const Vec2 q = nodes[end(b)].position;
    const double turn = (tip.x - p.x) * (q.y - tip.y) - (tip.y - p.y) * (q.x - tip.x);
    if (turn >= 0.0 || std::abs(distance(p, tip) - distance(q, tip)) > 1.0) {
        return std::nullopt;
    }
    return Dart{.id = ids.next(),
                .leg_a = nodes[one.first].id,
                .apex = nodes[two.first].id,
                .leg_b = nodes[end(b)].id};
}

} // namespace

std::optional<GarmentCodeImport> import_garmentcode(std::string_view text, UuidSource& ids,
                                                    Message& error) {
    const json file = json::parse(text, nullptr, false);
    if (file.is_discarded()) {
        error = {"garmentcode.error.json", {}};
        return std::nullopt;
    }
    const json* pattern = member(file, "pattern");
    const json* panels = pattern == nullptr ? nullptr : member(*pattern, "panels");
    if (panels == nullptr || !panels->is_object()) {
        error = {"garmentcode.error.not_pattern", {}};
        return std::nullopt;
    }
    if (panels->size() > most_panels) {
        error = {"garmentcode.error.too_complex", {}};
        return std::nullopt;
    }
    GarmentCodeImport out;
    const json* properties = member(file, "properties");
    const json* units = properties == nullptr ? nullptr : member(*properties, "units_in_meter");
    if (units != nullptr && units->is_number() && units->get<double>() >= 0.01 &&
        units->get<double>() <= 1e5) {
        out.mm_per_unit = 1000.0 / units->get<double>();
        out.units_from_file = true;
    }
    const json* coords = properties == nullptr ? nullptr : member(*properties, "curvature_coords");
    const bool relative = coords == nullptr || *coords != "absolute";

    std::map<std::string, Panel> read;
    std::vector<std::string> order;
    // Each panel has its own origin: they are set out in rows.
    constexpr double gap = 50.0;
    constexpr double row = 1500.0;
    Vec2 corner;
    double top = 0.0;
    for (const auto& [name, panel] : panels->items()) {
        std::optional<Panel> p = read_panel(name, panel, out.mm_per_unit, relative, ids);
        if (!p) {
            out.warnings.push_back({"garmentcode.warning.panel", {{"name", name}}});
            continue;
        }
        const Extent box = outline_bounds(p->piece);
        std::vector<Piece> one{std::move(p->piece)};
        io::translate(one, corner - box.low);
        p->piece = std::move(one.front());
        Project alone;
        alone.pieces = {p->piece};
        if (validate(alone)) {
            out.warnings.push_back({"garmentcode.warning.panel", {{"name", name}}});
            continue;
        }
        corner.x += box.high.x - box.low.x + gap;
        top = std::max(top, corner.y + box.high.y - box.low.y + gap);
        if (corner.x > row) {
            corner = {0.0, top};
        }
        order.push_back(name);
        read.emplace(name, std::move(*p));
    }
    if (read.empty()) {
        error = {"garmentcode.error.empty", {}};
        return std::nullopt;
    }

    std::size_t skipped = 0;
    const json* list = member(*pattern, "stitches");
    if (list != nullptr && list->is_array()) {
        for (const json& stitch : *list) {
            std::array<Panel*, 2> side{};
            std::array<std::size_t, 2> edge{};
            bool good = stitch.is_array() && stitch.size() >= 2;
            for (std::size_t i = 0; good && i < 2; ++i) {
                const json* name = member(stitch[i], "panel");
                const auto e = index(member(stitch[i], "edge"));
                const auto at = name != nullptr && name->is_string()
                                    ? read.find(name->get<std::string>())
                                    : read.end();
                good = at != read.end() && e && *e < at->second.edges.size() &&
                       !at->second.edges[*e].sewn;
                if (good) {
                    side[i] = &at->second;
                    edge[i] = *e;
                }
            }
            if (!good || (side[0] == side[1] && edge[0] == edge[1])) {
                ++skipped;
                continue;
            }
            side[0]->edges[edge[0]].sewn = true;
            side[1]->edges[edge[1]].sewn = true;
            if (side[0] == side[1]) {
                if (const std::optional<Dart> dart = as_dart(*side[0], edge[0], edge[1], ids)) {
                    Project alone;
                    alone.pieces = {side[0]->piece};
                    alone.pieces[0].darts.push_back(*dart);
                    if (!validate(alone)) {
                        side[0]->piece.darts.push_back(*dart);
                        continue;
                    }
                }
            }
            // The end of one edge meets the start of the other, right side to right side, unless
            // the file says that a right side goes to a wrong side.
            const bool same_way = stitch.size() > 2 && stitch[2] == "right_wrong";
            Seam seam;
            seam.id = ids.next();
            for (std::size_t i = 0; i < 2; ++i) {
                const Panel::Edge& e = side[i]->edges[edge[i]];
                const std::vector<Node>& nodes = side[i]->piece.outline;
                (i == 0 ? seam.a : seam.b)
                    .push_back({side[i]->piece.id,
                                {nodes[e.first].id, 0.0},
                                {nodes[e.first + e.count - 1].id, 1.0},
                                i == 1 && !same_way});
            }
            out.seams.push_back(std::move(seam));
        }
    }
    for (const std::string& name : order) {
        out.pieces.push_back(std::move(read.at(name).piece));
    }
    // A seam the pattern cannot hold (one that would run over a dart, say) is left out.
    std::erase_if(out.seams, [&](const Seam& seam) {
        Project alone;
        for (const Piece& piece : out.pieces) {
            if (piece.id == seam.a[0].piece || piece.id == seam.b[0].piece) {
                alone.pieces.push_back(piece);
            }
        }
        alone.seams = {seam};
        const bool bad = validate(alone).has_value();
        skipped += bad ? 1 : 0;
        return bad;
    });
    if (skipped > 0) {
        out.warnings.push_back(
            {"garmentcode.warning.stitches", {{"count", std::to_string(skipped)}}});
    }
    if (!out.units_from_file) {
        out.warnings.push_back({"garmentcode.warning.units", {}});
    }
    return out;
}

} // namespace fuail::pattern
