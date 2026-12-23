#include <fuail/core/geometry.hpp>
#include <fuail/core/sewing.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace fuail::pattern {

namespace {

std::size_t segment_count(std::span<const Node> nodes, bool closed) {
    if (closed) {
        return nodes.size();
    }
    return nodes.empty() ? 0 : nodes.size() - 1;
}

std::optional<TrackSegment> search(const Track& track, const Uuid& edge) {
    const std::size_t segments = segment_count(track.nodes, track.closed);
    for (std::size_t i = 0; i < segments; ++i) {
        if (track.nodes[i].id == edge) {
            return TrackSegment{track, i};
        }
    }
    return std::nullopt;
}

bool dart_leg(const Piece& piece, const Uuid& start) {
    return std::any_of(piece.darts.begin(), piece.darts.end(),
                       [&start](const Dart& d) { return d.leg_a == start || d.apex == start; });
}

// A run end this close to a node, along the curve, is taken to be at the node.
constexpr double node_snap_mm = 1e-9;

std::optional<Track> find_track(const Piece& piece, const Uuid& id) {
    if (id == piece.id) {
        return Track{piece.id, piece.outline, true, true};
    }
    for (const Hole& h : piece.holes) {
        if (h.id == id) {
            return Track{h.id, h.nodes, true, false};
        }
    }
    for (const Path& p : piece.internals) {
        if (p.id == id) {
            return Track{p.id, p.nodes, p.closed, false};
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> index_of(std::span<const Node> nodes, const Uuid& id) {
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].id == id) {
            return i;
        }
    }
    return std::nullopt;
}

// Re-anchors one run end (see reanchor_seams); false when the run must go.
bool reanchor(const Piece& old_piece, const Piece& piece, EdgePoint& at, bool is_from) {
    const std::optional<TrackSegment> old_segment = find_segment(old_piece, at.edge);
    if (!old_segment) {
        return true; // not a segment before this edit: validate() judges it
    }
    const Track& old_track = old_segment->track;
    const std::optional<Track> found = find_track(piece, old_track.id);
    if (!found) {
        return false;
    }
    const Track& track = *found;
    const std::size_t old_n = old_track.nodes.size();
    const std::size_t i = old_segment->segment;
    const Uuid old_end = old_track.nodes[(i + 1) % old_n].id;
    if (const std::optional<TrackSegment> now = find_segment(piece, at.edge);
        now && now->track.id == track.id &&
        now->track.nodes[(now->segment + 1) % now->track.nodes.size()].id == old_end) {
        return true; // the segment is unchanged
    }
    const Cubic old_curve = loop_segment(old_track.nodes, i);
    const Vec2 place = point_at(old_curve, parameter_at_fraction(old_curve, at.fraction));

    // The nearest nodes either side of the old segment that still exist, as new indices.
    std::optional<std::size_t> first;
    for (std::size_t step = 0; step < old_n && !first; ++step) {
        if (!old_track.closed && step > i) {
            break;
        }
        first = index_of(track.nodes, old_track.nodes[(i + old_n - step) % old_n].id);
    }
    std::optional<std::size_t> last;
    for (std::size_t step = 1; step <= old_n && !last; ++step) {
        if (!old_track.closed && i + step >= old_n) {
            break;
        }
        last = index_of(track.nodes, old_track.nodes[(i + step) % old_n].id);
    }
    const std::size_t n = track.nodes.size();
    const std::size_t segments = segment_count(track.nodes, track.closed);
    const std::size_t begin = first.value_or(0);
    const std::size_t end = last.value_or(track.closed ? begin : n - 1);
    std::vector<std::size_t> candidates;
    if (track.closed) {
        std::size_t k = begin;
        do {
            candidates.push_back(k);
            k = (k + 1) % n;
        } while (k != end);
    } else {
        for (std::size_t k = begin; k < end && k < segments; ++k) {
            candidates.push_back(k);
        }
    }
    if (candidates.empty()) {
        return false; // the stretch collapsed
    }
    std::size_t best = candidates.front();
    Nearest nearest{0.0, std::numeric_limits<double>::infinity()};
    for (const std::size_t k : candidates) {
        const Nearest q =
            nearest_point(loop_segment(track.nodes, k), track.nodes[k].segment, place);
        if (q.distance < nearest.distance) {
            nearest = q;
            best = k;
        }
    }
    const Cubic curve = loop_segment(track.nodes, best);
    const double total = length(curve);
    const double along = track.nodes[best].segment == SegmentKind::line
                             ? nearest.t * total
                             : length_to(curve, nearest.t);
    double fraction = total > 0.0 ? std::clamp(along / total, 0.0, 1.0) : 0.0;
    if (is_from && total - along <= node_snap_mm) {
        if (track.closed || best + 1 < segments) {
            best = (best + 1) % n;
            fraction = 0.0;
        } else {
            fraction = 1.0; // the end of an open path: not a valid `from`, so refused
        }
    } else if (!is_from && along <= node_snap_mm) {
        if (track.closed || best > 0) {
            best = (best + n - 1) % n;
            fraction = 1.0;
        } else {
            fraction = 0.0; // the start of an open path: not a valid `to`, so refused
        }
    } else if (is_from && fraction >= 1.0) {
        fraction = std::nextafter(1.0, 0.0);
    } else if (!is_from && fraction <= 0.0) {
        fraction = std::nextafter(0.0, 1.0);
    }
    at = EdgePoint{track.nodes[best].id, fraction};
    return true;
}

// One side's runs in sewing order: each run's interval of normalised arc length, and where its
// cloth is (+1 on the left of the sewing direction, -1 on the right, 0 an internal line).
struct SideRuns {
    double length = 0.0;
    std::vector<double> run_length;
    std::vector<int> cloth;
    std::vector<int> layer; // of each run's piece
};

std::optional<SideRuns> side_runs(const Project& project, const std::vector<SeamRun>& runs) {
    SideRuns side;
    for (const SeamRun& run : runs) {
        const Piece* piece = find_piece(project, run.piece);
        if (piece == nullptr) {
            return std::nullopt;
        }
        const std::optional<std::vector<SegmentSpan>> spans = covered_spans(*piece, run);
        const std::optional<TrackSegment> start = find_segment(*piece, run.from.edge);
        if (!spans || !start) {
            return std::nullopt;
        }
        const double length = spans_length(start->track, *spans);
        // Outlines run anticlockwise and holes clockwise, so the cloth is on the left of both.
        const Uuid track = start->track.id;
        const bool edge =
            start->track.outline || std::any_of(piece->holes.begin(), piece->holes.end(),
                                                [&track](const Hole& h) { return h.id == track; });
        side.run_length.push_back(length);
        side.cloth.push_back(edge ? (run.reversed ? -1 : 1) : 0);
        const auto placement =
            std::ranges::find(project.scene.placements, run.piece, &Placement::piece);
        side.layer.push_back(placement == project.scene.placements.end() ? 0 : placement->layer);
        side.length += length;
    }
    return side;
}

} // namespace

