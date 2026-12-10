// Recovery from an interpenetrated start (FR-SIM-05, FR-SIM-04, FR-APP-06; M3 criterion C11),
// headless on the CPU solver (D22). Each sample project starts with its pieces pushed into the
// built-in body: every placement is moved 40 mm inwards along its normal. A placement's normal is
// its local +Z, the right side's normal at the piece's centre, flat or wrapped (ADR 0005,
// pattern::place_point); "inwards" is whichever way along it brings the piece nearer the body,
// read from the body's exact signed distance at the piece's mean vertex moved 40 mm either way.
// The move is made in the placement's own coordinates, so it is the same for a placement at an
// arrangement point, whose frame is orthonormal.
//
// The run starts as a simulation does (ADR 0008): the pull-out pass moves every vertex more than
// the solver's body depth (20 mm) inside the body to just outside it; the contact energies, the
// signed body pairs and the layer-ordered push-out then restore the garment. It passes when, within
// 600 frames (20 s), the garment has settled (M2 C10's reading: no vertex faster than 5 mm/s over
// 10 frames) and then has no vertex inside the body and no cloth edge crossing a cloth triangle.
//
// Each sample runs at the quality listed with it (FR-SIM-08): Draft where the garment's pieces are
// wide enough for a 20 mm mesh, to keep the CPU runs short; Normal for the pleated skirt, whose
// fold layers are 18 to 35 mm wide (at Draft, one or two triangles across, the folds cannot form).
// Data-driven over the sample names; each run prints its wall time.
#include "collision.hpp"
#include "scene_support.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <limits>
#include <map>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fuail;

constexpr double push_mm = 40.0;
constexpr int max_frames = 600; // 20 s
constexpr int calm_frames = 10;
constexpr double rest_speed = 0.005; // m/s
constexpr float frame_s = 1.0F / 30.0F;

// The project with every placement moved push_mm inwards along its normal.
pattern::Project pushed_in(pattern::Project project, const sim::BodyDistance& body) {
    const sim::QualityPreset preset = sim::simulation_settings(project.scene.simulation);
    const scene::Scene s = scene::make_scene(project, preset.particle_distance_mm, 1);
    const std::vector<sim::Vec3f> x = s.positions();
    std::map<Uuid, std::size_t> index;
    for (std::size_t i = 0; i < s.sim.mesh.pieces.size(); ++i) {
        index[s.sim.mesh.pieces[i]] = i;
    }
    for (pattern::Placement& placement : project.scene.placements) {
        const std::size_t i = index.at(placement.piece);
        sim::Vec3d centre;
        const auto first = s.sim.mesh.piece_vertex_offset[i];
        const auto last = s.sim.mesh.piece_vertex_offset[i + 1];
        for (auto v = first; v < last; ++v) {
            centre = {centre.x + x[v].x, centre.y + x[v].y, centre.z + x[v].z};
        }
        const double n = static_cast<double>(last - first);
        centre = {centre.x / n, centre.y / n, centre.z / n};
        // The normal in the world: the mean right-side normal of the piece's triangles, the
        // image of the placement's local +Z (a wrap bends the piece symmetrically about it).
        sim::Vec3d normal;
        for (auto t = s.sim.mesh.piece_triangle_offset[i];
             t < s.sim.mesh.piece_triangle_offset[i + 1]; ++t) {
            const auto& tri = s.sim.mesh.triangles[t];
            const sim::Vec3f a = x[tri[0]];
            const sim::Vec3f b = x[tri[1]];
            const sim::Vec3f c = x[tri[2]];
            const double ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
            const double vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
            normal = {normal.x + uy * vz - uz * vy, normal.y + uz * vx - ux * vz,
                      normal.z + ux * vy - uy * vx};
        }
        const double len = std::hypot(normal.x, normal.y, normal.z);
        REQUIRE(len > 0.0);
        const double m = 1e-3 * push_mm / len;
        const double along = body.signed_distance(
            {centre.x + m * normal.x, centre.y + m * normal.y, centre.z + m * normal.z});
        const double against = body.signed_distance(
            {centre.x - m * normal.x, centre.y - m * normal.y, centre.z - m * normal.z});
        const double sign = along < against ? 1.0 : -1.0;
        const pattern::Point3 local = pattern::rotate_xyz({0.0, 0.0, 1.0}, placement.rotation_deg);
        placement.position_mm = {placement.position_mm.x + sign * push_mm * local.x,
                                 placement.position_mm.y + sign * push_mm * local.y,
                                 placement.position_mm.z + sign * push_mm * local.z};
    }
    return project;
}

