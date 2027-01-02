// Shared set-up for the headless solver scenes (D22): rectangular pieces, the clamp used by the
// cantilever and hang tests, and running to rest.
#pragma once

#include <fuail/core/fabric.hpp>
#include <fuail/core/fabric_tests.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/swatch.hpp>
#include <fuail/core/uuid.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace scene {

inline constexpr double gravity = fuail::fabric::gravity_m_s2;

// An axis-aligned rectangle [x0, x1] x [y0, y1], mm, anticlockwise from (x0, y0). Edges 0 to 3
// are bottom, right, top, left.
fuail::pattern::Piece rectangle(fuail::UuidSource& ids, std::string name, double x0, double y0,
                                double x1, double y1);

// Edge i of `a` sewn to edge k of `b`, `b` sewn backward, so two rectangles that touch along
// those edges are sewn straight across.
fuail::pattern::Seam edge_seam(fuail::UuidSource& ids, const fuail::pattern::Piece& a,
                               std::size_t i, const fuail::pattern::Piece& b, std::size_t k);

// A built simulation with its pattern, mesh and solver.
struct Scene {
    fuail::pattern::Project project{};
    fuail::mesh::ProjectMesh mesh{};
    fuail::sim::Model sim{};
    std::unique_ptr<fuail::sim::ISolver> solver{};

    [[nodiscard]] std::vector<fuail::sim::Vec3f> positions() const;
    // The vertices of piece `piece` (index into the project) whose pattern point satisfies pred.
    template <typename Pred>
    [[nodiscard]] std::vector<std::uint32_t> vertices(std::size_t piece, Pred pred) const {
        std::vector<std::uint32_t> out;
        for (auto v = sim.mesh.piece_vertex_offset[piece];
             v < sim.mesh.piece_vertex_offset[piece + 1]; ++v) {
            if (pred(sim.mesh.pattern_mm[v])) {
                out.push_back(v);
            }
        }
        return out;
    }
};

// Height in mm by which ADR 0006 raised the built-in default body onto the floor: scenes written
// in Spike C's frame (origin near the crotch) add it to their y coordinates, as schema 4 does to
// older files.
constexpr double body_lift_mm = fuail::pattern::schema3_body_floor_mm;

// The built-in body in its rest pose as colliders (FR-SIM-03), built once per run; the build time
// is printed.
const fuail::sim::ColliderSet& default_body();

// A sample's own body, in the pose its pieces are arranged for.
fuail::sim::ColliderSet body_of(const fuail::pattern::Project& project);

// Meshes the project at h, builds it and makes a CPU solver with this many threads.
Scene make_scene(fuail::pattern::Project project, double h_mm, unsigned threads = 1);

// FNV-1a over the bytes of every position: equal for bit-identical runs (NFR-QUAL-03).
std::uint64_t hash(const std::vector<fuail::sim::Vec3f>& x);

// Adds `fabric` to the project and assigns it to every piece (FR-FAB-02).
void cut_all_from(fuail::UuidSource& ids, fuail::pattern::Project& project,
                  const fuail::fabric::Parameters& fabric);

// Places piece `piece` (ADR 0005) at position_mm, rotated by rotation_deg.
void place(fuail::pattern::Project& project, const fuail::Uuid& piece,
           fuail::pattern::Point3 position_mm, fuail::pattern::Point3 rotation_deg = {});

// Steps until every vertex is slower than rest_speed for 30 frames running and then, for 5 s
// more, the watched value changes by less than 1% of itself (Spike A2: a slow creep passes a
// speed test). Gives up after max_seconds. Returns the simulated seconds, or -1 on giving up.
template <typename Watch>
double run_to_rest(Scene& s, const fuail::sim::StepSettings& step, double max_seconds,
                   double rest_speed, Watch watch) {
    constexpr float dt = 1.0F / 30.0F;
    int calm = 0;
    double t = 0.0;
    while (t < max_seconds) {
        s.solver->step(dt, step);
        t += dt;
        calm = s.solver->stats().max_speed_m_s < rest_speed ? calm + 1 : 0;
        if (calm < 30) {
            continue;
        }
        const double before = watch();
        for (int f = 0; f < 150; ++f) {
            s.solver->step(dt, step);
            t += dt;
        }
        const double after = watch();
        if (std::abs(after - before) < 0.01 * std::abs(after)) {
            return t;
        }
        calm = 0;
    }
    return -1.0;
}

