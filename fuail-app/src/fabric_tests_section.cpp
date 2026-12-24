#include "fabric_tests_section.hpp"

#include "editor/fabrics.hpp"
#include "widgets.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <imgui.h>
#include <string_view>
#include <utility>

namespace fuail::app {

namespace {

std::string text(const i18n::Translator& tr, std::string_view key) {
    return std::string(tr.get(key));
}

std::string reading_label(const i18n::Translator& tr, std::string_view key) {
    return text(tr, std::string("fabric.reading.").append(key));
}

// The value to one decimal place, as a ruler is read.
std::string one_decimal(double value) {
    return editor::format_value(std::round(value * 10.0) / 10.0);
}

// A message about readings or values, whose arguments name them by key.
std::string explain(const i18n::Translator& tr, Message message) {
    for (auto& [name, value] : message.args) {
        if (name == "reading") {
            value = reading_label(tr, value);
        } else if (name == "parameter") {
            value = text(tr, std::string("fabric.param.").append(value));
        }
    }
    return tr.format(message);
}

// The cloth of a virtual test: a strip from its side, the drape from above.
void picture(const editor::SwatchRun::Result& r) {
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = std::min(width * 0.6F, 14.0F * ImGui::GetFontSize());
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width, height});
    if (r.positions.empty()) {
        return;
    }
    const auto flat = [&](const sim::Vec3f& p) {
        return r.plan.setup.kind == sim::SwatchKind::drape ? ImVec2{p.x, p.z} : ImVec2{p.x, -p.y};
    };
    ImVec2 lo{FLT_MAX, FLT_MAX};
    ImVec2 hi{-FLT_MAX, -FLT_MAX};
    for (const sim::Vec3f& p : r.positions) {
        const ImVec2 q = flat(p);
        lo = {std::min(lo.x, q.x), std::min(lo.y, q.y)};
        hi = {std::max(hi.x, q.x), std::max(hi.y, q.y)};
    }
    const float scale = 0.94F * std::min(width / std::max(hi.x - lo.x, 1e-3F),
                                         height / std::max(hi.y - lo.y, 1e-3F));
    const auto at = [&](std::uint32_t v) {
        const ImVec2 q = flat(r.positions[v]);
        return ImVec2{corner.x + 0.5F * width + scale * (q.x - 0.5F * (lo.x + hi.x)),
                      corner.y + 0.5F * height + scale * (q.y - 0.5F * (lo.y + hi.y))};
    };
    ImDrawList* const draw = ImGui::GetWindowDrawList();
    const ImU32 colour = ImGui::GetColorU32(ImGuiCol_Text, 0.55F);
    for (const auto& t : r.triangles) {
        draw->AddTriangle(at(t[0]), at(t[1]), at(t[2]), colour);
    }
}

} // namespace

void FabricTestsSection::draw(editor::Editor& editor, const i18n::Translator& tr,
                              const pattern::ProjectFabric& fabric) {
    if (fabric_ != fabric.id) {
        run_.stop();
        run_.start(fabric.fabric.parameters, {});
        fields_ = {};
        swatch_ = {};
        const std::string date = editor::today();
        date_ = {};
        std::memcpy(date_.data(), date.data(), std::min(date.size(), date_.size() - 1));
        measured_ = refused_ = false;
        fabric_ = fabric.id;
    }
    ImGui::PushID("tests");
    ImGui::Spacing();
    if (ImGui::CollapsingHeader((text(tr, "app.fabric.measure.heading") + "###measure").c_str())) {
        wrapped(text(tr, "app.fabric.measure.intro"));
        readings(tr);
        apply(editor, tr, fabric);
    }
    if (ImGui::CollapsingHeader((text(tr, "app.fabric.test.heading") + "###virtual").c_str())) {
        virtual_tests(tr, fabric);
    }
    ImGui::PopID();
}

void FabricTestsSection::readings(const i18n::Translator& tr) {
    // The instructions stand above the first reading of each test.
    constexpr std::array<std::pair<std::string_view, const char*>, 5> guides{{
        {"swatch_width_mm", "app.fabric.measure.weigh"},
        {"thickness_mm", "app.fabric.measure.thickness"},
        {"overhang_warp_mm", "app.fabric.measure.cantilever"},
        {"strip_width_mm", "app.fabric.measure.hang"},
        {"slide_body_deg", "app.fabric.measure.tilt"},
    }};
    const auto table = fabric::reading_table();
    static_assert(readings_count == 17);
    for (std::size_t i = 0; i < table.size(); ++i) {
        const fabric::ReadingInfo& r = table[i];
        for (const auto& [first, guide] : guides) {
            if (first == r.key) {
                ImGui::Spacing();
                wrapped(text(tr, guide));
            }
        }
        wrapped(tr.format("app.fabric.measure.reading",
                          {{"label", reading_label(tr, r.key)}, {"unit", r.unit}}));
        ImGui::PushID(r.key);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputText("###reading", fields_[i].data(), fields_[i].size(),
                             ImGuiInputTextFlags_CharsDecimal)) {
            measured_ = refused_ = false;
        }
        if (fields_[i].front() != '\0' && !parse_number(fields_[i].data())) {
            problem(tr.format("app.status.problem",
                              {{"message", text(tr, "app.fabric.measure.not_number")}}));
        }
        ImGui::PopID();
    }
}

