#include "fabric_photo_dialog.hpp"

#include "dialog_parts.hpp"
#include "editor/fabrics.hpp"
#include "editor/project_file.hpp"
#include "editor/swatches.hpp"
#include "image_import.hpp"

#include <fuail/core/pattern_pdf.hpp>
#include <fuail/render/scene.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <tuple>
#include <utility>

namespace fuail::app {

namespace {

using editor::three_figures;
using editor::Vec2;

constexpr const char* dialog_id = "###fabric_photo";

Vec2 picture_size(const digitise::FlatPicture& flat) {
    return flat.mm_per_pixel *
           Vec2{static_cast<double>(flat.image.width), static_cast<double>(flat.image.height)};
}

std::string one_decimal(double v) {
    return editor::format_value(std::round(v * 10.0) / 10.0);
}

bool number_input(const std::string& name, const char* id, const std::string& unit, double& value,
                  const char* format = "%.1f") {
    wrapped(name + " (" + unit + ")");
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool changed = ImGui::InputDouble(id, &value, 0.0, 0.0, format);
    value = std::max(value, 0.0);
    return changed;
}

ImVec2 to_im(Vec2 p) {
    return {static_cast<float>(p.x), static_cast<float>(p.y)};
}

// Part of the window to draw in, with paper behind it.
struct Canvas {
    Canvas(ImVec2 corner, ImVec2 size, Vec2 low, Vec2 high) : list(ImGui::GetWindowDrawList()) {
        view.set_canvas({corner.x, corner.y}, {size.x, size.y});
        view.fit(low, high, 0.0);
        const ImVec2 far(corner.x + size.x, corner.y + size.y);
        list->PushClipRect(corner, far, true);
        list->AddRectFilled(corner, far, paper_colour);
    }
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;
    Canvas(Canvas&&) = delete;
    Canvas& operator=(Canvas&&) = delete;
    ~Canvas() { list->PopClipRect(); }

    [[nodiscard]] ImVec2 at(Vec2 p) const { return to_im(view.to_screen(p)); }
    void picture(const wgpu::TextureView& texture, Vec2 size) const {
        const auto id = reinterpret_cast<std::uintptr_t>(texture.Get());
        list->AddImage(ImTextureRef(static_cast<ImTextureID>(id)), at({0.0, size.y}),
                       at({size.x, 0.0}));
    }
    // A light ring round a dark line reads on any cloth.
    void line(const std::vector<ImVec2>& points, ImDrawFlags flags) const {
        const float width = ImGui::GetFontSize() / 7.0F;
        for (const auto& [colour, wide] : {std::pair{IM_COL32_WHITE, 2.2F}, {point_colour, 1.0F}}) {
            list->AddPolyline(points.data(), static_cast<int>(points.size()), colour, wide * width,
                              flags);
        }
    }

