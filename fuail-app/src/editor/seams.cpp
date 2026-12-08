#include "seams.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/sewing.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace fuail::app::editor {

using nlohmann::json;
using pattern::Piece;
using pattern::SeamRun;

namespace {

// Below this, a seam's two sides count as the same length.
constexpr double mismatch_shown_mm = 0.05;
// Two picked places closer than this (in segment-plus-fraction units) are the same place.
constexpr double same_place = 1e-9;

// One stretch of a segment, in sewing order: the curve, the arc-length fractions it runs from
// and to (from > to when sewn backwards), and its length in mm.
struct Stretch {
    pattern::Cubic curve{};
    double from = 0.0;
    double to = 1.0;
    double length = 0.0;
};

std::optional<std::vector<Stretch>> stretches(const Piece& piece, const SeamRun& run) {
    const std::optional<std::vector<pattern::SegmentSpan>> spans =
        pattern::covered_spans(piece, run);
    const std::optional<pattern::TrackSegment> start = pattern::find_segment(piece, run.from.edge);
    if (!spans || !start) {
        return std::nullopt;
    }
    std::vector<Stretch> out;
    for (const pattern::SegmentSpan& s : *spans) {
        const pattern::Cubic c = pattern::loop_segment(start->track.nodes, s.segment);
        out.push_back({c, s.from, s.to, (s.to - s.from) * pattern::length(c)});
    }
    if (run.reversed) {
        std::reverse(out.begin(), out.end());
        for (Stretch& s : out) {
            std::swap(s.from, s.to);
        }
    }
    return out;
}

Vec2 point_on(const Stretch& s, double local) {
    const double fraction = s.from + (s.to - s.from) * local;
    return pattern::point_at(s.curve, pattern::parameter_at_fraction(s.curve, fraction));
}

double total_length(const std::vector<Stretch>& list) {
    double total = 0.0;
    for (const Stretch& s : list) {
        total += s.length;
    }
    return total;
}

// The place at `target` mm along the stretches, sewing order.
std::optional<Vec2> point_at_length(const std::vector<Stretch>& list, double target) {
    for (const Stretch& s : list) {
        if (target <= s.length || &s == &list.back()) {
            return point_on(s, s.length > 0.0 ? std::clamp(target / s.length, 0.0, 1.0) : 0.0);
        }
        target -= s.length;
    }
    return std::nullopt;
}

// The distance from `p` to the line segment a-b.
double segment_distance(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 d = b - a;
    const double length2 = d.x * d.x + d.y * d.y;
    const double t = length2 > 0.0
                         ? std::clamp(((p.x - a.x) * d.x + (p.y - a.y) * d.y) / length2, 0.0, 1.0)
                         : 0.0;
    const Vec2 q = a + t * d;
    return std::hypot(p.x - q.x, p.y - q.y);
}

json edge_point(const pattern::EdgePoint& p) {
    return {{"edge", p.edge.to_string()}, {"fraction", p.fraction}};
}

json runs_json(const std::vector<SeamRun>& runs) {
    json out = json::array();
    for (const SeamRun& r : runs) {
        out.push_back({{"piece", r.piece.to_string()},
                       {"from", edge_point(r.from)},
                       {"to", edge_point(r.to)},
                       {"reversed", r.reversed}});
    }
    return out;
}

} // namespace

std::vector<Vec2> run_points(const Piece& piece, const SeamRun& run, int samples) {
    std::vector<Vec2> out;
    const std::optional<std::vector<Stretch>> list = stretches(piece, run);
    if (!list || samples < 1) {
        return out;
    }
    for (const Stretch& s : *list) {
        for (int k = 0; k <= samples; ++k) {
            out.push_back(point_on(s, static_cast<double>(k) / samples));
        }
    }
    return out;
}

std::optional<Vec2> run_point(const Piece& piece, const SeamRun& run, double s) {
    const std::optional<std::vector<Stretch>> list = stretches(piece, run);
    if (!list || list->empty()) {
        return std::nullopt;
    }
    return point_at_length(*list, std::clamp(s, 0.0, 1.0) * total_length(*list));
}

std::optional<Vec2> side_point(const pattern::Project& project, std::span<const SeamRun> side,
                               double s) {
    std::vector<std::vector<Stretch>> runs;
    double total = 0.0;
    for (const SeamRun& run : side) {
        const Piece* piece = pattern::find_piece(project, run.piece);
        std::optional<std::vector<Stretch>> list =
            piece != nullptr ? stretches(*piece, run) : std::nullopt;
        if (!list || list->empty()) {
            return std::nullopt;
        }
        total += total_length(*list);
        runs.push_back(std::move(*list));
    }
    if (runs.empty()) {
        return std::nullopt;
    }
    double target = std::clamp(s, 0.0, 1.0) * total;
    for (const std::vector<Stretch>& list : runs) {
        const double length = total_length(list);
        if (target <= length || &list == &runs.back()) {
            return point_at_length(list, std::min(target, length));
        }
        target -= length;
    }
    return std::nullopt;
}

