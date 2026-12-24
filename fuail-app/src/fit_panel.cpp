#include "fit_panel.hpp"

#include "widgets.hpp"

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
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

// A length to the millimetre: the cloth is not read more finely than that.
std::string length_text(double mm, editor::Unit unit) {
    const double whole = std::round(mm) + 0.0; // no "-0"
    return std::format("{:.{}f}", editor::to_unit(whole, unit), editor::unit_decimals(unit) - 1);
}

// The finding's own words, its lengths in the unit shown.
std::string words(const fit::Finding& finding, const i18n::Translator& tr, editor::Unit unit) {
    Message message = finding.text;
    for (auto& [name, value] : message.args) {
        if (name == "mm" || name == "more") {
            value = length_text(std::strtod(value.c_str(), nullptr), unit);
        }
    }
    message.args.emplace_back("unit", tr.get(editor::unit_symbol_key(unit)));
    return tr.format(message);
}

} // namespace

void FitPanel::update(const editor::Editor& editor, const GarmentPanel& garment) {
    reader_.update(garment.drape(), editor.project().scene.body, shown_, ImGui::GetTime());
}

void FitPanel::draw(const editor::Editor& editor, const i18n::Translator& tr,
                    GarmentPanel& garment) {
    shown_ = true;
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
        std::string names;
        for (const Uuid& id : f.pieces) {
            if (const pattern::Piece* piece = pattern::find_piece(editor.project(), id)) {
                names += (names.empty() ? "" : ", ") + piece->name;
            }
        }
        const std::string lines = tr.format(f.side.empty() ? "app.fit.at" : "app.fit.at_side",
                                            {{"number", std::to_string(i + 1)},
                                             {"place", tr.get(f.place)},
                                             {"side", f.side.empty() ? "" : tr.get(f.side)}}) +
                                  "\n" + words(f, tr, editor.unit) + "\n" +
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

void FitPanel::ease(const editor::Editor& editor, const i18n::Translator& tr,
                    const fit::Report& report) {
    if (report.ease.empty()) {
        return; // an imported body has no measurements
    }
    heading(text(tr, "app.fit.ease_heading"));
    const auto length = [&](double mm) { return length_text(mm, editor.unit); };
    for (const fit::Ease& e : report.ease) {
        wrapped(tr.format(e.side != 0 ? "app.fit.ease_side" : "app.fit.ease_fact",
                          {{"place", tr.get("fit.place." + e.tape)},
                           {"side", tr.get(e.side > 0 ? "fit.side.left" : "fit.side.right")},
                           {"body", length(e.body_mm)},
                           {"garment", length(e.garment_mm)},
                           {"spare", length(e.ease_mm())},
                           {"unit", tr.get(editor::unit_symbol_key(editor.unit))}}));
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
