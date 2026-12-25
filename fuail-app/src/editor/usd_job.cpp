#include "usd_job.hpp"

#include <chrono>
#include <utility>
#include <vector>

namespace fuail::app::editor {

void UsdJob::start(const Drape& drape, const Walk* walk, const Files& files, bool with_body,
                   const cloth::UsdOptions& options, std::string path) {
    stop();
    stop_ = false;
    done_ = 0.0;
    cloth::UsdMotion motion;
    if (walk != nullptr) {
        motion = walk->motion(with_body);
    } else {
        motion.garment =
            [x = std::vector<sim::Vec3f>(drape.positions().begin(), drape.positions().end())](
                std::size_t, std::vector<sim::Vec3f>& points) {
                points = x;
                return true;
            };
        if (with_body) {
            motion.body = [body = drape.body()](std::size_t, sim::BodyMesh& mesh) {
                mesh = body;
                return true;
            };
        }
    }
    worker_ = std::async(std::launch::async,
                         [this, project = drape.built_from(), model = drape.model(), files, options,
                          motion = std::move(motion), path = std::move(path)]() -> Result {
                             Message error;
                             const bool written = cloth::save_usda(
                                 path, project, model, motion, options, files,
                                 [this](double part) {
                                     done_ = part;
                                     return !stop_;
                                 },
                                 error);
                             return {path, written ? std::nullopt : std::optional(error)};
                         });
}

void UsdJob::stop() {
    stop_ = true;
    if (worker_.valid()) {
        worker_.get();
    }
}

std::optional<UsdJob::Result> UsdJob::finished() {
    if (!worker_.valid() ||
        worker_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return std::nullopt;
    }
    return worker_.get();
}

} // namespace fuail::app::editor
