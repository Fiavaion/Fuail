#include "pattern_dialogs.hpp"

#include "dialog_parts.hpp"
#include "widgets.hpp"

#include <fuail/core/construction.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/paths.hpp>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <imgui.h>
#include <iterator>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace fuail::app {

namespace {

using editor::PatternFormat;
using editor::Unit;
using editor::Vec2;

constexpr const char* import_id = "###import_pattern";
constexpr const char* picture_id = "###lay_picture";
constexpr const char* export_id = "###export_pattern";

constexpr double mm_per_inch = 25.4;
// The width suggested for a picture that does not say its size.
constexpr double usual_width_mm = 500.0;

// A short stretch of a kind of line, on paper: its colour and dashes, or a filled patch.
void kind_sample(const io::pdf::LineKind& kind, float width) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetFrameHeight();
    ImGui::Dummy({width, height});
    ImDrawList* const list = ImGui::GetWindowDrawList();
    list->AddRectFilled(at, {at.x + width, at.y + height}, paper_colour);
    const auto channel = [&kind](std::size_t i) { return static_cast<float>(kind.colour.at(i)); };
    const ImU32 ink = ImGui::ColorConvertFloat4ToU32({channel(0), channel(1), channel(2), 1.0F});
    const float middle = at.y + 0.5F * height;
    const float pad = 0.15F * height;
    if (kind.filled) {
        list->AddRectFilled({at.x + pad, at.y + pad}, {at.x + width - pad, at.y + height - pad},
                            ink);
        return;
    }
    const float thick = height / 10.0F;
    double period = 0.0;
    for (const double d : kind.dash) {
        period += d;
    }
    if (period <= 0.0) {
        list->AddLine({at.x + pad, middle}, {at.x + width - pad, middle}, ink, thick);
        return;
    }
    // Two and a half rounds of the dashes fill the sample, whatever their length.
    const double scale = (width - 2.0F * pad) / (2.5 * period);
    double x = 0.0;
    for (std::size_t i = 0; x < 2.5 * period && i < 100; ++i) {
        const double next = std::min(x + kind.dash[i % kind.dash.size()], 2.5 * period);
        if (i % 2 == 0) {
            const float from = at.x + pad + static_cast<float>(x * scale);
            const float to = at.x + pad + static_cast<float>(next * scale);
            list->AddLine({from, middle}, {std::max(to, from + thick), middle}, ink, thick);
        }
        x = next;
    }
}

} // namespace

void PatternDialogs::begin(const char* id) {
    path_.fill('\0');
    error_.reset();
    saved_.reset();
    draft_.reset();
    picture_.reset();
    stale_ = reading_.valid();
    focus_path_ = true;
    open_ = id;
}

void PatternDialogs::menu_items(const editor::Editor& editor, const i18n::Translator& tr) {
    if (ImGui::MenuItem(label(tr, "app.import.menu", "###import").c_str())) {
        begin(import_id);
    }
    if (ImGui::MenuItem(label(tr, "app.picture.menu", "###picture").c_str())) {
        begin(picture_id);
    }
    if (ImGui::MenuItem(label(tr, "app.export.menu", "###export").c_str(), nullptr, false,
                        !editor.project().pieces.empty())) {
        begin(export_id);
    }
}

void PatternDialogs::draw(editor::Editor& editor, const i18n::Translator& tr) {
    if (open_ != nullptr) {
        ImGui::OpenPopup(open_);
        open_ = nullptr;
    }
    collect();
    import_dialog(editor, tr);
    picture_dialog(editor, tr);
    export_dialog(editor, tr);
}

void PatternDialogs::collect() {
    if (!reading_.valid() ||
        reading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return;
    }
    Read read = reading_.get();
    if (std::exchange(stale_, false)) {
        return;
    }
    if (read.draft) {
        draft_ = std::move(read.draft);
        next_end_ = 0;
    } else if (read.picture) {
        picture_ = std::move(read.picture);
        picture_path_ = read.path;
        picture_width_mm_ = picture_->dots_per_inch
                                ? mm_per_inch * picture_->width_in_file / *picture_->dots_per_inch
                                : usual_width_mm;
    } else {
        error_ = read.error;
    }
}

