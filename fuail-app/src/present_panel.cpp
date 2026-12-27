#include "present_panel.hpp"

#include "editor/present.hpp"
#include "editor/program.hpp"
#include "screenshot.hpp"
#include "widgets.hpp"

#include <fuail/core/image.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <imgui.h>
#include <span>
#include <string_view>
#include <utility>

namespace fuail::app {

namespace {

// Where messages belong.
constexpr const char* at_picture = "picture";
constexpr const char* at_moving = "moving";
constexpr const char* at_export = "export";

constexpr std::array<int, 4> rates{24, 25, 30, 60};
constexpr double min_seconds = 1.0;
constexpr double max_seconds = 60.0;

constexpr std::array<std::pair<io::ObjUnits, const char*>, 3> length_units{
    {{io::ObjUnits::mm, "app.units.mm"},
     {io::ObjUnits::cm, "app.units.cm"},
     {io::ObjUnits::m, "app.body.units_m"}}};

constexpr std::array<std::pair<std::optional<io::ExportTarget>, const char*>, 5> programs{
    {{io::ExportTarget::blender, "app.present.program.blender"},
     {io::ExportTarget::maya, "app.present.program.maya"},
     {io::ExportTarget::unreal, "app.present.program.unreal"},
     {io::ExportTarget::unity, "app.present.program.unity"},
     {std::nullopt, "app.present.program.other"}}};

std::string text(const i18n::Translator& tr, std::string_view key) {
    return std::string(tr.get(key));
}

bool button(const i18n::Translator& tr, const char* key) {
    return wrapping_button(text(tr, key) + "###" + key);
}

// A path field under its label, full width, with a Browse button.
void path_field(const i18n::Translator& tr, const char* label_key, std::span<char> buffer,
                const FileDialog& dialog) {
    wrapped(text(tr, label_key));
    path_input((std::string("###") + label_key).c_str(), buffer, text(tr, "app.file.browse"),
               dialog);
}

FileDialog save_dialog(const i18n::Translator& tr, const char* title_key, const char* type_key,
                       const char* extension) {
    return {.kind = Browse::save_file,
            .title = text(tr, title_key),
            .type_name = text(tr, type_key),
            .extension = extension};
}

std::string size_text(const i18n::Translator& tr, std::size_t i) {
    const auto [width, height] = editor::picture_sizes.at(i);
    return tr.format("app.present.size_value",
                     {{"width", std::to_string(width)}, {"height", std::to_string(height)}});
}

} // namespace

void PresentPanel::result(const std::optional<Message>& error, const std::string& path,
                          const char* where) {
    failed_ = error.has_value();
    message_ = error ? *error : Message{"app.present.saved", {{"path", path}}};
    message_at_ = where;
}

void PresentPanel::show_result(const i18n::Translator& tr, const char* where) const {
    if (!message_ || std::string_view(message_at_) != where) {
        return;
    }
    if (failed_) {
        problem(tr.format("app.status.problem", {{"message", tr.format(*message_)}}));
    } else {
        wrapped(tr.format(*message_));
    }
}

void PresentPanel::set_ffmpeg(const std::string& path) {
    path.copy(ffmpeg_path_.data(), ffmpeg_path_.size() - 1);
}

void PresentPanel::update(const editor::Editor& editor, const render::Gpu& gpu,
                          GarmentPanel& garment) {
    if (const std::optional<editor::UsdJob::Result> saved = usd_job_.finished()) {
        result(saved->error, saved->path, at_export);
    }
    if (!job_.running()) {
        walk_in_use_.reset();
        return;
    }
    if (job_of_walk_ && !garment.walk().available()) { // its garment has changed under it
        job_.stop();
        message_ = Message{"app.present.stopped", {}};
        failed_ = false;
        message_at_ = at_moving;
        return;
    }
    job_.advance([&](int frame) {
        const auto [width, height] = editor::picture_sizes.at(job_size_);
        editor::OrbitCamera camera = job_camera_;
        if (job_of_walk_) {
            garment.show_walk_frame(editor,
                                    garment.walk().lead() + static_cast<std::size_t>(frame));
            camera = garment.camera();
        } else {
            camera.orbit(job_turn_.angle(frame), 0.0);
        }
        return garment.picture(gpu, camera, width, height, job_transparent_);
    });
    const editor::PicturesRequest& request = job_.request();
    if (job_.state() == editor::PicturesJob::State::failed) {
        result(job_.error(), {}, at_moving);
    } else if (job_.state() == editor::PicturesJob::State::done) {
        result(std::nullopt, request.video, at_moving);
        if (request.video.empty()) {
            message_ =
                Message{"app.present.saved_folder",
                        {{"count", std::to_string(request.frames)}, {"path", request.folder}}};
        }
    }
}

void PresentPanel::draw(const editor::Editor& editor, const i18n::Translator& tr,
                        const render::Gpu& gpu, GarmentPanel& garment) {
    lighting(tr, garment.view_settings());
    // Pictures being saved keep the size and background they began with.
    size_choice(tr);
    picture(tr, gpu, garment);
    moving(tr, garment);
    exporting(editor, tr, garment);
}

void PresentPanel::lighting(const i18n::Translator& tr, ViewSettings& view) {
    heading(text(tr, "app.present.lighting"));
    const auto name = [&tr](std::size_t i) {
        return text(
            tr, std::string("app.present.environment.").append(render::environment_names.at(i)));
    };
    const auto chosen = static_cast<std::size_t>(view.environment);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("###environment", name(chosen).c_str())) {
        for (std::size_t i = 0; i < render::environment_names.size(); ++i) {
            if (ImGui::Selectable(name(i).c_str(), i == chosen)) {
                view.environment = static_cast<render::Environment>(i);
            }
        }
        ImGui::EndCombo();
    }
    check(text(tr, "app.present.light_follows"), "###light_follows", view.light_follows);
    wrapped(text(tr, "app.present.light_turn"));
    constexpr double half_turn = 180.0;
    constexpr double least = -half_turn;
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::SliderScalar("###light_turn", ImGuiDataType_Double, &view.light_turn_degrees, &least,
                        &half_turn, "%.0f", ImGuiSliderFlags_AlwaysClamp);

