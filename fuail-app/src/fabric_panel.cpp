#include "fabric_panel.hpp"

#include "editor/fabrics.hpp"
#include "image_import.hpp"
#include "widgets.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <imgui.h>
#include <span>
#include <string>
#include <string_view>

namespace fuail::app {

namespace {

std::string text(const i18n::Translator& tr, std::string_view key) {
    return std::string(tr.get(key));
}

std::string preset_name_key(std::string_view id) {
    return std::string("fabric.preset.").append(id);
}

bool button(const i18n::Translator& tr, const char* key, const char* id) {
    return ImGui::Button((text(tr, key) + id).c_str());
}

void copy_to(std::span<char> buffer, std::string_view value) {
    const std::size_t n = std::min(value.size(), buffer.size() - 1);
    std::memcpy(buffer.data(), value.data(), n);
    buffer[n] = '\0';
}

// A path field under its label, full width, with a Browse button for fabric files or a folder.
void path_field(const i18n::Translator& tr, const char* label_key, const char* id,
                std::span<char> buffer, Browse kind, const char* title_key) {
    wrapped(text(tr, label_key));
    FileDialog dialog{.kind = kind, .title = text(tr, title_key), .type_name = {}, .extension = {}};
    if (kind != Browse::folder) {
        dialog.type_name = text(tr, "app.fabric.file_type");
        dialog.extension = "fufab";
    }
    path_input(id, buffer, text(tr, "app.file.browse"), dialog);
}

// A full-width selectable row whose text wraps, so a long name is never clipped (NFR-UX-04).
// ImGui's Selectable does not wrap, so the text is drawn over an unlabelled row of its height.
bool wrapped_selectable(const std::string& row, const std::string& id, bool selected) {
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 size = ImGui::CalcTextSize(row.c_str(), nullptr, false, width);
    const bool clicked = ImGui::Selectable(("###" + id).c_str(), selected, 0, {width, size.y});
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), at,
                                        ImGui::GetColorU32(ImGuiCol_Text), row.c_str(), nullptr,
                                        width);
    return clicked;
}

} // namespace

std::string default_fabric_name(const i18n::Translator& tr) {
    return tr.format("app.fabric.default_name",
                     {{"name", tr.get(preset_name_key(fabric::default_preset_id))}});
}

void FabricPanel::set_library(const std::string& folder) {
    copy_to(library_folder_, folder);
    library_error_ = {};
    library_ = editor::read_library(folder, library_error_);
}

void FabricPanel::result(const editor::Editor& editor, bool done, const char* where) {
    notice_.clear();
    if (done) {
        problem_.reset();
    } else {
        problem_ = editor.status();
        problem_at_ = where;
    }
}

void FabricPanel::edited(const editor::Editor& editor, editor::Editor::FabricEdit edit,
                         const char* where) {
    result(editor, edit.done, where);
    if (edit.now_provisional) {
        now_provisional_ = where;
    }
}

void FabricPanel::added(const editor::Editor& editor, const std::optional<Uuid>& id,
                        const char* where) {
    result(editor, id.has_value(), where);
    if (id) {
        selected_ = id;
        now_provisional_.reset();
    }
}

void FabricPanel::show_problem(const i18n::Translator& tr, const char* where) const {
    if (problem_ && std::string_view(problem_at_) == where) {
        problem(tr.format("app.status.problem", {{"message", tr.format(*problem_)}}));
    }
}

void FabricPanel::draw(editor::Editor& editor, const i18n::Translator& tr) {
    photo_of_.reset();
    // A fabric removed by delete or undo is no longer selected; with none selected, the first
    // fabric is, so its values are in view.
    if (selected_ && editor::find_fabric(editor.project(), *selected_) == nullptr) {
        selected_.reset();
    }
    if (!selected_ && !editor.project().fabrics.empty()) {
        selected_ = editor.project().fabrics.front().id;
    }
    fabric_list(editor, tr);
    selected_piece(editor, tr);
    fabric_editor(editor, tr);
    add_fabrics(editor, tr);
    library(editor, tr);
}

