#include "fit_reader.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <numbers>
#include <string>
#include <utility>

namespace fuail::app::editor {

void FitReader::clear() {
    report_.reset();
    chosen_.reset();
    at_rest_ = false;
    seen_.clear();
    seen_cloth_s_ = -1.0;
    read_cloth_s_ = -1.0;
}

void FitReader::take(fit::Report report) {
    std::optional<std::size_t> same;
    if (const fit::Finding* was = finding()) {
        const auto found = std::ranges::find_if(report.findings, [&](const fit::Finding& f) {
            return f.kind == was->kind && f.place == was->place && f.side == was->side;
        });
        if (found != report.findings.end()) {
            same = static_cast<std::size_t>(found - report.findings.begin());
        }
    }
    report_ = std::move(report);
    chosen_ = same;
}

void FitReader::update(const Drape& drape, const pattern::Body& body, bool wanted, double now_s) {
    if (revision_ != drape.revision()) {
        clear();
        revision_ = drape.revision();
    }
    if (drape.elsewhere()) { // a frame of a walk: the report stays that of the drape
        return;
    }
    if (job_.valid() && job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        fit::Report done = job_.get();
        if (job_revision_ == revision_ && drape.stats()) {
            take(std::move(done));
        }
    }
    if (!drape.stats() || drape.positions().empty()) {
        clear();
        return;
    }
    const double cloth_s = drape.stats()->simulated_s;
    const std::vector<sim::Vec3f>& x = drape.positions();
    const bool playing = drape.state() == DrapeState::playing;
    if (cloth_s > seen_cloth_s_ && now_s - seen_now_s_ >= interval_s) {
        if (seen_.size() == x.size()) {
            double moved = 0.0;
            for (std::size_t i = 0; i < x.size(); ++i) {
                moved += std::hypot(x[i].x - seen_[i].x, x[i].y - seen_[i].y, x[i].z - seen_[i].z);
            }
            at_rest_ =
                moved < rest_speed_m_s * (cloth_s - seen_cloth_s_) * static_cast<double>(x.size());
        }
        seen_ = x;
        seen_cloth_s_ = cloth_s;
        seen_now_s_ = now_s;
    }
    if (!wanted || job_.valid() || cloth_s <= 0.0 || cloth_s == read_cloth_s_ ||
        (playing && read_cloth_s_ >= 0.0 && now_s - read_now_s_ < interval_s)) {
        return;
    }
    if (distance_ == nullptr || body_revision_ != drape.body_revision()) {
        distance_ = drape.body().positions.empty()
                        ? nullptr
                        : std::make_shared<const sim::BodyDistance>(drape.body());
        body_revision_ = drape.body_revision();
    }
    std::vector<fit::BodyTape> tapes;
    body_.clear();
    for (const MeasurementRow& row : measures_.update(body)) {
        tapes.push_back({std::string(row.name), row.tape.points, row.tape.closed, row.achieved_mm});
        body_.push_back({std::string(row.name), row.achieved_mm});
    }
    read_cloth_s_ = cloth_s;
    read_now_s_ = now_s;
    job_revision_ = revision_;
    job_ = std::async(
        std::launch::async, [model = drape.model(), positions = x, tapes = std::move(tapes),
                             colliders = drape.colliders().value_or(sim::ColliderSet{}),
                             distance = distance_, step = drape.preset().step] {
            return fit::fit_report(model, positions, tapes, colliders, distance.get(), step);
        });
}

double turn_to_face(const fit::Finding& finding, const Drape& drape, Vec3d forward) {
    // The cloth's area as a vector: it cancels out for cloth that goes all the way round.
    double across = 0.0;
    double ahead = 0.0;
    double size = 0.0;
    for (const std::uint32_t t : finding.triangles) {
        const std::array<std::uint32_t, 3>& tri = drape.triangles()[t];
        const sim::Vec3f& a = drape.positions()[tri[0]];
        const sim::Vec3f& b = drape.positions()[tri[1]];
        const sim::Vec3f& c = drape.positions()[tri[2]];
        const Vec3d u{b.x - a.x, b.y - a.y, b.z - a.z};
        const Vec3d v{c.x - a.x, c.y - a.y, c.z - a.z};
        const Vec3d n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
        across += n.x;
        ahead += n.z;
        size += std::hypot(n.x, n.y, n.z);
    }
    if (!(std::hypot(across, ahead) > 0.3 * size)) {
        return 0.0;
    }
    return std::remainder(std::atan2(across, ahead) - std::atan2(-forward.x, -forward.z),
                          2.0 * std::numbers::pi);
}

} // namespace fuail::app::editor
