#include <fuail/core/stage.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fuail::motion {

namespace {

constexpr double smooth_s = 0.25; // of the path: longer than a step's sway, shorter than a halt

} // namespace

Stage::Stage(avatar::BodyModel model, avatar::Shape shape, BodyMotion motion)
    : model_(std::move(model)), shape_(std::move(shape)), motion_(std::move(motion)) {
    const auto count = std::ssize(motion_.frames);
    const auto reach = static_cast<std::ptrdiff_t>(std::ceil(3.0 * smooth_s / motion_.frame_time));
    path_.reserve(motion_.frames.size());
    for (std::ptrdiff_t f = 0; f < count; ++f) {
        double x = 0.0;
        double z = 0.0;
        double sum = 0.0;
        for (std::ptrdiff_t k = -reach; k <= reach; ++k) {
            const double t = static_cast<double>(k) * motion_.frame_time / smooth_s;
            const double weight = std::exp(-0.5 * t * t);
            const Vec3 at = motion_
                                .frames[static_cast<std::size_t>(
                                    std::clamp<std::ptrdiff_t>(f + k, 0, count - 1))]
                                .move;
            x += weight * at.x;
            z += weight * at.z;
            sum += weight;
        }
        path_.push_back({static_cast<float>(x / sum), 0.0F, static_cast<float>(z / sum)});
    }
    // The garment was draped at the origin: the axes start there exactly.
    const Vec3 start = path_.empty() ? Vec3{} : path_.front();
    for (Vec3& at : path_) {
        at = {at.x - start.x, 0.0F, at.z - start.z};
    }
}

sim::BodyMesh Stage::body(std::size_t frame) const {
    const Stance& stance = motion_.frames[frame];
    const std::optional<avatar::Posed> posed = model_.pose(shape_, stance.rotations);
    sim::BodyMesh out;
    if (!posed) { // only if the movement was made for another body
        return out;
    }
    const Vec3 move{stance.move.x - path_[frame].x, stance.move.y, stance.move.z - path_[frame].z};
    out.positions.reserve(posed->vertices.size());
    for (const Vec3& v : posed->vertices) {
        out.positions.push_back({v.x + move.x, v.y + move.y, v.z + move.z});
    }
    out.triangles.assign(model_.triangles().begin(), model_.triangles().end());
    return out;
}

Vec3 Stage::pull(std::size_t frame) const {
    if (frame == 0) {
        return {};
    }
    // The axes travel evenly within a frame and change speed between two; the first starts from
    // rest.
    const Vec3& now = path_[frame];
    const Vec3& last = path_[frame - 1];
    const Vec3& before = path_[frame < 2 ? 0 : frame - 2];
    const double per = -1.0 / (motion_.frame_time * motion_.frame_time);
    return {static_cast<float>(per * (double{now.x} - 2.0 * last.x + before.x)), 0.0F,
            static_cast<float>(per * (double{now.z} - 2.0 * last.z + before.z))};
}

} // namespace fuail::motion
