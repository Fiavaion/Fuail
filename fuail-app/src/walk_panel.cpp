#include "walk_panel.hpp"

#include "widgets.hpp"

#include <fuail/core/motion.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <imgui.h>
#include <string_view>
#include <utility>

namespace fuail::app {

namespace {

constexpr const char* at_steps = "steps";
constexpr const char* at_recordings = "recordings";
constexpr const char* at_bones = "bones";

constexpr std::array<double, 5> speeds{0.1, 0.25, 0.5, 1.0, 2.0};
constexpr std::array<std::pair<editor::WalkCamera, const char*>, 4> cameras{
    {{editor::WalkCamera::follow, "app.walk.camera_follow"},
     {editor::WalkCamera::front, "app.walk.camera_front"},
     {editor::WalkCamera::side, "app.walk.camera_side"},
     {editor::WalkCamera::orbit, "app.walk.camera_orbit"}}};
constexpr float number_lines = 6.0F; // a number field's width, in lines of text

std::string text(const i18n::Translator& tr, const std::string& key) {
    return std::string(tr.get(key));
}

bool button(const i18n::Translator& tr, const char* key) {
    return wrapping_button(text(tr, key) + "###" + key);
}

// Puts the next item on the same line when it fits, so that buttons wrap at 200%.
void flow(const std::string& label) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float width =
        ImGui::CalcTextSize(label.c_str(), nullptr, true).x + 2.0F * style.FramePadding.x;
    const float line_end = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= line_end) {
        ImGui::SameLine();
    }
}

std::string fixed(double value, int decimals) {
    std::array<char, 32> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%.*f", decimals, value);
    return buffer.data();
}

const motion::LibraryClip* library_clip(const std::string& id) {
    const auto it = std::ranges::find(motion::library(), id, &motion::LibraryClip::id);
    return it == motion::library().end() ? nullptr : &*it;
}

// "Walk, confident".
std::string clip_name(const i18n::Translator& tr, const motion::LibraryClip& clip) {
    const char* kind = clip.kind == motion::ClipKind::walk   ? "motion.kind.walk"
                       : clip.kind == motion::ClipKind::turn ? "motion.kind.turn"
                                                             : "motion.kind.stand";
    return tr.format(
        "app.walk.clip_name",
        {{"kind", tr.get(kind)}, {"style", tr.get("motion.character." + clip.character)}});
}

std::string step_name(const i18n::Translator& tr, const pattern::Project& project,
                      const pattern::MotionStep& step) {
    if (step.recording) {
        const auto it =
            std::ranges::find(project.motion.recordings, *step.recording, &pattern::Recording::id);
        return it == project.motion.recordings.end() ? std::string() : it->name;
    }
    const motion::LibraryClip* clip = library_clip(step.clip);
    return clip != nullptr ? clip_name(tr, *clip) : step.clip;
}

// A number field that gives its value when the typing ends.
bool number(const char* id, double& value, double low, double high) {
    ImGui::SetNextItemWidth(
        std::min(number_lines * ImGui::GetFontSize(), ImGui::GetContentRegionAvail().x));
    ImGui::InputDouble(id, &value, 0.0, 0.0, "%.2f");
    if (!ImGui::IsItemDeactivatedAfterEdit()) {
        return false;
    }
    value = std::clamp(value, low, high);
    return true;
}

} // namespace

void WalkPanel::result(const editor::Editor& editor, bool done, const char* where) {
    problem_ = done ? std::nullopt : editor.status();
    problem_at_ = where;
}

void WalkPanel::show_problem(const i18n::Translator& tr, const char* where) const {
    if (problem_ && std::string_view(problem_at_) == where) {
        problem(tr.format("app.status.problem", {{"message", tr.format(*problem_)}}));
    }
}

void WalkPanel::draw(editor::Editor& editor, const i18n::Translator& tr, const render::Gpu& gpu,
                     GarmentPanel& garment) {
    runway(editor, tr);
    steps(editor, tr);
    simulate(editor, tr, gpu, garment);
    watch(tr, garment);
    recordings(editor, tr);
}

// --- what is walked ----------------------------------------------------------------------------

