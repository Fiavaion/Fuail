// The fit report (FR-AI-02 stage 1): see fuail/core/fit.hpp and docs/formats/fit-report.md.
#include "../sim/elements.hpp"
#include "parallel.hpp"

#include <fuail/core/cloth.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/uuid.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fuail::fit {

namespace {

using V = sim::detail::V3<double>;
using sim::detail::cross;
using sim::detail::dot;
using sim::detail::length;
using Edge = std::pair<std::uint32_t, std::uint32_t>; // of joined vertices, the lower first

constexpr double degrees = 180.0 / std::numbers::pi;

// The least ease a woven garment needs to be worn and moved in, mm.
struct Need {
    std::string_view tape;
    double ease_mm;
    bool limb;
};
constexpr std::array<Need, 10> needs{{{"neck", 5.0, false},
                                      {"bust", 40.0, false},
                                      {"underbust", 25.0, false},
                                      {"waist", 15.0, false},
                                      {"high_hip", 20.0, false},
                                      {"hip", 25.0, false},
                                      {"bicep", 20.0, true},
                                      {"wrist", 10.0, true},
                                      {"thigh", 25.0, true},
                                      {"calf", 20.0, true}}};

constexpr double comfortable_share = 0.35; // of the strain limit: comfortable to wear
constexpr double knit_limit = 0.25;        // a fabric that stretches further than this is a knit
constexpr double knit_share = 0.25;        // of its strain limit: what a knit may be cut smaller by
constexpr double tight_scale_mm = 15.0;    // each of these short of the ease needed adds 1
constexpr double pressure_kpa = 4.0;
constexpr double region_m2 = 40e-4; // a smaller region counts for less
constexpr double fold_window_m = 0.06;
constexpr double fold_per_m = 20.0; // rms curvature: folds 60 mm apart and 2.5 mm deep to each side
constexpr double slack_share = 0.12;     // of the length cut, taken up by folds across the grain
constexpr double slack_across_mm = 80.0; // to each side, over cloth this wide
constexpr double slack_along_mm = 40.0;  // and this long
constexpr double seam_lean_deg = 4.0;
constexpr double plumb_deg = 4.0;
constexpr double hem_mm = 20.0;
constexpr double collapse_mm = 15.0;
constexpr double follows_m = 0.16; // what lies this near a tight tape follows from it

V to_v(sim::Vec3f p) {
    return {p.x, p.y, p.z};
}
V to_v(sim::Vec3d p) {
    return {p.x, p.y, p.z};
}
sim::Vec3d to_d(V p) {
    return {p.x, p.y, p.z};
}

std::string whole(double x) {
    return std::to_string(std::llround(x));
}

struct Place {
    std::string name; // of "fit.place.*"
    std::vector<V> points;
    bool limb = false;
};

class Reader {
public:
    Reader(const sim::Model& model, std::span<const sim::Vec3f> positions,
           const std::vector<BodyTape>& tapes)
        : model_(model), mesh_(model.mesh), x_(positions.size()),
          join_(cloth::joined_vertices(model)) {
        for (std::size_t v = 0; v < x_.size(); ++v) {
            x_[v] = to_v(positions[v]);
        }
        join();
        set_places(tapes);
    }

    Report read(const std::vector<float>& pressure) {
        ease();
        strain();
        pressed(pressure);
        extra_length();
        folds();
        side_seams();
        plumb();
        hem();
        collapse();
        settle();
        return std::move(report_);
    }

private:
    // ---- The mesh, sewn -------------------------------------------------------------------------

    void join() {
        for (std::uint32_t t = 0; t < mesh_.triangles.size(); ++t) {
            for (int e = 0; e < 3; ++e) {
                edges_[edge(t, e)].push_back(t);
            }
        }
        piece_of_.resize(mesh_.triangles.size());
        for (std::uint32_t p = 0; p < mesh_.pieces.size(); ++p) {
            for (std::uint32_t t = mesh_.piece_triangle_offset[p];
                 t < mesh_.piece_triangle_offset[p + 1]; ++t) {
                piece_of_[t] = p;
            }
        }
    }

    [[nodiscard]] Edge edge(std::uint32_t t, int e) const {
        const auto& tri = mesh_.triangles[t];
        const std::uint32_t a = join_[tri[static_cast<std::size_t>(e)]];
        const std::uint32_t b = join_[tri[static_cast<std::size_t>((e + 1) % 3)]];
        return {std::min(a, b), std::max(a, b)};
    }

    [[nodiscard]] V middle(std::uint32_t t) const {
        const auto& tri = mesh_.triangles[t];
        return (1.0 / 3.0) * (x_[tri[0]] + x_[tri[1]] + x_[tri[2]]);
    }

    [[nodiscard]] double area(std::uint32_t t) const { return model_.params.triangles[t].area; }

    // A length of the triangle's cloth at rest for one of its pattern: less than 1 where it has
    // been painted to shrink.
    [[nodiscard]] double shrunk(std::uint32_t t) const {
        const auto& tri = mesh_.triangles[t];
        const pattern::Vec2 a = mesh_.pattern_mm[tri[1]] - mesh_.pattern_mm[tri[0]];
        const pattern::Vec2 b = mesh_.pattern_mm[tri[2]] - mesh_.pattern_mm[tri[0]];
        return std::sqrt(area(t) / (0.5e-6 * std::abs(a.x * b.y - a.y * b.x)));
    }

    // The triangle's yarns as deformed: warp and weft, 1 long at rest.
    [[nodiscard]] std::pair<V, V> yarns(std::uint32_t t) const {
        const auto& tri = mesh_.triangles[t];
        const auto frame = sim::detail::triangle_frame(
            model_.params.triangles[t], std::array<V, 3>{x_[tri[0]], x_[tri[1]], x_[tri[2]]});
        return {frame.fu, frame.fv};
    }

    // ---- Places ---------------------------------------------------------------------------------

