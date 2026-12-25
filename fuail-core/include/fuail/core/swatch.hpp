// Virtual swatch tests (FR-FAB-05, ADR 0010): the cantilever, hang and circular-drape tests run
// in the simulation on any fabric, to set beside what was measured on the real one. Headless and
// always on the deterministic CPU solver.
#pragma once

#include <fuail/core/fabric.hpp>
#include <fuail/core/fabric_tests.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace fuail::sim {

// Each project holds two pieces, first the frozen clamp or support, then the cloth, cut from
// `fabric` and welded to it. `h_mm` is the particle distance the project will be meshed at; the
// clamps are two of them deep.

// A strip cut in `direction`, `overhang_mm` long, out level along +X from the clamp at the origin,
// at y = 0. Its width is 25 mm, or four particle distances if that is more.
[[nodiscard]] pattern::Project cantilever_project(const fabric::Parameters& fabric,
                                                  fabric::Direction direction, double overhang_mm,
                                                  double h_mm);

// A strip cut in `direction` hanging down -Y from its clamp at y = 0, in the plane z = 0.
[[nodiscard]] pattern::Project hang_project(const fabric::Parameters& fabric,
                                            fabric::Direction direction, double width_mm,
                                            double length_mm, double h_mm);

// The circular drape (Cusick 1968): a swatch 300 mm across, level at y = 0 with its centre at the
// origin and the grain along X, on a disc 180 mm across that holds its middle flat.
inline constexpr double drape_swatch_mm = 300.0;
inline constexpr double drape_support_mm = 180.0;
// Another support changes how much hangs down; it is narrower than the swatch, whose middle may
// lie `off_centre` from its own (mm, in the plane of the pattern).
[[nodiscard]] pattern::Project drape_project(const fabric::Parameters& fabric,
                                             double support_mm = drape_support_mm,
                                             pattern::Vec2 off_centre = {});

// `load_n` hung along the strip's bottom edge: extra mass on its vertices, each by its share of
// the edge. `strip` is a model of hang_project().
[[nodiscard]] std::vector<ElementParamPatch> hang_load(const Model& strip, double load_n);

enum class SwatchKind : std::uint8_t { cantilever, hang, drape };

struct SwatchSetup {
    SwatchKind kind = SwatchKind::cantilever;
    fabric::Direction direction = fabric::Direction::warp; // not for the drape
    // The hang test's strip and its weight.
    double strip_width_mm = 50.0;
    double strip_length_mm = 100.0;
    double load_g = 0.0;
};

enum class SwatchState : std::uint8_t {
    running,
    settled,
    unsettled, // still moving after the longest a test runs
};

// One test, run frame by frame, for example on a worker thread. Not thread-safe.
class SwatchTest {
public:
    static constexpr double frame_s = 1.0 / 30.0;
    static constexpr double longest_s = 60.0;

    // Throws std::invalid_argument for parameters outside their ranges, a bias strip in the
    // cantilever longer or a hang strip larger than can be meshed.
    SwatchTest(const fabric::Parameters& fabric, const SwatchSetup& setup);

    // One frame, while running.
    void step();
    // Settled: every vertex slower than 0.1 mm/s (the drape, 2 mm/s) for a second and then, over 5
    // s more, less than 1% change in the reading.
    [[nodiscard]] SwatchState state() const { return state_; }
    [[nodiscard]] double simulated_s() const { return simulated_s_; }

    // The reading, as of the last frame:
    // - cantilever: the overhang at which this cloth would reach the 41.5° slope, mm
    //   (Readings::overhang_*), from the droop of a strip of about twice its bending length;
    // - hang: the strip's length with its weight on, mm (Readings::hung_*);
    // - drape: the drape coefficient, %: the share of the ring of cloth outside the disc that its
    //   shadow from above still covers, 100 for a board and near 0 for the limpest cloth.
    [[nodiscard]] double reading() const;

    [[nodiscard]] const Model& model() const { return model_; }
    [[nodiscard]] const std::vector<Vec3f>& positions() const { return positions_; } // world, m

private:
    SwatchSetup setup_;
    StepSettings step_;
    double overhang_mm_ = 0.0;
    Model model_;
    std::unique_ptr<ISolver> solver_;
    std::vector<Vec3f> positions_;
    std::vector<std::uint32_t> tip_; // the free edge of a strip
    SwatchState state_ = SwatchState::running;
    double simulated_s_ = 0.0;
    int calm_frames_ = 0;
    double calm_reading_ = 0.0;
};

// The drape coefficient, %, of a swatch of drape_project() at `positions`.
[[nodiscard]] double drape_coefficient(const SimMesh& mesh, std::span<const Vec3f> positions,
                                       double support_mm = drape_support_mm);

} // namespace fuail::sim