std::optional<TrackSegment> find_segment(const Piece& piece, const Uuid& edge) {
    if (auto found = search({piece.id, piece.outline, true, true}, edge)) {
        return found;
    }
    for (const Hole& h : piece.holes) {
        if (auto found = search({h.id, h.nodes, true, false}, edge)) {
            return found;
        }
    }
    for (const Path& p : piece.internals) {
        if (auto found = search({p.id, p.nodes, p.closed, false}, edge)) {
            return found;
        }
    }
    return std::nullopt;
}

std::optional<std::vector<SegmentSpan>> covered_spans(const Piece& piece, const SeamRun& run) {
    const std::optional<TrackSegment> start = find_segment(piece, run.from.edge);
    const std::optional<TrackSegment> end = find_segment(piece, run.to.edge);
    if (!start || !end || start->track.id != end->track.id) {
        return std::nullopt;
    }
    const double f0 = run.from.fraction;
    const double f1 = run.to.fraction;
    if (!(f0 >= 0.0 && f0 < 1.0) || !(f1 > 0.0 && f1 <= 1.0)) {
        return std::nullopt;
    }
    const Track& track = start->track;
    const std::size_t n = segment_count(track.nodes, track.closed);
    const std::size_t i = start->segment;
    const std::size_t j = end->segment;
    std::vector<SegmentSpan> spans;
    const auto add = [&](std::size_t k, double from, double to) {
        if (!(track.outline && dart_leg(piece, track.nodes[k].id))) {
            spans.push_back({k, from, to});
        }
    };
    if (i == j && f1 > f0) {
        add(i, f0, f1);
        return spans;
    }
    if (!track.closed && (j < i || i == j)) {
        return std::nullopt; // on an open path `to` must come after `from`
    }
    add(i, f0, 1.0);
    for (std::size_t k = (i + 1) % n; k != j; k = (k + 1) % n) {
        add(k, 0.0, 1.0);
    }
    add(j, 0.0, f1);
    return spans;
}

double spans_length(const Track& track, std::span<const SegmentSpan> spans) {
    double total = 0.0;
    for (const SegmentSpan& s : spans) {
        total += (s.to - s.from) * length(loop_segment(track.nodes, s.segment));
    }
    return total;
}

std::optional<SeamMeasure> measure_seam(const Project& project, const Seam& seam) {
    const std::optional<SideRuns> a = side_runs(project, seam.a);
    const std::optional<SideRuns> b = side_runs(project, seam.b);
    if (!a || !b || !(a->length > 0.0) || !(b->length > 0.0)) {
        return std::nullopt;
    }
    SeamMeasure m{a->length, b->length, a->length - b->length, false};
    constexpr double overlap = 1e-9; // in normalised arc length
    double ua = 0.0;
    for (std::size_t i = 0; i < a->cloth.size(); ++i) {
        const double ua1 = ua + a->run_length[i] / a->length;
        double ub = 0.0;
        for (std::size_t k = 0; k < b->cloth.size(); ++k) {
            const double ub1 = ub + b->run_length[k] / b->length;
            if (a->cloth[i] != 0 && a->cloth[i] == b->cloth[k] && a->layer[i] == b->layer[k] &&
                std::min(ua1, ub1) - std::max(ua, ub) > overlap) {
                m.twisted = true;
            }
            ub = ub1;
        }
        ua = ua1;
    }
    return m;
}

namespace {

// Re-anchors both ends of a run; false when the run must go.
bool reanchor_run(const Project& before, const Project& next, SeamRun& run) {
    const Piece* piece = find_piece(next, run.piece);
    if (piece == nullptr) {
        return false;
    }
    const Piece* old = find_piece(before, run.piece);
    return old == nullptr ||
           (reanchor(*old, *piece, run.from, true) && reanchor(*old, *piece, run.to, false));
}

} // namespace

void reanchor_seams(const Project& before, Project& next) {
    for (Seam& seam : next.seams) {
        for (std::vector<SeamRun>* side : {&seam.a, &seam.b}) {
            std::erase_if(*side, [&](SeamRun& run) { return !reanchor_run(before, next, run); });
        }
    }
    std::erase_if(next.seams, [](const Seam& s) { return s.a.empty() || s.b.empty(); });
    std::erase_if(next.elastics, [&](Elastic& e) { return !reanchor_run(before, next, e.run); });
}

} // namespace fuail::pattern