void WalkPanel::runway(editor::Editor& editor, const i18n::Translator& tr) {
    heading(text(tr, "app.walk.runway"));
    wrapped(text(tr, "app.walk.character"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("###character", text(tr, "motion.character." + character_).c_str())) {
        for (const motion::LibraryClip& clip : motion::library()) {
            if (clip.kind == motion::ClipKind::walk &&
                ImGui::Selectable(
                    (text(tr, "motion.character." + clip.character) + "###" + clip.id).c_str(),
                    clip.character == character_)) {
                character_ = clip.character;
            }
        }
        ImGui::EndCombo();
    }
    if (button(tr, "app.walk.set_runway")) {
        result(editor, editor.set_runway(character_), at_steps);
    }
    item_tooltip(text(tr, "app.walk.set_runway_tip"));
}

void WalkPanel::step(editor::Editor& editor, const i18n::Translator& tr, std::size_t i) {
    const pattern::Project& project = editor.project();
    pattern::MotionStep s = project.motion.steps[i];
    ImGui::PushID(s.id.to_string().c_str());
    ImGui::Separator();
    wrapped(tr.format("app.walk.step",
                      {{"number", std::to_string(i + 1)}, {"name", step_name(tr, project, s)}}));
    bool changed = number("###seconds", s.seconds, pattern::min_step_s, pattern::max_step_s);
    beside(text(tr, "app.walk.seconds"));
    if (s.recording) {
        changed = number("###from", s.from_s, 0.0, pattern::max_from_s) || changed;
        beside(text(tr, "app.walk.from"));
        const bool before = s.repeats;
        check(text(tr, "app.walk.repeats"), "###repeats", s.repeats);
        item_tooltip(text(tr, "app.walk.repeats_tip"));
        changed = changed || s.repeats != before;
    }
    enum class Act : std::uint8_t { none, earlier, later, remove };
    Act act = Act::none;
    ImGui::BeginDisabled(i == 0);
    if (button(tr, "app.walk.earlier")) {
        act = Act::earlier;
    }
    ImGui::EndDisabled();
    flow(text(tr, "app.walk.later"));
    ImGui::BeginDisabled(i + 1 == project.motion.steps.size());
    if (button(tr, "app.walk.later")) {
        act = Act::later;
    }
    ImGui::EndDisabled();
    flow(text(tr, "app.walk.remove"));
    if (button(tr, "app.walk.remove")) {
        act = Act::remove;
    }
    ImGui::PopID();
    switch (act) {
    case Act::none:
        if (changed) {
            result(editor, editor.set_step(s), at_steps);
        }
        break;
    case Act::earlier:
        result(editor, editor.move_step(s.id, i - 1), at_steps);
        break;
    case Act::later:
        result(editor, editor.move_step(s.id, i + 1), at_steps);
        break;
    case Act::remove:
        result(editor, editor.delete_step(s.id), at_steps);
        break;
    }
}

void WalkPanel::add_step(editor::Editor& editor, const i18n::Translator& tr) {
    const std::vector<pattern::Recording>& own = editor.project().motion.recordings;
    const auto chosen =
        recording_ ? std::ranges::find(own, *recording_, &pattern::Recording::id) : own.end();
    if (chosen == own.end()) {
        recording_.reset();
    }
    const motion::LibraryClip* clip = library_clip(clip_);
    const std::string current = recording_        ? chosen->name
                                : clip != nullptr ? clip_name(tr, *clip)
                                                  : std::string();
    wrapped(text(tr, "app.walk.add_label"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("###clip", current.c_str())) {
        for (const pattern::Recording& r : own) {
            if (ImGui::Selectable((r.name + "###" + r.id.to_string()).c_str(),
                                  recording_ == r.id)) {
                recording_ = r.id;
            }
        }
        for (const motion::LibraryClip& c : motion::library()) {
            if (ImGui::Selectable((clip_name(tr, c) + "###" + c.id).c_str(),
                                  !recording_ && c.id == clip_)) {
                clip_ = c.id;
                recording_.reset();
            }
        }
        ImGui::EndCombo();
    }
    if (button(tr, "app.walk.add")) {
        if (recording_) {
            const pattern::Recording& r =
                *std::ranges::find(own, *recording_, &pattern::Recording::id);
            const editor::RecordingFacts* known = facts(editor, r);
            const double seconds = known != nullptr ? known->seconds : pattern::min_step_s;
            result(editor,
                   editor.add_step(r.id,
                                   std::clamp(seconds, pattern::min_step_s, pattern::max_step_s)),
                   at_steps);
        } else {
            result(editor, editor.add_step(clip_), at_steps);
        }
    }
}

void WalkPanel::steps(editor::Editor& editor, const i18n::Translator& tr) {
    heading(text(tr, "app.walk.steps"));
    if (editor.project().motion.steps.empty()) {
        wrapped(text(tr, "app.walk.no_steps"));
    }
    for (std::size_t i = 0; i < editor.project().motion.steps.size(); ++i) {
        step(editor, tr, i); // which may take it away
    }
    ImGui::Separator();
    add_step(editor, tr);
    show_problem(tr, at_steps);

    const pattern::Movement& movement = editor.project().motion;
    double fade = movement.fade_s;
    if (number("###fade", fade, 0.0, pattern::max_fade_s)) {
        editor.set_movement(fade, movement.fps);
    }
    beside(text(tr, "app.walk.fade"));
    ImGui::SetNextItemWidth(
        std::min(number_lines * ImGui::GetFontSize(), ImGui::GetContentRegionAvail().x));
    if (ImGui::BeginCombo("###fps", std::to_string(movement.fps).c_str())) {
        for (const int fps : pattern::frame_rates) {
            if (ImGui::Selectable(std::to_string(fps).c_str(), fps == movement.fps)) {
                editor.set_movement(editor.project().motion.fade_s, fps);
            }
        }
        ImGui::EndCombo();
    }
    beside(text(tr, "app.walk.fps"));
}

// --- the garment on it -------------------------------------------------------------------------

void WalkPanel::simulate(const editor::Editor& editor, const i18n::Translator& tr,
                         const render::Gpu& gpu, GarmentPanel& garment) {
    heading(text(tr, "app.walk.simulate_title"));
    editor::Walk& walk = garment.walk();
    if (walk.working()) {
        if (walk.preparing()) {
            wrapped(text(tr, "app.walk.preparing"));
        } else {
            const std::string done =
                tr.format("app.walk.progress", {{"number", std::to_string(walk.recorded())},
                                                {"total", std::to_string(walk.frames())}});
            wrapped(done);
            if (const std::optional<double> left = walk.seconds_left()) {
                constexpr double minute = 60.0;
                wrapped(*left < minute
                            ? text(tr, "app.walk.left_short")
                            : tr.format("app.walk.left", {{"minutes", fixed(*left / minute, 0)}}));
            }
            ImGui::ProgressBar(static_cast<float>(walk.recorded()) /
                                   static_cast<float>(walk.frames()),
                               {-FLT_MIN, 0}, "");
        }
        if (button(tr, "app.walk.stop")) {
            walk.stop();
        }
    } else {
        const bool draped = garment.drape().stats().has_value();
        const bool busy = walk.busy();
        if (busy) {
            wrapped(text(tr, "app.walk.in_use"));
        } else if (!draped) {
            wrapped(text(tr, "app.walk.drape_first"));
        }
        ImGui::BeginDisabled(!draped || busy);
        if (button(tr, "app.walk.simulate")) {
            garment.simulate_walk(editor, gpu, false);
        }
        ImGui::EndDisabled();
        item_tooltip(text(tr, "app.walk.simulate_tip"));
        if (walk.available()) {
            ImGui::BeginDisabled(busy);
            if (button(tr, "app.walk.from_here")) {
                garment.simulate_walk(editor, gpu, true);
            }
            ImGui::EndDisabled();
            item_tooltip(text(tr, "app.walk.from_here_tip"));
        }
    }
    if (const std::optional<Message>& error = walk.error()) {
        problem(tr.format("app.status.problem", {{"message", tr.format(*error)}}));
    }
    if (const std::optional<Message>& note = walk.solver_note()) {
        wrapped(tr.format(*note));
    }
    if (walk.available() && walk.stale()) {
        wrapped(text(tr, "app.walk.stale"));
    }
    if (walk.available() && !walk.kept()) {
        wrapped(text(tr, "app.walk.not_kept"));
    }
}

void WalkPanel::watch(const i18n::Translator& tr, GarmentPanel& garment) {
    heading(text(tr, "app.walk.watch"));
    editor::Walk& walk = garment.walk();
    if (!walk.available()) {
        wrapped(text(tr, "app.walk.nothing"));
        return;
    }
    const std::string play =
        text(tr, walk.playing() ? "app.walk.pause" : "app.walk.play") + "###play";
    if (wrapping_button(play)) {
        if (walk.playing()) {
            walk.pause();
        } else {
            walk.play();
        }
    }
    flow(text(tr, "app.walk.leave"));
    ImGui::BeginDisabled(!walk.viewing());
    if (button(tr, "app.walk.leave")) {
        garment.leave_walk();
    }
    ImGui::EndDisabled();

    const auto seconds = [&](std::size_t frame) {
        return fixed(static_cast<double>(frame) * walk.frame_time(), 1);
    };
    wrapped(tr.format("app.walk.status",
                      {{"seconds", seconds(walk.frame())}, {"total", seconds(walk.frames() - 1)}}));
    auto frame = static_cast<int>(walk.frame());
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::SliderInt("###timeline", &frame, 0, static_cast<int>(walk.recorded()) - 1, "%d",
                         ImGuiSliderFlags_AlwaysClamp)) {
        walk.pause();
        walk.seek(static_cast<std::size_t>(std::max(frame, 0)));
    }
    item_tooltip(text(tr, "app.walk.timeline_tip"));

    wrapped(text(tr, "app.walk.speed"));
    const auto speed_text = [&](double speed) {
        return tr.format("app.walk.speed_value",
                         {{"percent", std::to_string(std::lround(100.0 * speed))}});
    };
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("###speed", speed_text(walk.speed).c_str())) {
        for (const double speed : speeds) {
            if (ImGui::Selectable(speed_text(speed).c_str(), speed == walk.speed)) {
                walk.speed = speed;
            }
        }
        ImGui::EndCombo();
    }
    check(text(tr, "app.walk.loop"), "###loop", walk.loop);

    wrapped(text(tr, "app.walk.camera"));
    for (const auto& [how, key] : cameras) {
        ImGui::PushID(key);
        if (ImGui::RadioButton("###radio", garment.walk_camera() == how)) {
            garment.set_walk_camera(how);
        }
        ImGui::SameLine();
        wrapped(text(tr, key));
        if (ImGui::IsItemClicked()) {
            garment.set_walk_camera(how);
        }
        ImGui::PopID();
    }
}