    void set_places(const std::vector<BodyTape>& tapes) {
        V sum{};
        for (const V& p : x_) {
            sum = sum + p;
        }
        axis_ = (1.0 / static_cast<double>(std::max<std::size_t>(x_.size(), 1))) * sum;
        for (const BodyTape& tape : tapes) {
            const auto need = std::ranges::find(needs, std::string_view(tape.name), &Need::tape);
            Place place{.name = tape.name, .points = {}, .limb = false};
            for (const sim::Vec3d& p : tape.points) {
                place.points.push_back(to_v(p));
            }
            if (place.points.empty()) {
                continue;
            }
            if (tape.name == "shoulder_width") {
                place.name = "shoulder";
                place.points = {place.points.front(), place.points.back()};
                places_.push_back(std::move(place));
                continue;
            }
            if (need == needs.end() || !tape.closed) {
                continue;
            }
            place.limb = need->limb;
            if (tape.name == "waist") {
                axis_ = centre(place.points);
            }
            tapes_.push_back(
                {tape.name, need->limb ? 1 : 0, tape.length_mm, need->ease_mm, place.points});
            places_.push_back(place);
            if (need->limb) {
                for (V& p : place.points) {
                    p.x = -p.x;
                }
                tapes_.push_back({tape.name, -1, tape.length_mm, need->ease_mm, place.points});
                places_.push_back(std::move(place));
            }
        }
    }

    static V centre(const std::vector<V>& points) {
        V sum{};
        for (const V& p : points) {
            sum = sum + p;
        }
        return (1.0 / static_cast<double>(points.size())) * sum;
    }

    // Which side of the body a direction from its axis faces.
    static std::string_view facing(double x, double z) {
        if (std::abs(x) > std::abs(z)) {
            return x > 0.0 ? "fit.side.left" : "fit.side.right";
        }
        return z > 0.0 ? "fit.side.front" : "fit.side.back";
    }

    [[nodiscard]] const Place* place_of(V at) const {
        const Place* nearest = nullptr;
        double least = std::numeric_limits<double>::infinity();
        for (const Place& place : places_) {
            for (const V& p : place.points) {
                const double d = length(p - at);
                if (d < least) {
                    least = d;
                    nearest = &place;
                }
            }
        }
        return nearest;
    }

    void locate(Finding& f, V at) const {
        f.at = to_d(at);
        const Place* const nearest = place_of(at);
        const bool limb = nearest != nullptr && (nearest->limb || nearest->name == "shoulder");
        f.place = nearest != nullptr ? "fit.place." + nearest->name : "fit.place.garment";
        f.side = limb ? (at.x > axis_.x ? "fit.side.left" : "fit.side.right")
                      : facing(at.x - axis_.x, at.z - axis_.z);
    }

    void add(FindingKind kind, double severity, Message text, V at,
             std::vector<std::uint32_t> triangles) {
        Finding f;
        f.kind = kind;
        f.severity = severity;
        f.text = std::move(text);
        locate(f, at);
        double least = std::numeric_limits<double>::infinity();
        for (const std::uint32_t t : triangles) {
            if (const double d = length(middle(t) - at); d < least) {
                least = d;
                const auto& tri = mesh_.triangles[t];
                f.at_piece = mesh_.pieces[piece_of_[t]];
                f.at_mm = (1.0 / 3.0) * (mesh_.pattern_mm[tri[0]] + mesh_.pattern_mm[tri[1]] +
                                         mesh_.pattern_mm[tri[2]]);
            }
        }
        std::set<std::uint32_t> pieces;
        for (const std::uint32_t t : triangles) {
            pieces.insert(piece_of_[t]);
        }
        for (const std::uint32_t p : pieces) {
            f.pieces.push_back(mesh_.pieces[p]);
        }
        f.triangles = std::move(triangles);
        report_.findings.push_back(std::move(f));
    }

    // ---- Ease -----------------------------------------------------------------------------------

    struct Tape {
        std::string name;
        int side = 0;
        double length_mm = 0.0;
        double need_mm = 0.0;
        std::vector<V> points;
    };

    // One loop of cloth cut by the plane of a tape.
    struct Loop {
        double rest_mm = 0.0;
        double turns = 0.0; // round the tape's centre
        double reach = 0.0; // mean distance from it, m
        double stretch_limit = 0.0;
        std::vector<std::uint32_t> triangles;
    };

    [[nodiscard]] std::vector<Loop> cut(V centre, V normal, V across) const {
        const V up = cross(normal, across);
        const auto height = [&](std::uint32_t v) { return dot(normal, x_[join_[v]] - centre); };
        const auto crosses = [&](const Edge& e) {
            return (height(e.first) >= 0.0) != (height(e.second) >= 0.0);
        };
        // Where the plane cuts edge `e` of triangle t: in the world, and in its pattern.
        const auto point = [&](std::uint32_t t, const Edge& e) {
            const auto& tri = mesh_.triangles[t];
            std::uint32_t a = tri[0];
            std::uint32_t b = tri[0];
            for (const std::uint32_t v : tri) {
                a = join_[v] == e.first ? v : a;
                b = join_[v] == e.second ? v : b;
            }
            const double ha = height(a);
            const double s = ha / (ha - height(b));
            return std::pair{x_[a] + s * (x_[b] - x_[a]),
                             mesh_.pattern_mm[a] + s * (mesh_.pattern_mm[b] - mesh_.pattern_mm[a])};
        };
        std::vector<Loop> loops;
        std::vector<std::uint8_t> used(mesh_.triangles.size(), 0);
        for (std::uint32_t seed = 0; seed < mesh_.triangles.size(); ++seed) {
            if (used[seed] != 0) {
                continue;
            }
            std::array<Edge, 2> ends{};
            int found = 0;
            for (int e = 0; e < 3 && found < 2; ++e) {
                if (crosses(edge(seed, e))) {
                    ends[static_cast<std::size_t>(found++)] = edge(seed, e);
                }
            }
            if (found < 2) {
                continue;
            }
            Loop loop;
            double weight = 0.0;
            std::uint32_t t = seed;
            Edge in = ends[0];
            bool closed = false;
            while (true) {
                used[t] = 1;
                Edge out = in;
                for (int e = 0; e < 3; ++e) {
                    if (edge(t, e) != in && crosses(edge(t, e))) {
                        out = edge(t, e);
                    }
                }
                const auto [wa, pa] = point(t, in);
                const auto [wb, pb] = point(t, out);
                const V a = wa - centre;
                const V b = wb - centre;
                const double ax = dot(a, across);
                const double ay = dot(a, up);
                const double bx = dot(b, across);
                const double by = dot(b, up);
                const double mm = shrunk(t) * std::hypot(pb.x - pa.x, pb.y - pa.y);
                loop.rest_mm += mm;
                loop.turns += std::atan2(ax * by - ay * bx, ax * bx + ay * by);
                loop.reach += mm * std::hypot(ax, ay);
                const double limit = model_.params.triangles[t].strain_limit - 1.0;
                loop.stretch_limit += mm * limit;
                weight += mm;
                loop.triangles.push_back(t);
                if (out == ends[0]) {
                    closed = true;
                    break;
                }
                const auto& round = edges_.at(out);
                const auto next =
                    std::ranges::find_if(round, [&](std::uint32_t n) { return used[n] == 0; });
                if (next == round.end()) {
                    break;
                }
                t = *next;
                in = out;
            }
            loop.turns = std::abs(loop.turns) / (2.0 * std::numbers::pi);
            if (closed && weight > 0.0 && loop.turns > 0.5) {
                loop.reach /= weight;
                loop.stretch_limit /= weight;
                loops.push_back(std::move(loop));
            }
        }
        return loops;
    }

