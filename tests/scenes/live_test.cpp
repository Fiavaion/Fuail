// Live update of a running drape, headless on the CPU solver (FR-SIM-07; M3 criteria C12 and C14).
//
// The garment: a 300 x 400 mm calico panel hanging from four pins along its top edge, 1 m up, with
// a 30 mm dart in the middle of the top edge (apex 120 mm down), and below it a 300 x 150 mm
// calico band welded to the panel's bottom edge. Meshed and stepped at Normal quality.
//
// C12: a dart's width changes while the garment hangs at rest. The garment is remeshed and its
// state carried across (sim::transfer_positions): each new vertex v starts at T(v), the old
// drape's position of v's pattern point. The jump of v is |x1(v) - T(v)|, x1 its position after
// the next frame. The edit's own displacement at v is |xr(v) - T(v)|, xr its position once the
// edited garment has come to rest again: how far the edit moves that point of the cloth in the
// end. The criterion: for every vertex, jump - own displacement <= 5 mm, so no vertex jumps in
// that frame further than the edit takes it. Also reported, not a criterion: the jump beyond half
// the gap of the vertex's dart pair (zero off the dart), which leaves out the cloth the dart drags
// with it. Run for a wider dart (the new legs lie inside the old cloth) and a narrower one (they
// lie in the old dart's opening, outside the old piece, and take the nearest old point).
//
// C14: a seam's stiffness and a fabric's bending and stretch change during the drape. The new
// build has the same topology, so the running solver takes it through updateParams and
// updateConstraints, with no rebuild: a solver patched that way steps exactly as a fresh build of
// the edited project does, and the change shows in the very next frame.
#include "scene_support.hpp"

#include <fuail/core/commands.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/sim.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <utility>
#include <vector>

using namespace fuail;
using nlohmann::json;

