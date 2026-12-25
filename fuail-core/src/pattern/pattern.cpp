#include <fuail/core/avatar.hpp>
#include <fuail/core/container.hpp>
#include <fuail/core/fabric.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/motion.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/property_maps.hpp>
#include <fuail/core/sewing.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace fuail::pattern {

namespace {

constexpr double max_seam_allowance = 100.0; // mm
constexpr double min_area = 1e-6;            // mm²
constexpr double min_run_length = 0.01;      // mm
constexpr double overlap_tolerance = 1e-9;   // in segments
constexpr double cloth_tolerance = 0.01;     // mm: a cloth point this near its piece is on it

Message problem(const char* key, std::string path) {
    return Message{key, {{"path", std::move(path)}}};
}

// Finite and within max_coordinate (NaN fails both comparisons).
bool finite(Vec2 v) {
    return std::abs(v.x) <= max_coordinate && std::abs(v.y) <= max_coordinate;
}

class Checker {
public:
    std::optional<Message> found;

    void fail(Message m) {
        if (!found) {
            found = std::move(m);
        }
    }
    void id(const Uuid& value, const std::string& path) {
        if (value.is_nil()) {
            fail(problem("project.error.bad_value", path + ".id"));
        } else if (!seen_.insert(value).second) {
            fail(Message{"project.error.duplicate_id", {{"id", value.to_string()}}});
        }
    }
    void nodes(const std::vector<Node>& list, const std::string& path, bool outline) {
        if (list.size() < 2) {
            fail(problem("project.error.degenerate", path));
        }
        for (std::size_t i = 0; i < list.size(); ++i) {
            const Node& n = list[i];
            const std::string at = path + "[" + std::to_string(i) + "]";
            id(n.id, at);
            const bool cubic = n.segment == SegmentKind::cubic;
            if (!finite(n.position) || (cubic && (!finite(n.handle_out) || !finite(n.handle_in)))) {
                fail(problem("project.error.bad_value", at));
            }
            if (!cubic && (n.handle_out != Vec2{} || n.handle_in != Vec2{})) {
                fail(problem("project.error.bad_value", at)); // lines carry no handles
            }
            const double sa = n.seam_allowance;
            if (!std::isfinite(sa) || sa < 0.0 || sa > max_seam_allowance ||
                (!outline && sa != 0.0)) {
                fail(problem("project.error.bad_value", at + ".seam_allowance"));
            }
        }
    }

private:
    std::set<Uuid> seen_;
};

bool in_range(double value, double low, double high) {
    return value >= low && value <= high; // false for NaN
}

// A fold's rest angle and strength (FR-SEW-06, 07; ADR 0007), allowed only where `allowed`.
void check_fold(Checker& check, const std::optional<double>& angle,
                const std::optional<double>& strength, bool allowed, const std::string& at) {
    if (angle && (!allowed || !in_range(*angle, -max_fold_angle_deg, max_fold_angle_deg))) {
        check.fail(problem("project.error.bad_value", at + ".fold_angle_deg"));
    }
    if (strength && (!allowed || !in_range(*strength, min_multiplier, max_multiplier))) {
        check.fail(problem("project.error.bad_value", at + ".fold_strength"));
    }
}

bool consecutive(const std::vector<Node>& outline, const Dart& d) {
    const auto at = [&outline](const Uuid& id) {
        return std::find_if(outline.begin(), outline.end(),
                            [&id](const Node& n) { return n.id == id; }) -
               outline.begin();
    };
    const auto size = static_cast<std::ptrdiff_t>(outline.size());
    const std::ptrdiff_t a = at(d.leg_a);
    const std::ptrdiff_t b = at(d.apex);
    const std::ptrdiff_t c = at(d.leg_b);
    return size >= 3 && a < size && b < size && c < size && b == (a + 1) % size &&
           c == (b + 1) % size;
}

void check_piece(Checker& check, const Piece& piece, const std::string& path) {
    check.id(piece.id, path);
    if (piece.quantity < 1 || piece.quantity > max_quantity) {
        check.fail(problem("project.error.bad_value", path + ".quantity"));
    }
    if (!is_utf8(piece.name)) {
        check.fail(problem("project.error.bad_value", path + ".name"));
    }
    check.nodes(piece.outline, path + ".outline", true);
    if (check.found) {
        return; // the geometry below needs finite nodes
    }
    const double area = signed_area(piece.outline);
    if (!(std::abs(area) >= min_area)) {
        check.fail(problem("project.error.degenerate", path + ".outline"));
    } else if (area < 0.0) {
        check.fail(problem("project.error.winding", path + ".outline"));
    }
    for (std::size_t h = 0; h < piece.holes.size(); ++h) {
        const std::string at = path + ".holes[" + std::to_string(h) + "]";
        check.id(piece.holes[h].id, at);
        check.nodes(piece.holes[h].nodes, at + ".nodes", false);
        if (!check.found) {
            const double hole_area = signed_area(piece.holes[h].nodes);
            if (!(std::abs(hole_area) >= min_area)) {
                check.fail(problem("project.error.degenerate", at));
            } else if (hole_area > 0.0) {
                check.fail(problem("project.error.winding", at));
            }
        }
    }
    for (std::size_t i = 0; i < piece.internals.size(); ++i) {
        const Path& p = piece.internals[i];
        const std::string at = path + ".internals[" + std::to_string(i) + "]";
        check.id(p.id, at);
        check.nodes(p.nodes, at + ".nodes", false);
        if (p.closed != (p.kind == PathKind::region)) {
            check.fail(problem("project.error.bad_value", at + ".closed"));
        }
        // An open path ends at its last node: no segment starts there.
        if (!p.closed && !p.nodes.empty() && p.nodes.back().segment != SegmentKind::line) {
            check.fail(problem("project.error.bad_value", at + ".nodes"));
        }
        check_fold(check, p.fold_angle_deg, p.fold_strength, p.kind == PathKind::fold, at);
    }
    for (std::size_t i = 0; i < piece.points.size(); ++i) {
        const std::string at = path + ".points[" + std::to_string(i) + "]";
        check.id(piece.points[i].id, at);
        if (!finite(piece.points[i].position)) {
            check.fail(problem("project.error.bad_value", at));
        }
    }
    for (std::size_t i = 0; i < piece.notches.size(); ++i) {
        const Notch& n = piece.notches[i];
        const std::string at = path + ".notches[" + std::to_string(i) + "]";
        check.id(n.id, at);
        if (find_outline_node(piece, n.edge) == nullptr) {
            check.fail(problem("project.error.bad_reference", at + ".edge"));
        }
        if (!(n.fraction >= 0.0 && n.fraction <= 1.0)) {
            check.fail(problem("project.error.bad_value", at + ".fraction"));
        }
    }
    for (std::size_t i = 0; i < piece.darts.size(); ++i) {
        const std::string at = path + ".darts[" + std::to_string(i) + "]";
        check.id(piece.darts[i].id, at);
        if (!consecutive(piece.outline, piece.darts[i])) {
            check.fail(problem("project.error.bad_reference", at));
        }
    }
    if (piece.grainline && (!finite(piece.grainline->start) || !finite(piece.grainline->end) ||
                            piece.grainline->start == piece.grainline->end)) {
        check.fail(problem("project.error.bad_value", path + ".grainline"));
    }
    if (piece.fold_edge) {
        const Node* edge = find_outline_node(piece, *piece.fold_edge);
        if (edge == nullptr || edge->segment != SegmentKind::line) {
            check.fail(problem("project.error.bad_reference", path + ".fold_edge"));
        }
    }
}

bool on_dart_leg(const Piece& piece, const Uuid& edge) {
    return std::any_of(piece.darts.begin(), piece.darts.end(),
                       [&edge](const Dart& d) { return d.leg_a == edge || d.apex == edge; });
}

// A stretch of a track sewn by one run, in segments: segment index plus fraction.
struct Interval {
    Uuid piece;
    Uuid track;
    double from = 0.0;
    double to = 0.0;
};

// Checks one run and appends the stretches it covers, merged where they touch. Returns false
// after a failure.
bool check_run(Checker& check, const Project& project, const SeamRun& run, const std::string& at,
               std::vector<Interval>& covered) {
    const Piece* piece = find_piece(project, run.piece);
    if (piece == nullptr) {
        check.fail(problem("project.error.bad_reference", at + ".piece"));
        return false;
    }
    const std::optional<TrackSegment> start = find_segment(*piece, run.from.edge);
    if (!start) {
        check.fail(problem("project.error.bad_reference", at + ".from.edge"));
        return false;
    }
    const std::optional<TrackSegment> end = find_segment(*piece, run.to.edge);
    if (!end || end->track.id != start->track.id) {
        check.fail(problem("project.error.bad_reference", at + ".to.edge"));
        return false;
    }
    const std::optional<std::vector<SegmentSpan>> spans = covered_spans(*piece, run);
    if (!spans) {
        check.fail(problem("project.error.bad_value", at));
        return false;
    }
    if (start->track.outline) {
        const auto on_fold = [piece](const Uuid& edge) {
            return piece->fold_edge && *piece->fold_edge == edge;
        };
        if (on_dart_leg(*piece, run.from.edge) || on_dart_leg(*piece, run.to.edge) ||
            on_fold(run.from.edge) || on_fold(run.to.edge) ||
            std::any_of(spans->begin(), spans->end(), [&](const SegmentSpan& s) {
                return on_fold(start->track.nodes[s.segment].id);
            })) {
            check.fail(problem("project.error.bad_value", at));
            return false;
        }
    }
    if (!(spans_length(start->track, *spans) >= min_run_length)) {
        check.fail(problem("project.error.seam", at));
        return false;
    }
    std::vector<Interval> own;
    for (const SegmentSpan& s : *spans) {
        own.push_back({piece->id, start->track.id, static_cast<double>(s.segment) + s.from,
                       static_cast<double>(s.segment) + s.to});
    }
    std::sort(own.begin(), own.end(),
              [](const Interval& x, const Interval& y) { return x.from < y.from; });
    for (const Interval& x : own) {
        if (!covered.empty() && covered.back().piece == x.piece &&
            covered.back().track == x.track &&
            std::abs(covered.back().to - x.from) <= overlap_tolerance) {
            covered.back().to = x.to;
        } else {
            covered.push_back(x);
        }
    }
    return true;
}

// Seams: references, runs, and no two runs of one seam sewing the same stretch.
void check_seams(Checker& check, const Project& project) {
    for (std::size_t i = 0; i < project.seams.size() && !check.found; ++i) {
        const Seam& seam = project.seams[i];
        const std::string at = "seams[" + std::to_string(i) + "]";
        check.id(seam.id, at);
        if (seam.a.empty() || seam.b.empty()) {
            check.fail(problem("project.error.seam", at));
            return;
        }
        if (!in_range(seam.stiffness, min_multiplier, max_multiplier)) {
            check.fail(problem("project.error.bad_value", at + ".stiffness"));
        }
        check_fold(check, seam.fold_angle_deg, seam.fold_strength, seam.welded, at);
        std::vector<Interval>
            covered; // each run's stretches, merged; runs do not overlap themselves
        for (const auto& [name, runs] : {std::pair{"a", &seam.a}, std::pair{"b", &seam.b}}) {
            for (std::size_t k = 0; k < runs->size(); ++k) {
                const std::string run_at = std::string(at)
                                               .append(".")
                                               .append(name)
                                               .append("[")
                                               .append(std::to_string(k))
                                               .append("]");
                if (!check_run(check, project, (*runs)[k], run_at, covered)) {
                    return;
                }
            }
        }
        std::sort(covered.begin(), covered.end(), [](const Interval& x, const Interval& y) {
            return std::tie(x.piece, x.track, x.from) < std::tie(y.piece, y.track, y.from);
        });
        for (std::size_t k = 1; k < covered.size(); ++k) {
            const Interval& before = covered[k - 1];
            const Interval& x = covered[k];
            // Sorted by start, an overlap shows against the preceding stretch's end.
            if (before.piece == x.piece && before.track == x.track &&
                x.from < before.to - overlap_tolerance) {
                check.fail(problem("project.error.bad_value", at));
                return;
            }
        }
    }
}

bool finite(Point3 v) {
    return std::abs(v.x) <= max_coordinate && std::abs(v.y) <= max_coordinate &&
           std::abs(v.z) <= max_coordinate;
}

// A cloth point names a piece and lies on it (ADR 0005, D8).
void check_cloth_point(Checker& check, const Project& project, const ClothPoint& point,
                       const std::string& at) {
    const Piece* piece = find_piece(project, point.piece);
    if (piece == nullptr) {
        check.fail(problem("project.error.bad_reference", at + ".piece"));
    } else if (!finite(point.point_mm)) {
        check.fail(problem("project.error.bad_value", at + ".point_mm"));
    } else if (!piece_contains(*piece, point.point_mm, cloth_tolerance)) {
        check.fail(problem("project.error.outside_piece", at + ".point_mm"));
    }
}

void check_pins_and_tacks(Checker& check, const Project& project) {
    for (std::size_t i = 0; i < project.pins.size() && !check.found; ++i) {
        const Pin& pin = project.pins[i];
        const std::string at = "pins[" + std::to_string(i) + "]";
        check.id(pin.id, at);
        check_cloth_point(check, project, pin.at, at + ".at");
        if (pin.world_mm && !finite(*pin.world_mm)) {
            check.fail(problem("project.error.bad_value", at + ".world_mm"));
        }
    }
    for (std::size_t i = 0; i < project.tacks.size() && !check.found; ++i) {
        const Tack& tack = project.tacks[i];
        const std::string at = "tacks[" + std::to_string(i) + "]";
        check.id(tack.id, at);
        check_cloth_point(check, project, tack.a, at + ".a");
        if (const auto* cloth = std::get_if<ClothPoint>(&tack.b)) {
            check_cloth_point(check, project, *cloth, at + ".b");
        } else if (!finite(std::get<BodyPoint>(tack.b).body_mm)) {
            check.fail(problem("project.error.bad_value", at + ".b.body_mm"));
        }
    }
}

// Pieces named by the scene exist, each at most once in a list.
void check_scene_piece(Checker& check, const Project& project, const Uuid& piece,
                       std::set<Uuid>& seen, const std::string& at) {
    if (find_piece(project, piece) == nullptr) {
        check.fail(problem("project.error.bad_reference", at));
    } else if (!seen.insert(piece).second) {
        check.fail(problem("project.error.duplicate_entry", at));
    }
}

// Elastics (FR-SEW-08, ADR 0007): each run follows the seam-run rules.
void check_elastics(Checker& check, const Project& project) {
    for (std::size_t i = 0; i < project.elastics.size() && !check.found; ++i) {
        const Elastic& e = project.elastics[i];
        const std::string at = "elastics[" + std::to_string(i) + "]";
        check.id(e.id, at);
        std::vector<Interval> covered;
        if (!check_run(check, project, e.run, at + ".run", covered)) {
            return;
        }
        if (!in_range(e.ratio, min_elastic_ratio, max_elastic_ratio)) {
            check.fail(problem("project.error.bad_value", at + ".ratio"));
        }
        if (!(e.strength_n > 0.0) || !(e.strength_n <= max_elastic_strength_n)) {
            check.fail(problem("project.error.bad_value", at + ".strength_n"));
        }
    }
}

// Property maps (FR-PNT-03, ADR 0009): one per piece and channel, on a piece of the project.
void check_maps(Checker& check, const Project& project) {
    std::set<std::pair<Uuid, Channel>> seen;
    for (std::size_t i = 0; i < project.maps.size() && !check.found; ++i) {
        const PropertyMap& m = project.maps[i];
        const std::string at = "maps[" + std::to_string(i) + "]";
        if (find_piece(project, m.piece) == nullptr) {
            check.fail(problem("project.error.bad_reference", at + ".piece"));
        }
        if (!seen.emplace(m.piece, m.channel).second) {
            check.fail(problem("project.error.duplicate_entry", at));
        }
        if (!finite(m.origin) || !in_range(m.rotation_degrees, -360.0, 360.0) ||
            !in_range(m.mm_per_texel, min_mm_per_texel, max_mm_per_texel)) {
            check.fail(problem("project.error.bad_value", at));
        }
        if (m.texels != nullptr) {
            const Texels& t = *m.texels;
            if (t.width < 1 || t.width > max_map_side || t.height < 1 || t.height > max_map_side ||
                t.values.size() != std::size_t{t.width} * t.height ||
                std::find(t.values.begin(), t.values.end(), std::uint16_t{0}) != t.values.end()) {
                check.fail(problem("project.error.bad_value", at + ".image"));
            }
        }
    }
}

// Interfacing (FR-PNT-05, ADR 0009): on a piece, or on one of its closed regions.
void check_prints(Checker& check, const Project& project) {
    std::set<Uuid> seen;
    for (std::size_t i = 0; i < project.prints.size(); ++i) {
        const Print& p = project.prints[i];
        const std::string at = "prints[" + std::to_string(i) + "]";
        if (find_piece(project, p.piece) == nullptr || !seen.insert(p.piece).second) {
            check.fail(problem("project.error.bad_reference", at + ".piece"));
        }
        if (!finite(p.offset_mm) || !std::isfinite(p.rotation_degrees) ||
            !(p.scale >= min_print_scale && p.scale <= max_print_scale)) {
            check.fail(problem("project.error.bad_value", at));
        }
    }
}

void check_interfacing(Checker& check, const Project& project) {
    for (std::size_t i = 0; i < project.interfacing.size() && !check.found; ++i) {
        const Interfacing& f = project.interfacing[i];
        const std::string at = "interfacing[" + std::to_string(i) + "]";
        check.id(f.id, at);
        const Piece* piece = find_piece(project, f.piece);
        if (piece == nullptr) {
            check.fail(problem("project.error.bad_reference", at + ".piece"));
            return;
        }
        if (f.region &&
            std::none_of(piece->internals.begin(), piece->internals.end(), [&f](const Path& path) {
                return path.id == *f.region && path.kind == PathKind::region;
            })) {
            check.fail(problem("project.error.bad_reference", at + ".region"));
        }
        if (f.name.empty() || !is_utf8(f.name)) {
            check.fail(problem("project.error.bad_value", at + ".name"));
        }
        for (const fabric::InterfacingField& field : fabric::interfacing_fields()) {
            if (!in_range(f.values.*field.value, field.minimum, field.maximum)) {
                check.fail(problem("project.error.bad_value", at + "." + field.key));
            }
        }
    }
}

// A member of the .fuail container, not project.json itself, whose name ends with one of these.
bool names_member(std::string_view file, std::span<const std::string_view> extensions) {
    return is_utf8(file) && valid_entry_name(file) && file != "project.json" &&
           std::ranges::any_of(extensions, [file](std::string_view ext) {
               return file.size() > ext.size() &&
                      std::equal(ext.begin(), ext.end(),
                                 file.substr(file.size() - ext.size()).begin(), [](char a, char b) {
                                     return a == std::tolower(static_cast<unsigned char>(b));
                                 });
           });
}

void check_motion(Checker& check, const Movement& motion) {
    if (!in_range(motion.fade_s, 0.0, max_fade_s)) {
        check.fail(problem("project.error.bad_value", "motion.fade_s"));
    }
    if (std::ranges::find(frame_rates, motion.fps) == frame_rates.end()) {
        check.fail(problem("project.error.bad_value", "motion.fps"));
    }
    for (std::size_t i = 0; i < motion.recordings.size(); ++i) {
        const Recording& r = motion.recordings[i];
        const std::string at = "motion.recordings[" + std::to_string(i) + "]";
        check.id(r.id, at);
        if (r.name.empty() || !is_utf8(r.name)) {
            check.fail(problem("project.error.bad_value", at + ".name"));
        }
        if (!names_member(r.file, recording_extensions)) {
            check.fail(problem("project.error.bad_value", at + ".file"));
        }
        for (const auto& [part, bone] : r.bones) {
            if (!motion::find_part(part) || bone.empty() || !is_utf8(bone)) {
                check.fail(problem("project.error.bad_value", at + ".bones"));
            }
        }
    }
    if (motion.steps.size() > max_motion_steps) {
        check.fail(problem("project.error.bad_value", "motion.steps"));
    }
    for (std::size_t i = 0; i < motion.steps.size(); ++i) {
        const MotionStep& s = motion.steps[i];
        const std::string at = "motion.steps[" + std::to_string(i) + "]";
        check.id(s.id, at);
        if (!in_range(s.seconds, min_step_s, max_step_s)) {
            check.fail(problem("project.error.bad_value", at + ".seconds"));
        }
        if (!in_range(s.from_s, 0.0, max_from_s)) {
            check.fail(problem("project.error.bad_value", at + ".from_s"));
        }
        if (s.recording
                ? std::ranges::none_of(motion.recordings,
                                       [&s](const Recording& r) { return r.id == *s.recording; })
                : std::ranges::none_of(motion::library(),
                                       [&s](const auto& clip) { return clip.id == s.clip; })) {
            check.fail(problem("project.error.bad_reference",
                               at + (s.recording ? ".recording" : ".clip")));
        }
    }
}

bool in_rotation_range(Point3 r) {
    return in_range(r.x, -max_rotation_deg, max_rotation_deg) &&
           in_range(r.y, -max_rotation_deg, max_rotation_deg) &&
           in_range(r.z, -max_rotation_deg, max_rotation_deg);
}

void check_body(Checker& check, const Body& body) {
    const Body builtin;
    if (body.source == BodySource::builtin) {
        if (body.file != builtin.file || body.scale != builtin.scale || body.transform) {
            check.fail(problem("project.error.bad_value", "scene.body"));
        } else if (std::optional<Message> bad =
                       validate_body_shape(body, "project", "scene.body")) {
            check.fail(*bad);
        }
        return;
    }
    if (!body.parameters.empty() || !body.measurements.empty() || body.pose != builtin.pose) {
        check.fail(problem("project.error.bad_value", "scene.body"));
    }
    if (!names_member(body.file, body_mesh_extensions)) {
        check.fail(problem("project.error.bad_value", "scene.body.file"));
    }
    if (!(body.scale > 0.0) || !(body.scale <= max_body_scale)) {
        check.fail(problem("project.error.bad_value", "scene.body.scale"));
    }
    if (const std::optional<BodyTransform>& t = body.transform;
        t && (!finite(t->position_mm) || !in_rotation_range(t->rotation_deg) ||
              !in_range(t->scale, min_body_transform_scale, max_body_transform_scale))) {
        check.fail(problem("project.error.bad_value", "scene.body.transform"));
    }
}

void check_overrides(Checker& check, const SimulationOverrides& o) {
    const std::string at = "scene.simulation.overrides.";
    const auto number = [&](const std::optional<double>& value, const char* key, double low,
                            double high) {
        if (value && !in_range(*value, low, high)) {
            check.fail(problem("project.error.bad_value", at + key));
        }
    };
    number(o.particle_distance_mm, "particle_distance_mm", mesh::min_particle_distance_mm,
           mesh::max_particle_distance_mm);
    number(o.gravity_m_s2, "gravity_m_s2", 0.0, max_gravity_m_s2);
    number(o.air_damping, "air_damping", 0.0, max_air_damping);
    number(o.global_damping, "global_damping", 0.0, max_global_damping_per_s);
    if (o.substeps && (*o.substeps < 1 || *o.substeps > max_substeps)) {
        check.fail(problem("project.error.bad_value", at + "substeps"));
    }
    if (o.iterations && (*o.iterations < 1 || *o.iterations > max_iterations)) {
        check.fail(problem("project.error.bad_value", at + "iterations"));
    }
}

void check_scene(Checker& check, const Project& project) {
    const Scene& scene = project.scene;
    std::set<Uuid> placed;
    for (std::size_t i = 0; i < scene.placements.size() && !check.found; ++i) {
        const Placement& p = scene.placements[i];
        const std::string at = "scene.placements[" + std::to_string(i) + "]";
        check_scene_piece(check, project, p.piece, placed, at + ".piece");
        if (!finite(p.position_mm)) {
            check.fail(problem("project.error.bad_value", at + ".position_mm"));
        }
        if (!in_rotation_range(p.rotation_deg)) {
            check.fail(problem("project.error.bad_value", at + ".rotation_deg"));
        }
        if (p.wrap_radius_mm &&
            (!(*p.wrap_radius_mm > 0.0) || !(*p.wrap_radius_mm <= max_wrap_radius_mm))) {
            check.fail(problem("project.error.bad_value", at + ".wrap_radius_mm"));
        }
        if (p.bend && !(std::abs(p.bend->height_mm) <= max_bend_mm)) {
            check.fail(problem("project.error.bad_value", at + ".bend.height_mm"));
        }
        if (p.bend && (!(p.bend->radius_mm > 0.0) || !(p.bend->radius_mm <= max_bend_mm))) {
            check.fail(problem("project.error.bad_value", at + ".bend.radius_mm"));
        }
        // Arrangement points belong to the built-in body (FR-AVA-06).
        if (p.arrangement && (scene.body.source != BodySource::builtin ||
                              std::find(arrangement_names.begin(), arrangement_names.end(),
                                        *p.arrangement) == arrangement_names.end())) {
            check.fail(problem("project.error.bad_value", at + ".arrangement"));
        }
        if (p.layer < 0 || p.layer > max_layer) {
            check.fail(problem("project.error.bad_value", at + ".layer"));
        }
    }
    check_body(check, scene.body);
    check_overrides(check, scene.simulation.overrides);
    std::set<Uuid> frozen;
    for (std::size_t i = 0; i < scene.frozen.size() && !check.found; ++i) {
        check_scene_piece(check, project, scene.frozen[i], frozen,
                          "scene.frozen[" + std::to_string(i) + "]");
    }
}

template <typename ProjectT>
auto* find_piece_in(ProjectT& project, const Uuid& id) {
    const auto it = std::find_if(project.pieces.begin(), project.pieces.end(),
                                 [&id](const Piece& p) { return p.id == id; });
    return it == project.pieces.end() ? nullptr : &*it;
}

} // namespace