void PatternDialogs::show_error(const i18n::Translator& tr) const {
    if (error_) {
        problem(tr.format("app.status.problem", {{"message", tr.format(*error_)}}));
    }
}

bool PatternDialogs::read_path(const i18n::Translator& tr, const char* path_key,
                               const FileDialog& dialog) {
    wrapped(text(tr, path_key));
    if (focus_path_) {
        ImGui::SetKeyboardFocusHere();
        focus_path_ = false;
    }
    const bool entered = path_input("###path", path_, text(tr, "app.file.browse"), dialog,
                                    ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::BeginDisabled(reading_.valid());
    const bool pressed = ImGui::Button(label(tr, "app.import.read", "###read").c_str());
    ImGui::EndDisabled();
    if (reading_.valid()) {
        wrapped(text(tr, "app.import.reading"));
    }
    if ((!entered && !pressed) || reading_.valid() || path_.front() == '\0') {
        return false;
    }
    error_.reset();
    return true;
}

// --- importing a pattern -----------------------------------------------------------------------

void PatternDialogs::import_dialog(editor::Editor& editor, const i18n::Translator& tr) {
    if (!begin_dialog(tr, "app.import.title", import_id)) {
        return;
    }
    const std::vector<std::string> extensions = io::pattern_extensions();
    if (read_path(tr, "app.import.path",
                  {.kind = Browse::open_file,
                   .title = text(tr, "app.import.title"),
                   .type_name = text(tr, "app.import.type"),
                   .extension = extensions.front(),
                   .more_extensions = {extensions.begin() + 1, extensions.end()}})) {
        draft_.reset();
        reading_ = std::async(std::launch::async,
                              [path = std::string(path_.data()), language = tr.language()] {
                                  Read out;
                                  out.draft = editor::PatternDraft::read(path, language, out.error);
                                  return out;
                              });
    }
    if (draft_ && draft_->pdf() != nullptr) {
        pdf_step(*draft_, editor, tr);
    }
    const bool ready = draft_ && !draft_->pieces().empty();
    if (draft_ && ready) {
        scale_step(*draft_, editor, tr);
    }
    show_error(tr);
    bool done = false;
    if (draft_ && ready) {
        if (ImGui::Button(label(tr, "app.import.action", "###add").c_str())) {
            done = editor.add_pattern(draft_->pieces(), {}, draft_->seams());
            if (!done) {
                error_ = editor.status();
            }
        }
        ImGui::SameLine();
    }
    end_dialog(tr, done);
}

void PatternDialogs::pdf_step(editor::PatternDraft& draft, const editor::Editor& editor,
                              const i18n::Translator& tr) {
    using io::pdf::Pages;
    ImGui::Separator();
    const io::pdf::Drawing& drawing = *draft.pdf();
    io::pdf::Choice choice = draft.choice();
    bool changed = false;
    const float em = ImGui::GetFontSize();
    if (drawing.kinds.size() > 1) {
        wrapped(text(tr, "app.import.pdf.kinds"));
        ImGui::SetNextWindowSizeConstraints({0.0F, 0.0F},
                                            {FLT_MAX, 5.5F * ImGui::GetFrameHeightWithSpacing()});
        // ImGui's flag type is a plain int, so the bitwise OR is on signed values by design.
        // NOLINTBEGIN(bugprone-signed-bitwise)
        const int flags =
            ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened;
        // NOLINTEND(bugprone-signed-bitwise)
        if (ImGui::BeginChild("###kinds", {0.0F, 0.0F}, flags)) {
            for (std::size_t i = 0; i < drawing.kinds.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                bool used = choice.kinds[i];
                if (ImGui::Checkbox("###use", &used)) {
                    choice.kinds[i] = used;
                    changed = true;
                }
                ImGui::SameLine();
                if (ImGui::Button(label(tr, "app.import.pdf.only", "###only").c_str())) {
                    choice.kinds.assign(choice.kinds.size(), false);
                    choice.kinds[i] = true;
                    changed = true;
                }
                ImGui::SameLine();
                kind_sample(drawing.kinds[i], 3.0F * em);
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                wrapped(io::pdf::describe(drawing.kinds[i], tr));
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }
    if (drawing.pages.size() > 1) {
        wrapped(
            tr.format("app.import.pdf.pages", {{"count", std::to_string(drawing.pages.size())}}));
        if (drawing.joined) {
            changed = radio(tr, "app.import.pdf.joined", Pages::joined, choice.pages) || changed;
        }
        changed = radio(tr, "app.import.pdf.apart", Pages::apart, choice.pages) || changed;
        changed = radio(tr, "app.import.pdf.by_hand", Pages::by_hand, choice.pages) || changed;
    }
    if (choice.pages == Pages::by_hand) {
        ImGui::Indent();
        const auto count = [&](const char* id, const char* key, std::size_t& value) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text(tr, key).c_str());
            ImGui::SameLine();
            int typed = static_cast<int>(value);
            ImGui::SetNextItemWidth(8.0F * em);
            if (ImGui::InputInt(id, &typed)) {
                value = static_cast<std::size_t>(
                    std::clamp(typed, 1, static_cast<int>(drawing.pages.size())));
                changed = true;
            }
        };
        std::size_t first = choice.grid.first_page + 1;
        count("###first", "app.import.pdf.first", first);
        choice.grid.first_page = first - 1;
        count("###columns", "app.import.pdf.columns", choice.grid.columns);
        changed = radio(tr, "app.import.pdf.across", false, choice.grid.down_first) || changed;
        changed = radio(tr, "app.import.pdf.down", true, choice.grid.down_first) || changed;
        const Vec2 page{drawing.pages.front().width, drawing.pages.front().height};
        for (const auto& [id, key, value, most] :
             {std::tuple{"###over_x", "app.import.pdf.overlap_across", &choice.grid.overlap.x,
                         page.x},
              std::tuple{"###over_y", "app.import.pdf.overlap_up", &choice.grid.overlap.y,
                         page.y}}) {
            if (length_input(tr, id, key, editor.unit, *value)) {
                *value = std::clamp(*value, 0.0, 0.5 * most);
                changed = true;
            }
        }
        ImGui::Unindent();
    }
    if (changed) {
        Message error;
        error_.reset();
        next_end_ = 0;
        if (!draft.choose(std::move(choice), tr.language(), error)) {
            error_ = error;
        }
    } else if (draft.pieces().empty() && !error_) {
        error_ = Message{"pdf_import.error.no_pieces", {}};
    }
}

void PatternDialogs::scale_step(editor::PatternDraft& draft, const editor::Editor& editor,
                                const i18n::Translator& tr) {
    ImGui::Separator();
    const Unit unit = editor.unit;
    const Vec2 size = draft.high() - draft.low();
    wrapped(tr.format("app.import.size", {{"pieces", std::to_string(draft.pieces().size())},
                                          {"width", editor::format_length(size.x, unit)},
                                          {"height", editor::format_length(size.y, unit)},
                                          {"unit", tr.get(editor::unit_symbol_key(unit))}}));
    wrapped(text(tr, draft.scale_from_file() ? "app.import.scale_file" : "app.import.scale_guess"));
    preview(draft);
    wrapped(text(tr, "app.import.pick"));
    for (std::size_t end = 0; end < 2; ++end) {
        ImGui::PushID(static_cast<int>(end));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(
            tr.format("app.import.point", {{"number", std::to_string(end + 1)}}).c_str());
        ImGui::SameLine();
        if (ImGui::Button(label(tr, "app.import.previous", "###previous").c_str())) {
            draft.step(end, true);
        }
        ImGui::SameLine();
        if (ImGui::Button(label(tr, "app.import.next", "###next").c_str())) {
            draft.step(end, false);
        }
        ImGui::PopID();
    }
    double mm = draft.distance_mm();
    if (length_input(tr, "###distance", "app.import.distance", unit, mm)) {
        error_.reset();
        if (!draft.set_distance(mm)) {
            error_ = Message{"app.import.distance_error", {}};
        }
    }
    const std::vector<Message>& warnings = draft.warnings();
    if (!warnings.empty() &&
        ImGui::CollapsingHeader(
            (tr.format("app.import.warnings", {{"count", std::to_string(warnings.size())}}) +
             "###warnings")
                .c_str(),
            ImGuiTreeNodeFlags_DefaultOpen)) {
        constexpr float most_lines = 6.0F;
        const float line = ImGui::GetTextLineHeightWithSpacing();
        ImGui::SetNextWindowSizeConstraints({0.0F, line}, {FLT_MAX, most_lines * line});
        if (ImGui::BeginChild("###warning_list", {0.0F, 0.0F}, ImGuiChildFlags_AutoResizeY)) {
            for (const Message& warning : warnings) {
                ImGui::Bullet();
                wrapped(tr.format(warning));
            }
        }
        ImGui::EndChild();
    }
}

void PatternDialogs::preview(editor::PatternDraft& draft) {
    const float em = ImGui::GetFontSize();
    const ImVec2 size(ImGui::GetContentRegionAvail().x,
                      std::min(14.0F * em, 0.35F * ImGui::GetMainViewport()->WorkSize.y));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    editor::View view;
    view.set_canvas({at.x, at.y}, {size.x, size.y});
    view.fit(draft.low(), draft.high(), 1.5 * em);
    // The buttons below the drawing do the same from the keyboard.
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    if (ImGui::InvisibleButton("###drawing", size)) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        draft.pick(next_end_, view.to_pattern({mouse.x, mouse.y}));
        next_end_ = 1 - next_end_;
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
    const float width = em / 12.0F;
    const double tolerance = 0.5 / view.scale();
    const auto line = [&](const std::vector<Vec2>& points, bool closed) {
        std::vector<ImVec2> out;
        out.reserve(points.size());
        std::ranges::transform(points, std::back_inserter(out), on_screen);
        list->AddPolyline(out.data(), static_cast<int>(out.size()), ink_colour, width,
                          closed ? ImDrawFlags_Closed : ImDrawFlags_None);
    };
    for (const pattern::Piece& piece : draft.pieces()) {
        line(pattern::flatten_loop(piece.outline, tolerance), true);
        for (const pattern::Hole& hole : piece.holes) {
            line(pattern::flatten_loop(hole.nodes, tolerance), true);
        }
        for (const pattern::Path& path : piece.internals) {
            line(pattern::flatten_path(path.nodes, tolerance), path.closed);
        }
    }
    list->AddLine(on_screen(draft.end(0)), on_screen(draft.end(1)), point_colour, width);
    for (std::size_t end = 0; end < 2; ++end) {
        const ImVec2 centre = on_screen(draft.end(end));
        const std::string number = std::to_string(end + 1);
        const ImVec2 half = ImGui::CalcTextSize(number.c_str());
        list->AddCircleFilled(centre, 0.7F * em, point_colour);
        list->AddText({centre.x - 0.5F * half.x, centre.y - 0.5F * half.y}, IM_COL32_WHITE,
                      number.c_str());
    }
    list->PopClipRect();
}

// --- a picture behind the pattern --------------------------------------------------------------

void PatternDialogs::picture_dialog(editor::Editor& editor, const i18n::Translator& tr) {
    if (!begin_dialog(tr, "app.picture.title", picture_id)) {
        return;
    }
    const std::vector<std::string> extensions = picture_extensions();
    if (read_path(tr, "app.picture.path",
                  {.kind = Browse::open_file,
                   .title = text(tr, "app.picture.title"),
                   .type_name = text(tr, "app.fabric.look.picture_type"),
                   .extension = extensions.front(),
                   .more_extensions = {extensions.begin() + 1, extensions.end()}})) {
        picture_.reset();
        reading_ = std::async(std::launch::async, [path = std::string(path_.data())] {
            Read out{.path = path};
            out.picture = read_picture(path, out.error);
            return out;
        });
    }
    bool done = false;
    if (picture_) {
        ImGui::Separator();
        wrapped(
            text(tr, picture_->dots_per_inch ? "app.picture.size_file" : "app.picture.size_guess"));
        double mm = picture_width_mm_;
        if (length_input(tr, "###width", "app.background.width", editor.unit, mm) && mm > 0.0) {
            picture_width_mm_ = mm;
        }
        wrapped(text(tr, "app.picture.dpi"));
        double dpi = mm_per_inch * picture_->width_in_file / picture_width_mm_;
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputDouble("###dpi", &dpi, 0.0, 0.0, "%.1f");
        if (ImGui::IsItemDeactivatedAfterEdit() && dpi > 0.0) {
            picture_width_mm_ = mm_per_inch * picture_->width_in_file / dpi;
        }
    }
    show_error(tr);
    if (picture_) {
        if (ImGui::Button(label(tr, "app.picture.action", "###lay").c_str())) {
            done = editor.add_background(picture_path_, picture_->image, picture_width_mm_);
            if (!done) {
                error_ = editor.status();
            }
        }
        ImGui::SameLine();
    }
    end_dialog(tr, done);
    if (done) {
        picture_.reset();
    }
}

// --- exporting the pattern ---------------------------------------------------------------------

void PatternDialogs::export_dialog(const editor::Editor& editor, const i18n::Translator& tr) {
    if (!begin_dialog(tr, "app.export.title", export_id)) {
        return;
    }
    wrapped(text(tr, "app.export.format"));
    const std::string old_ending = std::string(".") + editor::pattern_extension(format_);
    bool changed = radio(tr, "app.export.format.pdf", PatternFormat::pdf, format_);
    changed = radio(tr, "app.export.format.svg", PatternFormat::svg, format_) || changed;
    changed = radio(tr, "app.export.format.dxf", PatternFormat::dxf, format_) || changed;
    if (changed) {
        // A file already named follows the format.
        std::string path(path_.data());
        if (path.ends_with(old_ending)) {
            path.replace(path.size() - old_ending.size(), old_ending.size(),
                         std::string(".") + editor::pattern_extension(format_));
            std::ranges::copy(path, path_.begin()); // every ending is as long as another
        }
    }
    if (format_ == PatternFormat::pdf) {
        ImGui::Spacing();
        wrapped(text(tr, "app.export.paper"));
        radio(tr, "app.export.paper.a4", io::Paper::a4, pdf_.paper);
        radio(tr, "app.export.paper.a3", io::Paper::a3, pdf_.paper);
        radio(tr, "app.export.paper.roll", io::Paper::roll, pdf_.paper);
        double mm = pdf_.roll_width_mm;
        if (pdf_.paper == io::Paper::roll &&
            length_input(tr, "###roll", "app.export.roll_width", editor.unit, mm)) {
            pdf_.roll_width_mm = std::clamp(mm, io::min_roll_width_mm, io::max_roll_width_mm);
        }
    }
    ImGui::Spacing();
    wrapped(text(tr, "app.export.path"));
    if (focus_path_) {
        ImGui::SetKeyboardFocusHere();
        focus_path_ = false;
    }
    const bool entered = path_input("###path", path_, text(tr, "app.file.browse"),
                                    {.kind = Browse::save_file,
                                     .title = text(tr, "app.export.title"),
                                     .type_name = text(tr, "app.export.type"),
                                     .extension = editor::pattern_extension(format_)},
                                    ImGuiInputTextFlags_EnterReturnsTrue);
    const bool pressed = ImGui::Button(label(tr, "app.export.action", "###save").c_str());
    ImGui::SameLine();
    if ((entered || pressed) && path_.front() != '\0') {
        const std::string path = path_with(path_, editor::pattern_extension(format_));
        pdf_.title = editor.path() ? path_text(to_path(*editor.path()).stem()) : std::string();
        pdf_.language = tr.language();
        std::size_t pages = 0;
        error_ = editor::save_pattern(editor.project(), format_, pdf_, path, pages);
        saved_.reset();
        if (!error_) {
            saved_ = Message{pages > 0 ? "app.export.saved_pdf" : "app.export.saved",
                             {{"path", path}, {"pages", std::to_string(pages)}}};
        }
    }
    const bool close = ImGui::Button(label(tr, "app.export.close", "###close").c_str()) ||
                       ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    show_error(tr);
    if (saved_) {
        wrapped(tr.format(*saved_));
    }
    if (close) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace fuail::app
