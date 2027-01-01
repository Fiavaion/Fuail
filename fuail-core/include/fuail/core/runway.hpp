// The garment on the moving body (FR-MOT-04 to 06): the project's steps as a stage, the run that
// takes the draped garment through it frame by frame, and the cache that keeps the frames beside
// the project (D13). Rules and the cache's layout: docs/formats/motion.md.
#pragma once

#include <fuail/core/mesh.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/sim.hpp>
#include <fuail/core/stage.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fuail::motion {

using Files = std::map<std::string, std::vector<std::uint8_t>>;

// The project's steps walked by its built-in body, from the pose the garment is draped in. On
// failure (no steps, an imported body, a recording that cannot be read, lacks bones or
// jumps) returns nullopt and sets `error`.
[[nodiscard]] std::optional<Stage> project_stage(const pattern::Project& project,
                                                 const Files& files, Message& error);

// Equal for two projects whose runs are the same: the pattern, sewing, cloth, body, settings and
// steps, but not how the cloth looks.
[[nodiscard]] std::uint64_t run_key(const pattern::Project& project, const Files& files);
// Equal for two projects whose body moves alike.
[[nodiscard]] std::uint64_t movement_key(const pattern::Project& project, const Files& files);
// Equal for two garments whose vertices are the same points of the same pattern.
[[nodiscard]] std::uint64_t garment_key(const sim::SimMesh& mesh);

struct CacheInfo {
    std::uint64_t garment = 0;   // garment_key
    std::uint64_t movement = 0;  // movement_key
    std::uint64_t made_from = 0; // run_key
    std::uint32_t vertices = 0;
    std::uint32_t frames = 0; // of the whole run
    std::uint32_t lead = 0;   // Stage::lead
    std::uint32_t fps = 30;
    std::uint32_t state_bytes = 0; // of ISolver::saveState

    friend bool operator==(const CacheInfo&, const CacheInfo&) = default;
};

// The frames of a run in one file: the garment's positions at each, and every state_every frames
// the solver's state, from which the run can be done again. One thread may add frames while
// another reads.
class FrameCache {
public:
    static constexpr std::size_t state_every = 15;

    // Starts a new file in place of any there is.
    [[nodiscard]] static std::unique_ptr<FrameCache> create(const std::string& path,
                                                            const CacheInfo& info, Message& error);
    // Opens one to look at, or to go on with. A file of another kind or a damaged one is an error.
    [[nodiscard]] static std::unique_ptr<FrameCache> open(const std::string& path, Message& error);

    [[nodiscard]] CacheInfo info() const;
    [[nodiscard]] std::size_t recorded() const; // frames kept so far, from the first
    // The next frame; `state` is needed when wants_state(). False when the disk does not take it.
    [[nodiscard]] bool append(std::span<const sim::Vec3f> positions,
                              std::span<const std::uint8_t> state);
    [[nodiscard]] bool wants_state() const { return recorded() % state_every == 0; }
    [[nodiscard]] bool read(std::size_t frame, std::vector<sim::Vec3f>& positions) const;

    // The last frame at or before `frame` whose state is kept, and that state (empty if it cannot
    // be read). Needs a recorded frame.
    [[nodiscard]] static std::size_t restart_frame(std::size_t frame) {
        return frame / state_every * state_every;
    }
    [[nodiscard]] std::vector<std::uint8_t> state(std::size_t frame) const;
    // Forgets the frames after `frame`: those that follow are made from `made_from`.
    [[nodiscard]] bool go_on_after(std::size_t frame, std::uint64_t made_from);

private:
    FrameCache() = default;
    [[nodiscard]] std::uint64_t at(std::size_t frame) const;
    [[nodiscard]] bool write_header();

    mutable std::mutex mutex_;
    mutable std::fstream file_;
    CacheInfo info_;
    std::size_t recorded_ = 0;
};

// Takes a garment along with a moving body, a frame at a time. A frame in which the body goes more
// than 1 mm through cloth is taken again, the body in the first of `finer_steps` times smaller
// steps, and if it still does, in the second.
class Carrier {
public:
    // `solver` holds a garment of so many vertices and must outlive the carrier.
    Carrier(sim::ISolver& solver, std::size_t vertices) : solver_(solver), positions_(vertices) {}

    // One frame of `seconds`, the body going from `from`, where it stands now, to `to`.
    void step(const sim::BodyMesh& from, const sim::BodyMesh& to, float seconds,
              sim::StepSettings settings);
    // To be called when the garment was changed other than by step().
    void forget() { sunk_.clear(); }

    static constexpr std::array<int, 2> finer_steps{4, 16};

private:
    // Which vertices are deeper in the body than 1 mm with a way out of it.
    [[nodiscard]] std::vector<std::uint8_t> sunk(const sim::BodyMesh& body);

    sim::ISolver& solver_;
    std::vector<sim::Vec3f> positions_;
    std::vector<std::uint8_t> sunk_{}; // after the last frame; empty when not yet looked at
};

// Takes a garment through a stage, a frame at a time.
class Run {
public:
    // `solver` holds the garment of `model`, draped on the stage's first body. Its tacks to the
    // body go with the body; pins to the room and frozen pieces are let go, which on a walking body
    // would tear the garment off. All of these must outlive the run.
    Run(const Stage& stage, sim::ISolver& solver, const sim::Model& model,
        const sim::StepSettings& settings, FrameCache& cache);

    // Records the garment as it is as the first frame of an empty cache.
    [[nodiscard]] bool begin(Message& error);
    // Goes on from the state kept at or before `frame`, forgetting what was recorded after it. The
    // cache must be of the same garment and movement; its cloth and settings may have changed.
    [[nodiscard]] bool resume(std::size_t frame, std::uint64_t made_from, Message& error);
    // Simulates the next frame, as Carrier does, and records it. Not after the last.
    [[nodiscard]] bool step(Message& error);
    [[nodiscard]] bool done() const { return cache_.recorded() >= stage_.frames(); }

    // In fewer substeps, for 1/30 s, moving cloth is softer than its fabric and falls too slowly.
    static constexpr int least_substeps = 20;
    // What the solver settings of a frame of 1/30 s become in a run at the stage's frame rate.
    [[nodiscard]] static sim::StepSettings at_rate(sim::StepSettings settings, double frame_time);

private:
    void stand(std::size_t frame);
    [[nodiscard]] bool record(Message& error);

    const Stage& stage_;
    sim::ISolver& solver_;
    FrameCache& cache_;
    sim::StepSettings settings_;
    std::vector<sim::Vec3f> positions_;
    Carrier carrier_;
};

// What a cache for a run about to begin has to say of itself.
[[nodiscard]] CacheInfo cache_info(const Stage& stage, const sim::ISolver& solver,
                                   const sim::Model& model, const pattern::Project& project,
                                   const Files& files);

} // namespace fuail::motion