const Node* find_outline_node(const Piece& piece, const Uuid& id) {
    const auto it = std::find_if(piece.outline.begin(), piece.outline.end(),
                                 [&id](const Node& n) { return n.id == id; });
    return it == piece.outline.end() ? nullptr : &*it;
}

Piece* find_piece(Project& project, const Uuid& id) {
    return find_piece_in(project, id);
}

const Piece* find_piece(const Project& project, const Uuid& id) {
    return find_piece_in(project, id);
}

bool is_utf8(std::string_view text) {
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 0;
        std::uint32_t code = 0;
        std::uint32_t least = 0; // the smallest code point this length may encode
        if (lead < 0x80) {
            ++i;
            continue;
        }
        if ((lead & 0xE0U) == 0xC0) {
            length = 2;
            code = lead & 0x1FU;
            least = 0x80;
        } else if ((lead & 0xF0U) == 0xE0) {
            length = 3;
            code = lead & 0x0FU;
            least = 0x800;
        } else if ((lead & 0xF8U) == 0xF0) {
            length = 4;
            code = lead & 0x07U;
            least = 0x10000;
        } else {
            return false;
        }
        if (text.size() - i < length) {
            return false;
        }
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0U) != 0x80) {
                return false;
            }
            code = (code << 6U) | (next & 0x3FU);
        }
        if (code < least || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
            return false;
        }
        i += length;
    }
    return true;
}
namespace {

struct ParameterRange {
    std::vector<std::string> names;
    std::vector<std::pair<double, double>> ranges; // per name
};

// The built-in body's parameters, read once.
const ParameterRange& body_parameter_table() {
    static const ParameterRange table = [] {
        ParameterRange out;
        std::string ignored;
        if (const std::optional<avatar::BodyModel> model = avatar::BodyModel::builtin(ignored)) {
            for (const avatar::Parameter& p : model->parameters()) {
                out.names.push_back(p.name);
                out.ranges.emplace_back(p.anchors.front(), p.anchors.back());
            }
        }
        return out;
    }();
    return table;
}

} // namespace

