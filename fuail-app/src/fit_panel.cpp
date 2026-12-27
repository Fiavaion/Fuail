#include "fit_panel.hpp"

#include "widgets.hpp"

#include <fuail/core/alterations.hpp>
#include <fuail/core/fit_words.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/tutor.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fuail::app {

namespace {

using editor::Vec3d;

std::string text(const i18n::Translator& tr, const std::string& key) {
    return std::string(tr.get(key));
}

fit::LengthUnit length_unit(const i18n::Translator& tr, editor::Unit unit) {
    return {std::string(tr.get(editor::unit_symbol_key(unit))), editor::to_unit(1.0, unit),
            editor::unit_decimals(unit) - 1};
}

} // namespace

void FitPanel::update(const editor::Editor& editor, const GarmentPanel& garment) {
    reader_.update(garment.drape(), editor.project().scene.body, shown_, ImGui::GetTime());
    tutor_.update();
}

void FitPanel::draw(editor::Editor& editor, const i18n::Translator& tr, GarmentPanel& garment,
                    const std::optional<AiEndpoint>& ai) {
    shown_ = true;
    if (project_ != editor.project_number()) {
        project_ = editor.project_number();
        tutor_.stop(); // it was about another garment
        thoughts_.fill('\0');
    }
    if (reader_.report() == nullptr || !garment.drape().stats()) {
        tutor_.preview(std::nullopt); // there is nothing here to put it away with
    }
    wrapped(text(tr, "app.fit.intro"));
    if (!garment.drape().stats()) {
        wrapped(text(tr, "app.fit.not_draped"));
        return;
    }
    const fit::Report* report = reader_.report();
    if (report == nullptr) {
        wrapped(text(tr, "app.fit.reading"));
        return;
    }
    if (!reader_.at_rest()) {
        wrapped(text(tr, "app.fit.moving"));
    }
    findings(editor, tr, garment, *report);
    heading(text(tr, "app.tutor.heading"));
    if (ai) {
        tutor(editor, tr, *ai);
    } else {
        wrapped(text(tr, "app.tutor.none"));
    }
    ease(editor, tr, *report);
}

void FitPanel::findings(const editor::Editor& editor, const i18n::Translator& tr,
                        GarmentPanel& garment, const fit::Report& report) {
    heading(text(tr, "app.fit.findings"));
    if (report.findings.empty()) {
        // Without the body's measurements, nothing was said about room at them.
        wrapped(text(tr, report.ease.empty() ? "app.fit.none_no_ease" : "app.fit.none"));
        return;
    }
    for (std::size_t i = 0; i < report.findings.size(); ++i) {
        const fit::Finding& f = report.findings[i];
        const std::string names = fit::piece_names(editor.project(), f.pieces);
        const std::string lines = tr.format("app.fit.at", {{"number", std::to_string(i + 1)},
                                                           {"place", fit::where(f, tr)}}) +
                                  "\n" + fit::words(f, tr, length_unit(tr, editor.unit)) + "\n" +
                                  tr.format("app.fit.pieces", {{"names", names}});
        // One item for all its lines, so that one key or click chooses it.
        const float pad = 0.3F * ImGui::GetFontSize();
        const float width = ImGui::GetContentRegionAvail().x;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float height =
            ImGui::CalcTextSize(lines.c_str(), nullptr, false, width - 2.0F * pad).y;
        const bool chosen = reader_.chosen() == i;
        if (ImGui::Selectable(("###finding" + std::to_string(i)).c_str(), chosen, 0,
                              {width, height + 2.0F * pad})) {
            if (chosen) {
                reader_.choose(std::nullopt);
            } else {
                reader_.choose(i);
                garment.turn_view(
                    editor::turn_to_face(f, garment.drape(), garment.camera().forward()));
            }
        }
        ImGui::GetWindowDrawList()->AddText(nullptr, 0.0F, {at.x + pad, at.y + pad},
                                            ImGui::GetColorU32(ImGuiCol_Text), lines.c_str(),
                                            nullptr, width - 2.0F * pad);
    }
}