void check_pushed_in(const std::string& name, pattern::Quality quality) {
    const sim::ColliderSet& colliders = scene::default_body();
    const sim::BodyDistance body(*colliders.body);
    pattern::Project sample = scene::load_sample(name);
    sample.scene.simulation.quality = quality;
    pattern::Project project = pushed_in(std::move(sample), body);
    const sim::QualityPreset preset = sim::simulation_settings(project.scene.simulation);
    scene::Scene s = scene::make_scene(std::move(project), preset.particle_distance_mm, 0);
    s.solver->setColliders(colliders);

    std::vector<sim::Vec3f> x = s.positions();
    const auto inside = [&](const std::vector<sim::Vec3f>& at) {
        std::size_t count = 0;
        for (const sim::Vec3f& p : at) {
            count += body.signed_distance({p.x, p.y, p.z}) < 0.0 ? 1 : 0;
        }
        return count;
    };
    const std::size_t inside_at_start = inside(x);
    // Pulled out to the cloth-body contact distance (ADR 0008): the thickest fabric's, at least
    // the solver's floor.
    double clearance = preset.step.min_contact_distance;
    for (const sim::VertexParams& v : s.sim.params.vertices) {
        clearance = std::max(clearance, static_cast<double>(v.thickness));
    }
    const std::size_t pulled =
        sim::pull_out_of_body(body, x, sim::detail::ProximitySettings{}.depth_obstacle, clearance);
    s.solver->writePositions(x);
    // Pushing pieces in can also push them through each other (neighbouring pieces move along
    // different normals); reported, since the run must untangle these too.
    const std::size_t crossed_at_start = scene::crossings(s.sim.mesh, x, s.sim.constraints.sewing);
    std::printf("%s pushed in 40 mm: %zu crossing edge-triangle pairs after the pull-out pass\n",
                name.c_str(), crossed_at_start);
    std::fflush(stdout);

    const auto started = std::chrono::steady_clock::now();
    std::vector<std::vector<sim::Vec3f>> ring(calm_frames, x);
    int settled = -1;
    for (int f = 1; f <= max_frames; ++f) {
        s.solver->step(frame_s, preset.step);
        x = s.positions();
        const bool calm =
            f >= calm_frames &&
            scene::window_speed(ring[f % calm_frames], x,
                                calm_frames * static_cast<double>(frame_s)) < rest_speed;
        ring[f % calm_frames] = x;
        if (calm) {
            settled = f;
            break;
        }
    }
    const double wall =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    const std::size_t inside_at_end = inside(x);
    const std::size_t crossed = scene::crossings(s.sim.mesh, x, s.sim.constraints.sewing);
    std::printf("%s pushed in 40 mm: %zu vertices on %u threads, %zu inside the body at the start, "
                "%zu pulled out; settled after %d frames in %.1f s wall time; %zu inside the body "
                "and %zu crossing edge-triangle pairs at the end\n",
                name.c_str(), x.size(), s.solver->stats().threads, inside_at_start, pulled, settled,
                wall, inside_at_end, crossed);
    CHECK(inside_at_start > 0U); // the push did put the garment into the body
    CHECK(settled > 0);
    CHECK(inside_at_end == 0U);
    CHECK(crossed == 0U);
}

} // namespace

// The samples so far; the shirt and the lined jacket join the list when they land.
TEST_CASE("FR-SIM-05, FR-APP-06: each sample started 40 mm into the body recovers and settles "
          "clear of it, untangled (M3 C11)") {
    struct Case {
        const char* name;
        pattern::Quality quality;
    };
    for (const Case& c :
         {Case{"t_shirt", pattern::Quality::draft}, Case{"circle_skirt", pattern::Quality::draft},
          Case{"pleated_skirt", pattern::Quality::normal}}) {
        SUBCASE(c.name) {
            check_pushed_in(c.name, c.quality);
        }
    }
}