    heading(text(tr, "app.present.background"));
    for (const auto& [key, colour] : {std::pair{"app.present.background_above", &view.above},
                                      std::pair{"app.present.background_below", &view.below}}) {
        wrapped(text(tr, key));
        std::array<float, 3> value{static_cast<float>(colour->r), static_cast<float>(colour->g),
                                   static_cast<float>(colour->b)};
        if (colour_field(key, value)) {
            *colour = {value[0], value[1], value[2], 1.0};
        }
    }
}

void PresentPanel::size_choice(const i18n::Translator& tr) {
    heading(text(tr, "app.present.size"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("###size", size_text(tr, size_).c_str())) {
        for (std::size_t i = 0; i < editor::picture_sizes.size(); ++i) {
            if (ImGui::Selectable(size_text(tr, i).c_str(), i == size_)) {
                size_ = i;
            }
        }
        ImGui::EndCombo();
    }
    check(text(tr, "app.present.transparent"), "###transparent", transparent_);
}

void PresentPanel::picture(const i18n::Translator& tr, const render::Gpu& gpu,
                           GarmentPanel& garment) {
    heading(text(tr, "app.present.picture"));
    wrapped(text(tr, "app.present.picture_hint"));
    path_field(tr, "app.present.picture_path", picture_path_,
               save_dialog(tr, "app.present.picture_title", "app.fabric.look.picture_type", "png"));
    if (button(tr, "app.present.picture_save") && picture_path_.front() != '\0') {
        const std::string path = path_with(picture_path_, "png");
        const auto [width, height] = editor::picture_sizes.at(size_);
        const std::optional<Image> image =
            garment.picture(gpu, garment.camera(), width, height, transparent_);
        std::optional<Message> error;
        if (!image) {
            error = Message{"app.present.error.draw", {}};
        } else if (!write_png(path, image->width, image->height, image->rgba)) {
            error = Message{"app.file.error.write", {{"path", path}}};
        }
        result(error, path, at_picture);
    }
    show_result(tr, at_picture);
}

void PresentPanel::start_moving(GarmentPanel& garment, editor::PicturesRequest request) {
    editor::Walk& walk = garment.walk();
    garment.pause();
    walk.pause();
    job_of_walk_ = of_walk_ && walk.available();
    job_turn_ = turn_;
    if (job_of_walk_) { // from the first step, without the way there from the drape pose
        request.frames = static_cast<int>(walk.recorded()) - static_cast<int>(walk.lead());
        request.frames_per_second = static_cast<int>(std::lround(1.0 / walk.frame_time()));
        if (request.frames <= 0) {
            result(Message{"app.present.error.walk_short", {}}, {}, at_moving);
            return;
        }
    } else {
        request.frames = turn_.frames();
        request.frames_per_second = turn_.frames_per_second;
    }
    job_camera_ = garment.camera();
    job_size_ = size_;
    // A video has no transparency.
    job_transparent_ = transparent_ && request.video.empty();
    message_.reset();
    walk_in_use_ = job_of_walk_ ? walk.in_use() : nullptr;
    job_.start(request);
    if (job_.state() == editor::PicturesJob::State::failed) {
        result(job_.error(), {}, at_moving);
    }
}

void PresentPanel::progress(const i18n::Translator& tr) {
    const int total = job_.request().frames;
    const std::string line =
        job_.state() == editor::PicturesJob::State::video
            ? text(tr, "app.present.making_video")
            : tr.format("app.present.progress",
                        {{"number", std::to_string(std::min(job_.drawn() + 1, total))},
                         {"total", std::to_string(total)}});
    wrapped(line);
    ImGui::ProgressBar(static_cast<float>(job_.drawn()) / static_cast<float>(total), {-FLT_MIN, 0},
                       "");
    if (button(tr, "app.present.stop")) {
        job_.stop();
        message_ = Message{"app.present.stopped", {}};
        failed_ = false;
        message_at_ = at_moving;
    }
}

void PresentPanel::turn_length(const i18n::Translator& tr) {
    wrapped(text(tr, "app.present.seconds"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputDouble("###seconds", &turn_.seconds, 0.0, 0.0, "%g");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        turn_.seconds = std::clamp(turn_.seconds, min_seconds, max_seconds);
    }
    wrapped(text(tr, "app.present.rate"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("###rate", std::to_string(turn_.frames_per_second).c_str())) {
        for (const int rate : rates) {
            if (ImGui::Selectable(std::to_string(rate).c_str(), rate == turn_.frames_per_second)) {
                turn_.frames_per_second = rate;
            }
        }
        ImGui::EndCombo();
    }
}

void PresentPanel::moving(const i18n::Translator& tr, GarmentPanel& garment) {
    heading(text(tr, "app.present.moving"));
    if (job_.running()) {
        progress(tr);
        return;
    }
    const bool walked = garment.walk().available();
    for (const auto& [walk, key] :
         {std::pair{false, "app.present.of_turn"}, std::pair{true, "app.present.of_walk"}}) {
        ImGui::PushID(key);
        ImGui::BeginDisabled(walk && !walked);
        if (ImGui::RadioButton("###radio", (of_walk_ && walked) == walk)) {
            of_walk_ = walk;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        wrapped(text(tr, key));
        ImGui::PopID();
    }
    if (of_walk_ && walked) {
        wrapped(text(tr, "app.present.walk_hint"));
    } else {
        turn_length(tr);
    }

    path_field(tr, "app.present.folder_path", folder_path_,
               {.kind = Browse::folder,
                .title = text(tr, "app.present.folder_title"),
                .type_name = {},
                .extension = {}});
    if (button(tr, "app.present.folder_save") && folder_path_.front() != '\0') {
        start_moving(garment, {.folder = folder_path_.data()});
    }

    ImGui::Spacing();
    if (!ffmpeg_found_) {
        ffmpeg_found_ = editor::find_program("ffmpeg");
    }
    const std::string ffmpeg =
        ffmpeg_path_.front() != '\0' ? ffmpeg_path_.data() : ffmpeg_found_->value_or("");
    if (ffmpeg.empty()) {
        wrapped(text(tr, "app.present.ffmpeg_missing"));
    }
    path_field(tr, "app.present.video_path", video_path_,
               save_dialog(tr, "app.present.video_title", "app.present.video_type", "mp4"));
    ImGui::BeginDisabled(ffmpeg.empty());
    if (button(tr, "app.present.video_save") && video_path_.front() != '\0') {
        start_moving(garment, {.video = path_with(video_path_, "mp4"), .ffmpeg = ffmpeg});
    }
    ImGui::EndDisabled();
    path_field(tr, "app.present.ffmpeg_path", ffmpeg_path_,
               {.kind = Browse::open_file,
                .title = text(tr, "app.present.ffmpeg_title"),
                .type_name = {},
                .extension = {}});
    show_result(tr, at_moving);
}

io::ExportFrame PresentPanel::frame(bool usd) const {
    if (!program_) {
        return {.units = units_};
    }
    return usd ? io::usd_frame(*program_) : io::obj_frame(*program_);
}

// The program sets the units and which way is up, which glTF files need no telling (FR-EXP-07).
void PresentPanel::program_choice(const i18n::Translator& tr) {
    const auto choice = [&tr](const char* label_key, const auto& options, auto& chosen) {
        wrapped(text(tr, label_key));
        const auto now = std::ranges::find(options, chosen, [](const auto& o) { return o.first; });
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo((std::string("###") + label_key).c_str(),
                              text(tr, now->second).c_str())) {
            for (const auto& [value, key] : options) {
                if (ImGui::Selectable(text(tr, key).c_str(), value == chosen)) {
                    chosen = value;
                }
            }
            ImGui::EndCombo();
        }
    };
    choice("app.present.program", programs, program_);
    if (!program_) {
        choice("app.present.units", length_units, units_);
    }
}

void PresentPanel::usd(const editor::Editor& editor, const i18n::Translator& tr,
                       const GarmentPanel& garment) {
    if (usd_job_.running()) {
        const double done = usd_job_.done();
        wrapped(tr.format("app.present.usd_progress",
                          {{"percent", std::to_string(static_cast<int>(100.0 * done))}}));
        ImGui::ProgressBar(static_cast<float>(done), {-FLT_MIN, 0}, "");
        if (button(tr, "app.present.usd_stop")) {
            usd_job_.stop();
            message_ = Message{"app.present.stopped", {}};
            failed_ = false;
            message_at_ = at_export;
        }
        return;
    }
    const bool walked = garment.walk().available();
    for (const auto& [walk, key] :
         {std::pair{false, "app.present.usd_still"}, std::pair{true, "app.present.of_walk"}}) {
        ImGui::PushID(key);
        ImGui::BeginDisabled(walk && !walked);
        if (ImGui::RadioButton("###usd", (usd_walk_ && walked) == walk)) {
            usd_walk_ = walk;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        wrapped(text(tr, key));
        ImGui::PopID();
    }
    check(text(tr, "app.present.usd_body"), "###usd_body", usd_body_);
    path_field(tr, "app.present.usd_path", usd_path_,
               save_dialog(tr, "app.present.usd_title", "app.present.usd_type", "usda"));
    if (button(tr, "app.present.usd_save") && usd_path_.front() != '\0') {
        message_.reset();
        usd_job_.start(garment.drape(), usd_walk_ && walked ? &garment.walk() : nullptr,
                       editor.files(), usd_body_, {.frame = frame(true), .thick = thick_},
                       path_with(usd_path_, "usda"));
    }
}

void PresentPanel::exporting(const editor::Editor& editor, const i18n::Translator& tr,
                             const GarmentPanel& garment) {
    heading(text(tr, "app.present.export"));
    wrapped(text(tr, "app.present.export_hint"));
    check(text(tr, "app.present.thick"), "###thick", thick_);
    path_field(tr, "app.present.glb_path", glb_path_,
               save_dialog(tr, "app.present.glb_title", "app.present.glb_type", "glb"));
    if (button(tr, "app.present.glb_save") && glb_path_.front() != '\0') {
        const std::string path = path_with(glb_path_, "glb");
        result(editor::save_glb(garment.drape(), editor.files(), thick_, path), path, at_export);
    }
    ImGui::Spacing();
    program_choice(tr);
    ImGui::Spacing();
    usd(editor, tr, garment);
    ImGui::Spacing();
    path_field(tr, "app.present.obj_path", obj_path_,
               save_dialog(tr, "app.present.obj_title", "app.present.obj_type", "obj"));
    if (button(tr, "app.present.obj_save") && obj_path_.front() != '\0') {
        const std::string path = path_with(obj_path_, "obj");
        result(editor::save_obj(garment.drape(), thick_, frame(false), path), path, at_export);
    }
    show_result(tr, at_export);
}

} // namespace fuail::app