void FabricPanel::fabric_list(editor::Editor& editor, const i18n::Translator& tr) {
    const pattern::Project& project = editor.project();
    heading(text(tr, "app.fabric.project_fabrics"));
    ImGui::PushID("list");
    wrapped(tr.format("app.fabric.row",
                      {{"name", default_fabric_name(tr)},
                       {"count", std::to_string(editor::pieces_cut_from(project, std::nullopt))}}));
    wrapped(text(tr, "app.fabric.default_note"));
    if (project.fabrics.empty()) {
        wrapped(text(tr, "app.fabric.none"));
    }
    for (const pattern::ProjectFabric& f : project.fabrics) {
        const std::string row = tr.format(
            "app.fabric.row", {{"name", f.fabric.name},
                               {"count", std::to_string(editor::pieces_cut_from(project, f.id))}});
        if (wrapped_selectable(row, f.id.to_string(), selected_ == f.id)) {
            if (selected_ != f.id) {
                now_provisional_.reset();
                problem_.reset();
                notice_.clear();
            }
            selected_ = f.id;
        }
    }
    ImGui::PopID();
}

void FabricPanel::selected_piece(editor::Editor& editor, const i18n::Translator& tr) {
    const pattern::Piece* piece = editor.selected_piece();
    ImGui::PushID("piece");
    ImGui::Spacing();
    if (piece == nullptr) {
        wrapped(text(tr, "app.fabric.select_piece"));
        ImGui::PopID();
        return;
    }
    const pattern::ProjectFabric* current = editor::piece_fabric(editor.project(), piece->id);
    wrapped(tr.format(
        "app.fabric.piece",
        {{"piece", piece->name},
         {"fabric", current != nullptr ? current->fabric.name : default_fabric_name(tr)}}));
    const pattern::ProjectFabric* chosen =
        selected_ ? editor::find_fabric(editor.project(), *selected_) : nullptr;
    if (chosen != nullptr && chosen != current) {
        if (ImGui::Button(tr.format("app.fabric.assign", {{"name", chosen->fabric.name}})
                              .append("###assign")
                              .c_str())) {
            result(editor, editor.assign_fabric(chosen->id), "piece");
        }
    }
    if (current != nullptr && button(tr, "app.fabric.unassign", "###unassign")) {
        result(editor, editor.unassign_fabric(), "piece");
        current = nullptr;
    }
    show_problem(tr, "piece");
    if (current != nullptr && (!current->fabric.appearance.texture.empty() ||
                               !current->fabric.appearance.normal_map.empty())) {
        print_placement(editor, tr, *piece);
    }
    ImGui::PopID();
}