    void ease() {
        for (const Tape& tape : tapes_) {
            const V c = centre(tape.points);
            V normal{};
            double radius = 0.0;
            for (std::size_t i = 0; i < tape.points.size(); ++i) {
                normal = normal +
                         cross(tape.points[i] - c, tape.points[(i + 1) % tape.points.size()] - c);
                radius += length(tape.points[i] - c) / static_cast<double>(tape.points.size());
            }
            if (!(length(normal) > 0.0)) {
                continue;
            }
            normal = (1.0 / length(normal)) * normal;
            V across = tape.points[0] - c;
            across = across - dot(across, normal) * normal;
            across = (1.0 / length(across)) * across;
            const Loop* tightest = nullptr;
            const std::vector<Loop> loops = cut(c, normal, across);
            for (const Loop& loop : loops) {
                // Cloth that goes round the torso as well is not round this limb.
                if ((tape.side == 0 || loop.reach < 2.5 * radius) &&
                    (tightest == nullptr || loop.rest_mm < tightest->rest_mm)) {
                    tightest = &loop;
                }
            }
            if (tightest == nullptr) {
                continue;
            }
            Ease e{.tape = tape.name,
                   .side = tape.side,
                   .body_mm = tape.length_mm,
                   .garment_mm = tightest->rest_mm,
                   .needed_mm = tightest->stretch_limit > knit_limit
                                    ? -knit_share * tightest->stretch_limit * tape.length_mm
                                    : tape.need_mm};
            const double lacking = e.needed_mm - e.ease_mm();
            if (lacking > 0.0) {
                const bool small = e.ease_mm() < 0.0;
                add(FindingKind::tight, 1.0 + lacking / tight_scale_mm,
                    {small ? "fit.finding.tight" : "fit.finding.little_ease",
                     {{"mm", whole(std::abs(e.ease_mm()))}, {"more", whole(lacking)}}},
                    c, tightest->triangles);
                Finding& f = report_.findings.back();
                f.place = "fit.place." + tape.name;
                f.side = tape.side == 0 ? "" : tape.side > 0 ? "fit.side.left" : "fit.side.right";
                f.amount = lacking;
                std::map<std::uint32_t, std::pair<pattern::Vec2, double>> middles;
                for (const std::uint32_t t : tightest->triangles) {
                    auto& [sum, count] = middles[piece_of_[t]];
                    for (const std::uint32_t v : mesh_.triangles[t]) {
                        sum = sum + mesh_.pattern_mm[v];
                        count += 1.0;
                    }
                }
                for (const auto& [p, m] : middles) {
                    f.round.push_back({mesh_.pieces[p], (1.0 / m.second) * m.first});
                }
                tight_.push_back(&tape);
            }
            report_.ease.push_back(std::move(e));
        }
    }

    // ---- Strain and pressure --------------------------------------------------------------------

    // Joined patches of the triangles whose value (in units of its threshold) is over 1.
    void regions(const std::vector<double>& value, FindingKind kind,
                 const std::function<Message(double)>& text) {
        std::vector<std::uint8_t> used(value.size(), 0);
        for (std::uint32_t seed = 0; seed < value.size(); ++seed) {
            if (used[seed] != 0 || !(value[seed] > 1.0)) {
                continue;
            }
            std::vector<std::uint32_t> patch{seed};
            used[seed] = 1;
            double size = 0.0;
            double total = 0.0;
            V at{};
            for (std::size_t i = 0; i < patch.size(); ++i) {
                const std::uint32_t t = patch[i];
                size += area(t);
                total += area(t) * value[t];
                at = at + area(t) * middle(t);
                for (int e = 0; e < 3; ++e) {
                    for (const std::uint32_t n : edges_.at(edge(t, e))) {
                        if (used[n] == 0 && value[n] > 1.0) {
                            used[n] = 1;
                            patch.push_back(n);
                        }
                    }
                }
            }
            const double mean = total / size;
            const double severity = mean * std::min(1.0, size / region_m2);
            if (severity > 1.0) {
                add(kind, severity, text(mean), (1.0 / size) * at, std::move(patch));
            }
        }
    }

    // Each triangle's value averaged with its neighbours', so that one stretched triangle at a
    // seam's end is not a region.
    [[nodiscard]] std::vector<double> smoothed(const std::vector<double>& value) const {
        std::vector<double> at(x_.size(), 0.0);
        std::vector<double> share(x_.size(), 0.0);
        for (std::uint32_t t = 0; t < value.size(); ++t) {
            for (const std::uint32_t v : mesh_.triangles[t]) {
                at[join_[v]] += area(t) * value[t];
                share[join_[v]] += area(t);
            }
        }
        std::vector<double> out(value.size(), 0.0);
        for (std::uint32_t t = 0; t < value.size(); ++t) {
            for (const std::uint32_t v : mesh_.triangles[t]) {
                out[t] += at[join_[v]] / (3.0 * share[join_[v]]);
            }
        }
        return out;
    }

