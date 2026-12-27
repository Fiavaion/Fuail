// The Fit panel's logic (FR-AI-02 stage 1, NFR-PERF-07): the core's fit report on the garment as it
// hangs, read again as it moves and once more when it comes to rest, off the window's thread, and
// the finding chosen in it. No ImGui or Dawn here, so tests/app can drive it headless.
#pragma once

#include "body.hpp"
#include "drape.hpp"

#include <fuail/core/fit.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/tutor.hpp>

#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <vector>

namespace fuail::app::editor {

class FitReader {
public:
    static constexpr double interval_s = 1.0; // wall time between readings while the cloth moves
    static constexpr double rest_speed_m_s = 0.01; // the cloth's mean speed, at rest

    // Once a frame: watches how fast the cloth moves, takes up a finished reading and, while the
    // report is `wanted`, starts the next when the garment has moved on. `now_s` is wall time. A
    // garment that has not been draped has no report, and a new mesh drops the old one's.
    void update(const Drape& drape, const pattern::Body& body, bool wanted, double now_s);

    // The latest reading; nullptr before the first.
    [[nodiscard]] const fit::Report* report() const { return report_ ? &*report_ : nullptr; }
    // The body's measurements when it was read; empty for an imported body.
    [[nodiscard]] const std::vector<tutor::BodyLength>& body() const { return body_; }
    // The garment mesh's it was read on (Drape::revision()).
    [[nodiscard]] std::uint32_t revision() const { return revision_; }
    // Whether the cloth has come to rest.
    [[nodiscard]] bool at_rest() const { return at_rest_; }

    // The finding chosen, by its place in report()->findings. A new reading keeps it while the
    // same kind of fault is still found at the same place.
    void choose(std::optional<std::size_t> finding) { chosen_ = finding; }
    [[nodiscard]] std::optional<std::size_t> chosen() const { return chosen_; }
    [[nodiscard]] const fit::Finding* finding() const {
        return report_ && chosen_ ? &report_->findings[*chosen_] : nullptr;
    }

private:
    void take(fit::Report report);
    void clear();

    BodyMeasures measures_{};
    std::shared_ptr<const sim::BodyDistance> distance_{};
    std::uint32_t body_revision_ = 0; // of distance_
    std::uint32_t revision_ = 0;      // the garment mesh's, of everything below
    std::optional<fit::Report> report_{};
    std::vector<tutor::BodyLength> body_{};
    bool at_rest_ = false;
    std::optional<std::size_t> chosen_{};
    std::vector<sim::Vec3f> seen_{}; // the positions last looked at, to tell how fast they move
    double seen_cloth_s_ = -1.0;     // and their cloth time
    double seen_now_s_ = 0.0;
    double read_cloth_s_ = -1.0; // of the last job
    double read_now_s_ = 0.0;
    std::uint32_t job_revision_ = 0;
    std::future<fit::Report> job_{};
};

// The yaw to turn a camera looking along `forward` by, so that it faces the cloth of a finding; 0
// for cloth all round the body, which every view shows.
[[nodiscard]] double turn_to_face(const fit::Finding& finding, const Drape& drape, Vec3d forward);

} // namespace fuail::app::editor
