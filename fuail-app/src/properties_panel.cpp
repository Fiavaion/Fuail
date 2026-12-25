#include "properties_panel.hpp"

#include "editor/fabrics.hpp"
#include "editor/overlay.hpp"
#include "editor/seams.hpp"
#include "fabric_panel.hpp"
#include "widgets.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/sewing.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <imgui.h>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace fuail::app {

namespace {

using editor::Editor;
using editor::SelectionKind;
using editor::Tool;
using editor::Unit;
using pattern::Vec2;

constexpr double percent = 100.0;
constexpr int max_quantity = 1000;
// A piece first curved round the body: about the radius of a waist.
constexpr double default_wrap_radius_mm = 150.0;
// A fold first turned over the shoulder: from a little above a bodice's middle, about as round
// as the top of a shoulder.
constexpr pattern::Bend default_bend{.height_mm = 100.0, .radius_mm = 80.0};

std::string text(const i18n::Translator& tr, const char* key) {
    return std::string(tr.get(key));
}

// "Label (unit)".
std::string with_unit(const i18n::Translator& tr, const char* key, Unit unit) {
    return tr.format("app.prop.with_unit",
                     {{"label", tr.get(key)}, {"unit", tr.get(editor::unit_symbol_key(unit))}});
}

// A number field under its label, full width. Returns true, with the value in `out`, when the
// user has finished typing a new value.
bool number_field(const char* id, const std::string& label, double value, int decimals,
                  double& out) {
    wrapped(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
    const std::string format = "%." + std::to_string(decimals) + "f";
    ImGui::InputDouble(id, &value, 0.0, 0.0, format.c_str());
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        out = value;
        return true;
    }
    return false;
}

// A length field shown in the display unit; `out` is millimetres.
bool length_field(const char* id, const i18n::Translator& tr, const char* key, double mm, Unit unit,
                  double& out) {
    double typed = 0.0;
    if (number_field(id, with_unit(tr, key, unit), editor::to_unit(mm, unit),
                     editor::unit_decimals(unit), typed)) {
        out = editor::from_unit(typed, unit);
        return true;
    }
    return false;
}

bool position_fields(const i18n::Translator& tr, Vec2 position, Unit unit, Vec2& out) {
    double x = 0.0;
    double y = 0.0;
    if (length_field("###x", tr, "app.prop.x", position.x, unit, x)) {
        out = {x, position.y};
        return true;
    }
    if (length_field("###y", tr, "app.prop.y", position.y, unit, y)) {
        out = {position.x, y};
        return true;
    }
    return false;
}

bool button(const i18n::Translator& tr, const char* key, const char* id) {
    return ImGui::Button((text(tr, key) + id).c_str());
}

// How many cuts or pleats, from 1 up.
void count_field(const std::string& name, const char* id, int& value) {
    wrapped(name);
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputInt(id, &value, 1, 5);
    constexpr int most = 200;
    value = std::clamp(value, 1, most);
}

// Radio buttons for an enum, one per line.
template <typename E, std::size_t N>
void choice(const std::array<std::pair<E, const char*>, N>& items, E& value,
            const i18n::Translator& tr) {
    for (const auto& [option, key] : items) {
        ImGui::PushID(key);
        if (ImGui::RadioButton("###radio", value == option)) {
            value = option;
        }
        ImGui::SameLine();
        wrapped(text(tr, key));
        if (ImGui::IsItemClicked()) {
            value = option;
        }
        ImGui::PopID();
    }
}

} // namespace

void PropertiesPanel::draw(Editor& editor, const i18n::Translator& tr) {
    // While painting, the brush comes first: its settings change from stroke to stroke.
    const bool painting = editor.tool() == Tool::paint;
    if (painting) {
        tool(editor, tr);
    }
    if (const pattern::Seam* s = editor.selected_seam()) {
        seam(editor, tr, *s);
    } else if (editor.selected_piece() == nullptr) {
        ImGui::TextWrapped("%s", text(tr, "app.prop.nothing").c_str());
    } else {
        piece(editor, tr);
        // Each section's buttons may delete the piece.
        for (const auto section :
             {&PropertiesPanel::item, &PropertiesPanel::interfacing, &PropertiesPanel::placement}) {
            if (editor.selected_piece() != nullptr) {
                section(editor, tr);
            }
        }
    }
    backgrounds(editor, tr);
    if (!painting) {
        tool(editor, tr);
    }
}