void FabricPanel::add_fabrics(editor::Editor& editor, const i18n::Translator& tr) {
    heading(text(tr, "app.fabric.add_heading"));
    ImGui::PushID("add");

    // A built-in fabric, named in the user's language.
    const std::span<const fabric::Preset> presets = fabric::presets();
    preset_ = std::clamp(preset_, 0, static_cast<int>(presets.size()) - 1);
    wrapped(text(tr, "app.fabric.preset"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    const std::string current = text(tr, preset_name_key(presets[preset_].id));
    if (ImGui::BeginCombo("###preset", current.c_str())) {
        for (std::size_t i = 0; i < presets.size(); ++i) {
            const bool is_selected = static_cast<int>(i) == preset_;
            const std::string name =
                text(tr, preset_name_key(presets[i].id)) + "###" + presets[i].id;
            if (ImGui::Selectable(name.c_str(), is_selected)) {
                preset_ = static_cast<int>(i);
            }
            if (is_selected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    if (button(tr, "app.fabric.add_action", "###add_preset")) {
        added(editor, editor.add_preset_fabric(presets[preset_].id, current), "add");
    }

    // A .fufab file.
    ImGui::Spacing();
    path_field(tr, "app.fabric.import_path", "###import_path", import_path_, Browse::open_file,
               "app.fabric.import_title");
    if (button(tr, "app.fabric.import_action", "###import") && import_path_.front() != '\0') {
        Message error;
        if (const std::optional<fabric::Fabric> f =
                editor::import_fufab(import_path_.data(), error)) {
            added(editor, editor.add_fabric(*f), "add");
        } else {
            problem_ = error;
            problem_at_ = "add";
        }
    }
    show_problem(tr, "add");
    ImGui::PopID();
}

void FabricPanel::library(editor::Editor& editor, const i18n::Translator& tr) {
    heading(text(tr, "app.fabric.library"));
    ImGui::PushID("library");
    path_field(tr, "app.fabric.library_folder", "###folder", library_folder_, Browse::folder,
               "app.fabric.library_title");
    if (button(tr, "app.fabric.library_read", "###read") && library_folder_.front() != '\0') {
        set_library(library_folder_.data());
    }
    if (!library_error_.empty()) {
        problem(tr.format("app.status.problem", {{"message", tr.format(library_error_)}}));
    } else if (!library_) {
        wrapped(text(tr, "app.fabric.library_none"));
    } else if (library_->empty()) {
        wrapped(text(tr, "app.fabric.library_empty"));
    } else {
        for (const fabric::LibraryEntry& entry : *library_) {
            const std::string file = editor::file_name(entry);
            ImGui::PushID(file.c_str());
            if (entry.fabric) {
                wrapped(tr.format("app.fabric.library_entry",
                                  {{"name", entry.fabric->name}, {"file", file}}));
                if (button(tr, "app.fabric.add_action", "###add")) {
                    added(editor, editor.add_fabric(*entry.fabric), "library");
                }
            } else {
                problem(tr.format("app.fabric.library_problem",
                                  {{"file", file}, {"message", tr.format(entry.error)}}));
            }
            ImGui::PopID();
        }
    }
    show_problem(tr, "library");
    ImGui::PopID();
}

void FabricPanel::fabric_editor(editor::Editor& editor, const i18n::Translator& tr) {
    const pattern::ProjectFabric* pf =
        selected_ ? editor::find_fabric(editor.project(), *selected_) : nullptr;
    if (pf == nullptr) {
        return;
    }
    const fabric::Fabric& f = pf->fabric;
    heading(tr.format("app.fabric.editor", {{"name", f.name}}));
    ImGui::PushID(pf->id.to_string().c_str());

    if (!name_editing_) {
        copy_to(name_, f.name);
    }
    wrapped(text(tr, "app.prop.name"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("###name", name_.data(), name_.size());
    name_editing_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        result(editor, editor.rename_fabric(pf->id, name_.data()), "name");
    }
    show_problem(tr, "name");

    look(editor, tr, *pf);

    // Where the values came from (FR-FAB-03); each measured one says so below.
    if (f.measured.empty()) {
        wrapped(text(tr, "fabric.provenance.provisional"));
    } else {
        wrapped(tr.format("fabric.provenance.measured_count",
                          {{"count", std::to_string(f.measured.size())}}));
    }
    wrapped(text(tr, "app.fabric.tip_note"));

    for (const editor::FabricField& field : editor::fabric_fields()) {
        ImGui::PushID(field.key);
        parameter(editor, tr, *pf, field);
        ImGui::PopID();
    }
    tests_.draw(editor, tr, *pf);
    if (tests_.wants_photo()) {
        photo_of_ = pf->id;
    }

    ImGui::Spacing();
    path_field(tr, "app.fabric.export_path", "###export_path", export_path_, Browse::save_file,
               "app.fabric.export_title");
    if (button(tr, "app.fabric.export_action", "###export") && export_path_.front() != '\0') {
        const std::string path(export_path_.data());
        if (const std::optional<Message> error = editor::export_fufab(f, path)) {
            problem_ = error;
            problem_at_ = "export";
        } else {
            problem_.reset();
            notice_ = tr.format("app.fabric.exported", {{"path", path}});
        }
    }
    show_problem(tr, "export");
    if (!notice_.empty()) {
        wrapped(notice_);
    }

    ImGui::Spacing();
    if (button(tr, "app.fabric.delete", "###delete")) {
        result(editor, editor.delete_fabric(pf->id), "delete");
    }
    show_problem(tr, "delete");
    ImGui::PopID();
}

// --- how it looks ------------------------------------------------------------------------------

void FabricPanel::look(editor::Editor& editor, const i18n::Translator& tr,
                       const pattern::ProjectFabric& pf) {
    if (!ImGui::CollapsingHeader((text(tr, "app.fabric.look.heading") + "###look").c_str())) {
        return;
    }
    // A command replaces the project's fabrics, so each control reads the fabric afresh.
    const Uuid id = pf.id;
    const auto now = [&]() -> const pattern::ProjectFabric& {
        return *editor::find_fabric(editor.project(), id);
    };
    look_colour(editor, tr, now(), "front", &fabric::Appearance::front);
    look_colour(editor, tr, now(), "back", &fabric::Appearance::back);
    look_picture(editor, tr, now(), "texture", std::string(now().fabric.appearance.texture),
                 texture_path_);
    look_picture(editor, tr, now(), "normal_map", std::string(now().fabric.appearance.normal_map),
                 normal_map_path_);
    if (const fabric::Appearance& a = now().fabric.appearance;
        !a.texture.empty() || !a.normal_map.empty()) {
        look_number(editor, tr, now(), "print_width_mm");
    }
    look_number(editor, tr, now(), "roughness");
    look_colour(editor, tr, now(), "sheen", &fabric::Appearance::sheen);
    look_number(editor, tr, now(), "sheen_roughness");
    look_number(editor, tr, now(), "opacity");
    ImGui::Separator();
}

void FabricPanel::look_colour(editor::Editor& editor, const i18n::Translator& tr,
                              const pattern::ProjectFabric& pf, const char* key,
                              fabric::Rgb fabric::Appearance::* colour) {
    wrapped(text(tr, std::string("app.fabric.look.") + key));
    const bool editing = colour_edit_ && colour_edit_->fabric == pf.id && colour_edit_->key == key;
    const fabric::Rgb& shown = editing ? colour_edit_->value : pf.fabric.appearance.*colour;
    std::array<float, 3> value{static_cast<float>(shown[0]), static_cast<float>(shown[1]),
                               static_cast<float>(shown[2])};
    const Uuid id = pf.id;
    if (colour_field(key, value)) {
        // As a screen has them: whole steps of 1/255.
        fabric::Rgb rounded{};
        for (std::size_t c = 0; c < rounded.size(); ++c) {
            rounded[c] = std::round(std::clamp(value[c], 0.0F, 1.0F) * 255.0F) / 255.0;
        }
        colour_edit_ = ColourEdit{id, key, rounded};
    } else if (editing && !ImGui::IsAnyItemActive()) {
        const fabric::Rgb chosen = colour_edit_->value;
        colour_edit_.reset();
        result(editor, editor.set_look(id, key, chosen), key);
    }
    show_problem(tr, key);
}

void FabricPanel::look_number(editor::Editor& editor, const i18n::Translator& tr,
                              const pattern::ProjectFabric& pf, std::string_view key) {
    const auto numbers = fabric::appearance_numbers();
    const auto number = std::ranges::find_if(
        numbers, [key](const fabric::AppearanceNumber& n) { return n.key == key; });
    ImGui::PushID(number->key);
    wrapped(tr.format("app.fabric.param_plain",
                      {{"label", tr.get(std::string("app.fabric.look.").append(key))},
                       {"min", editor::format_value(number->minimum)},
                       {"max", editor::format_value(number->maximum)}}));
    const double current = pf.fabric.appearance.*(number->value);
    double value = current;
    const Uuid id = pf.id;
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputDouble("###value", &value, 0.0, 0.0, "%g");
    if (ImGui::IsItemDeactivatedAfterEdit() && value != current) {
        result(editor, editor.set_look(id, key, value), number->key);
    }
    show_problem(tr, number->key);
    ImGui::PopID();
}

void FabricPanel::look_picture(editor::Editor& editor, const i18n::Translator& tr,
                               const pattern::ProjectFabric& pf, const char* slot,
                               const std::string& current, std::span<char> path) {
    const Uuid id = pf.id;
    ImGui::PushID(slot);
    ImGui::Spacing();
    wrapped(text(tr, std::string("app.fabric.look.") + slot));
    if (current.empty()) {
        wrapped(text(tr, "app.fabric.look.picture_none"));
    } else {
        wrapped(tr.format("app.fabric.look.picture_now",
                          {{"name", current.substr(current.rfind('/') + 1)}}));
        if (button(tr, "app.fabric.look.picture_remove", "###remove")) {
            result(editor, editor.remove_fabric_image(id, slot), slot);
        }
    }
    wrapped(text(tr, "app.fabric.look.picture_path"));
    std::vector<std::string> extensions = picture_extensions();
    FileDialog dialog{.kind = Browse::open_file,
                      .title = text(tr, "app.fabric.look.picture_title"),
                      .type_name = text(tr, "app.fabric.look.picture_type"),
                      .extension = extensions.front()};
    dialog.more_extensions.assign(extensions.begin() + 1, extensions.end());
    path_input("###path", path, text(tr, "app.file.browse"), dialog);
    if (button(tr, "app.fabric.look.picture_use", "###use") && path.front() != '\0') {
        const std::string file(path.data());
        Message error;
        if (const std::optional<Picture> picture = read_picture(file, error)) {
            result(editor, editor.add_fabric_image(id, slot, file, picture->image), slot);
        } else {
            problem_ = error;
            problem_at_ = slot;
        }
    }
    show_problem(tr, slot);
    ImGui::PopID();
}

void FabricPanel::print_placement(editor::Editor& editor, const i18n::Translator& tr,
                                  const pattern::Piece& piece) {
    if (!ImGui::CollapsingHeader((text(tr, "app.fabric.print.heading") + "###print").c_str(),
                                 ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    const std::vector<pattern::Print>& prints = editor.project().prints;
    const auto placed = std::ranges::find(prints, piece.id, &pattern::Print::piece);
    const bool is_placed = placed != prints.end();
    const pattern::Print start{.piece = piece.id, .offset_mm = {}};
    const pattern::Print before = is_placed ? *placed : start;
    pattern::Print print = before;
    const editor::Unit unit = editor.unit;
    bool edited = false;
    const auto number = [&](const std::string& label, const char* id, double& value) {
        wrapped(label);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputDouble(id, &value, 0.0, 0.0, "%g");
        edited = ImGui::IsItemDeactivatedAfterEdit() || edited;
    };
    const auto length = [&](const char* label, const char* id, double& mm) {
        double value = editor::to_unit(mm, unit);
        const double was = value;
        number(tr.format("app.prop.with_unit", {{"label", tr.get(label)},
                                                {"unit", tr.get(editor::unit_symbol_key(unit))}}),
               id, value);
        if (value != was) {
            mm = editor::from_unit(value, unit);
        }
    };
    length("app.fabric.print.across", "###across", print.offset_mm.x);
    length("app.fabric.print.along", "###along", print.offset_mm.y);
    number(tr.format("app.prop.degrees", {{"label", tr.get("app.fabric.print.turn")}}), "###turn",
           print.rotation_degrees);
    number(text(tr, "app.fabric.print.scale"), "###scale", print.scale);
    if (edited && print != before) {
        result(editor, editor.set_print(print), "print");
    } else if (is_placed && button(tr, "app.fabric.print.reset", "###reset")) {
        result(editor, editor.reset_print(start.piece), "print");
    }
    show_problem(tr, "print");
}

void FabricPanel::parameter(editor::Editor& editor, const i18n::Translator& tr,
                            const pattern::ProjectFabric& pf, const editor::FabricField& field) {
    const fabric::Fabric& f = pf.fabric;
    const std::string label = text(tr, editor::label_key(field));
    const std::string min = editor::format_value(field.minimum);
    const std::string max = editor::format_value(field.maximum);
    const std::string tip = text(tr, editor::tip_key(field));
    ImGui::Spacing();
    if (*field.unit == '\0') {
        wrapped(
            tr.format("app.fabric.param_plain", {{"label", label}, {"min", min}, {"max", max}}));
    } else {
        wrapped(tr.format("app.fabric.param",
                          {{"label", label}, {"min", min}, {"max", max}, {"unit", field.unit}}));
    }
    item_tooltip(tip);

    const std::optional<double> current = editor::field_value(f.parameters, field);
    const Uuid id = pf.id;
    if (current) {
        double value = *current;
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputDouble("###value", &value, 0.0, 0.0, "%g");
        item_tooltip(tip);
        if (ImGui::IsItemDeactivatedAfterEdit() && value != *current) {
            const editor::Editor::FabricEdit edit =
                editor.set_fabric_parameter(id, field.key, value);
            edited(editor, edit, field.key);
        }
        if (field.optional && button(tr, "app.fabric.bias_clear", "###clear")) {
            const editor::Editor::FabricEdit edit = editor.clear_fabric_bias(id);
            edited(editor, edit, field.key);
        }
    } else {
        // An absent bias is interpolated; setting one starts from the warp and weft average.
        wrapped(text(tr, "app.fabric.bias_interpolated"));
        if (button(tr, "app.fabric.bias_set", "###set")) {
            const double start =
                (f.parameters.bending_warp_un_m + f.parameters.bending_weft_un_m) / 2.0;
            const editor::Editor::FabricEdit edit =
                editor.set_fabric_parameter(id, field.key, start);
            edited(editor, edit, field.key);
        }
        item_tooltip(tip);
    }
    if (const auto test = f.measured.find(field.key); test != f.measured.end()) {
        const fabric::Measurement& m = test->second;
        wrapped(m.photo ? tr.format("fabric.provenance.photo",
                                    {{"date", m.date},
                                     {"swatch", m.swatch},
                                     {"low", editor::three_figures(m.photo->low)},
                                     {"high", editor::three_figures(m.photo->high)},
                                     {"unit", field.unit},
                                     {"misfit", editor::three_figures(m.photo->misfit_mm)}})
                        : tr.format("fabric.provenance.measured",
                                    {{"date", m.date}, {"swatch", m.swatch}}));
    } else if (now_provisional_ == field.key) {
        problem(text(tr, "app.fabric.now_provisional"));
    }
    show_problem(tr, field.key);
}

} // namespace fuail::app
