#include "avatar_panel.hpp"

#include "widgets.hpp"

#include <fuail/core/paths.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <imgui.h>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace fuail::app {

namespace {

using editor::MeasurementRow;
using editor::Vec3d;

// Where problems and notices belong.
constexpr const char* at_source = "source";
constexpr const char* at_shape = "shape";
constexpr const char* at_measurements = "measurements";
constexpr const char* at_pose = "pose";
constexpr const char* at_presets = "presets";
constexpr const char* at_chart = "chart";
constexpr const char* at_arrange = "arrange";
constexpr const char* at_import = "import";
constexpr const char* at_place = "place";

constexpr std::array<std::pair<pattern::Pose, const char*>, 3> poses{
    {{pattern::Pose::a, "app.body.pose_a"},
     {pattern::Pose::t, "app.body.pose_t"},
     {pattern::Pose::relaxed, "app.body.pose_relaxed"}}};

// The units an imported body's file may be in, and the scale that takes each to metres.
constexpr std::array<std::pair<double, const char*>, 3> import_units{
    {{0.001, "app.units.mm"}, {0.01, "app.units.cm"}, {1.0, "app.body.units_m"}}};

// The imported body's nudges: a step of position, turn and size.
constexpr double nudge_mm = 10.0;
constexpr double nudge_degrees = 15.0;
constexpr double nudge_scale = 1.05;
constexpr double full_turn = 360.0;
constexpr int percent = 100;

// The target field's width, in lines of text.
constexpr float target_width_lines = 5.0F;

// Tapes: orange ringed in black, readable on the body, the cloth and the background; the
// highlighted tape is white, thicker and labelled, so it does not rest on colour alone. Where a
// tape runs round the far side of the body it is thin and faint.
constexpr ImU32 tape_colour = IM_COL32(255, 150, 30, 255);
constexpr ImU32 tape_hidden = IM_COL32(255, 150, 30, 110);
constexpr ImU32 tape_selected = IM_COL32(255, 255, 255, 255);
constexpr ImU32 tape_ring = IM_COL32(0, 0, 0, 255);
constexpr ImU32 label_back = IM_COL32(0, 0, 0, 200);

std::string text(const i18n::Translator& tr, const char* key) {
    return std::string(tr.get(key));
}

std::string text(const i18n::Translator& tr, const std::string& key) {
    return std::string(tr.get(key));
}

bool button(const i18n::Translator& tr, const char* key, const char* id) {
    return ImGui::Button((text(tr, key) + id).c_str());
}

bool section(const i18n::Translator& tr, const char* key, const char* id, bool open) {
    return ImGui::CollapsingHeader((text(tr, key) + id).c_str(),
                                   open ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None);
}

void copy_to(std::span<char> buffer, std::string_view value) {
    std::size_t n = std::min(value.size(), buffer.size() - 1);
    // Never cut a character in two: back to the start of the one that did not fit.
    while (n < value.size() && n > 0 && (static_cast<unsigned char>(value[n]) & 0xC0U) == 0x80U) {
        --n;
    }
    std::memcpy(buffer.data(), value.data(), n);
    buffer[n] = '\0';
}

// A path field under its label, full width, with a Browse button.
void path_field(const i18n::Translator& tr, const char* label_key, const char* id,
                std::span<char> buffer, FileDialog dialog) {
    wrapped(text(tr, label_key));
    path_input(id, buffer, text(tr, "app.file.browse"), dialog);
}

// A number typed in a field; nullopt for an empty or unreadable one.
std::optional<double> parse_number(const char* typed) {
    std::string_view s(typed);
    while (!s.empty() && s.front() == ' ') {
        s.remove_prefix(1);
    }
    while (!s.empty() && s.back() == ' ') {
        s.remove_suffix(1);
    }
    double value = 0.0;
    const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (s.empty() || error != std::errc{} || end != s.data() + s.size() || !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

// Puts the next item on the same line when `width` more fits, so buttons wrap at 200%.
void flow(float width) {
    const float line_end = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= line_end) {
        ImGui::SameLine();
    }
}

float button_width(const std::string& label) {
    return ImGui::CalcTextSize(label.c_str(), nullptr, true).x +
           2.0F * ImGui::GetStyle().FramePadding.x;
}

// A checkbox with a wrapping label beside it; clicking the label toggles it too.
void check(const std::string& label, const char* id, bool& value) {
    ImGui::Checkbox(id, &value);
    ImGui::SameLine();
    wrapped(label);
    if (ImGui::IsItemClicked()) {
        value = !value;
    }
}

// A full-width selectable row whose text wraps instead of being cut off. Returns true when
// clicked or pressed.
bool selectable_text(const std::string& label, const char* id, bool selected) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = ImGui::CalcTextSize(label.c_str(), nullptr, false, width).y;
    const bool pressed = ImGui::Selectable(id, selected, ImGuiSelectableFlags_None, {0.0F, height});
    const ImVec2 after = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(at);
    ImGui::PushTextWrapPos(at.x + width);
    ImGui::TextUnformatted(label.c_str());
    ImGui::PopTextWrapPos();
    ImGui::SetCursorScreenPos(after);
    return pressed;
}

// A tick (met) or a cross (missed), a line of text high, before the status text: the shape tells
// them apart as well as the colour.
void status_icon(bool met) {
    const float s = ImGui::GetFontSize();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy({s, s});
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 colour =
        met ? ImGui::GetColorU32(ImGuiCol_Text) : ImGui::ColorConvertFloat4ToU32(problem_colour);
    const float t = std::max(1.5F, s / 8.0F);
    const auto at = [&](float x, float y) { return ImVec2(p.x + x * s, p.y + y * s); };
    if (met) {
        const std::array<ImVec2, 3> tick{at(0.15F, 0.55F), at(0.4F, 0.8F), at(0.85F, 0.25F)};
        dl->AddPolyline(tick.data(), static_cast<int>(tick.size()), colour, t);
    } else {
        dl->AddLine(at(0.2F, 0.2F), at(0.8F, 0.8F), colour, t);
        dl->AddLine(at(0.8F, 0.2F), at(0.2F, 0.8F), colour, t);
    }
    ImGui::SameLine();
}

double dot(Vec3d a, Vec3d b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3d sub(Vec3d a, Vec3d b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

// A turn kept within one full turn either way, as body.set_transform takes it.
double wrap_degrees(double degrees) {
    return std::fmod(degrees, full_turn);
}

} // namespace

// --- results -----------------------------------------------------------------------------------

void AvatarPanel::result(const editor::Editor& editor, bool done, const char* where) {
    notice_.clear();
    problem_text_.clear();
    if (done) {
        problem_.reset();
    } else {
        problem_ = editor.status();
        problem_at_ = where;
    }
}

void AvatarPanel::show_problem(const i18n::Translator& tr, const char* where) const {
    if (std::string_view(problem_at_) != where) {
        return;
    }
    if (problem_) {
        problem(tr.format("app.status.problem", {{"message", tr.format(*problem_)}}));
    } else if (!problem_text_.empty()) {
        problem(tr.format("app.status.problem", {{"message", problem_text_}}));
    }
    if (!notice_.empty() && std::string_view(notice_at_) == where) {
        wrapped(notice_);
    }
}

void AvatarPanel::request_fit(const editor::Editor& editor,
                              std::map<std::string, double> measurements, const char* where) {
    fit_measurements_ = std::move(measurements);
    fit_body_ = editor.project().scene.body;
    fit_project_ = editor.project_number();
    fit_job_ = std::async(std::launch::async, [measurements = fit_measurements_] {
        return pattern::fit_builtin_body(measurements, {});
    });
    problem_.reset();
    problem_text_.clear();
    notice_.clear();
    problem_at_ = where;
    notice_at_ = where;
}

// Pressed; greyed out while a fit is running.
bool AvatarPanel::fit_button(const i18n::Translator& tr) const {
    ImGui::BeginDisabled(fit_job_.valid());
    const bool pressed = button(tr, "app.body.fit", "###fit");
    ImGui::EndDisabled();
    return pressed;
}

// --- the panel ---------------------------------------------------------------------------------

void AvatarPanel::draw(editor::Editor& editor, const i18n::Translator& tr) {
    // A fit takes up to a second or two, so it runs on a worker thread while the panel says so.
    if (fit_job_.valid() &&
        fit_job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::optional<pattern::BodyFit> found = fit_job_.get();
        const char* where = problem_at_;
        if (fit_project_ != editor.project_number()) {
            // Another project is open: the fit was not for its body.
        } else if (fit_body_ != editor.project().scene.body) {
            notice_ = text(tr, "app.body.fit_stale");
        } else {
            // Without a fit, the command itself says what is wrong.
            result(editor,
                   found ? editor.fit_body(fit_measurements_, found->parameters)
                         : editor.fit_body(fit_measurements_),
                   where);
            fitted_ = editor.project().scene.body;
            if (problem_ == std::nullopt &&
                editor::unmet_messages(measures_.update(editor.project().scene.body)).empty()) {
                notice_ = text(tr, "app.body.fit_done");
            }
        }
    }
    source(editor, tr);
    if (fit_job_.valid()) {
        wrapped(text(tr, "app.body.fitting"));
    }
    const bool builtin = editor.project().scene.body.source == pattern::BodySource::builtin;
    if (builtin) {
        measurements(editor, tr);
        own_tape(editor, tr);
        shape(editor, tr);
        pose(editor, tr);
        arrangement(editor, tr);
        presets(editor, tr);
        size_chart(editor, tr);
    } else {
        wrapped(text(tr, "app.body.builtin_only"));
        placement(editor, tr);
    }
    import_section(editor, tr);
}

void AvatarPanel::source(editor::Editor& editor, const i18n::Translator& tr) {
    const pattern::Body& body = editor.project().scene.body;
    if (body.source == pattern::BodySource::builtin) {
        wrapped(text(tr, "app.body.source_builtin"));
        return;
    }
    wrapped(tr.format("app.body.source_mesh", {{"file", body.file}}));
    if (button(tr, "app.body.use_builtin", "###use_builtin")) {
        result(editor, editor.use_builtin_body(), at_source);
    }
    show_problem(tr, at_source);
}

// --- shape -------------------------------------------------------------------------------------

void AvatarPanel::shape(editor::Editor& editor, const i18n::Translator& tr) {
    if (!section(tr, "app.body.shape", "###shape", true)) {
        return;
    }
    ImGui::PushID("shape");
    for (const std::string& name : pattern::body_parameter_names()) {
        if (editor::overall_parameter(name)) {
            parameter(editor, tr, name);
        }
    }
    if (ImGui::TreeNodeEx((text(tr, "app.body.shape_fine") + "###fine").c_str())) {
        for (const std::string& name : pattern::body_parameter_names()) {
            if (!editor::overall_parameter(name)) {
                parameter(editor, tr, name);
            }
        }
        ImGui::TreePop();
    }
    show_problem(tr, at_shape);
    ImGui::PopID();
}

// One control: a slider over its own range (a view over the stored value, as D7 asks of fabric
// sliders), committed as one command when the drag or the typed value ends.
void AvatarPanel::parameter(editor::Editor& editor, const i18n::Translator& tr,
                            const std::string& name) {
    const std::optional<std::pair<double, double>> range = pattern::body_parameter_range(name);
    const std::optional<double> stored =
        editor::body_parameter_value(editor.project().scene.body, name);
    if (!range || !stored) {
        return;
    }
    wrapped(text(tr, editor::parameter_key(name)));
    float value = dragging_parameter_ == name ? dragged_value_ : static_cast<float>(*stored);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::SliderFloat(("###" + name).c_str(), &value, static_cast<float>(range->first),
                       static_cast<float>(range->second), "%.2f", ImGuiSliderFlags_AlwaysClamp);
    item_tooltip(text(tr, "app.body.slider_tip"));
    if (ImGui::IsItemActive()) {
        dragging_parameter_ = name;
        dragged_value_ = value;
    } else if (dragging_parameter_ == name) {
        dragging_parameter_.clear();
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        dragging_parameter_.clear();
        result(editor, editor.set_body_parameter(name, value), at_shape);
    }
}

// --- measurements ------------------------------------------------------------------------------

void AvatarPanel::sync_targets(const editor::Editor& editor) {
    const std::map<std::string, double>& stored = editor.project().scene.body.measurements;
    if (targets_of_ && *targets_of_ == stored && targets_unit_ == editor.unit) {
        return;
    }
    targets_of_ = stored;
    targets_unit_ = editor.unit;
    for (std::size_t i = 0; i < pattern::measurement_names.size(); ++i) {
        const auto found = stored.find(std::string(pattern::measurement_names[i]));
        copy_to(targets_[i], found == stored.end()
                                 ? std::string()
                                 : editor::format_length(found->second, editor.unit));
    }
}

void AvatarPanel::measurements(editor::Editor& editor, const i18n::Translator& tr) {
    if (!section(tr, "app.body.measurements", "###measurements", true)) {
        return;
    }
    ImGui::PushID("measurements");
    const editor::Unit unit = editor.unit;
    const std::string symbol(tr.get(editor::unit_symbol_key(unit)));
    sync_targets(editor);
    wrapped(tr.format("app.body.measurements_hint", {{"unit", symbol}}));
    check(text(tr, "app.body.show_tapes"), "###tapes", show_tapes_);

    // One block per measurement, its parts flowing onto as many lines as the width needs, so
    // nothing is clipped at 200% or in Irish: the name (select it to pick out its tape), the
    // target, the value on the body, and whether the fit met the target.
    const std::vector<MeasurementRow>& rows = measures_.update(editor.project().scene.body);
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const MeasurementRow& row = rows[i];
        const std::string name = text(tr, editor::measurement_key(row.name));
        ImGui::PushID(static_cast<int>(i));
        ImGui::Separator();
        const bool selected = selected_ == static_cast<int>(i);
        if (selectable_text(name, "###select", selected)) {
            selected_ = selected ? -1 : static_cast<int>(i);
        }
        ImGui::SetNextItemWidth(target_width_lines * ImGui::GetFontSize());
        ImGui::InputText("###target", targets_[i].data(), targets_[i].size(),
                         ImGuiInputTextFlags_CharsDecimal);
        if (ImGui::IsItemFocused()) {
            selected_ = static_cast<int>(i);
        }
        item_tooltip(tr.format("app.body.target_tip", {{"name", name}, {"unit", symbol}}));
        const std::string on_body =
            tr.format("app.body.on_body",
                      {{"value", editor::format_length(row.achieved_mm, unit)}, {"unit", symbol}});
        flow(ImGui::CalcTextSize(on_body.c_str()).x);
        wrapped(on_body);
        std::string status = text(tr, "app.body.status_none");
        if (const std::optional<double> d = row.difference_mm()) {
            const std::string difference =
                tr.format("app.canvas.length",
                          {{"length", (*d >= 0.0 ? "+" : "") + editor::format_length(*d, unit)},
                           {"unit", symbol}});
            status = row.met()
                         ? tr.format("app.body.status_met",
                                     {{"tolerance", editor::format_length(row.tolerance_mm, unit)},
                                      {"unit", symbol}})
                         : tr.format("app.body.status_missed", {{"difference", difference}});
            flow(ImGui::GetFontSize() + spacing + ImGui::CalcTextSize(status.c_str()).x);
            status_icon(row.met());
            if (row.met()) {
                wrapped(status);
            } else {
                problem(status);
            }
        } else {
            flow(ImGui::CalcTextSize(status.c_str()).x);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            wrapped(status);
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    // What the last fit could not reach, while the body is still the one it made.
    if (fitted_ && *fitted_ == editor.project().scene.body) {
        for (const MeasurementRow& row : rows) {
            if (!row.met()) {
                problem(tr.format("app.body.unmet",
                                  {{"name", text(tr, editor::measurement_key(row.name))},
                                   {"target", editor::format_length(*row.target_mm, unit)},
                                   {"achieved", editor::format_length(row.achieved_mm, unit)},
                                   {"unit", symbol}}));
            }
        }
    }

    if (fit_button(tr)) {
        std::map<std::string, double> wanted;
        std::string bad;
        for (std::size_t i = 0; i < pattern::measurement_names.size(); ++i) {
            if (targets_[i].front() == '\0') {
                continue;
            }
            const std::optional<double> typed = parse_number(targets_[i].data());
            const double mm = typed ? editor::from_unit(*typed, unit) : 0.0;
            if (!typed || mm < pattern::min_measurement_mm || mm > pattern::max_measurement_mm) {
                bad = tr.format(
                    "app.body.bad_target",
                    {{"name", text(tr, editor::measurement_key(pattern::measurement_names[i]))}});
                selected_ = static_cast<int>(i);
                break;
            }
            wanted[std::string(pattern::measurement_names[i])] = mm;
        }
        if (bad.empty()) {
            request_fit(editor, std::move(wanted), at_measurements);
        } else {
            problem_.reset();
            notice_.clear();
            problem_text_ = bad;
            problem_at_ = at_measurements;
        }
    }
    show_problem(tr, at_measurements);
    ImGui::PopID();
}

// --- pose --------------------------------------------------------------------------------------

void AvatarPanel::pose(editor::Editor& editor, const i18n::Translator& tr) {
    if (!section(tr, "app.body.pose", "###pose", true)) {
        return;
    }
    ImGui::PushID("pose");
    const pattern::Pose now = editor.project().scene.body.pose;
    for (const auto& [option, key] : poses) {
        ImGui::PushID(key);
        if (ImGui::RadioButton("###radio", now == option) && now != option) {
            result(editor, editor.set_body_pose(option), at_pose);
        }
        ImGui::SameLine();
        wrapped(text(tr, key));
        ImGui::PopID();
    }
    show_problem(tr, at_pose);
    ImGui::PopID();
}

// --- arrangement points ------------------------------------------------------------------------

void AvatarPanel::arrangement(editor::Editor& editor, const i18n::Translator& tr) {
    if (!section(tr, "app.body.arrange", "###arrange", true)) {
        return;
    }
    ImGui::PushID("arrange");
    const pattern::Piece* piece = editor.selected_piece();
    if (piece == nullptr) {
        wrapped(text(tr, "app.body.arrange_none_selected"));
        ImGui::PopID();
        return;
    }
    wrapped(tr.format("app.body.arrange_piece", {{"name", piece->name}}));
    const std::vector<pattern::Placement>& placements = editor.project().scene.placements;
    const auto found =
        std::find_if(placements.begin(), placements.end(),
                     [&](const pattern::Placement& q) { return q.piece == piece->id; });
    pattern::Placement now =
        found != placements.end() ? *found : pattern::Placement{piece->id, {}, {}, std::nullopt};

    wrapped(text(tr, "app.body.arrange_point"));
    const std::string current = now.arrangement
                                    ? text(tr, editor::arrangement_key(*now.arrangement))
                                    : text(tr, "app.body.arrange_free");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("###point", current.c_str())) {
        if (ImGui::Selectable((text(tr, "app.body.arrange_free") + "###free").c_str(),
                              !now.arrangement) &&
            now.arrangement) {
            now.arrangement.reset();
            now.position_mm = {};
            now.rotation_deg = {};
            now.wrap_radius_mm.reset();
            result(editor, editor.place_piece(now), at_arrange);
        }
        for (const std::string_view name : pattern::arrangement_names) {
            const bool chosen = now.arrangement && *now.arrangement == name;
            const std::string label =
                text(tr, editor::arrangement_key(name)) + "###" + std::string(name);
            if (ImGui::Selectable(label.c_str(), chosen) && !chosen) {
                // Offsets start at the point itself, wrapped round its own radius.
                now.arrangement = std::string(name);
                now.position_mm = {};
                now.rotation_deg = {};
                now.wrap_radius_mm.reset();
                result(editor, editor.place_piece(now), at_arrange);
            }
            if (chosen) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    item_tooltip(text(tr, "app.body.arrange_tip"));

    wrapped(text(tr, "app.body.layer"));
    int layer = now.layer;
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::SliderInt("###layer", &layer, 0, pattern::max_layer, "%d", ImGuiSliderFlags_AlwaysClamp);
    item_tooltip(text(tr, "app.body.layer_tip"));
    if (ImGui::IsItemDeactivatedAfterEdit() && layer != now.layer) {
        now.layer = layer;
        result(editor, editor.place_piece(now), at_arrange);
    }
    show_problem(tr, at_arrange);
    ImGui::PopID();
}

// --- presets and size charts -------------------------------------------------------------------

void AvatarPanel::presets(editor::Editor& editor, const i18n::Translator& tr) {
    if (!section(tr, "app.body.presets", "###presets", false)) {
        return;
    }
    ImGui::PushID("presets");
    wrapped(text(tr, "app.body.preset_name"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("###name", preset_name_.data(), preset_name_.size());
    path_field(tr, "app.body.preset_save_path", "###save_path", preset_save_path_,
               {.kind = Browse::save_file,
                .title = text(tr, "app.body.preset_save_title"),
                .type_name = text(tr, "app.body.file_type"),
                .extension = "fubody"});
    if (button(tr, "app.body.preset_save", "###save") && preset_save_path_.front() != '\0') {
        const std::string path(preset_save_path_.data());
        std::string name(preset_name_.data());
        if (name.empty()) {
            name = path_text(to_path(path).stem());
        }
        problem_text_.clear();
        notice_.clear();
        problem_at_ = at_presets;
        notice_at_ = at_presets;
        problem_ =
            editor::write_body_preset(path, editor::body_preset(editor.project().scene.body, name));
        if (!problem_) {
            notice_ = tr.format("app.body.preset_saved", {{"path", path}});
        }
    }
    path_field(tr, "app.body.preset_open_path", "###open_path", preset_open_path_,
               {.kind = Browse::open_file,
                .title = text(tr, "app.body.preset_open_title"),
                .type_name = text(tr, "app.body.file_type"),
                .extension = "fubody"});
    if (button(tr, "app.body.preset_open", "###open") && preset_open_path_.front() != '\0') {
        Message error;
        if (const std::optional<pattern::BodyPreset> preset =
                editor::read_body_preset(preset_open_path_.data(), error)) {
            result(editor, editor.load_body_preset(*preset), at_presets);
            if (!problem_) {
                copy_to(preset_name_, preset->name);
                notice_at_ = at_presets;
                notice_ = tr.format("app.body.preset_loaded", {{"name", preset->name}});
            }
        } else {
            notice_.clear();
            problem_text_.clear();
            problem_ = error;
            problem_at_ = at_presets;
        }
    }
    show_problem(tr, at_presets);
    ImGui::PopID();
}

void AvatarPanel::size_chart(const editor::Editor& editor, const i18n::Translator& tr) {
    if (!section(tr, "app.body.size_chart", "###chart", false)) {
        return;
    }
    ImGui::PushID("chart");
    path_field(tr, "app.body.size_chart_path", "###path", chart_path_,
               {.kind = Browse::open_file,
                .title = text(tr, "app.body.size_chart_title"),
                .type_name = text(tr, "app.body.size_chart_type"),
                .extension = "csv"});
    if (button(tr, "app.body.size_chart_read", "###read") && chart_path_.front() != '\0') {
        Message error;
        chart_ = editor::read_size_chart_file(chart_path_.data(), error);
        chart_row_ = 0;
        notice_.clear();
        problem_text_.clear();
        problem_at_ = at_chart;
        problem_ = chart_ ? std::nullopt : std::optional<Message>(error);
    }
    show_problem(tr, at_chart);
    if (chart_) {
        for (const pattern::SizeChartProblem& p : chart_->problems) {
            problem(tr.format(p.message));
        }
        if (chart_->rows.empty()) {
            wrapped(text(tr, "app.body.size_chart_none"));
        } else {
            wrapped(text(tr, "app.body.size_chart_pick"));
            for (std::size_t i = 0; i < chart_->rows.size(); ++i) {
                const pattern::SizeChartRow& row = chart_->rows[i];
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::RadioButton("###row", chart_row_ == static_cast<int>(i))) {
                    chart_row_ = static_cast<int>(i);
                }
                ImGui::SameLine();
                wrapped(tr.format(
                    "app.body.size_chart_row",
                    {{"size", row.name}, {"count", std::to_string(row.measurements.size())}}));
                ImGui::PopID();
            }
            if (fit_button(tr)) {
                request_fit(editor, chart_->rows[static_cast<std::size_t>(chart_row_)].measurements,
                            at_measurements);
            }
        }
    }
    ImGui::PopID();
}

// --- an imported body --------------------------------------------------------------------------

void AvatarPanel::import_section(editor::Editor& editor, const i18n::Translator& tr) {
    if (!section(tr, "app.body.import", "###import", false)) {
        return;
    }
    ImGui::PushID("import");
    path_field(tr, "app.body.import_path", "###path", import_path_,
               {.kind = Browse::open_file,
                .title = text(tr, "app.body.import"),
                .type_name = text(tr, "app.body.import_type"),
                .extension = "obj",
                .more_extensions = {"gltf", "glb", "fbx"}});
    // Only an OBJ file leaves its units open.
    const bool ask_units = !editor::has_own_units(import_path_.data());
    if (ask_units) {
        wrapped(text(tr, "app.body.import_units"));
    }
    for (std::size_t i = 0; ask_units && i < import_units.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::RadioButton("###unit", import_units_ == static_cast<int>(i))) {
            import_units_ = static_cast<int>(i);
        }
        ImGui::SameLine();
        wrapped(text(tr, import_units[i].second));
        ImGui::PopID();
    }
    if (button(tr, "app.body.import_action", "###import") && import_path_.front() != '\0') {
        result(editor,
               editor.import_body(import_path_.data(),
                                  import_units[static_cast<std::size_t>(import_units_)].first),
               at_import);
    }
    show_problem(tr, at_import);
    ImGui::PopID();
}

// The placement gizmo of an imported body (FR-AVA-07): dragged or typed numbers, and nudge
// buttons that the keyboard presses too (Space repeats while held).
void AvatarPanel::placement(editor::Editor& editor, const i18n::Translator& tr) {
    if (!section(tr, "app.body.place", "###place", true)) {
        return;
    }
    ImGui::PushID("place");
    const pattern::Body& body = editor.project().scene.body;
    const pattern::BodyTransform stored = body.transform.value_or(pattern::BodyTransform{});
    pattern::BodyTransform now = dragged_transform_.value_or(stored);
    wrapped(text(tr, "app.body.place_hint"));

    bool active = false;
    bool commit = false;
    const auto field = [&](const char* key, const char* id, double* values, int count, float speed,
                           double lo, double hi, const char* format) {
        wrapped(text(tr, key));
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::DragScalarN(id, ImGuiDataType_Double, values, count, speed, &lo, &hi, format,
                           ImGuiSliderFlags_AlwaysClamp);
        item_tooltip(text(tr, "app.body.slider_tip"));
        active = active || ImGui::IsItemActive();
        commit = commit || ImGui::IsItemDeactivatedAfterEdit();
    };
    constexpr double far_mm = 1.0e5;
    field("app.body.position", "###position", &now.position_mm.x, 3, 1.0F, -far_mm, far_mm, "%.0f");
    field("app.body.rotation", "###rotation", &now.rotation_deg.x, 3, 0.5F,
          -pattern::max_rotation_deg, pattern::max_rotation_deg, "%.1f");
    field("app.body.scale", "###scale", &now.scale, 1, 0.005F, pattern::min_body_transform_scale,
          pattern::max_body_transform_scale, "%.3f");
    dragged_transform_ = active ? std::optional<pattern::BodyTransform>(now) : std::nullopt;

    wrapped(tr.format("app.body.nudge",
                      {{"mm", std::format("{:.0f}", nudge_mm)},
                       {"degrees", std::format("{:.0f}", nudge_degrees)},
                       {"percent", std::format("{:.0f}", (nudge_scale - 1.0) * percent)}}));
    pattern::BodyTransform nudged = stored;
    bool nudge = false;
    const std::array<std::pair<const char*, void (*)(pattern::BodyTransform&)>, 10> nudges{{
        {"app.body.nudge_left", [](pattern::BodyTransform& t) { t.position_mm.x -= nudge_mm; }},
        {"app.body.nudge_right", [](pattern::BodyTransform& t) { t.position_mm.x += nudge_mm; }},
        {"app.body.nudge_down", [](pattern::BodyTransform& t) { t.position_mm.y -= nudge_mm; }},
        {"app.body.nudge_up", [](pattern::BodyTransform& t) { t.position_mm.y += nudge_mm; }},
        {"app.body.nudge_back", [](pattern::BodyTransform& t) { t.position_mm.z -= nudge_mm; }},
        {"app.body.nudge_forward", [](pattern::BodyTransform& t) { t.position_mm.z += nudge_mm; }},
        {"app.body.nudge_turn_left",
         [](pattern::BodyTransform& t) {
             t.rotation_deg.y = wrap_degrees(t.rotation_deg.y - nudge_degrees);
         }},
        {"app.body.nudge_turn_right",
         [](pattern::BodyTransform& t) {
             t.rotation_deg.y = wrap_degrees(t.rotation_deg.y + nudge_degrees);
         }},
        {"app.body.nudge_smaller",
         [](pattern::BodyTransform& t) {
             t.scale = std::max(t.scale / nudge_scale, pattern::min_body_transform_scale);
         }},
        {"app.body.nudge_larger",
         [](pattern::BodyTransform& t) {
             t.scale = std::min(t.scale * nudge_scale, pattern::max_body_transform_scale);
         }},
    }};
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    bool first = true;
    for (const auto& [key, apply] : nudges) {
        const std::string label = text(tr, key) + "###" + key;
        if (!first) {
            flow(button_width(label));
        }
        first = false;
        if (ImGui::Button(label.c_str())) {
            apply(nudged);
            nudge = true;
        }
    }
    ImGui::PopItemFlag();

    if (commit) {
        result(editor, editor.set_body_transform(now), at_place);
    } else if (nudge) {
        result(editor, editor.set_body_transform(nudged), at_place);
    }
    show_problem(tr, at_place);
    ImGui::PopID();
}

// --- the user's own tape -----------------------------------------------------------------------

void AvatarPanel::own_tape(const editor::Editor& editor, const i18n::Translator& tr) {
    if (!section(tr, "app.body.own_tape", "###own_tape", false)) {
        return;
    }
    ImGui::PushID("own_tape");
    wrapped(text(tr, "app.body.own_tape_tip"));
    const std::array<const char*, 2> keys{"app.body.own_tape_from", "app.body.own_tape_to"};
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const std::string label = text(tr, keys[i]) + "###" + keys[i];
        if (i > 0) {
            flow(button_width(label));
        }
        if (ImGui::Button(label.c_str())) {
            picking_end_ = i;
        }
    }
    if (tape_ends_[0] || tape_ends_[1]) {
        const std::string label = text(tr, "app.body.own_tape_clear") + "###clear";
        flow(button_width(label));
        if (ImGui::Button(label.c_str())) {
            tape_ends_ = {};
            picking_end_.reset();
        }
    }
    if (picking_end_) {
        wrapped(text(tr, "app.body.own_tape_hint"));
    }
    if (tape_ends_[0] && tape_ends_[1]) {
        measures_.update(editor.project().scene.body);
        const std::string symbol(tr.get(editor::unit_symbol_key(editor.unit)));
        if (const std::optional<editor::OwnTape> tape =
                measures_.own_tape(*tape_ends_[0], *tape_ends_[1])) {
            wrapped(tr.format("app.body.own_tape_surface",
                              {{"value", editor::format_length(tape->surface_mm, editor.unit)},
                               {"unit", symbol}}));
            wrapped(tr.format("app.body.own_tape_straight",
                              {{"value", editor::format_length(tape->straight_mm, editor.unit)},
                               {"unit", symbol}}));
        }
    }
    ImGui::PopID();
}

// --- tapes -------------------------------------------------------------------------------------

void AvatarPanel::draw_tapes(const editor::Editor& editor, const i18n::Translator& tr,
                             GarmentPanel& garment) {
    const std::vector<MeasurementRow>& rows = measures_.update(editor.project().scene.body);
    if (const std::optional<editor::Ray> ray = garment.take_pick(); ray && picking_end_) {
        if (const std::optional<editor::BodyPoint> p = measures_.pick(*ray)) {
            tape_ends_[*picking_end_] = p;
            // The start leads on to an end that is not there yet.
            picking_end_ =
                *picking_end_ == 0 && !tape_ends_[1] ? std::optional<std::size_t>(1) : std::nullopt;
            garment.set_picking(picking_end_.has_value());
        }
    } else if (was_picking_ && !garment.picking()) {
        picking_end_.reset(); // Escape
    }
    if (rows.empty()) {
        picking_end_.reset(); // an imported body has no tapes
    }
    garment.set_picking(picking_end_.has_value());
    was_picking_ = picking_end_.has_value();
    const std::array<float, 4> rect = garment.view_rect();
    if (rows.empty() || rect[2] <= 0.0F || rect[3] <= 0.0F) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect({rect[0], rect[1]}, {rect[0] + rect[2], rect[1] + rect[3]}, true);
    const float unit = ImGui::GetFontSize() / 16.0F;
    const Vec3d eye = garment.eye();
    const auto draw_tape = [&](const editor::BodyTape& tape, bool selected, const char* name_key,
                               double length_mm) {
        const std::vector<Vec3d>& points = tape.points;
        const std::size_t n = points.size();
        const std::size_t segments = tape.closed ? n : (n > 0 ? n - 1 : 0);
        const float width = (selected ? 3.5F : 2.0F) * unit;
        std::optional<ImVec2> top; // the highest point facing the eye, for the label
        for (std::size_t s = 0; s < segments; ++s) {
            const std::size_t t = (s + 1) % n;
            const auto a = garment.to_screen(points[s]);
            const auto b = garment.to_screen(points[t]);
            if (!a || !b) {
                continue;
            }
            const ImVec2 pa((*a)[0], (*a)[1]);
            const ImVec2 pb((*b)[0], (*b)[1]);
            const bool facing = dot(tape.normals[s], sub(eye, points[s])) > 0.0 ||
                                dot(tape.normals[t], sub(eye, points[t])) > 0.0;
            if (!facing) {
                dl->AddLine(pa, pb, selected ? tape_selected : tape_hidden, 1.0F * unit);
                continue;
            }
            dl->AddLine(pa, pb, tape_ring, width + 2.0F * unit);
            dl->AddLine(pa, pb, selected ? tape_selected : tape_colour, width);
            if (!top || pa.y < top->y) {
                top = pa;
            }
        }
        if (selected && top) {
            const std::string label = tr.format(
                "app.body.tape_label", {{"name", text(tr, name_key)},
                                        {"value", editor::format_length(length_mm, editor.unit)},
                                        {"unit", tr.get(editor::unit_symbol_key(editor.unit))}});
            const ImVec2 size = ImGui::CalcTextSize(label.c_str());
            const float pad = 0.3F * ImGui::GetFontSize();
            const ImVec2 at(std::clamp(top->x - 0.5F * size.x, rect[0] + pad,
                                       std::max(rect[0] + pad, rect[0] + rect[2] - size.x - pad)),
                            std::max(rect[1] + pad, top->y - size.y - 2.0F * pad));
            dl->AddRectFilled({at.x - pad, at.y - 0.5F * pad},
                              {at.x + size.x + pad, at.y + size.y + 0.5F * pad}, label_back);
            dl->AddText(at, tape_selected, label.c_str());
        }
    };
    const auto draw_row = [&](const MeasurementRow& row, bool selected) {
        draw_tape(row.tape, selected, editor::measurement_key(row.name).c_str(), row.achieved_mm);
    };
    for (std::size_t i = 0; show_tapes_ && i < rows.size(); ++i) {
        if (static_cast<int>(i) != selected_) {
            draw_row(rows[i], false);
        }
    }
    if (show_tapes_ && selected_ >= 0 && static_cast<std::size_t>(selected_) < rows.size()) {
        draw_row(rows[static_cast<std::size_t>(selected_)], true);
    }
    const auto ring = [&](ImVec2 at) {
        dl->AddCircle(at, 6.0F * unit, tape_ring, 0, 4.0F * unit);
        dl->AddCircle(at, 6.0F * unit, tape_selected, 0, 2.0F * unit);
    };
    for (const std::optional<editor::BodyPoint>& end : tape_ends_) {
        const std::optional<Vec3d> p = end ? measures_.at(*end) : std::nullopt;
        if (const auto at = p ? garment.to_screen(*p) : std::nullopt) {
            ring({(*at)[0], (*at)[1]});
        }
    }
    if (tape_ends_[0] && tape_ends_[1]) {
        if (const std::optional<editor::OwnTape> tape =
                measures_.own_tape(*tape_ends_[0], *tape_ends_[1])) {
            draw_tape(tape->surface, true, "app.body.own_tape", tape->surface_mm);
        }
    }
    if (picking_end_) { // where Enter takes a point
        ring({rect[0] + 0.5F * rect[2], rect[1] + 0.5F * rect[3]});
    }
    dl->PopClipRect();
}

} // namespace fuail::app