SeamRun whole_segment(const Uuid& piece, const Uuid& edge) {
    return {.piece = piece,
            .from = {.edge = edge, .fraction = 0.0},
            .to = {.edge = edge, .fraction = 1.0},
            .reversed = false};
}

std::optional<SeamRun> free_run(const Piece& piece, const EdgeHit& start, const EdgeHit& end) {
    const std::optional<pattern::TrackSegment> a = pattern::find_segment(piece, start.edge);
    const std::optional<pattern::TrackSegment> b = pattern::find_segment(piece, end.edge);
    if (!a || !b || a->track.id != b->track.id) {
        return std::nullopt;
    }
    // Places along the track as segment index plus fraction.
    const double at_a = static_cast<double>(a->segment) + start.fraction;
    const double at_b = static_cast<double>(b->segment) + end.fraction;
    if (std::abs(at_a - at_b) <= same_place) {
        return std::nullopt;
    }
    const std::span<const pattern::Node> nodes = a->track.nodes;
    const bool closed = a->track.closed;
    const std::size_t segments = closed ? nodes.size() : nodes.size() - 1;
    // A run covers its track forwards from `from` to `to`, past node 0 on a closed track (ADR
    // 0003). Dragging forwards gives start..end; dragging backwards gives end..start, reversed.
    // On a closed track the drag means the shorter way round, which may cross node 0.
    bool reversed = at_b < at_a;
    if (closed) {
        const double n = static_cast<double>(segments);
        const double forwards = std::fmod(at_b - at_a + n, n);
        reversed = forwards > n - forwards;
    }
    const pattern::TrackSegment& first = reversed ? *b : *a;
    const pattern::TrackSegment& last = reversed ? *a : *b;
    double from_fraction = reversed ? end.fraction : start.fraction;
    double to_fraction = reversed ? start.fraction : end.fraction;
    std::size_t from_segment = first.segment;
    std::size_t to_segment = last.segment;
    // A run starts before the end of a segment and ends after the start of one.
    if (from_fraction >= 1.0) {
        from_segment = (from_segment + 1) % segments;
        from_fraction = 0.0;
    }
    if (to_fraction <= 0.0) {
        if (to_segment == 0 && !closed) {
            return std::nullopt;
        }
        to_segment = (to_segment + segments - 1) % segments;
        to_fraction = 1.0;
    }
    return SeamRun{.piece = piece.id,
                   .from = {.edge = nodes[from_segment].id, .fraction = from_fraction},
                   .to = {.edge = nodes[to_segment].id, .fraction = to_fraction},
                   .reversed = reversed};
}

std::size_t seam_number(const pattern::Project& project, const Uuid& seam) {
    for (std::size_t i = 0; i < project.seams.size(); ++i) {
        if (project.seams[i].id == seam) {
            return i + 1;
        }
    }
    return 0;
}

std::vector<const pattern::Seam*> seams_on_piece(const pattern::Project& project,
                                                 const Uuid& piece) {
    std::vector<const pattern::Seam*> out;
    const auto on_piece = [&piece](const SeamRun& r) { return r.piece == piece; };
    for (const pattern::Seam& seam : project.seams) {
        if (std::any_of(seam.a.begin(), seam.a.end(), on_piece) ||
            std::any_of(seam.b.begin(), seam.b.end(), on_piece)) {
            out.push_back(&seam);
        }
    }
    return out;
}

bool shows_mismatch(double mismatch_mm) {
    return std::abs(mismatch_mm) >= mismatch_shown_mm;
}

// --- the Sew tool ----------------------------------------------------------------------------

void Editor::sew_click(Vec2 press, Vec2 release, bool dragged) {
    // With no seam being made, a click on a seam selects it.
    if (sew_.empty() && !dragged) {
        if (const std::optional<Uuid> seam = seam_at(press, true)) {
            selection_ = {.kind = SelectionKind::seam, .piece = {}, .item = *seam};
            status_.reset();
            return;
        }
    }
    const std::optional<EdgeHit> start = edge_at(press, false);
    if (!start) {
        status_ = Message{"app.error.no_edge", {}};
        return;
    }
    std::optional<SeamRun> run;
    if (dragged) {
        const std::optional<EdgeHit> end = edge_at(release, false);
        const Piece* piece = pattern::find_piece(doc_.project(), start->piece);
        if (end && piece != nullptr && end->piece == start->piece) {
            run = free_run(*piece, *start, *end);
        }
        sew_.directed = sew_.directed || run.has_value();
    }
    (sew_.on_b ? sew_.b : sew_.a).push_back(run ? *run : whole_segment(start->piece, start->edge));
    status_.reset();
}