const std::vector<std::string>& body_parameter_names() {
    return body_parameter_table().names;
}

std::optional<std::pair<double, double>> body_parameter_range(std::string_view name) {
    const ParameterRange& t = body_parameter_table();
    const auto it = std::find(t.names.begin(), t.names.end(), name);
    if (it == t.names.end()) {
        return std::nullopt;
    }
    return t.ranges[static_cast<std::size_t>(it - t.names.begin())];
}

std::optional<Message> validate_body_shape(const Body& body, std::string_view prefix,
                                           const std::string& path) {
    const std::string key = std::string(prefix).append(".error.bad_value");
    const auto bad = [&](const char* map, const std::string& name) {
        const std::string at = path + "." + map + (is_utf8(name) ? "." + name : std::string());
        return Message{key, {{"path", at}}};
    };
    for (const auto& [name, value] : body.parameters) {
        const std::optional<std::pair<double, double>> range = body_parameter_range(name);
        if (!range || !in_range(value, range->first, range->second)) {
            return bad("parameters", name);
        }
    }
    for (const auto& [name, value] : body.measurements) {
        if (std::find(measurement_names.begin(), measurement_names.end(), name) ==
                measurement_names.end() ||
            !in_range(value, min_measurement_mm, max_measurement_mm)) {
            return bad("measurements", name);
        }
    }
    return std::nullopt;
}