// --- the user's own recordings -----------------------------------------------------------------

const editor::RecordingFacts* WalkPanel::facts(const editor::Editor& editor,
                                               const pattern::Recording& recording) {
    if (facts_project_ != editor.project_number()) {
        facts_project_ = editor.project_number();
        facts_.clear();
    }
    auto it = facts_.find(recording.file);
    if (it == facts_.end()) {
        it = facts_.emplace(recording.file, editor::recording_facts(recording, editor.files()))
                 .first;
    }
    return it->second ? &*it->second : nullptr;
}

void WalkPanel::bones(editor::Editor& editor, const i18n::Translator& tr,
                      const pattern::Recording& recording, const editor::RecordingFacts& facts) {
    if (!ImGui::TreeNodeEx((text(tr, "app.walk.bones") + "###bones").c_str())) {
        return;
    }
    wrapped(text(tr, "app.walk.bones_hint"));
    std::optional<std::map<std::string, std::string>> changed;
    for (std::size_t k = 0; k < motion::part_count; ++k) {
        const auto part = static_cast<motion::Part>(k);
        const std::string name(motion::part_name(part));
        const auto now = recording.bones.find(name);
        const std::string none = text(tr, "app.walk.bone_none");
        ImGui::PushID(static_cast<int>(k));
        wrapped(tr.format(motion::is_needed(part) ? "app.walk.part_needed" : "app.walk.part",
                          {{"part", tr.get("motion.part." + name)}}));
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("###bone",
                              now == recording.bones.end() ? none.c_str() : now->second.c_str())) {
            if (ImGui::Selectable((none + "###none").c_str(), now == recording.bones.end())) {
                changed = recording.bones;
                changed->erase(name);
            }
            for (std::size_t b = 0; b < facts.bones.size(); ++b) {
                const bool is = now != recording.bones.end() && now->second == facts.bones[b];
                if (ImGui::Selectable((facts.bones[b] + "###" + std::to_string(b)).c_str(), is)) {
                    changed = recording.bones;
                    (*changed)[name] = facts.bones[b];
                }
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    wrapped(text(tr, "app.walk.bones_path"));
    path_input("###bones_path", bones_path_, text(tr, "app.file.browse"),
               {.kind = Browse::save_file,
                .title = text(tr, "app.walk.bones_title"),
                .type_name = text(tr, "app.walk.bones_type"),
                .extension = "fubones",
                .folder = shared_});
    const bool named = bones_path_.front() != '\0';
    ImGui::BeginDisabled(!named);
    if (button(tr, "app.walk.bones_load") && named) {
        Message error;
        changed = editor::read_bones(path_with(bones_path_, "fubones"), error);
        problem_ = changed ? std::nullopt : std::optional(error);
        problem_at_ = at_bones;
        bones_of_ = recording.id;
        bones_saved_.clear();
    }
    flow(text(tr, "app.walk.bones_save"));
    if (button(tr, "app.walk.bones_save") && named) {
        const std::string path = path_with(bones_path_, "fubones");
        problem_ = editor::write_bones(path, recording);
        problem_at_ = at_bones;
        bones_of_ = recording.id;
        bones_saved_ = problem_ ? std::string() : path;
    }
    ImGui::EndDisabled();
    if (bones_of_ == recording.id) {
        show_problem(tr, at_bones);
        if (!bones_saved_.empty()) {
            wrapped(tr.format("app.walk.bones_saved", {{"path", bones_saved_}}));
        }
    }
    ImGui::TreePop();
    if (changed) {
        result(editor, editor.set_recording_bones(recording.id, *changed), at_bones);
        bones_of_ = recording.id;
        bones_saved_.clear();
    }
}

void WalkPanel::recordings(editor::Editor& editor, const i18n::Translator& tr) {
    heading(text(tr, "app.walk.recordings"));
    wrapped(text(tr, "app.walk.recordings_hint"));
    wrapped(text(tr, "app.walk.import_path"));
    path_input("###import_path", import_path_, text(tr, "app.file.browse"),
               {.kind = Browse::open_file,
                .title = text(tr, "app.walk.import_title"),
                .type_name = text(tr, "app.walk.import_type"),
                .extension = "bvh",
                .more_extensions = {"fbx"},
                .folder = shared_});
    if (button(tr, "app.walk.import") && import_path_.front() != '\0') {
        const bool done = editor.import_recording(import_path_.data());
        result(editor, done, at_recordings);
        if (done) {
            recording_ = editor.project().motion.recordings.back().id;
            show_recording_ = recording_;
        }
    }
    show_problem(tr, at_recordings);
    // A copy: an edit replaces the project's own.
    const std::vector<pattern::Recording> own = editor.project().motion.recordings;
    for (const pattern::Recording& r : own) {
        ImGui::PushID(r.id.to_string().c_str());
        ImGui::Separator();
        const editor::RecordingFacts* known = facts(editor, r);
        if (known == nullptr) {
            wrapped(r.name);
        } else {
            wrapped(tr.format("app.walk.recording",
                              {{"name", r.name}, {"seconds", fixed(known->seconds, 1)}}));
            const bool fresh = show_recording_ == r.id;
            if (fresh) {
                // It is added below the button, where it may be out of sight.
                ImGui::SetScrollHereY(0.0F);
                show_recording_.reset();
            }
            std::string lacking;
            for (const motion::Part part : editor::parts_missing(r, *known)) {
                lacking += (lacking.empty() ? "" : ", ") +
                           text(tr, "motion.part." + std::string(motion::part_name(part)));
            }
            if (lacking.empty()) {
                wrapped(text(tr, "app.walk.bones_ready"));
            } else {
                problem(tr.format("app.walk.bones_missing", {{"parts", lacking}}));
            }
            if (fresh && !lacking.empty()) {
                ImGui::SetNextItemOpen(true);
            }
            bones(editor, tr, r, *known);
        }
        if (button(tr, "app.walk.delete_recording")) {
            result(editor, editor.delete_recording(r.id), at_recordings);
        }
        ImGui::PopID();
    }
}

} // namespace fuail::app