bool Editor::sew_enter() {
    const std::vector<SeamRun>& side = sew_.on_b ? sew_.b : sew_.a;
    if (side.empty()) {
        status_ = Message{"app.error.sew_empty_side", {}};
        return true;
    }
    if (!sew_.on_b) {
        sew_.on_b = true;
        status_.reset();
        return true;
    }
    // Clicked edges say nothing about direction: sew side B the way that does not twist the seam
    // (ADR 0003), as seam.reverse would (agreed for the Sew tool, P8). A dragged stretch keeps
    // the direction it was dragged.
    if (!sew_.directed) {
        const pattern::Seam seam{.id = {}, .a = sew_.a, .b = sew_.b};
        const std::optional<pattern::SeamMeasure> m = pattern::measure_seam(doc_.project(), seam);
        if (m && m->twisted) {
            std::reverse(sew_.b.begin(), sew_.b.end());
            for (SeamRun& r : sew_.b) {
                r.reversed = !r.reversed;
            }
        }
    }
    const Uuid id = ids_.next();
    if (run("seam.create",
            json{{"id", id.to_string()}, {"a", runs_json(sew_.a)}, {"b", runs_json(sew_.b)}}
                .dump())) {
        sew_ = {};
        selection_ = {.kind = SelectionKind::seam, .piece = {}, .item = id};
    }
    return true;
}

void Editor::sew_cycle(bool backwards) {
    std::vector<EdgeHit> edges;
    const auto add = [&edges](const Piece& p, const std::vector<pattern::Node>& nodes, bool closed,
                              bool outline, const Uuid& owner) {
        const std::size_t count = closed ? nodes.size() : nodes.size() - 1;
        for (std::size_t i = 0; i < count; ++i) {
            const pattern::Cubic c = pattern::loop_segment(nodes, i);
            edges.push_back({p.id, nodes[i].id, 0.5,
                             pattern::point_at(c, pattern::parameter_at_fraction(c, 0.5)), outline,
                             owner});
        }
    };
    for (const Piece& p : doc_.project().pieces) {
        add(p, p.outline, true, true, {});
        for (const pattern::Hole& h : p.holes) {
            add(p, h.nodes, true, false, h.id);
        }
        for (const pattern::Path& path : p.internals) {
            add(p, path.nodes, path.closed, false, path.id);
        }
    }
    if (edges.empty()) {
        return;
    }
    std::size_t next = backwards ? edges.size() - 1 : 0;
    for (std::size_t i = 0; sew_cursor_ && i < edges.size(); ++i) {
        if (edges[i].edge == sew_cursor_->edge) {
            next = backwards ? (i + edges.size() - 1) % edges.size() : (i + 1) % edges.size();
        }
    }
    sew_cursor_ = edges[next];
}

bool Editor::set_draft_fraction(bool side_b, std::size_t index, bool end, double fraction) {
    std::vector<SeamRun>& side = side_b ? sew_.b : sew_.a;
    const bool allowed =
        end ? (fraction > 0.0 && fraction <= 1.0) : (fraction >= 0.0 && fraction < 1.0);
    if (index >= side.size() || !allowed) {
        status_ = Message{"app.error.sew_fraction", {}};
        return false;
    }
    SeamRun run = side[index];
    (end ? run.to : run.from).fraction = fraction;
    // On one segment a start after the end would wrap round the whole track (ADR 0003).
    if (run.from.edge == run.to.edge && run.from.fraction >= run.to.fraction) {
        status_ = Message{"app.error.sew_order", {}};
        return false;
    }
    side[index] = run;
    status_.reset();
    return true;
}

const pattern::Seam* Editor::selected_seam() const {
    if (selection_.kind != SelectionKind::seam) {
        return nullptr;
    }
    const std::vector<pattern::Seam>& seams = doc_.project().seams;
    const auto it = std::find_if(seams.begin(), seams.end(), [this](const pattern::Seam& s) {
        return s.id == selection_.item;
    });
    return it == seams.end() ? nullptr : &*it;
}

std::optional<Uuid> Editor::seam_at(Vec2 at, bool stretches) const {
    const pattern::Project& project = doc_.project();
    std::optional<Uuid> best;
    double best_distance = hit_radius_mm();
    const auto consider = [&](const pattern::Seam& seam, Vec2 a, Vec2 b) {
        if (const double d = segment_distance(at, a, b); d <= best_distance) {
            best_distance = d;
            best = seam.id;
        }
    };
    for (const pattern::Seam& seam : project.seams) {
        for (const double t : seam_ticks) {
            const std::optional<Vec2> a = side_point(project, seam.a, t);
            const std::optional<Vec2> b = side_point(project, seam.b, t);
            if (a && b) {
                consider(seam, *a, *b);
            }
        }
        if (!stretches) {
            continue;
        }
        for (const std::vector<SeamRun>* side : {&seam.a, &seam.b}) {
            for (const SeamRun& run : *side) {
                const Piece* piece = pattern::find_piece(project, run.piece);
                const std::vector<Vec2> line =
                    piece != nullptr ? run_points(*piece, run, seam_samples) : std::vector<Vec2>{};
                for (std::size_t i = 1; i < line.size(); ++i) {
                    consider(seam, line[i - 1], line[i]);
                }
            }
        }
    }
    return best;
}

bool Editor::reverse_seam() {
    const pattern::Seam* seam = selected_seam();
    return seam != nullptr && run("seam.reverse", json{{"seam", seam->id.to_string()}}.dump());
}

} // namespace fuail::app::editor
