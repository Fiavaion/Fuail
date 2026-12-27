// The walk in the app (FR-MOT-03 to 07; docs/formats/motion.md): the draped garment taken through
// the project's steps, the frames kept in a file beside the project, and those frames shown again
// from there at any speed. No ImGui or Dawn here, so tests/app can drive it headless.
//
// A CPU solver runs on a worker thread, all the way; the frames it has done can be watched
// meanwhile. A GPU solver steps on the calling thread, a frame of the walk each window frame.
#pragma once

#include "camera.hpp"
#include "drape.hpp"
#include "editor.hpp"

#include <fuail/core/message.hpp>
#include <fuail/core/runway.hpp>
#include <fuail/core/stage.hpp>
#include <fuail/core/usd.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fuail::app::editor {

class Walk {
public:
    Walk() = default;
    Walk(const Walk&) = delete;
    Walk& operator=(const Walk&) = delete;
    Walk(Walk&&) = delete;
    Walk& operator=(Walk&&) = delete;
    ~Walk(); // stops, waits for the frame in hand, and removes frames kept for no project file

    // Once per window frame, after Drape::sync(): carries the work on, and shows the frame that is
    // due. Frames saved beside a project just opened are taken up again if they fit it.
    void update(const Editor& editor, Drape& drape, double elapsed_s);

    // Simulates the walk from the garment as it is draped, on the solver `make` gives, in place of
    // any frames there are. False, with error() set, when that cannot be.
    bool simulate(const Editor& editor, Drape& drape, const SolverFactory& make);
    // Simulates on from the frame shown, or a little before, with the cloth and settings as they
    // are now; what came before it stays.
    bool simulate_from_here(const Editor& editor, Drape& drape, const SolverFactory& make);
    // The frames are being read elsewhere, by motion() or in_use(): they may not be made anew.
    [[nodiscard]] bool busy() const { return cache_ && !take_ && cache_.use_count() > 1; }
    // Keeps them so while what is returned lives.
    [[nodiscard]] std::shared_ptr<const void> in_use() const { return cache_; }
    void stop(); // what is done stays, and can be gone on with
    [[nodiscard]] bool working() const { return preparing_.valid() || take_ != nullptr; }
    [[nodiscard]] bool preparing() const { return preparing_.valid(); }
    // Of the frames still to do, at the pace so far; nullopt until there is one.
    [[nodiscard]] std::optional<double> seconds_left() const;

    // The frames there are of the garment as it is. The first `lead` go from the drape pose into
    // the walk.
    [[nodiscard]] bool available() const { return fits_ && stage_ != nullptr && recorded() > 0; }
    [[nodiscard]] std::size_t recorded() const { return cache_ ? cache_->recorded() : 0; }
    [[nodiscard]] std::size_t frames() const { return stage_ ? stage_->frames() : 0; }
    [[nodiscard]] std::size_t lead() const { return stage_ ? stage_->lead() : 0; }
    [[nodiscard]] double frame_time() const { return stage_ ? stage_->frame_time() : 1.0; }
    // For an export, which may outlast what is here. Needs available().
    [[nodiscard]] cloth::UsdMotion motion(bool with_body) const {
        return cloth::walk_motion(stage_, cache_, with_body);
    }
    // The project has changed since: its cloth, sewing, steps or body.
    [[nodiscard]] bool stale() const { return stale_; }
    // The frames are kept with the project, not only until the program closes.
    [[nodiscard]] bool kept() const { return !temporary_; }

    // Showing the frames in place of the drape.
    [[nodiscard]] bool viewing() const { return viewing_ && available(); }
    [[nodiscard]] bool playing() const { return viewing() && playing_; }
    [[nodiscard]] std::size_t frame() const { return frame_; }
    void play();
    void pause() { playing_ = false; }
    void seek(std::size_t frame);
    void leave(Drape& drape); // back to the drape
    double speed = 1.0;
    bool loop = true;

    // Where the body stands on the floor in the frame shown, m, and the corners of all the floor it
    // covers.
    [[nodiscard]] Vec3d at() const;
    [[nodiscard]] std::array<Vec3d, 2> ground() const { return ground_; }

    [[nodiscard]] const std::optional<Message>& error() const { return error_; }
    // Why the solver is not the one asked for.
    [[nodiscard]] const std::optional<Message>& solver_note() const { return solver_note_; }

private:
    using StagePtr = std::shared_ptr<const motion::Stage>;
    struct Staged {
        StagePtr stage{};
        Message error{};
    };

    // Everything a run works on; it stays where it is, as motion::Run refers to it.
    struct Take {
        StagePtr stage{};
        sim::Model model{};
        std::shared_ptr<motion::FrameCache> cache{};
        std::unique_ptr<sim::ISolver> solver{};
        std::optional<motion::Run> run{};
        std::atomic<bool> stop{false};
        std::future<std::optional<Message>> worker{};
        std::size_t first = 0; // frames there were when it began
        std::chrono::steady_clock::time_point began{};
    };

    bool begin(const Editor& editor, Drape& drape, const SolverFactory& make,
               std::optional<std::size_t> from);
    void prepare(const Editor& editor);
    void start(const Editor& editor);
    void carry_on();
    void finish(const std::optional<Message>& error);
    void take_stage(StagePtr stage);
    void close();
    void find_kept(const Editor& editor, const Drape& drape);
    void follow(const Editor& editor);
    void show(Drape& drape);
    // Where the project's frames go; for one never saved, among the system's temporary files.
    [[nodiscard]] static std::pair<std::string, bool> place(const Editor& editor);
    [[nodiscard]] static std::string temporary_place();

    std::optional<std::uint32_t> project_{}; // Editor::project_number() of what is here
    // Of the garment and the body that fits_ was found for.
    std::optional<std::array<std::uint32_t, 2>> revisions_{};
    std::optional<pattern::Project> compared_{}; // that stale_ was found for
    bool fits_ = false;
    bool stale_ = false;

    std::shared_ptr<motion::FrameCache> cache_{};
    std::string path_{};
    bool temporary_ = false;
    std::optional<std::string> saved_as_{}; // the project's file when path_ was chosen
    StagePtr stage_{};
    std::array<Vec3d, 2> ground_{};

    // While the steps are being put on the body, and what is to be done then.
    std::future<Staged> preparing_{};
    std::vector<std::future<Staged>> left_{}; // of projects closed since; nobody waits for these
    struct Wanted {
        SolverFactory make{}; // empty: only to look at the frames there are
        pattern::Project project{};
        sim::Model model{};
        std::vector<sim::Vec3f> draped{};
        std::optional<sim::ColliderSet> colliders{};
        sim::StepSettings step{};
        std::optional<std::size_t> from{};
    };
    Wanted wanted_{};
    std::unique_ptr<Take> take_{};

    bool viewing_ = false;
    bool playing_ = false;
    bool following_ = false; // shows each frame as it is done
    std::size_t frame_ = 0;
    std::optional<std::size_t> shown_{};
    double clock_s_ = 0.0;

    std::optional<Message> error_{};
    std::optional<Message> solver_note_{};
};

// Where the camera stands while the body walks (FR-MOT-07).
enum class WalkCamera : std::uint8_t {
    follow, // goes along with the body, however the view is turned
    front,  // at the end of the runway, turning to the body
    side,   // beside its middle, turning to the body
    orbit,  // goes along and slowly round
};

// Moves the camera as the body goes from one place on the floor to another.
void film(OrbitCamera& camera, WalkCamera how, const std::array<Vec3d, 2>& ground, Vec3d from,
          Vec3d to, double elapsed_s);

} // namespace fuail::app::editor