namespace {

const std::string panel = "a0000000-0000-4000-8000-000000000001";
const std::string band = "b0000000-0000-4000-8000-000000000001";
const std::string dart = "d0000000-0000-4000-8000-000000000001";
const std::string seam = "c0000000-0000-4000-8000-000000000001";
const std::string calico = "f0000000-0000-4000-8000-000000000001";
constexpr float frame_s = 1.0F / 30.0F;

void run(pattern::Document& doc, const std::string& name, const json& args) {
    const std::optional<Message> error = doc.run(name, args.dump());
    const std::string what = name + ": " + (error ? error->key : "");
    REQUIRE_MESSAGE(!error, what);
}

std::string node(const std::string& piece, int i) {
    return piece.substr(0, 34) + "1" + std::to_string(i);
}

pattern::Document garment() {
    pattern::Document doc;
    run(doc, "piece.create_rectangle",
        {{"id", panel},
         {"name", "Panel"},
         {"origin", {0, 150}},
         {"width", 300},
         {"height", 400},
         {"node_ids",
          json::array({node(panel, 0), node(panel, 1), node(panel, 2), node(panel, 3)})}});
    run(doc, "piece.create_rectangle",
        {{"id", band},
         {"name", "Band"},
         {"origin", {0, 0}},
         {"width", 300},
         {"height", 150},
         {"node_ids", json::array({node(band, 0), node(band, 1), node(band, 2), node(band, 3)})}});
    // The top edge runs from node 2 (300, 550) to node 3 (0, 550).
    run(doc, "dart.add",
        {{"piece", panel},
         {"id", dart},
         {"edge", node(panel, 2)},
         {"fraction", 0.5},
         {"width", 30},
         {"apex", {150, 430}}});
    // The panel's bottom edge to the band's top edge, straight across.
    run(doc, "seam.create",
        {{"id", seam},
         {"a", json::array({json{{"piece", panel},
                                 {"from", {{"edge", node(panel, 0)}, {"fraction", 0}}},
                                 {"to", {{"edge", node(panel, 0)}, {"fraction", 1}}}}})},
         {"b", json::array({json{{"piece", band},
                                 {"from", {{"edge", node(band, 2)}, {"fraction", 0}}},
                                 {"to", {{"edge", node(band, 2)}, {"fraction", 1}}},
                                 {"reversed", true}}})}});
    run(doc, "seam.set_welded", {{"seam", seam}, {"welded", true}});
    run(doc, "fabric.add_preset", {{"id", calico}, {"preset", "calico"}});
    run(doc, "fabric.assign", {{"pieces", json::array({panel, band})}, {"fabric", calico}});
    // Each piece is placed by the centre of its outline's bounding box: the panel's is 350 mm up
    // the pattern, the band's 75 mm, 275 mm apart.
    run(doc, "piece.place",
        {{"piece", panel}, {"position_mm", {0, 1000, 0}}, {"rotation_deg", {0, 0, 0}}});
    run(doc, "piece.place",
        {{"piece", band}, {"position_mm", {0, 725, 0}}, {"rotation_deg", {0, 0, 0}}});
    for (const double x : {10.0, 75.0, 225.0, 290.0}) {
        run(doc, "pin.add", {{"at", {{"piece", panel}, {"point_mm", {x, 545}}}}});
    }
    return doc;
}

const sim::QualityPreset& normal() {
    static const sim::QualityPreset preset = sim::quality_preset(pattern::Quality::normal);
    return preset;
}

sim::Model build(const pattern::Project& project) {
    Message error;
    auto mesh = mesh::mesh_project(
        project, {.particle_distance_mm = normal().particle_distance_mm, .flatness_mm = 0.05},
        error);
    REQUIRE_MESSAGE(mesh.has_value(), error.key);
    auto model = sim::build_simulation(project, *mesh, error);
    REQUIRE_MESSAGE(model.has_value(), error.key);
    return std::move(*model);
}

std::unique_ptr<sim::ISolver> solver_for(const sim::Model& model) {
    auto solver = sim::make_cpu_solver(); // the result does not depend on the thread count
    solver->build(model.mesh, model.params, model.constraints);
    return solver;
}

std::vector<sim::Vec3f> read(sim::ISolver& solver, std::size_t n) {
    std::vector<sim::Vec3f> x(n);
    solver.readPositions(x);
    return x;
}

double distance(const sim::Vec3f& a, const sim::Vec3f& b) {
    const double dx = double{a.x} - b.x;
    const double dy = double{a.y} - b.y;
    const double dz = double{a.z} - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// The garment hanging at rest, built once per run.
struct Rest {
    pattern::Document doc;
    sim::Model model;
    std::vector<sim::Vec3f> positions;
};

const Rest& at_rest() {
    static const Rest rest = [] {
        Rest r{garment(), {}, {}};
        scene::Scene s = scene::make_scene(r.doc.project(), normal().particle_distance_mm, 0);
        const double t = scene::run_to_rest(s, normal().step, 30.0, 0.01, [&s] {
            double y = 0.0;
            for (const sim::Vec3f& p : s.positions()) {
                y += p.y;
            }
            return y;
        });
        MESSAGE("garment at rest after " << t << " s, " << s.sim.mesh.positions.size()
                                         << " vertices");
        REQUIRE(t > 0.0);
        r.positions = s.positions();
        r.model = std::move(s.sim);
        return r;
    }();
    return rest;
}

} // namespace

TEST_CASE("C12, FR-SIM-07: changing a dart's width while draping remeshes, carries the state "
          "across and jumps no vertex more than 5 mm beyond the edit's own displacement") {
    const Rest& rest = at_rest();
    for (const double width : {45.0, 15.0}) {
        CAPTURE(width);
        pattern::Document doc = rest.doc;
        run(doc, "dart.set_width", {{"piece", panel}, {"dart", dart}, {"width_mm", width}});
        const sim::Model model = build(doc.project());
        REQUIRE_FALSE(sim::same_topology(rest.model, model));
        const std::vector<sim::Vec3f> start =
            sim::transfer_positions(rest.model.mesh, rest.positions, model.mesh);

        // The band did not change: it keeps its state exactly.
        const auto band_at = [](const sim::SimMesh& m) {
            return static_cast<std::size_t>(
                std::find(m.pieces.begin(), m.pieces.end(), *Uuid::parse(band)) - m.pieces.begin());
        };
        const std::size_t old_band = band_at(rest.model.mesh);
        const std::size_t new_band = band_at(model.mesh);
        REQUIRE(model.mesh.piece_vertex_offset[new_band + 1] -
                    model.mesh.piece_vertex_offset[new_band] ==
                rest.model.mesh.piece_vertex_offset[old_band + 1] -
                    rest.model.mesh.piece_vertex_offset[old_band]);
        for (std::uint32_t k = 0; k < model.mesh.piece_vertex_offset[new_band + 1] -
                                          model.mesh.piece_vertex_offset[new_band];
             ++k) {
            REQUIRE(start[model.mesh.piece_vertex_offset[new_band] + k] ==
                    rest.positions[rest.model.mesh.piece_vertex_offset[old_band] + k]);
        }

        // Half the gap of each dart pair: the dart's pairs are the ones within the panel.
        std::vector<double> half_gap(start.size(), 0.0);
        const std::uint32_t panel_end = model.mesh.piece_vertex_offset[1];
        REQUIRE(model.mesh.pieces[0] == *Uuid::parse(panel));
        // The sum over the pairs, not the widest: the pins either side of the dart's mouth hold it
        // open, since the cloth between them is shorter than they are apart once the dart is
        // taken out.
        const auto dart_gaps = [&model, panel_end](const std::vector<sim::Vec3f>& x) {
            double sum = 0.0;
            for (const sim::SewingPair& pair : model.constraints.sewing) {
                if (pair.a < panel_end && pair.b < panel_end) {
                    sum += distance(x[pair.a], x[pair.b]);
                }
            }
            return sum;
        };
        for (const sim::SewingPair& pair : model.constraints.sewing) {
            if (pair.a < panel_end && pair.b < panel_end) {
                const double half = 0.5 * distance(start[pair.a], start[pair.b]);
                half_gap[pair.a] = std::max(half_gap[pair.a], half);
                half_gap[pair.b] = std::max(half_gap[pair.b], half);
            }
        }

        auto solver = solver_for(model);
        solver->writePositions(start);
        solver->step(frame_s, normal().step);
        const std::vector<sim::Vec3f> next = read(*solver, start.size());
        // On to rest: at least 3 s, then until every point is slower than 10 mm/s.
        int frames = 1;
        while ((frames < 90 || solver->stats().max_speed_m_s > 0.01F) && frames < 600) {
            solver->step(frame_s, normal().step);
            ++frames;
        }
        const std::vector<sim::Vec3f> settled = read(*solver, start.size());
        for (const sim::Vec3f& p : settled) {
            REQUIRE(std::isfinite(p.x));
            REQUIRE(std::isfinite(p.y));
            REQUIRE(std::isfinite(p.z));
        }

        double worst_jump = 0.0;
        double worst_beyond = -1.0;
        double worst_beyond_gap = -1.0;
        for (std::size_t v = 0; v < start.size(); ++v) {
            const double jump = distance(next[v], start[v]);
            worst_jump = std::max(worst_jump, jump);
            worst_beyond = std::max(worst_beyond, jump - distance(settled[v], start[v]));
            worst_beyond_gap = std::max(worst_beyond_gap, jump - half_gap[v]);
        }
        const double gap_before = dart_gaps(start);
        const double gap_after = dart_gaps(settled);
        MESSAGE("dart " << width << " mm: dart gaps in all " << gap_before * 1e3
                        << " mm after the transfer, " << gap_after * 1e3 << " mm at rest again ("
                        << frames / 30.0 << " s); largest jump " << worst_jump * 1e3
                        << " mm; largest jump beyond the edit's own displacement "
                        << worst_beyond * 1e3 << " mm (beyond half its dart pair's gap "
                        << worst_beyond_gap * 1e3 << " mm)");
        CHECK(worst_beyond <= 0.005);
        CHECK(gap_after < 0.7 * gap_before); // the dart closes
    }
}

TEST_CASE("C14, FR-SIM-07: a seam or fabric change reaches a running drape in the next frame, "
          "without a rebuild") {
    const Rest& rest = at_rest();
    struct Edit {
        std::string what;
        std::string name;
        json args;
    };
    const std::vector<Edit> edits{
        {"seam stiffness 5x", "seam.set_properties", {{"seam", seam}, {"stiffness", 5.0}}},
        {"fabric bending warp 45",
         "fabric.set",
         {{"fabric", calico}, {"parameter", "bending_warp_un_m"}, {"value", 45.0}}},
        {"fabric stretch weft 200",
         "fabric.set",
         {{"fabric", calico}, {"parameter", "stretch_weft_n_m"}, {"value", 200.0}}},
    };
    for (const Edit& edit : edits) {
        CAPTURE(edit.what);
        pattern::Document doc = rest.doc;
        run(doc, edit.name, edit.args);
        const sim::Model edited = build(doc.project());
        // No rebuild: the same topology, so the solver takes the edit as it runs.
        REQUIRE(sim::same_topology(rest.model, edited));
        const std::vector<sim::ElementParamPatch> patches =
            sim::param_patches(rest.model.params, edited.params);
        CHECK_FALSE(patches.empty());
        MESSAGE(edit.what << ": " << patches.size() << " element patches");

        // A solver built before the edit and patched steps exactly as a fresh build of the edited
        // project: its parameters are the fresh build's.
        auto patched = solver_for(rest.model);
        patched->updateParams(patches);
        patched->updateConstraints(edited.constraints);
        auto fresh = solver_for(edited);
        for (int f = 0; f < 5; ++f) {
            patched->step(frame_s, normal().step);
            fresh->step(frame_s, normal().step);
        }
        const std::size_t n = edited.mesh.positions.size();
        CHECK(read(*patched, n) == read(*fresh, n));

        // On the hanging garment, the change shows in the next frame: the patched solver and an
        // unpatched twin, from the same state, part after one frame.
        auto running = solver_for(rest.model);
        auto twin = solver_for(rest.model);
        running->writePositions(rest.positions);
        twin->writePositions(rest.positions);
        running->updateParams(patches);
        running->updateConstraints(edited.constraints);
        running->step(frame_s, normal().step);
        twin->step(frame_s, normal().step);
        const std::vector<sim::Vec3f> a = read(*running, n);
        const std::vector<sim::Vec3f> b = read(*twin, n);
        double parted = 0.0;
        for (std::size_t v = 0; v < n; ++v) {
            parted = std::max(parted, distance(a[v], b[v]));
        }
        MESSAGE(edit.what << ": parted from the unedited twin by " << parted * 1e3
                          << " mm after one frame");
        CHECK(parted > 0.0);
    }
}
