#include "../sim/body.hpp"

#include <fuail/core/project_json.hpp>
#include <fuail/core/runway.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <iterator>
#include <string_view>
#include <utility>

namespace fuail::motion {

namespace {

// FNV-1a.
constexpr std::uint64_t hash_start = 14695981039346656037ULL;
std::uint64_t hash(std::uint64_t h, const void* data, std::size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        h = (h ^ bytes[i]) * 1099511628211ULL;
    }
    return h;
}

std::uint64_t hash_recordings(std::uint64_t h, const pattern::Project& project,
                              const Files& files) {
    for (const pattern::Recording& r : project.motion.recordings) {
        if (const auto found = files.find(r.file); found != files.end()) {
            h = hash(h, found->second.data(), found->second.size());
        }
    }
    return h;
}

// A recording as the project uses it, or a clip of the library: what a Step points into.
struct Source {
    Clip clip;
    Mapping mapping;
    bool repeats = false;
};

std::optional<Source> library_source(const std::string& id, Message& error) {
    const auto entry = std::ranges::find(library(), id, &LibraryClip::id);
    std::optional<Clip> clip = library_clip(id);
    std::optional<Mapping> mapping = clip ? recognise(*clip) : std::nullopt;
    if (entry == library().end() || !mapping) {
        error = {"motion.error.unmapped", {}};
        return std::nullopt;
    }
    return Source{*std::move(clip), *std::move(mapping), entry->kind != ClipKind::turn};
}

std::optional<Source> recorded_source(const pattern::Recording& recording, const Files& files,
                                      Message& error) {
    const auto found = files.find(recording.file);
    if (found == files.end()) {
        error = {"container.error.missing_file", {{"name", recording.file}}};
        return std::nullopt;
    }
    const std::string_view bytes(reinterpret_cast<const char*>(found->second.data()),
                                 found->second.size());
    std::optional<Clip> clip = read_motion(recording.file, bytes, error);
    if (!clip) {
        return std::nullopt;
    }
    Source out{*std::move(clip), {}, false};
    for (const auto& [part, bone] : recording.bones) {
        if (const std::optional<Part> known = find_part(part)) {
            out.mapping[*known] = bone;
        }
    }
    if (!missing(out.clip, out.mapping).empty()) {
        error = {"motion.error.unmapped_in", {{"name", recording.name}}};
        return std::nullopt;
    }
    return out;
}

void stand(sim::ISolver& solver, sim::BodyMesh body) {
    sim::ColliderSet colliders;
    colliders.body = std::make_shared<const sim::BodyMesh>(std::move(body));
    solver.setColliders(colliders);
}

} // namespace

std::optional<Stage> project_stage(const pattern::Project& project, const Files& files,
                                   Message& error) {
    const pattern::Movement& movement = project.motion;
    const pattern::Body& body = project.scene.body;
    if (movement.steps.empty()) {
        error = {"motion.error.no_steps", {}};
        return std::nullopt;
    }
    if (body.source != pattern::BodySource::builtin) {
        error = {"motion.error.imported_body", {}};
        return std::nullopt;
    }
    std::string reason;
    const std::optional<avatar::BodyModel> model = avatar::BodyModel::builtin(reason);
    const std::optional<avatar::Shape> shape =
        model ? model->shape(sim::detail::builtin_values(*model, body)) : std::nullopt;
    std::optional<std::vector<Mat3>> drape_pose =
        model ? sim::detail::pose_rotations(*model, body.pose) : std::nullopt;
    if (drape_pose && drape_pose->empty()) { // the model's rest pose
        drape_pose->assign(model->joints().size(), Mat3{});
    }
    if (!shape || !drape_pose) {
        error = {"sim.error.body_builtin", {}};
        return std::nullopt;
    }
    std::map<std::string, Source> sources; // by clip id or recording UUID; their places are kept
    Timeline timeline;
    timeline.fade = movement.fade_s;
    timeline.frame_time = 1.0 / movement.fps;
    for (const pattern::MotionStep& step : movement.steps) {
        const std::string key = step.recording ? step.recording->to_string() : step.clip;
        auto at = sources.find(key);
        if (at == sources.end()) {
            std::optional<Source> read;
            if (step.recording) {
                const auto recording = std::ranges::find(movement.recordings, *step.recording,
                                                         &pattern::Recording::id);
                if (recording == movement.recordings.end()) {
                    error = {"motion.error.no_steps", {}};
                    return std::nullopt;
                }
                read = recorded_source(*recording, files, error);
            } else {
                read = library_source(step.clip, error);
            }
            if (!read) {
                return std::nullopt;
            }
            at = sources.emplace(key, *std::move(read)).first;
        }
        const Source& source = at->second;
        timeline.steps.push_back({.clip = &source.clip,
                                  .mapping = &source.mapping,
                                  .repeats = step.recording ? step.repeats : source.repeats,
                                  .from = step.from_s,
                                  .seconds = step.seconds});
    }
    std::optional<BodyMotion> performed = perform(timeline, *model, *shape, *drape_pose, error);
    if (!performed) {
        return std::nullopt;
    }
    return Stage(*model, *shape, *std::move(performed));
}

std::uint64_t run_key(const pattern::Project& project, const Files& files) {
    pattern::Project bare = project;
    bare.backgrounds.clear();
    bare.prints.clear();
    for (pattern::ProjectFabric& f : bare.fabrics) {
        f.fabric.appearance = {};
    }
    const std::string text = pattern::to_json(bare);
    std::uint64_t h = hash(hash_start, text.data(), text.size());
    for (const pattern::PropertyMap& map : bare.maps) { // the text only names their images
        if (map.texels) {
            const auto& values = map.texels->values;
            h = hash(h, values.data(), values.size() * sizeof(values[0]));
        }
    }
    return hash_recordings(h, bare, files);
}