// run_to_rest on each item's `scene`, watching watch(item), every item on a thread of its own:
// the runs are independent, and the scenes are built and checked on the caller's thread, where
// doctest's assertions work. Returns each run's settling time in item order.
template <typename Item, typename Watch>
std::vector<double> run_all_to_rest(std::vector<Item>& items, const fuail::sim::StepSettings& step,
                                    double max_seconds, double rest_speed, Watch watch) {
    std::vector<double> settled(items.size(), 0.0);
    // std::thread, not std::jthread: Apple's libc++ has no jthread.
    std::vector<std::thread> threads;
    for (std::size_t i = 0; i < items.size(); ++i) {
        threads.emplace_back([&, i] {
            settled[i] = run_to_rest(items[i].scene, step, max_seconds, rest_speed,
                                     [&] { return watch(items[i]); });
        });
    }
    for (std::thread& t : threads) {
        t.join();
    }
    return settled;
}

using fuail::fabric::bending_length;
using fuail::fabric::elastica_bending_length;

// The elastica's tip drop as a fraction of the overhang (fabric::elastica_tip).
double elastica_drop(double ratio);

// A horizontal cantilever (NFR-QUAL-01, FR-FAB-05): a strip of `fabric`, the overhang cut along
// the warp or the weft, clamped by a frozen piece welded to its root (Spike A2: the clamp hinge
// carries only the free side). The overhang is a whole number of particle distances near twice
// the bending length, at least 2 and at most 3.9 c. With `split`, the overhang is cut in two at
// its middle and sewn back, welded or not (FR-SEW-05).
enum class Split : std::uint8_t { none, welded, unwelded };

struct Cantilever {
    Scene scene{};
    double bending_length_m = 0.0; // analytic
    double overhang_m = 0.0;
    std::vector<std::uint32_t> tip{}; // the free edge's vertices
};

// `root_stiffness` is the clamp seam's stiffness multiplier (FR-SEW-06).
Cantilever make_cantilever(const fuail::fabric::Parameters& fabric, bool weft, double h_mm,
                           Split split = Split::none, double root_stiffness = 1.0);

// The tip's mean drop below the clamp, m.
double tip_drop(const Cantilever& c);

// A hang test (NFR-QUAL-02, FR-FAB-04): a 50 x 100 mm strip of `fabric` hanging from a frozen
// clamp welded to its top edge, cut along the warp or the weft, with a weight spread along its
// bottom edge that would stretch it by `strain` if the yarn obeyed its stretch stiffness alone.
struct Hang {
    Scene scene{};
    double length_m = 0.0;
    double load_n = 0.0;
    double extension_m =
        0.0; // analytic, with the strip's own weight: (P L + rho g W L² / 2) / (k W)
    std::vector<std::uint32_t> bottom{};
    // The load, as extra mass on the bottom vertices; make_hang applies it to scene.solver.
    std::vector<fuail::sim::ElementParamPatch> load{};
};

Hang make_hang(const fuail::fabric::Parameters& fabric, bool weft, double h_mm, double strain);

// The bottom edge's mean drop below its rest height, m.
double extension(const Hang& hang);

// The largest principal stretch of any triangle of piece `piece`.
double max_principal_stretch(const Scene& s, std::size_t piece);

// The widest gap between the two vertices of any sewing pair, m.
double max_pair_gap(const Scene& s);

// A closed welded seam whose second piece is then written 50 mm away, and 2 s after that.
struct PartedSeam {
    double fastest_mps = 0.0; // the most any vertex moved in one frame, as a speed
    double gap_m = 0.0;       // the widest pair at the end
};
PartedSeam part_seam(const Scene& s, fuail::sim::ISolver& solver);

// How far a strip's cloth comes from where its tacks to the body should be, m, at worst over a
// second in which the body, a board, slides 1 m and turns by a quarter (FR-SEW-09, FR-MOT-06).
double carried_strip_gap(fuail::sim::ISolver& solver);