void PropertiesPanel::backgrounds(Editor& editor, const i18n::Translator& tr) {
    if (editor.project().backgrounds.empty()) {
        return;
    }
    heading(text(tr, "app.background.heading"));
    const Unit unit = editor.unit;
    // Each picture's fields run commands on the project, so they work on a copy.
    const std::vector<pattern::Background> pictures = editor.project().backgrounds;
    for (const pattern::Background& b : pictures) {
        const std::optional<std::array<Vec2, 4>> corners = editor.background_corners(b);
        ImGui::PushID(b.id.to_string().c_str());
        const std::string name = b.image.substr(b.image.rfind('/') + 1);
        if (!ImGui::CollapsingHeader((name + "###picture").c_str(),
                                     ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::PopID();
            continue;
        }
        pattern::Background next = b;
        check(text(tr, "app.background.visible"), "###visible", next.visible);
        check(text(tr, "app.background.locked"), "###locked", next.locked);
        double value = 0.0;
        if (const std::optional<editor::TapeReading>& tape = editor.tape()) {
            if (length_field("###tape", tr, "app.background.tape", tape->straight, unit, value)) {
                editor.scale_background_by_tape(b, value);
                ImGui::PopID();
                continue;
            }
        } else {
            wrapped(text(tr, "app.background.tape_hint"));
        }
        if (corners) {
            const double width =
                std::hypot((*corners)[1].x - b.origin.x, (*corners)[1].y - b.origin.y);
            if (length_field("###width", tr, "app.background.width", width, unit, value) &&
                value > 0.0) {
                next.mm_per_pixel *= value / width;
            }
        }
        if (Vec2 origin; position_fields(tr, b.origin, unit, origin)) {
            next.origin = origin;
        }
        if (number_field("###turn", text(tr, "app.background.turn"), b.rotation_degrees, 1,
                         value)) {
            next.rotation_degrees = value;
        }
        if (number_field("###opacity", text(tr, "app.background.opacity"), 100.0 * b.opacity, 0,
                         value)) {
            next.opacity = std::clamp(value / 100.0, 0.0, 1.0);
        }
        if (next != b) {
            editor.set_background(next);
        }
        if (button(tr, "app.background.delete", "###delete")) {
            editor.delete_background(b.id);
        }
        ImGui::PopID();
    }
}

void PropertiesPanel::piece(Editor& editor, const i18n::Translator& tr) {
    const pattern::Piece& p = *editor.selected_piece();
    heading(text(tr, "app.prop.piece"));
    ImGui::PushID("piece");

    if (!name_editing_) {
        const std::size_t n = std::min(p.name.size(), name_.size() - 1);
        std::memcpy(name_.data(), p.name.data(), n);
        name_.at(n) = '\0';
    }
    wrapped(text(tr, "app.prop.name"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("###name", name_.data(), name_.size());
    name_editing_ = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit() && name_.front() != '\0') {
        editor.set_piece_name(name_.data());
    }

    wrapped(text(tr, "app.prop.quantity"));
    int quantity = p.quantity;
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputInt("###quantity", &quantity, 0, 0);
    if (ImGui::IsItemDeactivatedAfterEdit() && quantity != p.quantity) {
        editor.set_piece_quantity(std::clamp(quantity, 1, max_quantity));
    }

    if (const pattern::ProjectFabric* f = editor::piece_fabric(editor.project(), p.id)) {
        wrapped(tr.format("app.prop.fabric", {{"name", f->fabric.name}}));
    } else {
        wrapped(tr.format("app.prop.fabric", {{"name", default_fabric_name(tr)}}));
    }

    if (const std::vector<const pattern::Seam*> seams =
            editor::seams_on_piece(editor.project(), p.id);
        !seams.empty()) {
        wrapped(text(tr, "app.prop.seams"));
        for (const pattern::Seam* s : seams) {
            const std::string name = tr.format(
                "app.seam.name",
                {{"number", std::to_string(editor::seam_number(editor.project(), s->id))}});
            if (ImGui::Button((name + "###seam" + s->id.to_string()).c_str())) {
                editor.select({.kind = SelectionKind::seam, .piece = {}, .item = s->id});
            }
        }
    }

    double mm = 0.0;
    if (length_field("###seam_allowance", tr, "app.prop.piece_seam_allowance",
                     p.outline.front().seam_allowance, editor.unit, mm)) {
        editor.set_piece_seam_allowance(mm);
    }

    if (p.grainline) {
        if (button(tr, "app.prop.remove_grainline", "###grainline")) {
            editor.clear_grainline();
        }
    } else {
        ImGui::TextWrapped("%s", text(tr, "app.prop.no_grainline").c_str());
    }
    if (p.fold_edge) {
        ImGui::TextWrapped("%s", text(tr, "app.prop.on_fold").c_str());
        if (button(tr, "app.edit.unfold", "###unfold")) {
            editor.unfold();
        }
        if (button(tr, "app.prop.remove_fold", "###fold")) {
            editor.clear_fold();
        }
    }
    if (p.symmetry) {
        const pattern::Piece* partner = pattern::find_piece(editor.project(), p.symmetry->partner);
        ImGui::TextWrapped(
            "%s", tr.format("app.prop.linked", {{"name", partner != nullptr ? partner->name : ""}})
                      .c_str());
        if (button(tr, "app.prop.unlink", "###unlink")) {
            editor.unlink();
        }
    }
    if (editor.selection().kind == SelectionKind::piece &&
        button(tr, "app.prop.delete_piece", "###delete")) {
        editor.delete_selection();
    }
    ImGui::PopID();
}

void PropertiesPanel::item(Editor& editor, const i18n::Translator& tr) {
    const pattern::Piece& p = *editor.selected_piece();
    const editor::Selection& s = editor.selection();
    ImGui::PushID("item");

    if (const std::optional<Uuid> edge = editor.selected_edge()) {
        heading(text(tr, "app.prop.edge"));
        for (std::size_t i = 0; i < p.outline.size(); ++i) {
            if (p.outline[i].id != *edge) {
                continue;
            }
            const pattern::Node& n = p.outline[i];
            double mm = 0.0;
            if (length_field("###length", tr, "app.prop.length",
                             pattern::length(pattern::loop_segment(p.outline, i)), editor.unit,
                             mm) &&
                mm > 0.0) {
                editor.set_edge_length(mm);
            }
            if (length_field("###edge_sa", tr, "app.prop.seam_allowance", n.seam_allowance,
                             editor.unit, mm)) {
                editor.set_edge_seam_allowance(mm);
            }
            const bool curved = n.segment == pattern::SegmentKind::cubic;
            wrapped(text(tr, curved ? "app.prop.curved" : "app.prop.straight"));
            if (button(tr, curved ? "app.prop.make_straight" : "app.prop.make_curved",
                       "###toggle")) {
                editor.toggle_curve();
            }
        }
    }

    switch (s.kind) {
    case SelectionKind::none:
    case SelectionKind::piece:
    case SelectionKind::edge:
    case SelectionKind::seam: // has its own section
        break;
    case SelectionKind::node:
        if (const pattern::Node* n = editor::find_any_node(p, s.item)) {
            heading(text(tr, "app.prop.node"));
            Vec2 moved;
            if (position_fields(tr, n->position, editor.unit, moved)) {
                editor.set_node_position(moved);
            }
            if (const pattern::Dart* d = editor.selected_dart()) {
                heading(text(tr, "app.tool.dart"));
                const pattern::Node* a = pattern::find_outline_node(p, d->leg_a);
                const pattern::Node* b = pattern::find_outline_node(p, d->leg_b);
                if (a != nullptr && b != nullptr) {
                    const double width =
                        std::hypot(a->position.x - b->position.x, a->position.y - b->position.y);
                    wrapped(tr.format("app.prop.dart_width",
                                      {{"width", editor::format_length(width, editor.unit)},
                                       {"unit", tr.get(editor::unit_symbol_key(editor.unit))}}));
                }
                if (button(tr, "app.prop.remove_dart", "###delete")) {
                    editor.delete_selection();
                }
            } else if (button(tr, "app.prop.delete_point", "###delete")) {
                editor.delete_selection();
            }
        }
        break;
    case SelectionKind::notch:
        for (const pattern::Notch& n : p.notches) {
            if (n.id != s.item) {
                continue;
            }
            heading(text(tr, "app.tool.notch"));
            double value = 0.0;
            if (number_field("###fraction", text(tr, "app.prop.notch_position"),
                             n.fraction * percent, 1, value)) {
                editor.set_notch_fraction(std::clamp(value / percent, 0.0, 1.0));
            }
            if (button(tr, "app.prop.delete", "###delete")) {
                editor.delete_selection();
            }
        }
        break;
    case SelectionKind::point:
        for (const pattern::InternalPoint& point : p.points) {
            if (point.id != s.item) {
                continue;
            }
            heading(text(tr, "app.tool.internal_point"));
            Vec2 moved;
            if (position_fields(tr, point.position, editor.unit, moved)) {
                editor.set_point_position(moved);
            }
            if (button(tr, "app.prop.delete", "###delete")) {
                editor.delete_selection();
            }
        }
        break;
    case SelectionKind::internal:
    case SelectionKind::hole:
        heading(
            text(tr, s.kind == SelectionKind::hole ? "app.tool.hole" : "app.tool.internal_line"));
        if (button(tr, "app.prop.delete", "###delete")) {
            editor.delete_selection();
        }
        break;
    }
    ImGui::PopID();
}

// Where the piece starts in 3D (piece.place), and whether it is held still (piece.freeze).
void PropertiesPanel::placement(Editor& editor, const i18n::Translator& tr) {
    const pattern::Piece& p = *editor.selected_piece();
    const std::vector<pattern::Placement>& placements = editor.project().scene.placements;
    const auto found = std::find_if(placements.begin(), placements.end(),
                                    [&p](const pattern::Placement& q) { return q.piece == p.id; });
    pattern::Placement now =
        found != placements.end() ? *found : pattern::Placement{p.id, {}, {}, std::nullopt};
    heading(text(tr, "app.prop.placement"));
    ImGui::PushID("placement");
    wrapped(text(tr, "app.prop.placement_hint"));
    bool changed = false;
    double value = 0.0;
    for (const auto& [id, key, field] :
         {std::tuple{"###across", "app.prop.across", &now.position_mm.x},
          std::tuple{"###up", "app.prop.up", &now.position_mm.y},
          std::tuple{"###forward", "app.prop.forward", &now.position_mm.z}}) {
        if (length_field(id, tr, key, *field, editor.unit, value)) {
            *field = value;
            changed = true;
        }
    }
    for (const auto& [id, key, field] :
         {std::tuple{"###tilt", "app.prop.tilt", &now.rotation_deg.x},
          std::tuple{"###turn", "app.prop.turn", &now.rotation_deg.y},
          std::tuple{"###lean", "app.prop.lean", &now.rotation_deg.z}}) {
        if (number_field(id, tr.format("app.prop.degrees", {{"label", tr.get(key)}}), *field, 0,
                         value)) {
            *field = value;
            changed = true;
        }
    }
    bool wrap = now.wrap_radius_mm.has_value();
    check(text(tr, "app.prop.wrap"), "###wrap", wrap);
    if (wrap != now.wrap_radius_mm.has_value()) {
        now.wrap_radius_mm =
            wrap ? std::optional<double>(default_wrap_radius_mm) : std::optional<double>();
        changed = true;
    }
    if (now.wrap_radius_mm &&
        length_field("###wrap_radius", tr, "app.prop.wrap_radius", *now.wrap_radius_mm, editor.unit,
                     value) &&
        value > 0.0) {
        now.wrap_radius_mm = value;
        changed = true;
    }
    bool bend = now.bend.has_value();
    check(text(tr, "app.prop.bend"), "###bend", bend);
    if (bend != now.bend.has_value()) {
        now.bend =
            bend ? std::optional<pattern::Bend>(default_bend) : std::optional<pattern::Bend>();
        changed = true;
    }
    if (now.bend && length_field("###bend_height", tr, "app.prop.bend_height", now.bend->height_mm,
                                 editor.unit, value)) {
        now.bend->height_mm = value;
        changed = true;
    }
    if (now.bend &&
        length_field("###bend_radius", tr, "app.prop.bend_radius", now.bend->radius_mm, editor.unit,
                     value) &&
        value > 0.0) {
        now.bend->radius_mm = value;
        changed = true;
    }
    if (changed) {
        editor.place_piece(now);
    }
    const std::vector<Uuid>& frozen = editor.project().scene.frozen;
    const bool was_frozen = std::find(frozen.begin(), frozen.end(), p.id) != frozen.end();
    bool is_frozen = was_frozen;
    check(text(tr, "app.prop.frozen"), "###frozen", is_frozen);
    if (is_frozen != was_frozen) {
        editor.freeze_piece(p.id, is_frozen);
    }
    ImGui::PopID();
}

void PropertiesPanel::seam(Editor& editor, const i18n::Translator& tr, const pattern::Seam& s) {
    const pattern::Project& project = editor.project();
    heading(tr.format("app.seam.name",
                      {{"number", std::to_string(editor::seam_number(project, s.id))}}));
    ImGui::PushID("seam");
    const auto length = [&](double mm) { return editor::format_length(mm, editor.unit); };
    const std::string unit(tr.get(editor::unit_symbol_key(editor.unit)));
    if (const std::optional<pattern::SeamMeasure> m = pattern::measure_seam(project, s)) {
        for (const bool b : {false, true}) {
            wrapped(tr.format("app.seam.side",
                              {{"side", tr.get(b ? "app.seam.letter_b" : "app.seam.letter_a")},
                               {"length", length(b ? m->length_b : m->length_a)},
                               {"unit", unit},
                               {"count", std::to_string((b ? s.b : s.a).size())}}));
        }
        if (!editor::shows_mismatch(m->mismatch)) {
            wrapped(text(tr, "app.seam.equal"));
        } else {
            wrapped(tr.format(m->mismatch > 0.0 ? "app.seam.a_longer" : "app.seam.b_longer",
                              {{"length", length(std::abs(m->mismatch))}, {"unit", unit}}));
        }
        if (m->twisted) {
            problem(text(tr, "app.seam.twisted"));
        }
        // Walking the seam: where the notches of the two sides meet (FR-PAT-09).
        int number = 0;
        for (const pattern::WalkedNotch& w : pattern::walk_seam(project, s)) {
            const std::string name = std::to_string(++number);
            if (!w.a || !w.b) {
                wrapped(
                    tr.format("app.seam.notch_alone",
                              {{"number", name},
                               {"side", tr.get(w.a ? "app.seam.letter_a" : "app.seam.letter_b")},
                               {"length", length(w.a.value_or(w.b.value_or(0.0)))},
                               {"unit", unit}}));
            } else {
                wrapped(tr.format(!editor::shows_mismatch(*w.a - *w.b) ? "app.seam.notch_equal"
                                  : *w.a > *w.b                        ? "app.seam.notch_a_longer"
                                                                       : "app.seam.notch_b_longer",
                                  {{"number", name},
                                   {"length", length(*w.a)},
                                   {"difference", length(std::abs(*w.a - *w.b))},
                                   {"unit", unit}}));
            }
        }
    }
    if (button(tr, "app.seam.reverse", "###reverse")) {
        editor.reverse_seam();
    }
    if (button(tr, "app.seam.delete", "###delete")) {
        editor.delete_selection();
    }
    ImGui::PopID();
}

// The Sew tool's stretches so far, each with a typed start and end along its edge, so a free
// stretch can be made without a mouse (NFR-UX-03).
void PropertiesPanel::sew_draft(Editor& editor, const i18n::Translator& tr) {
    const editor::SewDraft& draft = editor.sew_draft();
    for (const bool b : {false, true}) {
        const std::vector<pattern::SeamRun>& side = b ? draft.b : draft.a;
        const std::string letter(tr.get(b ? "app.seam.letter_b" : "app.seam.letter_a"));
        wrapped(tr.format(draft.on_b == b ? "app.seam.draft_side_current" : "app.seam.draft_side",
                          {{"side", letter}}));
        for (std::size_t i = 0; i < side.size(); ++i) {
            const pattern::Piece* piece = pattern::find_piece(editor.project(), side[i].piece);
            ImGui::PushID(static_cast<int>(b ? draft.a.size() + i : i));
            wrapped(
                tr.format("app.seam.draft_run",
                          {{"tag", tr.format("app.seam.draft_tag",
                                             {{"side", letter}, {"index", std::to_string(i + 1)}})},
                           {"piece", piece != nullptr ? piece->name : std::string()}}));
            double value = 0.0;
            if (number_field("###from", text(tr, "app.seam.start"), side[i].from.fraction * percent,
                             1, value)) {
                editor.set_draft_fraction(b, i, false, value / percent);
            }
            if (number_field("###to", text(tr, "app.seam.end"), side[i].to.fraction * percent, 1,
                             value)) {
                editor.set_draft_fraction(b, i, true, value / percent);
            }
            ImGui::PopID();
        }
    }
    const bool ready = !(draft.on_b ? draft.b : draft.a).empty();
    if (ready && button(tr, draft.on_b ? "app.seam.make" : "app.seam.next_side", "###next")) {
        editor.key_press(editor::Key::enter);
    }
    if (!draft.empty() && button(tr, "app.file.cancel", "###cancel")) {
        editor.key_press(editor::Key::escape);
    }
}

// The interfacing on the selected piece, or, with a closed region selected, in that region
// (FR-PNT-05): what it is, its values, and buttons that fuse another.
void PropertiesPanel::interfacing(Editor& editor, const i18n::Translator& tr) {
    const pattern::Piece p = *editor.selected_piece(); // copies: the buttons edit the project
    const editor::Selection s = editor.selection();
    std::optional<Uuid> region;
    if (s.kind == SelectionKind::internal) {
        for (const pattern::Path& path : p.internals) {
            if (path.id == s.item && path.kind == pattern::PathKind::region) {
                region = path.id;
            }
        }
    }
    if (s.kind != SelectionKind::piece && !region) {
        return;
    }
    ImGui::PushID("interfacing");
    heading(text(tr, region ? "app.interfacing.region" : "app.interfacing.piece"));
    const auto shown_name = [&](const std::string& name) {
        for (const fabric::InterfacingPreset& preset : fabric::interfacing_presets()) {
            if (name == preset.name) {
                return text(tr, (std::string("interfacing.preset.") + preset.id).c_str());
            }
        }
        return name;
    };
    const std::vector<pattern::Interfacing> layers = editor.project().interfacing;
    bool any = false;
    for (const pattern::Interfacing& f : layers) {
        if (f.piece != p.id || f.region != region) {
            continue;
        }
        any = true;
        ImGui::PushID(f.id.to_string().c_str());
        if (ImGui::TreeNodeEx("###layer", ImGuiTreeNodeFlags_DefaultOpen, "%s",
                              shown_name(f.name).c_str())) {
            for (const fabric::InterfacingField& field : fabric::interfacing_fields()) {
                double value = 0.0;
                if (number_field((std::string("##") + field.key).c_str(),
                                 text(tr, (std::string("app.interfacing.") + field.key).c_str()),
                                 f.values.*field.value, 2, value)) {
                    editor.set_interfacing(f.id, field.key,
                                           std::clamp(value, field.minimum, field.maximum));
                }
            }
            if (button(tr, "app.interfacing.remove", "###remove")) {
                editor.delete_interfacing(f.id);
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (!any) {
        wrapped(text(tr, "app.interfacing.none"));
    }
    wrapped(text(tr, "app.interfacing.add"));
    for (const fabric::InterfacingPreset& preset : fabric::interfacing_presets()) {
        const std::string id = std::string("###add_") + preset.id;
        if (button(tr, (std::string("interfacing.preset.") + preset.id).c_str(), id.c_str())) {
            editor.add_interfacing(preset.id);
        }
    }
    ImGui::PopID();
}

// The Paint tool's settings (FR-PNT-01, 02, 04).
void PropertiesPanel::paint(Editor& editor, const i18n::Translator& tr) {
    using fabric::BrushOperation;
    editor::PaintOptions& o = editor.options().paint;
    const auto channel_name = [&](const std::optional<pattern::Channel>& channel) {
        return text(tr, channel ? editor::channel_label_key(*channel) : "app.paint.channel_all");
    };
    wrapped(text(tr, "app.paint.channel"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("###channel", channel_name(o.channel).c_str())) {
        if (ImGui::Selectable(channel_name(std::nullopt).c_str(), !o.channel)) {
            o.channel.reset();
        }
        for (std::size_t i = 0; i < pattern::channel_names.size(); ++i) {
            const auto channel = static_cast<pattern::Channel>(i);
            if (ImGui::Selectable(channel_name(channel).c_str(), o.channel == channel)) {
                o.channel = channel;
            }
        }
        ImGui::EndCombo();
    }
    wrapped(text(tr, "app.paint.mode"));
    editor::PaintMode mode = o.mode;
    choice(std::array{std::pair{editor::PaintMode::brush, "app.paint.mode_brush"},
                      std::pair{editor::PaintMode::fill, "app.paint.mode_fill"},
                      std::pair{editor::PaintMode::gradient, "app.paint.mode_gradient"}},
           mode, tr);
    if (mode != o.mode) {
        o.mode = mode;
        editor.set_tool(Tool::paint); // drops a gradient begun
    }

    double value = 0.0;
    // A multiple of the fabric's own value, over the painted range (FR-PNT-02).
    const auto multiple = [&](const char* id, const char* key, double& multiplier) {
        if (number_field(id, text(tr, key), multiplier, 2, value)) {
            multiplier = std::clamp(value, pattern::min_multiplier, pattern::max_multiplier);
        }
        const double least = pattern::min_multiplier;
        const double most = pattern::max_multiplier;
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::PushID(id);
        ImGui::SliderScalar("###slider", ImGuiDataType_Double, &multiplier, &least, &most, "%.2f",
                            ImGuiSliderFlags_Logarithmic);
        ImGui::PopID();
    };
    const auto share = [&](const char* id, const char* key, double& part) {
        if (number_field(id, text(tr, key), percent * part, 0, value)) {
            part = std::clamp(value / percent, 0.0, 1.0);
        }
    };
    switch (o.mode) {
    case editor::PaintMode::brush:
        wrapped(text(tr, "app.paint.operation"));
        choice(std::array{std::pair{BrushOperation::set, "app.paint.op_set"},
                          std::pair{BrushOperation::add, "app.paint.op_add"},
                          std::pair{BrushOperation::subtract, "app.paint.op_subtract"},
                          std::pair{BrushOperation::smooth, "app.paint.op_smooth"}},
               o.operation, tr);
        if (o.operation != BrushOperation::smooth) {
            multiple("###value", "app.paint.value_times", o.value);
        }
        if (length_field("###radius", tr, "app.paint.radius", o.radius_mm, editor.unit, value)) {
            constexpr double least_mm = 0.5; // the limits of map.stroke
            constexpr double most_mm = 2000.0;
            o.radius_mm = std::clamp(value, least_mm, most_mm);
        }
        share("###hardness", "app.paint.hardness", o.hardness);
        share("###strength", "app.paint.strength", o.strength);
        check(text(tr, "app.paint.partner"), "###partner", o.partner);
        check(text(tr, "app.paint.mirror"), "###mirror", o.mirror);
        break;
    case editor::PaintMode::fill:
        multiple("###value", "app.paint.value_times", o.value);
        break;
    case editor::PaintMode::gradient:
        multiple("###from", "app.paint.from_times", o.from_value);
        multiple("###to", "app.paint.to_times", o.to_value);
        break;
    }
    ImGui::BeginDisabled(editor.selected_piece() == nullptr);
    if (button(tr, "app.paint.clear", "###clear")) {
        editor.clear_paint();
    }
    ImGui::EndDisabled();
}

void PropertiesPanel::tool(Editor& editor, const i18n::Translator& tr) {
    ImGui::PushID("tool");
    for (const editor::ToolInfo& t : editor::tools()) {
        if (t.tool == editor.tool()) {
            heading(tr.format("app.prop.tool", {{"tool", tr.get(t.name_key)}}));
        }
    }
    editor::ToolOptions& o = editor.options();
    double value = 0.0;
    switch (editor.tool()) {
    case Tool::rectangle:
        if (length_field("###width", tr, "app.prop.width", o.rectangle_width, editor.unit, value) &&
            value > 0.0) {
            o.rectangle_width = value;
        }
        if (length_field("###height", tr, "app.prop.height", o.rectangle_height, editor.unit,
                         value) &&
            value > 0.0) {
            o.rectangle_height = value;
        }
        break;
    case Tool::circle:
        if (length_field("###radius", tr, "app.prop.radius", o.circle_radius, editor.unit, value) &&
            value > 0.0) {
            o.circle_radius = value;
        }
        break;
    case Tool::dart:
        if (length_field("###dart_width", tr, "app.prop.width", o.dart_width, editor.unit, value) &&
            value > 0.0) {
            o.dart_width = value;
        }
        break;
    case Tool::slash: {
        const auto opening = [&](const char* id, const char* key, double& mm) {
            if (length_field(id, tr, key, mm, editor.unit, value) && value >= 0.0) {
                mm = value;
            }
        };
        opening("###open_from", "app.draft.open_from", o.open_from);
        opening("###open_to", "app.draft.open_to", o.open_to);
        count_field(text(tr, "app.draft.cuts"), "###cuts", o.cuts);
        wrapped(text(tr, "app.draft.cuts_help"));
        break;
    }
    case Tool::pleat:
        choice(std::array{std::pair{std::string("knife"), "app.pleat.knife"},
                          std::pair{std::string("box"), "app.pleat.box"},
                          std::pair{std::string("inverted"), "app.pleat.inverted"},
                          std::pair{std::string("tuck"), "app.pleat.tuck"}},
               o.pleat_kind, tr);
        count_field(text(tr, "app.pleat.count"), "###pleats", o.pleats);
        if (length_field("###depth", tr, "app.pleat.depth", o.pleat_depth, editor.unit, value) &&
            value > 0.0) {
            o.pleat_depth = value;
        }
        if (length_field("###spacing", tr, "app.pleat.spacing", o.pleat_spacing, editor.unit,
                         value) &&
            value > 0.0) {
            o.pleat_spacing = value;
        }
        if (o.pleat_kind == "knife") {
            check(text(tr, "app.pleat.turned"), "###turned", o.pleats_turned);
        }
        break;
    case Tool::notch:
        wrapped(text(tr, "app.prop.notch_shape"));
        choice(std::array{std::pair{pattern::NotchKind::slit, "app.notch.slit"},
                          std::pair{pattern::NotchKind::v, "app.notch.v"}},
               o.notch_kind, tr);
        break;
    case Tool::internal_line:
        wrapped(text(tr, "app.prop.line_kind"));
        choice(std::array{std::pair{pattern::PathKind::mark, "app.line.mark"},
                          std::pair{pattern::PathKind::fold, "app.line.fold"},
                          std::pair{pattern::PathKind::pleat, "app.line.pleat"},
                          std::pair{pattern::PathKind::placement, "app.line.placement"},
                          std::pair{pattern::PathKind::region, "app.line.region"}},
               o.line_kind, tr);
        break;
    case Tool::internal_point:
        wrapped(text(tr, "app.prop.point_kind"));
        choice(std::array{std::pair{pattern::PointKind::drill, "app.point.drill"},
                          std::pair{pattern::PointKind::mark, "app.point.mark"}},
               o.point_kind, tr);
        break;
    case Tool::mirror:
        check(text(tr, "app.prop.mirror_linked"), "###linked", o.mirror_linked);
        break;
    case Tool::sew:
        sew_draft(editor, tr);
        break;
    case Tool::paint:
        paint(editor, tr);
        break;
    case Tool::select:
    case Tool::polygon:
    case Tool::add_point:
    case Tool::grainline:
    case Tool::hole:
    case Tool::fold:
    case Tool::tape:
        break;
    }

    heading(text(tr, "app.view.snap"));
    editor::SnapOptions& snap = editor.snapping();
    check(text(tr, "app.snap.points"), "###points", snap.points);
    check(text(tr, "app.snap.edges"), "###edges", snap.edges);
    check(text(tr, "app.snap.grid"), "###grid", snap.grid);
    check(text(tr, "app.snap.angle"), "###angle", snap.angle);
    if (length_field("###grid_size", tr, "app.prop.grid_size", snap.grid_mm, editor.unit, value) &&
        value > 0.0) {
        snap.grid_mm = value;
    }

    heading(text(tr, "app.view.units"));
    choice(std::array{std::pair{Unit::mm, "app.units.mm"}, std::pair{Unit::cm, "app.units.cm"},
                      std::pair{Unit::inch, "app.units.inch"}},
           editor.unit, tr);
    ImGui::PopID();
}

} // namespace fuail::app