std::uint64_t movement_key(const pattern::Project& project, const Files& files) {
    pattern::Project bare;
    bare.motion = project.motion;
    bare.scene.body = project.scene.body;
    const std::string text = pattern::to_json(bare);
    return hash_recordings(hash(hash_start, text.data(), text.size()), bare, files);
}

std::uint64_t garment_key(const sim::SimMesh& mesh) {
    std::uint64_t h =
        hash(hash_start, mesh.triangles.data(), mesh.triangles.size() * sizeof(mesh.triangles[0]));
    return hash(h, mesh.pattern_mm.data(), mesh.pattern_mm.size() * sizeof(mesh.pattern_mm[0]));
}

CacheInfo cache_info(const Stage& stage, const sim::ISolver& solver, const sim::Model& model,
                     const pattern::Project& project, const Files& files) {
    return {.garment = garment_key(model.mesh),
            .movement = movement_key(project, files),
            .made_from = run_key(project, files),
            .vertices = static_cast<std::uint32_t>(model.mesh.positions.size()),
            .frames = static_cast<std::uint32_t>(stage.frames()),
            .lead = static_cast<std::uint32_t>(stage.lead()),
            .fps = static_cast<std::uint32_t>(std::lround(1.0 / stage.frame_time())),
            .state_bytes = static_cast<std::uint32_t>(solver.saveState().size())};
}

sim::StepSettings Run::at_rate(sim::StepSettings settings, double frame_time) {
    constexpr double usual = 1.0 / 30.0;
    settings.substeps = static_cast<int>(
        std::ceil(std::max(settings.substeps, least_substeps) * frame_time / usual - 1e-9));
    return settings;
}

Run::Run(const Stage& stage, sim::ISolver& solver, const sim::Model& model,
         const sim::StepSettings& settings, FrameCache& cache)
    : stage_(stage), solver_(solver), cache_(cache),
      settings_(at_rate(settings, stage.frame_time())), positions_(model.mesh.positions.size()),
      carrier_(solver, positions_.size()) {
    sim::ConstraintSet constraints = model.constraints;
    std::erase_if(constraints.pins, [](const sim::Pin& pin) { return !pin.to_body; });
    constraints.frozen.clear();
    sim::hold_to_body(constraints, stage.body(0));
    solver_.updateConstraints(constraints);
}

void Run::stand(std::size_t frame) {
    motion::stand(solver_, stage_.body(frame));
}

bool Run::record(Message& error) {
    solver_.readPositions(positions_);
    if (!cache_.append(positions_,
                       cache_.wants_state() ? solver_.saveState() : std::vector<std::uint8_t>{})) {
        error = {"motion.error.cache_write", {}};
        return false;
    }
    return true;
}

bool Run::begin(Message& error) {
    stand(0);
    return record(error);
}

bool Run::resume(std::size_t frame, std::uint64_t made_from, Message& error) {
    const std::size_t from = FrameCache::restart_frame(frame);
    if (from >= cache_.recorded()) {
        error = {"motion.error.cache", {}};
        return false;
    }
    try {
        stand(from);
        solver_.restoreState(cache_.state(from));
    } catch (const std::exception&) { // made by another solver, or damaged
        error = {"motion.error.cache", {}};
        return false;
    }
    carrier_.forget();
    if (!cache_.go_on_after(from, made_from)) {
        error = {"motion.error.cache_write", {}};
        return false;
    }
    return true;
}

bool Run::step(Message& error) {
    const std::size_t frame = cache_.recorded();
    sim::StepSettings settings = settings_;
    const Vec3 pull = stage_.pull(frame);
    settings.gravity = {settings.gravity.x + pull.x, settings.gravity.y + pull.y,
                        settings.gravity.z + pull.z};
    carrier_.step(stage_.body(frame - 1), stage_.body(frame),
                  static_cast<float>(stage_.frame_time()), settings);
    return record(error);
}

void Carrier::step(const sim::BodyMesh& from, const sim::BodyMesh& to, float seconds,
                   sim::StepSettings settings) {
    stand(solver_, to);
    if (sunk_.empty()) {
        sunk_ = sunk(from);
    }
    const std::vector<std::uint8_t> before = solver_.saveState();
    solver_.step(seconds, settings);
    std::vector<std::uint8_t> now = sunk(to);
    const auto sinks = [&] {
        for (std::size_t v = 0; v < now.size(); ++v) {
            if (now[v] != 0 && sunk_[v] == 0) {
                return true;
            }
        }
        return false;
    };
    for (const int finer : finer_steps) {
        if (!sinks()) {
            break;
        }
        // The body went through a fold it met. Contact seldom gets cloth back out, so the frame is
        // taken again with the body in smaller steps.
        stand(solver_, from);
        solver_.restoreState(before);
        stand(solver_, to);
        settings.body_steps = finer;
        solver_.step(seconds, settings);
        now = sunk(to);
    }
    sunk_ = std::move(now);
}

std::vector<std::uint8_t> Carrier::sunk(const sim::BodyMesh& body) {
    constexpr double deep = 0.001; // m
    solver_.readPositions(positions_);
    const sim::BodyDistance distance(body);
    std::vector<std::uint8_t> out(positions_.size(), 0);
    for (std::size_t v = 0; v < out.size(); ++v) {
        const sim::Vec3d p{positions_[v].x, positions_[v].y, positions_[v].z};
        out[v] = distance.signed_distance(p) < -deep && distance.has_way_out(p) ? 1 : 0;
    }
    return out;
}

} // namespace fuail::motion