void FitPanel::tutor(editor::Editor& editor, const i18n::Translator& tr, const AiEndpoint& ai) {
    if (tutor_.asking()) {
        wrapped(tr.format("app.tutor.asking",
                          {{"seconds", std::to_string(static_cast<int>(tutor_.waited_s()))}}));
        if (ImGui::Button((text(tr, "app.tutor.stop") + "###tutor_stop").c_str())) {
            tutor_.stop();
        }
        return;
    }
    if (tutor_.answer() != nullptr) {
        answer(editor, tr, ai);
    } else if (reader_.report()->findings.empty()) {
        wrapped(text(tr, "app.tutor.nothing"));
        return;
    } else {
        wrapped(text(tr, "app.tutor.intro"));
    }
    if (tutor_.error()) {
        problem(tr.format(*tutor_.error()));
    }
    if (!reader_.at_rest()) {
        wrapped(text(tr, "app.tutor.wait"));
        return;
    }
    if (reader_.report()->findings.empty()) {
        return;
    }
    if (ai.ask_first && tutor_.answer() == nullptr) {
        wrapped(text(tr, "app.tutor.ask_first"));
        ImGui::InputTextMultiline("###tutor_thoughts", thoughts_.data(), thoughts_.size(),
                                  {-FLT_MIN, 4.5F * ImGui::GetFontSize()},
                                  ImGuiInputTextFlags_WordWrap);
        wrapped(text(tr, "app.tutor.private"));
    }
    if (wrapping_button(
            text(tr, tutor_.answer() == nullptr ? "app.tutor.ask" : "app.tutor.ask_again") +
            "###tutor_ask")) {
        tutor_.ask(editor.project(), *reader_.report(), reader_.body(), tr,
                   length_unit(tr, editor.unit), ai);
    }
}

void FitPanel::answer(editor::Editor& editor, const i18n::Translator& tr, const AiEndpoint& ai) {
    const tutor::Answer& said = *tutor_.answer();
    wrapped(tr.format("app.tutor.from_model", {{"model", ai.model}}));
    if (thoughts_.front() != '\0') {
        wrapped(tr.format("app.tutor.you_said", {{"text", thoughts_.data()}}));
    }
    const auto about = [&](const std::vector<std::size_t>& findings) {
        std::string list;
        for (const std::size_t f : findings) {
            list +=
                (list.empty() ? "" : "; ") +
                tr.format("app.fit.at", {{"number", std::to_string(f + 1)},
                                         {"place", fit::where(tutor_.report().findings[f], tr)}});
        }
        return tr.format("app.tutor.about", {{"findings", list}});
    };
    const auto statements = [&](const char* title, const std::vector<tutor::Statement>& list) {
        if (!list.empty()) {
            heading(text(tr, title));
        }
        for (const tutor::Statement& s : list) {
            wrapped(s.text + "\n" + about(s.findings));
            ImGui::Spacing();
        }
    };
    statements("app.tutor.together", said.together);
    statements("app.tutor.causes", said.causes);
    if (said.dropped > 0) {
        wrapped(tr.format("app.tutor.dropped", {{"count", std::to_string(said.dropped)}}));
    }
    if (said.choices.empty()) {
        return;
    }
    heading(text(tr, "app.tutor.try"));
    const bool fits = tutor_.fits(editor.project());
    if (!fits) {
        wrapped(text(tr, "app.tutor.changed"));
    }
    for (const tutor::Choice& c : said.choices) {
        const fit::Alteration& a = tutor_.alterations()[c.alteration];
        ImGui::PushID(static_cast<int>(c.alteration));
        ImGui::Spacing();
        wrapped(fit::words(a, tutor_.project(), tr, length_unit(tr, editor.unit)));
        wrapped((c.reason.empty() ? std::string() : c.reason + "\n") + about(a.findings));
        if (fits && !a.steps.empty()) {
            bool looking = tutor_.previewed() == c.alteration;
            const bool was = looking;
            check(text(tr, "app.tutor.preview"), "###preview", looking);
            if (looking != was) {
                tutor_.preview(looking ? std::optional(c.alteration) : std::nullopt);
            }
            if (wrapping_button(text(tr, "app.tutor.make") + "###make")) {
                editor.alter(a);
            }
        }
        ImGui::PopID();
    }
    ImGui::Separator();
}

