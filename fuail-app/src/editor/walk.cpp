#include "walk.hpp"

#include <fuail/core/paths.hpp>
#include <fuail/core/uuid.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <filesystem>
#include <system_error>
#include <tuple>
#include <utility>

namespace fuail::app::editor {

namespace {

bool ready(const auto& future) {
    return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

Vec3d floor_at(const motion::Stage& stage, std::size_t frame) {
    const motion::Vec3 o = stage.origin(frame);
    return {o.x, o.y, o.z};
}

// Steps until the end, a stop or a failure.
std::optional<Message> work(motion::Run& run, const std::atomic<bool>& stop) {
    try {
        Message error;
        while (!run.done() && !stop) {
            if (!run.step(error)) {
                return error;
            }
        }
    } catch (const std::exception&) {
        return Message{"app.drape.error.solver_failed", {}};
    }
    return std::nullopt;
}

} // namespace

Walk::~Walk() {
    close();
}

std::pair<std::string, bool> Walk::place(const Editor& editor) {
    if (const std::optional<std::string>& project = editor.path()) {
        return {path_text(to_path(*project).replace_extension(".fucache")), false};
    }
    return {temporary_place(), true};
}

std::string Walk::temporary_place() {
    std::error_code ignored;
    UuidSource ids;
    return path_text(std::filesystem::temp_directory_path(ignored) /
                     ("fuail-walk-" + ids.next().to_string() + ".fucache"));
}

void Walk::close() {
    if (take_ && take_->worker.valid()) {
        take_->stop = true;
        take_->worker.wait();
    }
    take_.reset();
    if (preparing_.valid()) {
        left_.push_back(std::move(preparing_)); // it works on copies, and may take a while yet
    }
    wanted_ = {};
    cache_.reset();
    if (temporary_) {
        std::error_code ignored;
        std::filesystem::remove(to_path(path_), ignored);
    }
    path_.clear();
    saved_as_.reset();
    temporary_ = false;
    stage_.reset();
    fits_ = stale_ = viewing_ = playing_ = following_ = false;
    revisions_.reset();
    compared_.reset();
    shown_.reset();
    frame_ = 0;
}

void Walk::prepare(const Editor& editor) {
    preparing_ = std::async(
        std::launch::async, [project = editor.project(), files = editor.files()]() -> Staged {
            try {
                Message why;
                std::optional<motion::Stage> stage = motion::project_stage(project, files, why);
                return {stage ? std::make_shared<const motion::Stage>(*std::move(stage)) : nullptr,
                        why};
            } catch (const std::exception&) { // no memory for a very long recording
                return {nullptr, {"motion.error.too_large", {}}};
            }
        });
}

void Walk::take_stage(StagePtr stage) {
    stage_ = std::move(stage);
    ground_ = {};
    for (std::size_t f = 0; f < stage_->frames(); ++f) {
        const Vec3d o = floor_at(*stage_, f);
        ground_[0] = {std::min(ground_[0].x, o.x), 0.0, std::min(ground_[0].z, o.z)};
        ground_[1] = {std::max(ground_[1].x, o.x), 0.0, std::max(ground_[1].z, o.z)};
    }
}

// The frames saved beside a project, if they are of its garment and its walk.
void Walk::find_kept(const Editor& editor, const Drape& drape) {
    std::error_code ignored;
    const auto [path, temporary] = place(editor);
    if (temporary || drape.positions().empty() ||
        !std::filesystem::exists(to_path(path), ignored)) {
        return;
    }
    Message error;
    std::shared_ptr<motion::FrameCache> kept = motion::FrameCache::open(path, error);
    if (!kept || kept->recorded() == 0 ||
        kept->info().garment != motion::garment_key(drape.model().mesh) ||
        kept->info().movement != motion::movement_key(editor.project(), editor.files())) {
        return;
    }
    cache_ = std::move(kept);
    path_ = path;
    saved_as_ = editor.path();
    prepare(editor);
}

// The project has been saved, or saved under another name: its frames go to be beside it.
void Walk::follow(const Editor& editor) {
    if (!cache_ || working() || busy() || !editor.path() || saved_as_ == editor.path()) {
        return;
    }
    saved_as_ = editor.path();
    const std::string beside = place(editor).first;
    std::error_code failed;
    std::filesystem::copy_file(to_path(path_), to_path(beside),
                               std::filesystem::copy_options::overwrite_existing, failed);
    Message error;
    std::shared_ptr<motion::FrameCache> moved =
        failed ? nullptr : motion::FrameCache::open(beside, error);
    if (!moved) {
        error_ = Message{"motion.error.cache_write", {}};
        return;
    }
    cache_ = std::move(moved);
    if (temporary_) {
        std::filesystem::remove(to_path(path_), failed);
    }
    path_ = beside;
    temporary_ = false;
}

bool Walk::simulate(const Editor& editor, Drape& drape, const SolverFactory& make) {
    return begin(editor, drape, make, std::nullopt);
}

bool Walk::simulate_from_here(const Editor& editor, Drape& drape, const SolverFactory& make) {
    if (!available() ||
        cache_->info().movement != motion::movement_key(editor.project(), editor.files())) {
        error_ = Message{"motion.error.cache", {}};
        return false;
    }
    return begin(editor, drape, make, std::min(frame_, recorded() - 1));
}

bool Walk::begin(const Editor& editor, Drape& drape, const SolverFactory& make,
                 std::optional<std::size_t> from) {
    if (working()) {
        return false;
    }
    if (busy()) {
        error_ = Message{"app.walk.in_use", {}};
        return false;
    }
    error_.reset();
    solver_note_.reset();
    drape.pause();
    drape.wait();
    if (!from) {
        leave(drape);
        if (!drape.stats()) {
            error_ = Message{"app.walk.error.not_draped", {}};
            return false;
        }
    }
    wanted_ = {.make = make,
               .project = drape.built_from(),
               .model = drape.model(),
               .draped = drape.positions(),
               .colliders = drape.colliders(),
               .step = drape.preset().step,
               .from = from};
    if (from) { // on the same stage
        start(editor);
        return !error_;
    }
    prepare(editor);
    return true;
}

// With the stage ready: the solver, the file and the first frame, or the one to go on from.
void Walk::start(const Editor& editor) {
    Wanted wanted = std::exchange(wanted_, {});
    auto take = std::make_unique<Take>();
    take->stage = stage_;
    take->model = std::move(wanted.model);
    ActiveSolver active = wanted.make(wanted.project, take->model);
    solver_note_ = std::move(active.note);
    take->solver = std::move(active.solver);
    Message error;
    try {
        if (wanted.colliders) {
            take->solver->setColliders(*wanted.colliders);
        }
        if (!wanted.from) {
            take->solver->writePositions(wanted.draped);
            if (temporary_) {
                std::error_code ignored;
                cache_.reset();
                std::filesystem::remove(to_path(path_), ignored);
            }
            cache_.reset(); // the file is about to be written over
            std::tie(path_, temporary_) = place(editor);
            saved_as_ = editor.path();
            const motion::CacheInfo info = motion::cache_info(*stage_, *take->solver, take->model,
                                                              wanted.project, editor.files());
            cache_ = motion::FrameCache::create(path_, info, error);
            if (!cache_ && !temporary_) { // the project is on a share that is only for reading
                path_ = temporary_place();
                temporary_ = true;
                cache_ = motion::FrameCache::create(path_, info, error);
            }
            if (!cache_) {
                error_ = error;
                return;
            }
        }
        take->cache = cache_;
        take->run.emplace(*take->stage, *take->solver, take->model, wanted.step, *take->cache);
        const bool begun =
            wanted.from ? take->run->resume(*wanted.from,
                                            motion::run_key(wanted.project, editor.files()), error)
                        : take->run->begin(error);
        if (!begun) {
            error_ = error;
            return;
        }
    } catch (const std::exception&) {
        error_ = Message{"app.drape.error.solver_failed", {}};
        return;
    }
    take->first = cache_->recorded();
    take->began = std::chrono::steady_clock::now();
    take_ = std::move(take);
    if (!active.gpu) {
        take_->worker =
            std::async(std::launch::async, [t = take_.get()] { return work(*t->run, t->stop); });
    }
    revisions_.reset(); // to be looked at afresh
    compared_.reset();
    viewing_ = following_ = true;
    playing_ = false;
    frame_ = cache_->recorded() - 1;
    shown_.reset();
}

void Walk::stop() {
    if (take_) {
        take_->stop = true;
    } else if (preparing_.valid() && wanted_.make) {
        wanted_.make = nullptr; // nothing follows
        wanted_.draped.clear();
    }
}

void Walk::finish(const std::optional<Message>& error) {
    error_ = error;
    take_.reset();
    following_ = false;
}

void Walk::carry_on() {
    if (!take_) {
        return;
    }
    Take& take = *take_;
    if (take.worker.valid()) {
        if (ready(take.worker)) {
            const std::optional<Message> error = take.worker.get();
            finish(error);
        }
        return;
    }
    if (take.stop || !take.run || take.run->done()) {
        finish(std::nullopt);
        return;
    }
    try {
        Message error;
        if (!take.run->step(error)) {
            finish(error);
        }
    } catch (const std::exception&) {
        finish(Message{"app.drape.error.solver_failed", {}});
    }
}

std::optional<double> Walk::seconds_left() const {
    if (!take_ || recorded() <= take_->first) {
        return std::nullopt;
    }
    const std::chrono::duration<double> spent = std::chrono::steady_clock::now() - take_->began;
    return spent.count() / static_cast<double>(recorded() - take_->first) *
           static_cast<double>(frames() - recorded());
}

void Walk::update(const Editor& editor, Drape& drape, double elapsed_s) {
    if (project_ != editor.project_number()) {
        project_ = editor.project_number();
        close();
        error_.reset();
        solver_note_.reset();
        find_kept(editor, drape);
    }
    std::erase_if(left_, [](const std::future<Staged>& f) { return ready(f); });
    follow(editor);
    if (preparing_.valid() && ready(preparing_)) {
        Staged staged = preparing_.get();
        if (wanted_.make) {
            if (staged.stage) {
                take_stage(std::move(staged.stage));
                start(editor);
            } else {
                error_ = staged.error;
                wanted_ = {};
            }
        } else if (staged.stage && cache_ && !stage_ &&
                   staged.stage->frames() == cache_->info().frames) {
            take_stage(std::move(staged.stage));
        }
    }
    carry_on();
    if (!cache_ || !stage_) {
        return;
    }
    if (const std::array now{drape.revision(), drape.body_revision()}; revisions_ != now) {
        revisions_ = now;
        fits_ = !drape.positions().empty() &&
                drape.body().positions.size() == stage_->body(0).positions.size() &&
                cache_->info().garment == motion::garment_key(drape.model().mesh);
    }
    if (compared_ != editor.project()) {
        compared_ = editor.project();
        stale_ = cache_->info().made_from != motion::run_key(editor.project(), editor.files());
    }
    if (!viewing()) {
        return;
    }
    const std::size_t last = recorded() - 1;
    if (following_) {
        frame_ = last;
    } else if (playing_) {
        clock_s_ += elapsed_s * speed;
        const double end = static_cast<double>(last) * frame_time();
        if (clock_s_ > end) {
            clock_s_ = loop && end > 0.0 ? std::fmod(clock_s_, end) : end;
            playing_ = loop;
        }
        frame_ = static_cast<std::size_t>(clock_s_ / frame_time() + 1e-6);
    }
    frame_ = std::min(frame_, last);
    if (shown_ != frame_ || !drape.elsewhere()) {
        show(drape);
    }
}

void Walk::show(Drape& drape) {
    std::vector<sim::Vec3f> garment;
    if (!cache_->read(frame_, garment)) {
        error_ = Message{"motion.error.cache", {}};
        leave(drape);
        return;
    }
    std::vector<sim::Vec3f> body = stage_->body(frame_).positions;
    const Vec3d o = at();
    for (std::vector<sim::Vec3f>* points : {&garment, &body}) {
        for (sim::Vec3f& p : *points) {
            p = {static_cast<float>(p.x + o.x), static_cast<float>(p.y + o.y),
                 static_cast<float>(p.z + o.z)};
        }
    }
    drape.show(std::move(garment), std::move(body));
    shown_ = frame_;
}

void Walk::play() {
    if (!available()) {
        return;
    }
    following_ = false;
    viewing_ = playing_ = true;
    if (frame_ + 1 >= recorded()) {
        frame_ = 0;
    }
    clock_s_ = static_cast<double>(frame_) * frame_time();
}

void Walk::seek(std::size_t frame) {
    if (!available()) {
        return;
    }
    following_ = false;
    viewing_ = true;
    frame_ = std::min(frame, recorded() - 1);
    clock_s_ = static_cast<double>(frame_) * frame_time();
}

void Walk::leave(Drape& drape) {
    viewing_ = playing_ = following_ = false;
    shown_.reset();
    drape.show_drape();
}

Vec3d Walk::at() const {
    if (!stage_ || frame_ >= stage_->frames()) {
        return {};
    }
    return floor_at(*stage_, frame_);
}

// --- the cameras -------------------------------------------------------------------------------

void film(OrbitCamera& camera, WalkCamera how, const std::array<Vec3d, 2>& ground, Vec3d from,
          Vec3d to, double elapsed_s) {
    constexpr double middle_m = 0.92;    // of a body, over the floor
    constexpr double eye_m = 1.35;       // of someone sitting beside the runway
    constexpr double clear_m = 3.4;      // from the nearest the body comes: all of it in view
    constexpr double turn_rad_s = 0.35;  // a turn in 18 s
    constexpr double beside_share = 0.4; // of the runway's length
    const Vec3d body{to.x, middle_m, to.z};
    switch (how) {
    case WalkCamera::front:
        camera.look_from({0.5 * (ground[0].x + ground[1].x), eye_m, ground[1].z + clear_m}, body);
        break;
    case WalkCamera::side: {
        const double away = std::max(clear_m, beside_share * (ground[1].z - ground[0].z));
        camera.look_from({ground[1].x + away, eye_m, 0.5 * (ground[0].z + ground[1].z)}, body);
        break;
    }
    case WalkCamera::orbit:
        camera.orbit(turn_rad_s * elapsed_s, 0.0);
        [[fallthrough]];
    case WalkCamera::follow:
        camera.move({to.x - from.x, to.y - from.y, to.z - from.z});
        break;
    }
}

} // namespace fuail::app::editor