std::optional<Message> validate(const Project& project) {
    Checker check;
    for (std::size_t i = 0; i < project.pieces.size(); ++i) {
        check_piece(check, project.pieces[i], "pieces[" + std::to_string(i) + "]");
    }
    // Linked symmetric pairs name each other, share their axis, and the axis is a line.
    for (std::size_t i = 0; i < project.pieces.size() && !check.found; ++i) {
        const Piece& piece = project.pieces[i];
        if (!piece.symmetry) {
            continue;
        }
        const std::string at = "pieces[" + std::to_string(i) + "].symmetry";
        const Symmetry& s = *piece.symmetry;
        if (!finite(s.axis_start) || !finite(s.axis_end) || s.axis_start == s.axis_end) {
            check.fail(problem("project.error.bad_value", at + ".axis"));
            continue;
        }
        const Piece* partner = s.partner == piece.id ? nullptr : find_piece(project, s.partner);
        if (partner == nullptr || !partner->symmetry || partner->symmetry->partner != piece.id ||
            partner->symmetry->axis_start != s.axis_start ||
            partner->symmetry->axis_end != s.axis_end) {
            check.fail(problem("project.error.bad_reference", at + ".partner"));
        }
    }
    for (std::size_t i = 0; i < project.backgrounds.size(); ++i) {
        const Background& b = project.backgrounds[i];
        const std::string at = "backgrounds[" + std::to_string(i) + "]";
        check.id(b.id, at);
        if (b.image.empty() || !is_utf8(b.image) || !finite(b.origin) ||
            !std::isfinite(b.rotation_degrees) || !(b.mm_per_pixel > 0.0) ||
            !std::isfinite(b.mm_per_pixel) || !(b.opacity >= 0.0 && b.opacity <= 1.0)) {
            check.fail(problem("project.error.bad_value", at));
        }
    }
    check_seams(check, project);
    for (std::size_t i = 0; i < project.fabrics.size(); ++i) {
        const std::string at = "fabrics[" + std::to_string(i) + "]";
        check.id(project.fabrics[i].id, at);
        if (std::optional<Message> bad =
                fabric::validate(project.fabrics[i].fabric, "project", at)) {
            check.fail(*bad);
        }
    }
    for (const auto& [piece, fabric] : project.assignments) {
        const std::string at = "assignments." + piece.to_string();
        if (find_piece(project, piece) == nullptr ||
            std::none_of(project.fabrics.begin(), project.fabrics.end(),
                         [&fabric](const ProjectFabric& f) { return f.id == fabric; })) {
            check.fail(problem("project.error.bad_reference", at));
        }
    }
    if (!check.found) {
        check_pins_and_tacks(check, project);
        check_scene(check, project);
        check_elastics(check, project);
        check_maps(check, project);
        check_interfacing(check, project);
        check_prints(check, project);
        check_motion(check, project.motion);
    }
    return check.found;
}

} // namespace fuail::pattern