// A run gone on with from a saved state (FR-MOT-06): two layers of cloth on a ball that rolls and
// stops, with a state saved on the way. The largest distance, m, between a vertex of the first run
// and of a second solver that restores the state, and of the first solver put back to it.
double resumed_run_gap(fuail::sim::ISolver& first, fuail::sim::ISolver& second);

// Two 200 mm calico sheets 1 mm apart beside a body that moves far off, without gravity or air,
// pushed off aslant over 8 frames and then left alone for half a second (ADR 0008): how far they
// went in that time, how far they were due to go, and how far any vertex strayed from its place
// among the others, m.
struct Carried {
    double went_m = 0.0;
    double due_m = 0.0;
    double bent_m = 0.0;
};
Carried carried_layers(fuail::sim::ISolver& solver, double speed_m_s);

// The least signed distance of any cloth vertex to the colliders, m (FR-SIM-03).
double min_distance(const Scene& s, const fuail::sim::ColliderSet& colliders);

// The exact test of FR-SIM-04 (M3 C8): the number of (cloth edge, cloth triangle) pairs sharing no
// vertex where the edge passes through the inside of the triangle (Möller-Trumbore), not a touch
// at an edge or a corner. Zero means the cloth does not pass through itself or other cloth. As in
// contact (ADR 0008), the two vertices of a sewing pair count as one vertex: a closed seam is one
// line of cloth, and the triangles on either side of it meet there.
std::size_t crossings(const fuail::sim::SimMesh& mesh, const std::vector<fuail::sim::Vec3f>& x,
                      std::span<const fuail::sim::SewingPair> sewing = {});

// The sample project fuail-core/samples/<name>/project.json (FR-APP-06).
fuail::pattern::Project load_sample(const std::string& name);

// The fastest any vertex moved between two snapshots `seconds` apart, m/s: how the sample scenes
// read "settled" (M2 C10: no vertex faster than 5 mm/s over 10 frames).
double window_speed(const std::vector<fuail::sim::Vec3f>& from,
                    const std::vector<fuail::sim::Vec3f>& to, double seconds);

// The friction slope (FR-SIM-03, M2 criterion C7): a 100 x 40 mm calico strip with cloth-body
// friction mu, resting at its thickness on a plane through the origin tilted by `degrees` about Z,
// so that it would slide towards +X. Meshed at Normal; the plane is set on the CPU solver.
struct Slope {
    Scene scene{};
    fuail::sim::ColliderSet colliders{};
    fuail::sim::Vec3d downhill{}; // unit, along the plane
};
Slope slope(double mu, double degrees);

// How far the strip's centre is down the slope at positions x, m.
double travelled(const Slope& s, const std::vector<fuail::sim::Vec3f>& x);

// Two 400 x 400 mm calico sheets laid flat over a ball of radius 150 mm (two_sheets_ball, set on
// the CPU solver): the lower 30 mm above its top, the upper `gap_mm` above the lower. Meshed at
// Draft (M3 C8, C13).
Scene two_sheets(double gap_mm, unsigned threads);
fuail::sim::ColliderSet two_sheets_ball();

// Two 150 x 300 mm calico halves over that ball, to be sewn edge to edge down the middle, laid
// `overlap_mm` over each other there and the right one tilted by `tilt_deg` about the line across
// the seam's middle: they start passing through each other along it. Meshed at Draft.
Scene crossed_seam(double overlap_mm, double tilt_deg, unsigned threads);

// A ball of radius r (m) at the origin as a body mesh, its triangles anticlockwise from outside.
fuail::sim::BodyMesh ball_body(double r);

// A 500 x 100 mm satin strip meshed at 10 mm, and its positions folded back over itself (M3 C8):
// along its length 230 mm flat 1 mm above the floor, a fold of radius 15 mm, and the rest back
// over the first part 30 mm above it. top[i] is 1 for the vertices of the upper part.
Scene satin_strip();
std::vector<fuail::sim::Vec3f> folded_strip(const Scene& s, std::vector<std::uint8_t>& top);

} // namespace scene