    void strain() {
        std::vector<double> value(mesh_.triangles.size());
        double comfort = 0.0;
        for (std::uint32_t t = 0; t < value.size(); ++t) {
            const auto [warp, weft] = yarns(t);
            comfort = comfortable_share * (model_.params.triangles[t].strain_limit - 1.0);
            value[t] = comfort > 0.0 ? (std::max(length(warp), length(weft)) - 1.0) / comfort : 0.0;
        }
        regions(smoothed(value), FindingKind::strain,
                [](double) { return Message{"fit.finding.strain", {}}; });
    }

    void pressed(const std::vector<float>& pressure) {
        std::vector<double> value(mesh_.triangles.size());
        for (std::uint32_t t = 0; t < value.size(); ++t) {
            for (const std::uint32_t v : mesh_.triangles[t]) {
                value[t] += static_cast<double>(pressure[v]) / (3.0 * pressure_kpa);
            }
        }
        regions(smoothed(value), FindingKind::pressure,
                [](double) { return Message{"fit.finding.pressure", {}}; });
    }

    // The direction of the warp in a triangle's pattern.
    [[nodiscard]] pattern::Vec2 grain(std::uint32_t t) const {
        // `rest` takes the pattern's edges, in the grain's frame, to the triangle's own.
        const auto& m = model_.params.triangles[t].rest;
        const auto& tri = mesh_.triangles[t];
        const pattern::Vec2 a = mesh_.pattern_mm[tri[1]] - mesh_.pattern_mm[tri[0]];
        const pattern::Vec2 b = mesh_.pattern_mm[tri[2]] - mesh_.pattern_mm[tri[0]];
        const pattern::Vec2 g{m[0] * a.x + m[2] * b.x, m[0] * a.y + m[2] * b.y};
        return (1.0 / std::hypot(g.x, g.y)) * g;
    }

    // Cloth hanging in folds across itself: the grain, averaged over a wide, short part of the
    // piece, is shorter than it was cut, as it goes in and out over each fold.
    void extra_length() {
        std::vector<V> warp(mesh_.triangles.size());
        std::vector<pattern::Vec2> flat(mesh_.triangles.size());
        for (std::uint32_t t = 0; t < warp.size(); ++t) {
            warp[t] = yarns(t).first;
            const auto& tri = mesh_.triangles[t];
            flat[t] = (1.0 / 3.0) * (mesh_.pattern_mm[tri[0]] + mesh_.pattern_mm[tri[1]] +
                                     mesh_.pattern_mm[tri[2]]);
        }
        // Each piece's triangles by square cells of its pattern, so that a triangle looks only at
        // those near it.
        const double cell = std::hypot(slack_along_mm, slack_across_mm);
        using Cell = std::array<std::int64_t, 3>; // the piece, and the cell across and up
        const auto cell_of = [&](std::uint32_t t) {
            return Cell{piece_of_[t], static_cast<std::int64_t>(std::floor(flat[t].x / cell)),
                        static_cast<std::int64_t>(std::floor(flat[t].y / cell))};
        };
        std::map<Cell, std::vector<std::uint32_t>> cells;
        for (std::uint32_t t = 0; t < warp.size(); ++t) {
            cells[cell_of(t)].push_back(t);
        }
        std::vector<double> value(warp.size(), 0.0);
        detail::each(warp.size(), [&](std::size_t i) {
            const auto t = static_cast<std::uint32_t>(i);
            const pattern::Vec2 g = grain(t);
            V sum{};
            double size = 0.0;
            const Cell here = cell_of(t);
            for (int c = 0; c < 9; ++c) {
                const auto near = cells.find({here[0], here[1] + c % 3 - 1, here[2] + c / 3 - 1});
                if (near == cells.end()) {
                    continue;
                }
                for (const std::uint32_t n : near->second) {
                    const pattern::Vec2 d = flat[n] - flat[t];
                    if (std::abs(d.x * g.x + d.y * g.y) < slack_along_mm &&
                        std::abs(d.x * g.y - d.y * g.x) < slack_across_mm) {
                        sum = sum + area(n) * warp[n];
                        size += area(n);
                    }
                }
            }
            // Only cloth that hangs, away from its edges: a collar's grain bends round the neck,
            // and an armhole's edge turns over.
            if (size > 0.9 * 4e-6 * slack_along_mm * slack_across_mm &&
                std::abs(sum.y) > 0.8 * length(sum)) {
                value[t] = (1.0 - length(sum) / size) / slack_share;
            }
        });
        regions(value, FindingKind::extra_length,
                [](double) { return Message{"fit.finding.extra_length", {}}; });
        for (Finding& f : report_.findings) {
            if (f.kind != FindingKind::extra_length) {
                continue;
            }
            // The share folded away, over the height of the patch along the grain.
            double low = std::numeric_limits<double>::infinity();
            double high = -low;
            double share = 0.0;
            for (const std::uint32_t t : f.triangles) {
                const pattern::Vec2 g = grain(t);
                low = std::min(low, flat[t].x * g.x + flat[t].y * g.y);
                high = std::max(high, flat[t].x * g.x + flat[t].y * g.y);
                share += slack_share * value[t] / static_cast<double>(f.triangles.size());
            }
            f.amount = share * (high - low);
        }
    }

    // ---- Folds ----------------------------------------------------------------------------------

    using S = sim::detail::S3<double>;

    static S square(const S& a) {
        const V r0{a.xx, a.xy, a.xz};
        const V r1{a.xy, a.yy, a.yz};
        const V r2{a.xz, a.yz, a.zz};
        return {dot(r0, r0), dot(r1, r1), dot(r2, r2), dot(r0, r1), dot(r0, r2), dot(r1, r2)};
    }