void FitPanel::ease(const editor::Editor& editor, const i18n::Translator& tr,
                    const fit::Report& report) {
    if (report.ease.empty()) {
        return; // an imported body has no measurements
    }
    heading(text(tr, "app.fit.ease_heading"));
    const fit::LengthUnit unit = length_unit(tr, editor.unit);
    const auto length = [&](double mm) { return fit::length_words(mm, unit); };
    for (const fit::Ease& e : report.ease) {
        wrapped(tr.format(e.side != 0 ? "app.fit.ease_side" : "app.fit.ease_fact",
                          {{"place", tr.get("fit.place." + e.tape)},
                           {"side", tr.get(e.side > 0 ? "fit.side.left" : "fit.side.right")},
                           {"body", length(e.body_mm)},
                           {"garment", length(e.garment_mm)},
                           {"spare", length(e.ease_mm())},
                           {"unit", unit.symbol}}));
    }
}

void FitPanel::draw_mark(const GarmentPanel& garment) const {
    const fit::Finding* finding = marked(garment);
    const std::array<float, 4> rect = garment.view_rect();
    if (finding == nullptr || rect[2] <= 0.0F || rect[3] <= 0.0F) {
        return;
    }
    const editor::Drape& drape = garment.drape();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect({rect[0], rect[1]}, {rect[0] + rect[2], rect[1] + rect[3]}, true);
    const ImDrawFlags flags = dl->Flags;
    dl->Flags = ImDrawFlags_None; // smoothed edges would show between the triangles
    const Vec3d eye = garment.eye();
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> edges; // of the side in view
    for (const std::uint32_t t : finding->triangles) {
        const std::array<std::uint32_t, 3>& tri = drape.triangles()[t];
        std::array<Vec3d, 3> p{};
        std::array<ImVec2, 3> at{};
        bool in_view = true;
        for (std::size_t c = 0; c < 3; ++c) {
            const sim::Vec3f& x = drape.positions()[tri[c]];
            p[c] = {x.x, x.y, x.z};
            const auto s = garment.to_screen(p[c]);
            in_view = in_view && s;
            at[c] = s ? ImVec2((*s)[0], (*s)[1]) : ImVec2();
        }
        const Vec3d u{p[1].x - p[0].x, p[1].y - p[0].y, p[1].z - p[0].z};
        const Vec3d v{p[2].x - p[0].x, p[2].y - p[0].y, p[2].z - p[0].z};
        const Vec3d n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
        const Vec3d to_eye{eye.x - p[0].x, eye.y - p[0].y, eye.z - p[0].z};
        if (!in_view || n.x * to_eye.x + n.y * to_eye.y + n.z * to_eye.z <= 0.0) {
            continue;
        }
        dl->AddTriangleFilled(at[0], at[1], at[2], mark_fill);
        for (std::size_t c = 0; c < 3; ++c) {
            ++edges[std::minmax(tri[c], tri[(c + 1) % 3])];
        }
    }
    dl->Flags = flags;
    const float unit = ImGui::GetFontSize() / 16.0F;
    for (const auto [width, colour] :
         {std::pair{4.5F * unit, mark_ring}, std::pair{2.0F * unit, mark_line}}) {
        for (const auto& [e, count] : edges) {
            if (count != 1) {
                continue;
            }
            const sim::Vec3f& a = drape.positions()[e.first];
            const sim::Vec3f& b = drape.positions()[e.second];
            const auto pa = garment.to_screen({a.x, a.y, a.z});
            const auto pb = garment.to_screen({b.x, b.y, b.z});
            if (pa && pb) {
                dl->AddLine({(*pa)[0], (*pa)[1]}, {(*pb)[0], (*pb)[1]}, colour, width);
            }
        }
    }
    dl->PopClipRect();
}

} // namespace fuail::app
