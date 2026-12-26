#include "photo_dialogs.hpp"

#include "dialog_parts.hpp"
#include "editor/project_file.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/render/scene.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <utility>

namespace fuail::app {

namespace {

using digitise::Sheet;
using editor::Vec2;

constexpr const char* trace_id = "###trace_photo";
constexpr const char* sheet_id = "###photo_sheet";

constexpr double mm_per_inch = 25.4;

Vec2 picture_size(const digitise::FlatPicture& flat) {
    return flat.mm_per_pixel *
           Vec2{static_cast<double>(flat.image.width), static_cast<double>(flat.image.height)};
}

} // namespace

void PhotoDialogs::begin(const char* id) {
    path_.fill('\0');
    error_.reset();
    saved_.reset();
    traced_.reset();
    focus_path_ = true;
    open_ = id;
}

void PhotoDialogs::menu_items(const i18n::Translator& tr) {
    // A photo still being read belongs to a dialog that was closed.
    if (ImGui::MenuItem(label(tr, "app.photo.menu", "###photo").c_str(), nullptr, false,
                        !job_.valid())) {
        begin(trace_id);
    }
    if (ImGui::MenuItem(label(tr, "app.sheet.menu", "###sheet").c_str())) {
        begin(sheet_id);
    }
}

void PhotoDialogs::draw(const render::Gpu& gpu, editor::Editor& editor,
                        const i18n::Translator& tr) {
    if (!traced_) {
        texture_ = nullptr; // not sooner: the frame that closed the dialog still drew it
    }
    if (open_ != nullptr) {
        ImGui::OpenPopup(open_);
        open_ = nullptr;
    }
    if (job_.valid() && job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        Traced traced = job_.get();
        if (ImGui::IsPopupOpen(trace_id) && !stale_) {
            if (!traced.error.key.empty()) {
                error_ = traced.error;
            }
            if (traced.flat) {
                texture_ = render::image_view(gpu, traced.flat->image, false);
                wanted_.assign(traced.paper.pieces.size(), 1);
                traced_ = std::move(traced);
            }
        }
    }
    trace_dialog(editor, tr);
    sheet_dialog(tr);
}

// --- tracing -----------------------------------------------------------------------------------

void PhotoDialogs::start(const editor::Editor& editor, const i18n::Translator& tr) {
    error_.reset();
    traced_.reset();
    stale_ = false;
    traced_path_ = path_.data();
    job_ = std::async(std::launch::async, [path = traced_path_, scan = scan_, line = line_mm_,
                                           typed = dots_per_inch_, names = tr.language(),
                                           first = editor.project().pieces.size() + 1] {
        Traced out;
        std::optional<Picture> picture = read_picture(path, out.error);
        if (!picture) {
            return out;
        }
        if (scan) {
            const std::optional<double> dpi =
                typed > 0.0 ? std::optional(typed) : picture->dots_per_inch;
            if (!dpi) {
                out.error = {"app.photo.error.dpi", {}};
                return out;
            }
            const double mm = mm_per_inch / *dpi * picture->width_in_file / picture->image.width;
            out.flat = digitise::flat_scan(std::move(picture->image), mm);
        } else {
            out.flat = digitise::flatten_photo(picture->image, line, out.error);
        }
        if (out.flat) {
            UuidSource ids;
            out.paper = digitise::paper_pieces(*out.flat, ids, out.error, names, first);
        }
        return out;
    });
}

void PhotoDialogs::trace_dialog(editor::Editor& editor, const i18n::Translator& tr) {
    if (!begin_dialog(tr, "app.photo.title", trace_id)) {
        return;
    }
    const std::vector<std::string> extensions = picture_extensions();
    wrapped(text(tr, "app.photo.path"));
    if (focus_path_) {
        ImGui::SetKeyboardFocusHere();
        focus_path_ = false;
    }
    const bool entered = path_input("###path", path_, text(tr, "app.file.browse"),
                                    {.kind = Browse::open_file,
                                     .title = text(tr, "app.photo.title"),
                                     .type_name = text(tr, "app.fabric.look.picture_type"),
                                     .extension = extensions.front(),
                                     .more_extensions = {extensions.begin() + 1, extensions.end()}},
                                    ImGuiInputTextFlags_EnterReturnsTrue);
    bool changed = radio(tr, "app.photo.kind.photo", false, scan_);
    changed = radio(tr, "app.photo.kind.scan", true, scan_) || changed;
    if (scan_) {
        wrapped(text(tr, "app.photo.dpi"));
        ImGui::SetNextItemWidth(-FLT_MIN);
        changed = ImGui::InputDouble("###dpi", &dots_per_inch_, 0.0, 0.0, "%.0f") || changed;
        dots_per_inch_ = std::max(dots_per_inch_, 0.0);
    } else {
        double mm = line_mm_;
        if (length_input(tr, "###line", "app.photo.line", editor.unit, mm) && mm > 0.0) {
            line_mm_ = mm;
            changed = true;
        }
        item_tooltip(text(tr, "app.photo.line_help"));
    }
    if (changed) { // what was found is at the old scale
        traced_.reset();
        stale_ = true;
    }
    ImGui::BeginDisabled(job_.valid());
    const bool pressed = ImGui::Button(label(tr, "app.photo.read", "###read").c_str());
    ImGui::EndDisabled();
    if ((entered || pressed) && !job_.valid() && path_.front() != '\0') {
        start(editor, tr);
    }
    if (job_.valid()) {
        wrapped(text(tr, "app.photo.working"));
    }
    if (error_) {
        problem(tr.format("app.status.problem", {{"message", tr.format(*error_)}}));
    }
    bool done = false;
    if (traced_) {
        const Traced& traced = *traced_;
        found(traced, editor, tr);
        const bool any = std::ranges::find(wanted_, 1) != wanted_.end();
        ImGui::BeginDisabled(!any && !keep_picture_);
        if (ImGui::Button(label(tr, "app.photo.action", "###add").c_str())) {
            done = add(traced, editor);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
    }
    end_dialog(tr, done);
    if (done) {
        traced_.reset();
    }
}

void PhotoDialogs::found(const Traced& traced, const editor::Editor& editor,
                         const i18n::Translator& tr) {
    ImGui::Separator();
    const digitise::PaperPieces& paper = traced.paper;
    if (paper.pieces.empty()) {
        wrapped(text(tr, "app.photo.none"));
    } else {
        wrapped(tr.format("app.photo.found", {{"count", std::to_string(paper.pieces.size())}}));
    }
    preview(traced);
    for (std::size_t i = 0; i < paper.pieces.size(); ++i) {
        const pattern::Piece& piece = paper.pieces[i];
        const std::vector<Vec2> loop = pattern::flatten_loop(piece.outline, 0.1);
        const auto [left, right] = std::ranges::minmax(loop, {}, &Vec2::x);
        const auto [low, high] = std::ranges::minmax(loop, {}, &Vec2::y);
        bool wanted = wanted_[i] != 0;
        ImGui::PushID(static_cast<int>(i));
        check(tr.format(paper.error_mm[i] > 0.0 ? "app.photo.piece_error" : "app.photo.piece",
                        {{"name", piece.name},
                         {"width", editor::format_length(right.x - left.x, editor.unit)},
                         {"height", editor::format_length(high.y - low.y, editor.unit)},
                         {"unit", tr.get(editor::unit_symbol_key(editor.unit))},
                         {"error", editor::format_length(paper.error_mm[i], editor::Unit::mm)}}),
              "###wanted", wanted);
        ImGui::PopID();
        wanted_[i] = wanted ? 1 : 0;
    }
    for (const Message& warning : paper.warnings) {
        problem(tr.format(warning));
    }
    check(text(tr, "app.photo.keep"), "###keep", keep_picture_);
}

void PhotoDialogs::preview(const Traced& traced) {
    if (!traced.flat) {
        return;
    }
    const digitise::FlatPicture& flat = *traced.flat;
    const float em = ImGui::GetFontSize();
    const ImVec2 size(ImGui::GetContentRegionAvail().x,
                      std::min(18.0F * em, 0.4F * ImGui::GetMainViewport()->WorkSize.y));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    editor::View view;
    view.set_canvas({at.x, at.y}, {size.x, size.y});
    view.fit({}, picture_size(flat), 0.0);
    // The checkboxes below the picture do the same from the keyboard.
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    if (ImGui::InvisibleButton("###picture", size)) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const Vec2 p = view.to_pattern({mouse.x, mouse.y});
        for (std::size_t i = 0; i < traced.paper.pieces.size(); ++i) {
            if (pattern::piece_contains(traced.paper.pieces[i], p, 0.5)) {
                wanted_[i] = wanted_[i] != 0 ? 0 : 1;
            }
        }
    }
    ImGui::PopItemFlag();
    ImDrawList* const list = ImGui::GetWindowDrawList();
    const ImVec2 far(at.x + size.x, at.y + size.y);
    list->PushClipRect(at, far, true);
    list->AddRectFilled(at, far, paper_colour);
    const auto on_screen = [&view](Vec2 p) {
        const Vec2 s = view.to_screen(p);
        return ImVec2(static_cast<float>(s.x), static_cast<float>(s.y));
    };
    const Vec2 whole = picture_size(flat);
    const auto texture = reinterpret_cast<std::uintptr_t>(texture_.Get());
    list->AddImage(ImTextureRef(static_cast<ImTextureID>(texture)), on_screen({0.0, whole.y}),
                   on_screen({whole.x, 0.0}));
    const float width = em / 6.0F;
    for (std::size_t i = 0; i < traced.paper.pieces.size(); ++i) {
        if (wanted_[i] == 0) {
            continue;
        }
        const std::vector<Vec2> loop =
            pattern::flatten_loop(traced.paper.pieces[i].outline, 0.5 / view.scale());
        std::vector<ImVec2> points;
        std::ranges::transform(loop, std::back_inserter(points), on_screen);
        // A light ring round a dark line reads on any table.
        for (const auto& [colour, wide] : {std::pair{IM_COL32_WHITE, 2.0F}, {point_colour, 1.0F}}) {
            list->AddPolyline(points.data(), static_cast<int>(points.size()), colour, wide * width,
                              ImDrawFlags_Closed);
        }
        Vec2 middle;
        for (const Vec2 p : loop) {
            middle = middle + (1.0 / static_cast<double>(loop.size())) * p;
        }
        const ImVec2 centre = on_screen(middle);
        const std::string number = std::to_string(i + 1);
        const ImVec2 half = ImGui::CalcTextSize(number.c_str());
        list->AddCircleFilled(centre, 0.8F * em, point_colour);
        list->AddText({centre.x - 0.5F * half.x, centre.y - 0.5F * half.y}, IM_COL32_WHITE,
                      number.c_str());
    }
    list->PopClipRect();
}

bool PhotoDialogs::add(const Traced& traced, editor::Editor& editor) {
    if (!traced.flat) {
        return false;
    }
    std::vector<pattern::Piece> pieces;
    for (std::size_t i = 0; i < wanted_.size(); ++i) {
        if (wanted_[i] != 0) {
            pieces.push_back(traced.paper.pieces[i]);
        }
    }
    const digitise::FlatPicture& flat = *traced.flat;
    const bool done =
        pieces.empty() ? editor.add_background(traced_path_, flat.image, picture_size(flat).x)
        : keep_picture_
            ? editor.add_traced(std::move(pieces), traced_path_, flat.image, flat.mm_per_pixel)
            : editor.add_pattern(std::move(pieces));
    if (!done) {
        error_ = editor.status();
    }
    return done;
}

// --- the sheets --------------------------------------------------------------------------------

void PhotoDialogs::sheet_dialog(const i18n::Translator& tr) {
    if (!begin_dialog(tr, "app.sheet.title", sheet_id)) {
        return;
    }
    wrapped(text(tr, "app.sheet.about"));
    ImGui::Spacing();
    radio(tr, "app.sheet.a4", Sheet::a4, sheet_);
    radio(tr, "app.sheet.a3", Sheet::a3, sheet_);
    radio(tr, "app.sheet.corners", Sheet::corners, sheet_);
    ImGui::Spacing();
    wrapped(text(tr, "app.export.path"));
    if (focus_path_) {
        ImGui::SetKeyboardFocusHere();
        focus_path_ = false;
    }
    const bool entered = path_input("###path", path_, text(tr, "app.file.browse"),
                                    {.kind = Browse::save_file,
                                     .title = text(tr, "app.sheet.title"),
                                     .type_name = text(tr, "app.export.type"),
                                     .extension = "pdf"},
                                    ImGuiInputTextFlags_EnterReturnsTrue);
    const bool pressed = ImGui::Button(label(tr, "app.export.action", "###save").c_str());
    ImGui::SameLine();
    if ((entered || pressed) && path_.front() != '\0') {
        const std::string path = path_with(path_, "pdf");
        error_ = editor::write_file(path, digitise::sheet_pdf(sheet_, tr.language()));
        saved_.reset();
        if (!error_) {
            saved_ = Message{"app.sheet.saved", {{"path", path}}};
        }
    }
    const bool close = ImGui::Button(label(tr, "app.export.close", "###close").c_str()) ||
                       ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (error_) {
        problem(tr.format("app.status.problem", {{"message", tr.format(*error_)}}));
    }
    if (saved_) {
        wrapped(tr.format(*saved_));
    }
    if (close) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace fuail::app