    struct Fold {
        V at{};
        V along{};
        double curve = 0.0; // rms, 1/m
        double lean = 0.0;  // of its line from the vertical, degrees
        std::vector<std::uint32_t> triangles;
    };

    void folds() {
        // How the cloth curves at each vertex, as a tensor whose axis lies along the fold.
        std::vector<S> bend(x_.size());
        std::vector<double> share(x_.size(), 0.0);
        for (std::uint32_t t = 0; t < mesh_.triangles.size(); ++t) {
            for (const std::uint32_t v : mesh_.triangles[t]) {
                share[v] += area(t) / 3.0;
            }
        }
        for (std::size_t h = 0; h < mesh_.hinges.size(); ++h) {
            const sim::Hinge& hinge = mesh_.hinges[h];
            if (hinge.seam_pairs[0] != sim::no_index) {
                continue; // the seam's own ridge
            }
            const std::array<V, 4> p{x_[hinge.v[0]], x_[hinge.v[1]], x_[hinge.v[2]],
                                     x_[hinge.v[3]]};
            const double turn = sim::detail::hinge_turn<double>(
                sim::detail::hinge_angle<double>(p, nullptr), model_.params.hinges[h].rest_angle);
            const V along = p[3] - p[2];
            // A hinge names its two sides in no fixed order; the pattern tells which way it bends.
            const pattern::Vec2 edge = mesh_.pattern_mm[hinge.v[3]] - mesh_.pattern_mm[hinge.v[2]];
            const pattern::Vec2 side = mesh_.pattern_mm[hinge.v[0]] - mesh_.pattern_mm[hinge.v[2]];
            const double sign = edge.x * side.y - edge.y * side.x > 0.0 ? 1.0 : -1.0;
            const double len = length(along);
            if (len > 0.0) {
                for (const std::uint32_t v : hinge.v) {
                    sim::detail::add_outer(bend[v], 0.25 * sign * turn / len, along);
                }
            }
        }
        for (std::size_t v = 0; v < bend.size(); ++v) {
            S mean{};
            if (share[v] > 0.0) {
                sim::detail::add_scaled(mean, 1.0 / share[v], bend[v]);
            }
            bend[v] = mean;
        }
        std::vector<Fold> found;
        for (std::uint32_t p = 0; p < mesh_.pieces.size(); ++p) {
            std::vector<V> seeds;
            for (std::uint32_t v = mesh_.piece_vertex_offset[p];
                 v < mesh_.piece_vertex_offset[p + 1]; ++v) {
                if (std::ranges::all_of(seeds, [&](const V& s) {
                        return length(s - x_[v]) > 0.8 * fold_window_m;
                    })) {
                    seeds.push_back(x_[v]);
                }
            }
            for (const V& seed : seeds) {
                if (const std::optional<Fold> f = window(p, seed, bend, share)) {
                    found.push_back(*f);
                }
            }
        }
        // Folds of one kind next to each other make one finding.
        std::vector<std::uint8_t> used(found.size(), 0);
        for (std::size_t seed = 0; seed < found.size(); ++seed) {
            if (used[seed] != 0) {
                continue;
            }
            std::vector<std::size_t> group{seed};
            used[seed] = 1;
            double curve = 0.0;
            V at{};
            std::vector<std::uint32_t> triangles;
            for (std::size_t i = 0; i < group.size(); ++i) {
                const Fold& f = found[group[i]];
                curve += f.curve;
                at = at + f.at;
                triangles.insert(triangles.end(), f.triangles.begin(), f.triangles.end());
                for (std::size_t n = 0; n < found.size(); ++n) {
                    if (used[n] == 0 && length(found[n].at - f.at) < 1.6 * fold_window_m &&
                        std::abs(dot(found[n].along, f.along)) > 0.8) {
                        used[n] = 1;
                        group.push_back(n);
                    }
                }
            }
            const auto n = static_cast<double>(group.size());
            const double severity = curve / n / fold_per_m * std::min(1.0, std::sqrt(n / 3.0));
            if (group.size() < 2 || !(severity > 1.0)) {
                continue;
            }
            std::ranges::sort(triangles);
            const auto rest = std::ranges::unique(triangles);
            triangles.erase(rest.begin(), rest.end());
            add(FindingKind::drag_lines, severity, {"fit.finding.drag_lines", {}}, (1.0 / n) * at,
                std::move(triangles));
            from(group, found, report_.findings.back());
        }
    }

    // The folds of piece p round a point, when they are strong, run one way and do not hang.
    [[nodiscard]] std::optional<Fold> window(std::uint32_t p, V seed, const std::vector<S>& bend,
                                             const std::vector<double>& share) const {
        S mean{};
        S squares{};
        double size = 0.0;
        for (std::uint32_t v = mesh_.piece_vertex_offset[p]; v < mesh_.piece_vertex_offset[p + 1];
             ++v) {
            if (length(x_[v] - seed) < fold_window_m) {
                sim::detail::add_scaled(mean, share[v], bend[v]);
                sim::detail::add_scaled(squares, share[v], square(bend[v]));
                size += share[v];
            }
        }
        if (size < 0.4 * std::numbers::pi * fold_window_m * fold_window_m) {
            return std::nullopt;
        }
        // Less the part's own roundness: a body curves one way, folds go in and out.
        S vary{};
        sim::detail::add_scaled(vary, 1.0 / size, squares);
        S m{};
        sim::detail::add_scaled(m, 1.0 / size, mean);
        sim::detail::add_scaled(vary, -1.0, square(m));
        V axis{0.6, 0.5, 0.4};
        double strongest = 0.0;
        for (int i = 0; i < 40; ++i) {
            const V next = mul(vary, axis);
            strongest = length(next);
            if (!(strongest > 0.0)) {
                return std::nullopt;
            }
            axis = (1.0 / strongest) * next;
        }
        Fold f{
            .at = seed, .along = axis, .curve = std::sqrt(strongest), .lean = 0.0, .triangles = {}};
        f.lean = degrees * std::acos(std::min(1.0, std::abs(axis.y)));
        if (f.curve < 0.7 * fold_per_m || strongest < 0.75 * (vary.xx + vary.yy + vary.zz) ||
            f.lean < 25.0 || f.lean > 65.0) { // hanging, or extra length
            return std::nullopt;
        }
        for (std::uint32_t t = mesh_.piece_triangle_offset[p];
             t < mesh_.piece_triangle_offset[p + 1]; ++t) {
            if (length(middle(t) - seed) < fold_window_m) {
                f.triangles.push_back(t);
            }
        }
        return f;
    }

