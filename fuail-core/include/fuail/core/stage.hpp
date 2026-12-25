// A moving body as the solver takes it (FR-MOT-04 to 06). The simulation runs in axes that travel
// with the body, so that damping holds the cloth to the body and not to the room, and the cloth's
// coordinates stay small however far it walks. The axes only slide over the floor, along a smooth
// path; what the cloth would feel of their gaining or losing speed is given as gravity, so nothing
// is left out (docs/formats/motion.md).
#pragma once

#include <fuail/core/avatar.hpp>
#include <fuail/core/motion.hpp>
#include <fuail/core/sim.hpp>

#include <cstddef>
#include <optional>
#include <vector>

namespace fuail::motion {

class Stage {
public:
    Stage(avatar::BodyModel model, avatar::Shape shape, BodyMotion motion);

    [[nodiscard]] std::size_t frames() const { return motion_.frames.size(); }
    [[nodiscard]] double frame_time() const { return motion_.frame_time; }
    // The first recorded frame: those before it lead there from the drape pose.
    [[nodiscard]] std::size_t lead() const { return motion_.lead; }

    // The body at a frame, in the travelling axes.
    [[nodiscard]] sim::BodyMesh body(std::size_t frame) const;
    // Where the travelling axes stand on the floor at a frame, m.
    [[nodiscard]] Vec3 origin(std::size_t frame) const { return path_[frame]; }
    // What to add to gravity in the step from the frame before to this one, m/s².
    [[nodiscard]] Vec3 pull(std::size_t frame) const;

private:
    avatar::BodyModel model_;
    avatar::Shape shape_;
    BodyMotion motion_;
    std::vector<Vec3> path_;
};

} // namespace fuail::motion