    editor::View view;
    ImDrawList* list;
};

} // namespace

FabricPhotoDialog::~FabricPhotoDialog() {
    stop_ = true; // and the futures wait
}

void FabricPhotoDialog::open(const pattern::ProjectFabric& fabric) {
    if (fabric_ != fabric.id) {
        weight_g_ = 0.0;
        swatch_ = {};
        found_.reset();
    }
    fabric_ = fabric.id;
    cloth_ = fabric.fabric.parameters;
    thickness_mm_ = cloth_.thickness_mm;
    const std::string date = editor::today();
    date_ = {};
    std::memcpy(date_.data(), date.data(), std::min(date.size(), date_.size() - 1));
    template_saved_.reset();
    template_error_.reset();
    error_.reset();
    forget_picture();
    open_ = focus_ = true;
}

void FabricPhotoDialog::forget_result() {
    found_.reset();
    if (working()) {
        stale_ = true;
        stop_ = true;
    }
}

void FabricPhotoDialog::forget_picture() {
    forget_result();
    flat_.reset();
    placed_ = {};
    texture_ = nullptr;
}

void FabricPhotoDialog::collect(const render::Gpu& gpu) {
    const auto ready = [](const auto& job) {
        return job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    };
    const bool shown = ImGui::IsPopupOpen(dialog_id);
    if (ready(reading_)) {
        Read read = reading_.get();
        if (shown && !std::exchange(stale_, false)) {
            if (read.flat) {
                flat_ = std::move(read.flat);
                texture_ = render::image_view(gpu, flat_->image, false);
                placed_ = {};
                ends_ = {};
                next_end_ = 0;
            } else {
                error_ = read.error;
            }
        }
    }
    if (ready(finding_)) {
        Found found = finding_.get();
        if (shown && !std::exchange(stale_, false)) {
            if (found.bending) {
                found_ = std::move(found);
            } else {
                error_ = found.error;
            }
        }
    }
    if (!shown) {
        forget_picture();
    }
}

void FabricPhotoDialog::draw(const render::Gpu& gpu, editor::Editor& editor,
                             const i18n::Translator& tr) {
    if (open_) {
        ImGui::OpenPopup(dialog_id);
    }
    collect(gpu);
    open_ = false;
    if (!begin_dialog(tr, "app.fabric.photo.title", dialog_id)) {
        return;
    }
    prepare(editor, tr);
    photo(editor, tr);
    if (flat_) {
        mark(tr);
        estimate(tr);
    }
    if (error_) {
        problem(tr.format("app.status.problem", {{"message", tr.format(*error_)}}));
    }
    const bool done = found_ && results(editor, tr);
    end_dialog(tr, done);
}

void FabricPhotoDialog::prepare(const editor::Editor& editor, const i18n::Translator& tr) {
    wrapped(text(tr, "app.fabric.photo.steps"));
    wrapped(text(tr, "app.fabric.photo.scope"));
    if (ImGui::TreeNode(label(tr, "app.fabric.photo.template_save", "###template").c_str())) {
        wrapped(text(tr, "app.fabric.photo.template_path"));
        const bool entered =
            path_input("###template_path", template_path_, text(tr, "app.file.browse"),
                       {.kind = Browse::save_file,
                        .title = text(tr, "app.fabric.photo.template_save"),
                        .type_name = text(tr, "app.export.type"),
                        .extension = "pdf"},
                       ImGuiInputTextFlags_EnterReturnsTrue);
        const bool pressed =
            ImGui::Button(label(tr, "app.fabric.photo.template_save", "###save").c_str());
        if ((entered || pressed) && template_path_.front() != '\0') {
            const std::string path = path_with(template_path_, "pdf");
            const std::string name = text(tr, "assist.template.name");
            Message error;
            const std::optional<io::PatternPdf> pdf = io::export_pattern_pdf(
                assist::swatch_template(name), {.title = name, .language = tr.language()}, error);
            template_error_ = pdf ? editor::write_file(path, pdf->bytes) : std::optional(error);
            template_saved_.reset();
            if (!template_error_) {
                template_saved_ = Message{"app.fabric.photo.template_saved", {{"path", path}}};
            }
        }
        if (template_error_) {
            problem(tr.format("app.status.problem", {{"message", tr.format(*template_error_)}}));
        }
        if (template_saved_) {
            wrapped(tr.format(*template_saved_));
        }
        ImGui::TreePop();
    }
    ImGui::Separator();
    if (focus_) {
        ImGui::SetKeyboardFocusHere();
        focus_ = false;
    }
    bool changed = number_input(text(tr, "app.fabric.photo.weight"), "###weight",
                                text(tr, "app.unit.g"), weight_g_, "%.2f");
    changed |= number_input(text(tr, "app.fabric.photo.thickness"), "###thickness",
                            text(tr, "app.unit.mm"), thickness_mm_, "%.2f");
    changed |= length_input(tr, "###diameter", "app.fabric.photo.diameter", editor.unit,
                            support_.diameter_mm);
    changed |=
        length_input(tr, "###height", "app.fabric.photo.height", editor.unit, support_.height_mm);
    if (changed) {
        forget_result();
    }
}

void FabricPhotoDialog::photo(const editor::Editor& editor, const i18n::Translator& tr) {
    double mm = line_mm_;
    if (length_input(tr, "###line", "app.photo.line", editor.unit, mm) && mm > 0.0) {
        line_mm_ = mm;
        forget_picture(); // it was flattened by the old length
    }
    item_tooltip(text(tr, "app.photo.line_help"));
    const std::vector<std::string> extensions = picture_extensions();
    wrapped(text(tr, "app.fabric.photo.path"));
    const bool entered = path_input("###path", path_, text(tr, "app.file.browse"),
                                    {.kind = Browse::open_file,
                                     .title = text(tr, "app.fabric.photo.title"),
                                     .type_name = text(tr, "app.fabric.look.picture_type"),
                                     .extension = extensions.front(),
                                     .more_extensions = {extensions.begin() + 1, extensions.end()}},
                                    ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::BeginDisabled(working());
    const bool pressed = ImGui::Button(label(tr, "app.fabric.photo.read", "###read").c_str());
    ImGui::EndDisabled();
    if ((entered || pressed) && !working() && path_.front() != '\0') {
        error_.reset();
        forget_picture();
        stale_ = false;
        read_path_ = path_.data();
        reading_ = std::async(std::launch::async, [path = read_path_, line = line_mm_] {
            Read out;
            if (const std::optional<Picture> picture = read_picture(path, out.error)) {
                out.flat = digitise::flatten_photo(picture->image, line, out.error);
            }
            return out;
        });
    }
    if (working() && stale_) {
        wrapped(text(tr, "app.fabric.photo.stopping"));
    } else if (reading_.valid()) {
        wrapped(text(tr, "app.fabric.photo.reading"));
    }
}

void FabricPhotoDialog::mark(const i18n::Translator& tr) {
    if (!flat_) {
        return;
    }
    ImGui::Separator();
    wrapped(text(tr, "app.fabric.photo.mark"));
    const Vec2 whole = picture_size(*flat_);
    const float em = ImGui::GetFontSize();
    const ImVec2 size(ImGui::GetContentRegionAvail().x,
                      std::min(24.0F * em, 0.5F * ImGui::GetMainViewport()->WorkSize.y));
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    // The fields below the picture do the same from the keyboard.
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    const bool clicked = ImGui::InvisibleButton("###picture", size);
    ImGui::PopItemFlag();
    {
        const Canvas canvas(corner, size, {}, whole);
        canvas.picture(texture_, whole);
        if (clicked) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            ends_[next_end_] = canvas.view.to_pattern({mouse.x, mouse.y});
            placed_[next_end_] = true;
            next_end_ = 1 - next_end_;
            forget_result();
        }
        if (placed_[0] && placed_[1]) {
            canvas.line({canvas.at(ends_[0]), canvas.at(ends_[1])}, ImDrawFlags_None);
        }
        for (std::size_t i = 0; i < ends_.size(); ++i) {
            if (!placed_[i]) {
                continue;
            }
            const ImVec2 p = canvas.at(ends_[i]);
            const std::string number = std::to_string(i + 1);
            const ImVec2 wide = ImGui::CalcTextSize(number.c_str());
            // The number stands beside the end, which stays in view.
            const ImVec2 beside(p.x, p.y - 1.2F * em);
            canvas.list->AddCircle(p, 0.25F * em, point_colour, 0, em / 8.0F);
            canvas.list->AddCircleFilled(beside, 0.7F * em, point_colour);
            canvas.list->AddText({beside.x - 0.5F * wide.x, beside.y - 0.5F * wide.y},
                                 IM_COL32_WHITE, number.c_str());
        }
    }
    for (std::size_t i = 0; i < ends_.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        for (const auto& [axis, id, value] :
             {std::tuple{"app.fabric.photo.across", "###across", &ends_[i].x},
              {"app.fabric.photo.up", "###up", &ends_[i].y}}) {
            const std::string name =
                tr.format("app.fabric.photo.end",
                          {{"number", std::to_string(i + 1)}, {"axis", tr.get(axis)}});
            if (number_input(name, id, text(tr, "app.unit.mm"), *value)) {
                placed_[i] = true;
                forget_result();
            }
        }
        ImGui::PopID();
    }
}

void FabricPhotoDialog::estimate(const i18n::Translator& tr) {
    if (finding_.valid() && !stale_) {
        wrapped(tr.format("app.fabric.photo.working", {{"percent", std::to_string(percent_)}}));
        if (ImGui::Button(label(tr, "app.fabric.photo.stop", "###find").c_str())) {
            stop_ = true;
        }
        return;
    }
    wrapped(text(tr, "app.fabric.photo.needs"));
    const bool can = placed_[0] && placed_[1] && weight_g_ > 0.0 && !working();
    ImGui::BeginDisabled(!can);
    if (ImGui::Button(label(tr, "app.fabric.photo.estimate", "###find").c_str()) && flat_) {
        auto photo = *flat_;
        error_.reset();
        forget_result();
        stop_ = stale_ = false;
        percent_ = 0;
        fabric::Parameters cloth = cloth_;
        cloth.density_g_m2 = assist::density_of_swatch(weight_g_);
        cloth.thickness_mm = thickness_mm_;
        finding_ = std::async(std::launch::async, [this, cloth, flat = std::move(photo),
                                                   ends = ends_, support = support_] {
            Found out;
            out.swatch = assist::find_swatch(flat, ends, support, out.error);
            if (out.swatch) {
                out.bending = assist::estimate_bending(
                    *out.swatch, cloth, out.error,
                    [this](double share) { percent_ = static_cast<int>(100.0 * share); }, &stop_);
            }
            return out;
        });
    }
    ImGui::EndDisabled();
}

void FabricPhotoDialog::compare() const {
    if (!flat_ || !found_ || !found_->swatch || !found_->bending) {
        return;
    }
    const assist::DrapedSwatch& swatch = *found_->swatch;
    const assist::BendingEstimate& bending = *found_->bending;
    const float em = ImGui::GetFontSize();
    const float gap = 0.5F * em;
    const float side = std::min(0.5F * (ImGui::GetContentRegionAvail().x - gap),
                                0.45F * ImGui::GetMainViewport()->WorkSize.y);
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::Dummy({2.0F * side + gap, side});
    // Both stand the same way up and at the same scale.
    constexpr double room = 175.0; // mm each way
    {
        const Canvas canvas(corner, {side, side}, swatch.middle - Vec2{room, room},
                            swatch.middle + Vec2{room, room});
        canvas.picture(texture_, picture_size(*flat_));
        std::vector<ImVec2> points;
        for (std::size_t d = 0; d < bending.outline.size(); ++d) {
            const double angle = static_cast<double>(d) * 3.14159265358979 / 180.0;
            points.push_back(canvas.at(assist::on_picture(
                swatch, bending.outline[d] * Vec2{std::cos(angle), std::sin(angle)})));
        }
        canvas.line(points, ImDrawFlags_Closed);
    }
    const Canvas canvas({corner.x + side + gap, corner.y}, {side, side}, {-room, -room},
                        {room, room});
    const auto turned = [&](const sim::Vec3f& p) {
        const Vec2 flat{p.x * 1e3, -p.z * 1e3};
        return canvas.at(flat.x * swatch.warp + flat.y * Vec2{-swatch.warp.y, swatch.warp.x});
    };
    for (const std::array<std::uint32_t, 3>& t : bending.triangles) {
        const sim::Vec3f& a = bending.positions[t[0]];
        const sim::Vec3f& b = bending.positions[t[1]];
        const sim::Vec3f& c = bending.positions[t[2]];
        // Shaded by how it is turned to a light from the upper left.
        const double nx =
            static_cast<double>((b.y - a.y) * (c.z - a.z) - (b.z - a.z) * (c.y - a.y));
        const double ny =
            static_cast<double>((b.z - a.z) * (c.x - a.x) - (b.x - a.x) * (c.z - a.z));
        const double nz =
            static_cast<double>((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
        const double length = std::max(std::hypot(nx, ny, nz), 1e-12);
        const double up = ny < 0.0 ? -1.0 : 1.0;
        const double light = up * (-0.45 * nx + 0.77 * ny - 0.45 * nz) / length;
        const auto grey = static_cast<int>(std::clamp(70.0 + 175.0 * light, 30.0, 245.0));
        canvas.list->AddTriangleFilled(turned(a), turned(b), turned(c),
                                       IM_COL32(grey, grey, grey, 0xFF));
    }
}

bool FabricPhotoDialog::results(editor::Editor& editor, const i18n::Translator& tr) {
    if (!found_ || !found_->bending) {
        return false;
    }
    const assist::BendingEstimate& bending = *found_->bending;
    ImGui::Separator();
    for (const auto& [key, band] : {std::pair{"app.fabric.photo.warp", &bending.warp},
                                    std::pair{"app.fabric.photo.weft", &bending.weft}}) {
        wrapped(tr.format(key, {{"value", three_figures(band->value)},
                                {"low", three_figures(band->low)},
                                {"high", three_figures(band->high)}}));
    }
    compare();
    wrapped(tr.format("app.fabric.photo.compare", {{"misfit", one_decimal(bending.misfit_mm)}}));
    wrapped(text(tr, "app.fabric.measure.swatch"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("###swatch", swatch_.data(), swatch_.size());
    wrapped(text(tr, "app.fabric.measure.date"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("###date", date_.data(), date_.size());
    const bool named = swatch_.front() != '\0';
    if (!named) {
        wrapped(text(tr, "app.fabric.measure.name_swatch"));
    }
    ImGui::BeginDisabled(!named);
    const bool pressed = ImGui::Button(label(tr, "app.fabric.photo.apply", "###apply").c_str());
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (!pressed || !fabric_ || !flat_) {
        return false;
    }
    const bool done = editor.measure_by_photo(*fabric_, date_.data(), swatch_.data(), read_path_,
                                              flat_->image, bending, weight_g_, thickness_mm_);
    if (!done) {
        error_ = editor.status();
    }
    return done;
}

} // namespace fuail::app
