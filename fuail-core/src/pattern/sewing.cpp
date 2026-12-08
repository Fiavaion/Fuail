#include <fuail/core/geometry.hpp>
#include <fuail/core/sewing.hpp>

#include <algorithm>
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

} // namespace fuail::pattern
