#include "swatches.hpp"

#include <array>
#include <cstdio>
#include <ctime>
#include <utility>

namespace fuail::app::editor {

std::vector<SwatchPlan> plan_swatches(const fabric::Readings& r) {
    using fabric::Direction;
    using sim::SwatchKind;
    std::vector<SwatchPlan> out;
    const auto cantilever = [&](Direction d, const char* key, std::optional<double> read) {
        out.push_back({{.kind = SwatchKind::cantilever, .direction = d}, key, read});
    };
    cantilever(Direction::warp, "fabric.reading.overhang_warp_mm", r.overhang_warp_mm);
    cantilever(Direction::weft, "fabric.reading.overhang_weft_mm", r.overhang_weft_mm);
    if (r.overhang_bias_mm) {
        cantilever(Direction::bias, "fabric.reading.overhang_bias_mm", r.overhang_bias_mm);
    }
    const auto hang = [&](Direction d, const char* key, std::optional<double> load,
                          std::optional<double> read) {
        if (load && r.strip_width_mm && r.strip_length_mm) {
            out.push_back({{.kind = SwatchKind::hang,
                            .direction = d,
                            .strip_width_mm = *r.strip_width_mm,
                            .strip_length_mm = *r.strip_length_mm,
                            .load_g = *load},
                           key,
                           read});
        }
    };
    hang(Direction::warp, "fabric.reading.hung_warp_mm", r.load_warp_g, r.hung_warp_mm);
    hang(Direction::weft, "fabric.reading.hung_weft_mm", r.load_weft_g, r.hung_weft_mm);
    hang(Direction::bias, "fabric.reading.hung_bias_mm", r.load_bias_g, r.hung_bias_mm);
    out.push_back({{.kind = SwatchKind::drape}, "app.fabric.test.drape", std::nullopt});
    return out;
}

std::string today() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    std::array<char, 16> text{};
    std::strftime(text.data(), text.size(), "%Y-%m-%d", &local);
    return text.data();
}

SwatchRun::~SwatchRun() {
    stop();
}

void SwatchRun::stop() {
    stop_ = true;
    if (thread_.joinable()) {
        thread_.join();
    }
}

void SwatchRun::start(const fabric::Parameters& fabric, const std::vector<SwatchPlan>& plans) {
    stop();
    results_.clear();
    for (const SwatchPlan& plan : plans) {
        results_.push_back({.plan = plan});
    }
    fabric_ = fabric;
    stop_ = false;
    running_ = true;
    thread_ = std::thread([this, fabric] { work(fabric); });
}

void SwatchRun::work(const fabric::Parameters& fabric) {
    for (std::size_t i = 0; i < results_.size() && !stop_; ++i) { // its size is fixed by now
        sim::SwatchTest test(fabric, results_[i].plan.setup);
        const auto show = [&] {
            const bool ended = test.state() != sim::SwatchState::running;
            const double reading = ended ? test.reading() : 0.0;
            const std::scoped_lock lock(mutex_);
            Result& r = results_[i];
            r.started = true;
            r.state = test.state();
            r.simulated_s = test.simulated_s();
            r.reading = reading;
            r.positions = test.positions();
            if (r.triangles.empty()) {
                r.triangles = test.model().mesh.triangles;
            }
        };
        show();
        while (test.state() == sim::SwatchState::running && !stop_) {
            test.step();
            show();
        }
    }
    running_ = false;
}

std::vector<SwatchRun::Result> SwatchRun::results() const {
    const std::scoped_lock lock(mutex_);
    return results_;
}

} // namespace fuail::app::editor