    // Slanting folds whose lines meet near one place radiate from it: that is where the fault is.
    void from(const std::vector<std::size_t>& group, const std::vector<Fold>& found, Finding& f) {
        S lines{};
        V sum{};
        for (const std::size_t i : group) {
            S across{};
            sim::detail::add_diagonal(across, 1.0);
            sim::detail::add_outer(across, -1.0, found[i].along);
            sim::detail::add_scaled(lines, 1.0, across);
            sum = sum + mul(across, found[i].at);
        }
        V meet{};
        if (!sim::detail::solve(lines, sum, meet)) {
            return;
        }
        const V here = to_v(f.at);
        double off = 0.0;
        for (const std::size_t i : group) {
            const V d = meet - found[i].at;
            off = std::max(off, length(d - dot(d, found[i].along) * found[i].along));
        }
        if (off < 0.05 && length(meet - here) < 0.3) {
            locate(f, meet);
            f.text.key = "fit.finding.drag_lines_from";
        }
    }

    // ---- Balance --------------------------------------------------------------------------------

    void side_seams() {
        std::map<std::uint32_t, std::vector<const sim::SewingPair*>> seams;
        for (const sim::SewingPair& p : model_.constraints.sewing) {
            seams[p.seam].push_back(&p);
        }
        for (const auto& [seam, pairs] : seams) {
            V sum{};
            double low = std::numeric_limits<double>::infinity();
            double high = -low;
            for (const sim::SewingPair* p : pairs) {
                sum = sum + x_[p->a];
                low = std::min(low, x_[p->a].y);
                high = std::max(high, x_[p->a].y);
            }
            const V c = (1.0 / static_cast<double>(pairs.size())) * sum;
            // Down the side of the body: long, upright and nearer the side than the front.
            if (high - low < 0.2 || std::abs(c.x - axis_.x) < 1.2 * std::abs(c.z - axis_.z)) {
                continue;
            }
            double yy = 0.0;
            double yz = 0.0;
            double yx = 0.0;
            for (const sim::SewingPair* p : pairs) {
                const V d = x_[p->a] - c;
                yy += d.y * d.y;
                yz += d.y * d.z;
                yx += d.y * d.x;
            }
            if (std::abs(yx / yy) > 0.6) {
                continue; // under an arm
            }
            const std::uint32_t half = pairs[pairs.size() / 2]->a;
            const auto next = std::ranges::upper_bound(mesh_.piece_vertex_offset, half);
            const auto piece = std::distance(mesh_.piece_vertex_offset.begin(), next) - 1;
            report_.side_seams.push_back(
                {mesh_.pieces[static_cast<std::size_t>(piece)], mesh_.pattern_mm[half]});
            const double lean = -degrees * std::atan(yz / yy); // forwards as it goes down
            const double severity = std::abs(lean) / seam_lean_deg;
            if (severity > 1.0) {
                std::set<std::uint32_t> touched;
                for (const sim::SewingPair* p : pairs) {
                    touched.insert(join_[p->a]);
                }
                add(FindingKind::side_seam, severity,
                    {lean > 0.0 ? "fit.finding.side_seam_forward" : "fit.finding.side_seam_back",
                     {{"degrees", whole(std::abs(lean))}}},
                    c, round(touched));
                report_.findings.back().place = "fit.place.side_seam";
                report_.findings.back().amount = lean;
                front_first(report_.findings.back());
                report_.findings.back().side = c.x > axis_.x ? "fit.side.left" : "fit.side.right";
            }
        }
    }

    void front_first(Finding& f) const {
        std::map<Uuid, std::pair<double, int>> depth;
        for (const std::uint32_t t : f.triangles) {
            auto& [sum, count] = depth[mesh_.pieces[piece_of_[t]]];
            sum += middle(t).z;
            ++count;
        }
        const auto mean = [&](const Uuid& id) { return depth.at(id).first / depth.at(id).second; };
        std::ranges::sort(f.pieces,
                          [&](const Uuid& a, const Uuid& b) { return mean(a) > mean(b); });
    }

    // The triangles with a corner at one of these joined vertices.
    [[nodiscard]] std::vector<std::uint32_t> round(const std::set<std::uint32_t>& joined) const {
        std::vector<std::uint32_t> out;
        for (std::uint32_t t = 0; t < mesh_.triangles.size(); ++t) {
            if (std::ranges::any_of(mesh_.triangles[t],
                                    [&](std::uint32_t v) { return joined.contains(join_[v]); })) {
                out.push_back(t);
            }
        }
        return out;
    }

    void plumb() {
        for (const double front : {1.0, -1.0}) {
            std::vector<std::uint32_t> on;
            V sum{};
            V at{};
            pattern::Vec2 upright{};
            double size = 0.0;
            for (std::uint32_t t = 0; t < mesh_.triangles.size(); ++t) {
                const V m = middle(t);
                if (std::abs(m.x - axis_.x) > 0.04 || front * (m.z - axis_.z) < 0.02) {
                    continue;
                }
                const auto [along, weft] = yarns(t);
                V warp = along;
                warp = (warp.y < 0.0 ? -1.0 : 1.0) * warp;
                if (warp.y < 0.87 * length(warp)) {
                    continue; // cut on the bias, or lying across
                }
                on.push_back(t);
                size += area(t);
                sum = sum + area(t) * warp;
                // Up, as the pattern sees it: how much the cloth climbs along each of its threads.
                const pattern::Vec2 g = grain(t);
                upright = upright + area(t) * (along.y * g + weft.y * pattern::Vec2{-g.y, g.x});
                at = at + area(t) * m;
            }
            if (size < 100e-4) {
                continue;
            }
            const double lean = degrees * std::atan2(sum.x, sum.y);
            const double severity = std::abs(lean) / plumb_deg;
            if (severity > 1.0) {
                add(FindingKind::plumb, severity,
                    {"fit.finding.plumb", {{"degrees", whole(std::abs(lean))}}}, (1.0 / size) * at,
                    std::move(on));
                report_.findings.back().place = "fit.place.centre";
                report_.findings.back().plumb = (1.0 / std::hypot(upright.x, upright.y)) * upright;
            }
        }
    }