std::optional<fabric::Readings> FabricTestsSection::typed() const {
    fabric::Readings out;
    const auto table = fabric::reading_table();
    for (std::size_t i = 0; i < table.size(); ++i) {
        if (fields_[i].front() != '\0') {
            const std::optional<double> value = parse_number(fields_[i].data());
            if (!value) {
                return std::nullopt;
            }
            out.*table[i].value = value;
        }
    }
    return out;
}

void FabricTestsSection::apply(editor::Editor& editor, const i18n::Translator& tr,
                               const pattern::ProjectFabric& fabric) {
    ImGui::Spacing();
    wrapped(text(tr, "app.fabric.measure.swatch"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("###swatch", swatch_.data(), swatch_.size());
    wrapped(text(tr, "app.fabric.measure.date"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("###date", date_.data(), date_.size());

    const std::optional<fabric::Readings> readings = typed();
    if (measured_) {
        wrapped(text(tr, "app.fabric.measure.done"));
        return;
    }
    if (!readings || *readings == fabric::Readings{}) {
        return; // a field above says what is wrong, or nothing is typed yet
    }
    if (fabric::needs_weighing(fabric.fabric, *readings)) {
        wrapped(text(tr, "fabric.measure.error.weigh_first"));
        return;
    }
    Message error;
    const std::optional<fabric::Measured> measured =
        fabric::measure(fabric.fabric.parameters, *readings, error);
    if (!measured) {
        problem(tr.format("app.status.problem", {{"message", explain(tr, error)}}));
        return;
    }
    ImGui::Spacing();
    wrapped(text(tr, "app.fabric.measure.results"));
    for (const editor::FabricField& field : editor::fabric_fields()) {
        if (std::find(measured->keys.begin(), measured->keys.end(), field.key) ==
            measured->keys.end()) {
            continue;
        }
        const std::optional<double> before = editor::field_value(fabric.fabric.parameters, field);
        const auto shown = [](double v) {
            // Three significant figures: no table-top test gives more.
            const double unit = v > 0.0 ? std::pow(10.0, std::floor(std::log10(v)) - 2.0) : 1.0;
            return editor::format_value(std::round(v / unit) * unit);
        };
        const std::string after =
            shown(editor::field_value(measured->parameters, field).value_or(0.0));
        const std::string label = text(tr, editor::label_key(field));
        wrapped(before ? tr.format("app.fabric.measure.change", {{"label", label},
                                                                 {"before", shown(*before)},
                                                                 {"after", after},
                                                                 {"unit", field.unit}})
                       : tr.format("app.fabric.measure.new",
                                   {{"label", label}, {"after", after}, {"unit", field.unit}}));
    }
    const bool named = swatch_.front() != '\0';
    if (!named) {
        wrapped(text(tr, "app.fabric.measure.name_swatch"));
    }
    ImGui::BeginDisabled(!named);
    if (ImGui::Button((text(tr, "app.fabric.measure.action") + "###apply").c_str())) {
        measured_ = editor.measure_fabric(fabric.id, date_.data(), swatch_.data(), *readings);
        refused_ = !measured_;
    }
    ImGui::EndDisabled();
    if (refused_ && editor.status()) {
        problem(tr.format("app.status.problem", {{"message", explain(tr, *editor.status())}}));
    }
}

void FabricTestsSection::virtual_tests(const i18n::Translator& tr,
                                       const pattern::ProjectFabric& fabric) {
    wrapped(text(tr, "app.fabric.test.intro"));
    if (run_.running()) {
        if (ImGui::Button((text(tr, "app.fabric.test.stop") + "###run").c_str())) {
            run_.stop();
        }
    } else if (ImGui::Button((text(tr, "app.fabric.test.run") + "###run").c_str())) {
        run_.start(fabric.fabric.parameters,
                   editor::plan_swatches(typed().value_or(fabric::Readings{})));
    }
    const std::vector<editor::SwatchRun::Result> results = run_.results();
    if (!results.empty() && run_.fabric() != fabric.fabric.parameters) {
        problem(text(tr, "app.fabric.test.stale"));
    }
    for (const editor::SwatchRun::Result& r : results) {
        ImGui::Spacing();
        ImGui::Separator();
        wrapped(text(tr, r.plan.label_key));
        if (!r.started) {
            wrapped(
                text(tr, run_.running() ? "app.fabric.test.waiting" : "app.fabric.test.stopped"));
            continue;
        }
        if (r.state == sim::SwatchState::running) {
            wrapped(run_.running() ? tr.format("app.fabric.test.running",
                                               {{"seconds", one_decimal(r.simulated_s)}})
                                   : text(tr, "app.fabric.test.stopped"));
        } else if (r.plan.setup.kind == sim::SwatchKind::drape) {
            wrapped(tr.format("app.fabric.test.drape_result",
                              {{"percent", editor::format_value(std::round(r.reading))}}));
        } else if (r.plan.read) {
            wrapped(tr.format("app.fabric.test.both", {{"simulated", one_decimal(r.reading)},
                                                       {"read", one_decimal(*r.plan.read)}}));
        } else {
            wrapped(
                tr.format("app.fabric.test.simulated", {{"simulated", one_decimal(r.reading)}}));
        }
        if (r.state == sim::SwatchState::unsettled) {
            problem(text(tr, "app.fabric.test.unsettled"));
        }
        picture(r);
    }
}

} // namespace fuail::app