    // A closed free edge of the garment, by its joined vertices.
    struct Rim {
        std::vector<std::uint32_t> loop;
        double height = 0.0; // mean, m
    };

    // How far a loop turns round the upright line through a point.
    [[nodiscard]] double turns(const std::vector<std::uint32_t>& loop, V centre) const {
        double out = 0.0;
        for (std::size_t i = 0; i < loop.size(); ++i) {
            const V a = x_[loop[i]] - centre;
            const V b = x_[loop[(i + 1) % loop.size()]] - centre;
            out += std::atan2(a.x * b.z - a.z * b.x, a.x * b.x + a.z * b.z);
        }
        return std::abs(out);
    }

    // The hem is the lowest free edge that goes round the body. On trousers that edge is the
    // waist, and each leg has a hem.
    void hem() {
        std::map<std::uint32_t, std::vector<std::uint32_t>> next;
        for (const auto& [e, on] : edges_) {
            if (on.size() == 1) {
                next[e.first].push_back(e.second);
                next[e.second].push_back(e.first);
            }
        }
        std::set<std::uint32_t> used;
        std::optional<Rim> body;
        std::vector<std::pair<Rim, V>> others; // round something else, with their centres
        for (const auto& [seed, ends] : next) {
            if (used.contains(seed)) {
                continue;
            }
            Rim rim{.loop = {seed}};
            used.insert(seed);
            for (bool more = true; more;) { // joined end to end
                more = false;
                for (const std::uint32_t n : next.at(rim.loop.back())) {
                    if (!used.contains(n)) {
                        used.insert(n);
                        rim.loop.push_back(n);
                        more = true;
                        break;
                    }
                }
            }
            V middle{};
            for (const std::uint32_t v : rim.loop) {
                middle = middle + (1.0 / static_cast<double>(rim.loop.size())) * x_[v];
            }
            rim.height = middle.y;
            if (turns(rim.loop, axis_) > std::numbers::pi) {
                if (!body || rim.height < body->height) {
                    body = std::move(rim);
                }
            } else if (turns(rim.loop, middle) > std::numbers::pi) {
                others.emplace_back(std::move(rim), middle);
            }
        }
        std::array<const std::pair<Rim, V>*, 2> legs{}; // the lowest edge round each
        for (const auto& other : others) {
            if (body && other.first.height > body->height) {
                continue;
            }
            const Place* const place = place_of(other.second);
            if (place == nullptr) {
                return; // a body without tapes: this may be a leg or a sleeve
            }
            if (place->name == "thigh" || place->name == "calf") {
                auto& leg = legs[other.second.x > axis_.x ? 0 : 1];
                if (leg == nullptr || other.first.height < leg->first.height) {
                    leg = &other;
                }
            }
        }
        if (legs[0] == nullptr && legs[1] == nullptr) {
            if (body) {
                level(*body, axis_, {});
            }
            return;
        }
        for (const auto* leg : legs) {
            if (leg != nullptr) {
                level(leg->first, leg->second,
                      leg->second.x > axis_.x ? "fit.side.left" : "fit.side.right");
            }
        }
    }

    // Reports a hem that tilts, going round the upright line through `centre`: on the leg on
    // `side`, or, with that empty, on the side where it hangs lowest.
    void level(const Rim& hem, V centre, std::string_view side) {
        const std::vector<std::uint32_t>& loop = hem.loop;
        if (loop.size() < 8) {
            return;
        }
        // Which way it tilts: the height's first harmonic round the body, so flutes do not count.
        double c = 0.0;
        double s = 0.0;
        for (std::size_t i = 0; i < loop.size(); ++i) {
            const V a = x_[loop[i]] - centre;
            const V b = x_[loop[(i + 1) % loop.size()]] - centre;
            const double turn = std::abs(std::atan2(a.x * b.z - a.z * b.x, a.x * b.x + a.z * b.z));
            const double angle = std::atan2(a.z + b.z, a.x + b.x);
            const double y = 0.5 * (x_[loop[i]].y + x_[loop[(i + 1) % loop.size()]].y);
            c += turn * (y - hem.height) * std::cos(angle);
            s += turn * (y - hem.height) * std::sin(angle);
        }
        const double reach = std::hypot(c, s);
        if (!(reach > 0.0)) {
            return;
        }
        // How much lower the low quarter of the way round hangs than the high quarter opposite.
        std::array<double, 2> sum{};
        std::array<int, 2> count{};
        V at{centre.x, hem.height, centre.z};
        double lowest_way = -1.0;
        for (const std::uint32_t v : loop) {
            const V d = x_[v] - centre;
            const double up = (d.x * c + d.z * s) / (reach * std::hypot(d.x, d.z));
            if (std::abs(up) > std::numbers::sqrt2 / 2.0) {
                const std::size_t high = up > 0.0 ? 1 : 0;
                sum[high] += x_[v].y;
                ++count[high];
            }
            if (-up > lowest_way) {
                lowest_way = -up;
                at = x_[v];
            }
        }
        if (count[0] == 0 || count[1] == 0) {
            return;
        }
        const double tilt = 1e3 * (sum[1] / count[1] - sum[0] / count[0]);
        const double severity = tilt / hem_mm;
        if (severity > 1.0) {
            add(FindingKind::hem, severity, {"fit.finding.hem", {{"mm", whole(tilt)}}}, at,
                round({loop.begin(), loop.end()}));
            report_.findings.back().side =
                side.empty() ? facing(at.x - centre.x, at.z - centre.z) : side;
            report_.findings.back().place = "fit.place.hem";
            report_.findings.back().amount = tilt;
        }
    }

    // ---- Collapse -------------------------------------------------------------------------------

    // A free edge that was set standing above the seam or pins that hold it, and has dropped.
    void collapse() {
        std::vector<std::uint8_t> held(x_.size(), 0);
        for (const sim::SewingPair& p : model_.constraints.sewing) {
            held[p.a] = held[p.b] = 1;
        }
        for (const sim::Pin& p : model_.constraints.pins) {
            for (const std::uint32_t v : mesh_.triangles[p.at.triangle]) {
                held[v] = 1;
            }
        }
        const auto start = [&](std::uint32_t v) {
            return static_cast<double>(mesh_.positions[v].y) + mesh_.origin.y;
        };
        for (std::uint32_t p = 0; p < mesh_.pieces.size(); ++p) {
            const std::uint32_t begin = mesh_.piece_vertex_offset[p];
            const std::uint32_t end = mesh_.piece_vertex_offset[p + 1];
            std::set<std::uint32_t> free;
            for (std::uint32_t t = mesh_.piece_triangle_offset[p];
                 t < mesh_.piece_triangle_offset[p + 1]; ++t) {
                for (int e = 0; e < 3; ++e) {
                    if (edges_.at(edge(t, e)).size() == 1) {
                        free.insert(mesh_.triangles[t][static_cast<std::size_t>(e)]);
                        free.insert(mesh_.triangles[t][static_cast<std::size_t>((e + 1) % 3)]);
                    }
                }
            }
            std::erase_if(free, [&](std::uint32_t v) { return held[v] != 0; }); // a pinned edge
            std::vector<std::pair<double, std::uint32_t>> drops;
            for (const std::uint32_t v : free) {
                double least = std::numeric_limits<double>::infinity();
                std::uint32_t anchor = v;
                for (std::uint32_t a = begin; a < end; ++a) {
                    const double d = std::hypot(mesh_.pattern_mm[a].x - mesh_.pattern_mm[v].x,
                                                mesh_.pattern_mm[a].y - mesh_.pattern_mm[v].y);
                    if (held[a] != 0 && d < least) {
                        least = d;
                        anchor = a;
                    }
                }
                const double stood = 1e3 * (start(v) - start(anchor));
                if (least > 15.0 && least < 150.0 && stood > 0.7 * least) {
                    drops.emplace_back(stood - 1e3 * (x_[v].y - x_[anchor].y), v);
                }
            }
            // Most of the edge, or it is a sleeve that starts sloping along the arm.
            if (drops.size() < 5 || 2 * drops.size() < free.size()) {
                continue;
            }
            std::ranges::sort(drops, std::greater<>());
            drops.resize(std::max<std::size_t>(5, drops.size() / 4));
            double drop = 0.0;
            V at{};
            std::set<std::uint32_t> fallen;
            for (const auto& [d, v] : drops) {
                drop += d / static_cast<double>(drops.size());
                at = at + (1.0 / static_cast<double>(drops.size())) * x_[v];
                fallen.insert(join_[v]);
            }
            const double severity = drop / collapse_mm;
            if (severity > 1.0) {
                add(FindingKind::collapse, severity,
                    {"fit.finding.collapse", {{"mm", whole(drop)}}}, at, round(fallen));
                report_.findings.back().amount = drop;
            }
        }
    }

    // ---- The report -----------------------------------------------------------------------------

    // What follows from a tight place is not a finding of its own; the rest, most severe first.
    void settle() {
        // A torso's tight tape pulls all the cloth at its height; a limb's only what is round it.
        const auto follows = [](const Tape& tape, V at) {
            return std::ranges::any_of(tape.points, [&](const V& p) {
                return (tape.side == 0 ? std::abs(p.y - at.y) : length(p - at)) < follows_m;
            });
        };
        std::erase_if(report_.findings, [&](const Finding& f) {
            if (f.kind != FindingKind::strain && f.kind != FindingKind::pressure &&
                f.kind != FindingKind::drag_lines && f.kind != FindingKind::extra_length) {
                return false;
            }
            V middle_of{}; // drag lines are placed where they meet, not where they lie
            for (const std::uint32_t t : f.triangles) {
                middle_of = middle_of + (1.0 / static_cast<double>(f.triangles.size())) * middle(t);
            }
            return std::ranges::any_of(tight_, [&](const Tape* tape) {
                return follows(*tape, to_v(f.at)) || follows(*tape, middle_of);
            });
        });
        // Cloth that is too long folds aslant as well: those drag lines are the same fault.
        std::set<std::uint32_t> slack;
        for (const Finding& f : report_.findings) {
            if (f.kind == FindingKind::extra_length) {
                slack.insert(f.triangles.begin(), f.triangles.end());
            }
        }
        std::erase_if(report_.findings, [&](const Finding& f) {
            return f.kind == FindingKind::drag_lines &&
                   std::ranges::any_of(f.triangles,
                                       [&](std::uint32_t t) { return slack.contains(t); });
        });
        std::ranges::stable_sort(report_.findings, std::greater<>(), &Finding::severity);
    }

    const sim::Model& model_;
    const sim::SimMesh& mesh_;
    std::vector<V> x_;
    std::vector<std::uint32_t> join_;                  // each vertex's sewn-together group
    std::map<Edge, std::vector<std::uint32_t>> edges_; // the triangles on each joined edge
    std::vector<std::uint32_t> piece_of_;              // per triangle
    std::vector<Place> places_;
    std::vector<Tape> tapes_;
    std::vector<const Tape*> tight_; // those the garment is too tight at
    V axis_{}; // the middle of the body, at the waist when there is a tape there
    Report report_;
};

} // namespace

Report fit_report(const sim::Model& model, std::span<const sim::Vec3f> positions,
                  const std::vector<BodyTape>& tapes, const sim::ColliderSet& colliders,
                  const sim::BodyDistance* body, const sim::StepSettings& step) {
    return Reader(model, positions, tapes)
        .read(vertex_pressure_kpa(model, positions, colliders, body, step));
}

} // namespace fuail::fit
