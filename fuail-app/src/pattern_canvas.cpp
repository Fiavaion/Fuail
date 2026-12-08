#include "pattern_canvas.hpp"

#include "editor/seams.hpp"

#include <fuail/core/construction.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/sewing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <imgui.h>
#include <span>
#include <string>
#include <vector>

namespace fuail::app {

namespace {

using editor::Editor;
using editor::SelectionKind;
using editor::View;
using pattern::Node;
using pattern::Piece;
using pattern::Vec2;

// Pattern paper and what is drawn on it. Contrast against the paper (WCAG 2.2): ink 13:1, cut
// line 6.1:1, selection 5.9:1, seams 5.5:1, snap and cursor marks 4.8:1. The grid is decoration
// only.
constexpr ImU32 paper_colour = IM_COL32(0xF4, 0xF1, 0xEA, 0xFF);
constexpr ImU32 label_background = IM_COL32(0xF4, 0xF1, 0xEA, 0xE6);
constexpr ImU32 ink_colour = IM_COL32(0x2B, 0x2B, 0x2B, 0xFF);
constexpr ImU32 cut_colour = IM_COL32(0x5A, 0x5A, 0x5A, 0xFF);
constexpr ImU32 grid_colour = IM_COL32(0xDD, 0xD8, 0xCC, 0xFF);
constexpr ImU32 select_colour = IM_COL32(0x0B, 0x5C, 0xAD, 0xFF);
constexpr ImU32 snap_colour = IM_COL32(0xB5, 0x47, 0x08, 0xFF);
constexpr ImU32 seam_colour = IM_COL32(0x00, 0x6E, 0x5F, 0xFF);

using editor::seam_samples;
using editor::seam_ticks;

// Where a run's sewing-direction arrow sits, as fractions of its length.
constexpr double arrow_tail = 0.12;
constexpr double arrow_head = 0.2;
// Where a seam's label may go when the middle between its sides is taken, tried in this order:
// for each ring, each side, then these fractions along the side (nearest the middle first), the
// label just clear of the line plus the ring's distance (in font sizes), on one side of the line
// and then the other. The farther rings get a leader line back to the seam.
constexpr std::array<double, 5> label_fractions{0.5, 0.35, 0.65, 0.2, 0.8};
constexpr std::array<float, 3> label_rings{0.0F, 1.5F, 4.0F};

// Every size is a multiple of this, from the font size (which carries the UI scale).
float unit_px() {
    return ImGui::GetFontSize() / 16.0F;
}

ImVec2 im(Vec2 v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y)};
}

std::vector<ImVec2> to_screen(const View& view, const std::vector<Vec2>& points) {
    std::vector<ImVec2> out;
    out.reserve(points.size());
    for (const Vec2 p : points) {
        out.push_back(im(view.to_screen(p)));
    }
    return out;
}

// Dash patterns in multiples of unit_px(): on, off, on, off...
constexpr std::array<float, 2> dash_long{10.0F, 5.0F};
constexpr std::array<float, 2> dash_short{5.0F, 4.0F};
constexpr std::array<float, 2> dash_dotted{1.5F, 4.0F};
constexpr std::array<float, 4> dash_dot{10.0F, 3.0F, 2.0F, 3.0F};

void stroke(ImDrawList* dl, const std::vector<ImVec2>& pts, bool closed, ImU32 colour, float width,
            std::span<const float> dash = {}) {
    if (pts.size() < 2) {
        return;
    }
    if (dash.empty()) {
        dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), colour, width,
                        closed ? ImDrawFlags_Closed : ImDrawFlags_None);
        return;
    }
    const float k = unit_px();
    std::size_t d = 0;
    float left = dash[0] * k;
    const std::size_t count = closed ? pts.size() : pts.size() - 1;
    for (std::size_t i = 0; i < count; ++i) {
        const ImVec2 a = pts[i];
        const ImVec2 b = pts[(i + 1) % pts.size()];
        const float length = std::hypot(b.x - a.x, b.y - a.y);
        float at = 0.0F;
        while (length - at > 0.0F) {
            const float step = std::min(left, length - at);
            if (d % 2 == 0) {
                const float s = at / length;
                const float e = (at + step) / length;
                dl->AddLine({a.x + (b.x - a.x) * s, a.y + (b.y - a.y) * s},
                            {a.x + (b.x - a.x) * e, a.y + (b.y - a.y) * e}, colour, width);
            }
            at += step;
            left -= step;
            if (left <= 0.0F) {
                d = (d + 1) % dash.size();
                left = dash[d] * k;
            }
        }
    }
}

// A screen rectangle.
struct Box {
    ImVec2 min{};
    ImVec2 max{};
};

// The room text centred on `centre` takes, with `gap` all round.
Box text_box(ImVec2 centre, const std::string& text, float gap) {
    const ImVec2 size = ImGui::CalcTextSize(text.c_str());
    return {.min = {centre.x - 0.5F * size.x - gap, centre.y - 0.5F * size.y - gap},
            .max = {centre.x + 0.5F * size.x + gap, centre.y + 0.5F * size.y + gap}};
}

// Whether two boxes overlap.
bool overlap(const Box& a, const Box& b) {
    return a.min.x < b.max.x && b.min.x < a.max.x && a.min.y < b.max.y && b.min.y < a.max.y;
}

// Text centred on `centre`, on a paper-coloured panel so it reads over lines; `framed` draws a
// border round the panel in the text's colour, which marks a selected item without colour.
void label(ImDrawList* dl, ImVec2 centre, const std::string& text, ImU32 colour,
           bool framed = false) {
    const ImVec2 size = ImGui::CalcTextSize(text.c_str());
    const float pad = 0.2F * ImGui::GetFontSize();
    const ImVec2 at(std::floor(centre.x - 0.5F * size.x), std::floor(centre.y - 0.5F * size.y));
    const ImVec2 lo(at.x - pad, at.y - pad);
    const ImVec2 hi(at.x + size.x + pad, at.y + size.y + pad);
    dl->AddRectFilled(lo, hi, label_background, pad);
    if (framed) {
        dl->AddRect(lo, hi, colour, pad, 2.0F * unit_px());
    }
    dl->AddText(at, colour, text.c_str());
}

std::vector<Vec2> segment_points(const Node& from, const Node& to, double tolerance) {
    const std::array<Node, 2> pair{from, to};
    return pattern::flatten_path(pair, tolerance);
}

// The outward normal of an anticlockwise outline at parameter t of a segment.
Vec2 outward(const pattern::Cubic& c, double t) {
    Vec2 d = pattern::derivative_at(c, t);
    const double n = std::hypot(d.x, d.y);
    if (n <= 0.0) {
        d = c.p3 - c.p0;
    }
    const double m = std::max(std::hypot(d.x, d.y), 1e-12);
    return {d.y / m, -d.x / m};
}

// A screen direction for a pattern direction (y flips).
ImVec2 screen_dir(Vec2 v) {
    return {static_cast<float>(v.x), static_cast<float>(-v.y)};
}

ImVec2 offset(ImVec2 p, ImVec2 dir, float length) {
    return {p.x + dir.x * length, p.y + dir.y * length};
}

std::span<const float> dash_for(pattern::PathKind kind) {
    switch (kind) {
    case pattern::PathKind::mark:
        return {};
    case pattern::PathKind::fold:
        return dash_dot;
    case pattern::PathKind::pleat:
        return dash_long;
    case pattern::PathKind::placement:
        return dash_dotted;
    case pattern::PathKind::region:
        return dash_short;
    }
    return {};
}

std::string length_text(const i18n::Translator& tr, double mm, editor::Unit unit) {
    return tr.format("app.canvas.length", {{"length", editor::format_length(mm, unit)},
                                           {"unit", tr.get(editor::unit_symbol_key(unit))}});
}

void draw_marker(ImDrawList* dl, ImVec2 c, pattern::SnapKind kind, float r, ImU32 colour,
                 float width) {
    switch (kind) {
    case pattern::SnapKind::point:
        dl->AddRect({c.x - r, c.y - r}, {c.x + r, c.y + r}, colour, 0.0F, width);
        break;
    case pattern::SnapKind::edge:
        dl->AddQuad({c.x, c.y - r}, {c.x + r, c.y}, {c.x, c.y + r}, {c.x - r, c.y}, colour, width);
        break;
    case pattern::SnapKind::grid:
        dl->AddLine({c.x - r, c.y}, {c.x + r, c.y}, colour, width);
        dl->AddLine({c.x, c.y - r}, {c.x, c.y + r}, colour, width);
        break;
    case pattern::SnapKind::guide:
    case pattern::SnapKind::angle:
        dl->AddLine({c.x - r, c.y - r}, {c.x + r, c.y + r}, colour, width);
        dl->AddLine({c.x - r, c.y + r}, {c.x + r, c.y - r}, colour, width);
        break;
    }
}

class Painter {
public:
    Painter(ImDrawList* dl, const Editor& e, const i18n::Translator& tr)
        : dl_(dl), e_(e), tr_(tr), view_(e.view()), k_(unit_px()),
          tolerance_(0.3 / e.view().scale()) {}

    void grid() const {
        if (!e_.snapping().grid) {
            return;
        }
        const double step = e_.snapping().grid_mm;
        if (step * view_.scale() < 6.0 * k_) {
            return; // too dense to be useful
        }
        const Vec2 lo = view_.canvas_min();
        const Vec2 hi = lo + view_.canvas_size();
        const Vec2 a = view_.to_pattern({lo.x, hi.y});
        const Vec2 b = view_.to_pattern({hi.x, lo.y});
        const auto first_x = static_cast<long long>(std::ceil(a.x / step));
        const auto last_x = static_cast<long long>(std::floor(b.x / step));
        for (long long i = first_x; i <= last_x; ++i) {
            const double x = static_cast<double>(i) * step;
            const float sx = static_cast<float>(view_.to_screen({x, 0.0}).x);
            dl_->AddLine({sx, static_cast<float>(lo.y)}, {sx, static_cast<float>(hi.y)},
                         grid_colour, k_);
        }
        const auto first_y = static_cast<long long>(std::ceil(a.y / step));
        const auto last_y = static_cast<long long>(std::floor(b.y / step));
        for (long long i = first_y; i <= last_y; ++i) {
            const double y = static_cast<double>(i) * step;
            const float sy = static_cast<float>(view_.to_screen({0.0, y}).y);
            dl_->AddLine({static_cast<float>(lo.x), sy}, {static_cast<float>(hi.x), sy},
                         grid_colour, k_);
        }
    }

    // The piece; the boxes of its name lines go into `placed`, for seam labels to keep clear of.
    void piece(const Piece& p, std::vector<Box>& placed) const {
        const bool selected =
            e_.selection().kind != SelectionKind::none && e_.selection().piece == p.id;
        // Cut line (seam allowance) thin, then the stitch line edge by edge.
        stroke(dl_, to_screen(view_, pattern::cut_line(p)), true, cut_colour, k_);
        const ImU32 outline_colour = selected ? select_colour : ink_colour;
        for (std::size_t i = 0; i < p.outline.size(); ++i) {
            const Node& n = p.outline[i];
            const Node& next = p.outline[(i + 1) % p.outline.size()];
            const bool fold = p.fold_edge && *p.fold_edge == n.id;
            stroke(dl_, to_screen(view_, segment_points(n, next, tolerance_)), false,
                   outline_colour, 2.0F * k_,
                   fold ? std::span<const float>(dash_dot) : std::span<const float>());
        }
        for (const pattern::Hole& h : p.holes) {
            stroke(dl_, to_screen(view_, pattern::flatten_loop(h.nodes, tolerance_)), true,
                   ink_colour, 1.5F * k_);
        }
        for (const pattern::Path& path : p.internals) {
            const std::vector<Vec2> pts = path.closed
                                              ? pattern::flatten_loop(path.nodes, tolerance_)
                                              : pattern::flatten_path(path.nodes, tolerance_);
            stroke(dl_, to_screen(view_, pts), path.closed, ink_colour, 1.5F * k_,
                   dash_for(path.kind));
        }
        darts(p);
        notches(p);
        points(p);
        grainline(p);
        name(p, placed);
    }

    void darts(const Piece& p) const {
        for (const pattern::Dart& d : p.darts) {
            const Node* a = pattern::find_outline_node(p, d.leg_a);
            const Node* b = pattern::find_outline_node(p, d.leg_b);
            const Node* apex = pattern::find_outline_node(p, d.apex);
            if (a == nullptr || b == nullptr || apex == nullptr) {
                continue;
            }
            // The fold line of the sewn dart, from the middle of its opening to its point.
            const Vec2 mid = 0.5 * (a->position + b->position);
            stroke(dl_, {im(view_.to_screen(mid)), im(view_.to_screen(apex->position))}, false,
                   ink_colour, k_, dash_dotted);
        }
    }

    void notches(const Piece& p) const {
        const float min_length = 0.6F * ImGui::GetFontSize();
        for (const pattern::Notch& n : p.notches) {
            for (std::size_t i = 0; i < p.outline.size(); ++i) {
                if (p.outline[i].id != n.edge) {
                    continue;
                }
                const pattern::Cubic c = pattern::loop_segment(p.outline, i);
                const double t = pattern::parameter_at_fraction(c, n.fraction);
                const ImVec2 at = im(view_.to_screen(pattern::point_at(c, t)));
                const ImVec2 out = screen_dir(outward(c, t));
                const ImVec2 along(-out.y, out.x);
                const float length = std::max(
                    static_cast<float>(p.outline[i].seam_allowance * view_.scale()), min_length);
                const bool chosen =
                    e_.selection().kind == SelectionKind::notch && e_.selection().item == n.id;
                const ImU32 colour = chosen ? select_colour : ink_colour;
                const float width = (chosen ? 3.0F : 2.0F) * k_;
                if (n.kind == pattern::NotchKind::slit) {
                    dl_->AddLine(at, offset(at, out, length), colour, width);
                } else {
                    const ImVec2 tip = offset(at, out, length);
                    dl_->AddLine(at, offset(tip, along, 0.4F * length), colour, width);
                    dl_->AddLine(at, offset(tip, along, -0.4F * length), colour, width);
                }
            }
        }
    }

    void points(const Piece& p) const {
        const float r = 0.35F * ImGui::GetFontSize();
        for (const pattern::InternalPoint& point : p.points) {
            const ImVec2 c = im(view_.to_screen(point.position));
            const bool chosen =
                e_.selection().kind == SelectionKind::point && e_.selection().item == point.id;
            const ImU32 colour = chosen ? select_colour : ink_colour;
            const float width = (chosen ? 2.5F : 1.5F) * k_;
            if (point.kind == pattern::PointKind::drill) {
                dl_->AddCircle(c, r, colour, 0, width);
            }
            dl_->AddLine({c.x - r, c.y}, {c.x + r, c.y}, colour, width);
            dl_->AddLine({c.x, c.y - r}, {c.x, c.y + r}, colour, width);
        }
    }

    void grainline(const Piece& p) const {
        if (!p.grainline) {
            return;
        }
        const ImVec2 a = im(view_.to_screen(p.grainline->start));
        const ImVec2 b = im(view_.to_screen(p.grainline->end));
        dl_->AddLine(a, b, ink_colour, 1.5F * k_);
        const float length = std::hypot(b.x - a.x, b.y - a.y);
        if (length <= 0.0F) {
            return;
        }
        const ImVec2 dir((b.x - a.x) / length, (b.y - a.y) / length);
        const ImVec2 side(-dir.y, dir.x);
        const float head = 0.6F * ImGui::GetFontSize();
        const ImVec2 base = offset(b, dir, -head);
        dl_->AddTriangleFilled(b, offset(base, side, 0.45F * head),
                               offset(base, side, -0.45F * head), ink_colour);
    }

    // The piece's name and cutting notes, stacked at its middle; each line only if it fits
    // inside the piece at this zoom, so labels never spill over other pieces.
    void name(const Piece& p, std::vector<Box>& placed) const {
        Vec2 lo = p.outline.front().position;
        Vec2 hi = lo;
        for (const Node& n : p.outline) {
            lo = {std::min(lo.x, n.position.x), std::min(lo.y, n.position.y)};
            hi = {std::max(hi.x, n.position.x), std::max(hi.y, n.position.y)};
        }
        const double room_x = (hi.x - lo.x) * view_.scale() - ImGui::GetFontSize();
        const double room_y = (hi.y - lo.y) * view_.scale() - ImGui::GetFontSize();
        std::vector<std::string> lines{
            p.name, tr_.format("app.canvas.cut", {{"quantity", std::to_string(p.quantity)}})};
        if (p.fold_edge) {
            lines.emplace_back(tr_.get("app.canvas.fold"));
        }
        if (p.symmetry) {
            lines.emplace_back(tr_.get("app.canvas.linked"));
        }
        const float line = 1.4F * ImGui::GetFontSize();
        std::erase_if(lines, [room_x](const std::string& l) {
            return ImGui::CalcTextSize(l.c_str()).x > room_x;
        });
        while (!lines.empty() &&
               static_cast<double>(line) * static_cast<double>(lines.size()) > room_y) {
            lines.pop_back();
        }
        const ImVec2 c = im(view_.to_screen(0.5 * (lo + hi)));
        float y = c.y - 0.5F * line * static_cast<float>(lines.size() - 1);
        const float gap = 0.25F * ImGui::GetFontSize();
        for (const std::string& l : lines) {
            label(dl_, {c.x, y}, l, ink_colour);
            placed.push_back(text_box({c.x, y}, l, gap));
            y += line;
        }
    }

    void selection() const {
        const editor::Selection& s = e_.selection();
        const Piece* p =
            s.kind == SelectionKind::none ? nullptr : pattern::find_piece(e_.display(), s.piece);
        if (p == nullptr) {
            return;
        }
        // Edge lengths, always shown for the selected piece (FR-PAT-07): kept inside the canvas,
        // and a label that would cover one already drawn (short dart legs) is left out.
        const Vec2 canvas_lo = view_.canvas_min();
        const Vec2 canvas_hi = canvas_lo + view_.canvas_size();
        std::vector<ImVec4> placed;
        const float pad = 0.2F * ImGui::GetFontSize();
        for (std::size_t i = 0; i < p->outline.size(); ++i) {
            const pattern::Cubic c = pattern::loop_segment(p->outline, i);
            const double t = pattern::parameter_at_fraction(c, 0.5);
            const ImVec2 at = im(view_.to_screen(pattern::point_at(c, t)));
            const ImVec2 out = screen_dir(outward(c, t));
            const float clear = static_cast<float>(p->outline[i].seam_allowance * view_.scale()) +
                                ImGui::GetFontSize();
            const std::string text = length_text(tr_, pattern::length(c), e_.unit);
            const ImVec2 size = ImGui::CalcTextSize(text.c_str());
            const float hx = 0.5F * size.x + pad;
            const float hy = 0.5F * size.y + pad;
            ImVec2 centre = offset(at, out, clear);
            centre.x = std::clamp(centre.x, static_cast<float>(canvas_lo.x) + hx,
                                  std::max(static_cast<float>(canvas_hi.x) - hx,
                                           static_cast<float>(canvas_lo.x) + hx));
            centre.y = std::clamp(centre.y, static_cast<float>(canvas_lo.y) + hy,
                                  std::max(static_cast<float>(canvas_hi.y) - hy,
                                           static_cast<float>(canvas_lo.y) + hy));
            const ImVec4 box(centre.x - hx, centre.y - hy, centre.x + hx, centre.y + hy);
            const bool overlaps =
                std::any_of(placed.begin(), placed.end(), [&box](const ImVec4& o) {
                    return box.x < o.z && o.x < box.z && box.y < o.w && o.y < box.w;
                });
            if (!overlaps) {
                label(dl_, centre, text, select_colour);
                placed.push_back(box);
            }
        }
        // Its points, so they can be seen and picked.
        const float r = 0.3F * ImGui::GetFontSize();
        for (const Node& n : p->outline) {
            const ImVec2 c = im(view_.to_screen(n.position));
            dl_->AddRect({c.x - r, c.y - r}, {c.x + r, c.y + r}, select_colour, 0.0F, 1.5F * k_);
        }
        if (s.kind == SelectionKind::edge) {
            for (std::size_t i = 0; i < p->outline.size(); ++i) {
                if (p->outline[i].id == s.item) {
                    stroke(dl_,
                           to_screen(view_, segment_points(p->outline[i],
                                                           p->outline[(i + 1) % p->outline.size()],
                                                           tolerance_)),
                           false, select_colour, 4.0F * k_);
                }
            }
        }
        if (s.kind == SelectionKind::node) {
            if (const Node* n = editor::find_any_node(*p, s.item)) {
                const ImVec2 c = im(view_.to_screen(n->position));
                const float big = 1.6F * r;
                dl_->AddRectFilled({c.x - big, c.y - big}, {c.x + big, c.y + big}, select_colour);
            }
        }
        if (s.kind == SelectionKind::internal || s.kind == SelectionKind::hole) {
            for (const pattern::Path& path : p->internals) {
                if (path.id == s.item) {
                    stroke(dl_,
                           to_screen(view_, path.closed
                                                ? pattern::flatten_loop(path.nodes, tolerance_)
                                                : pattern::flatten_path(path.nodes, tolerance_)),
                           path.closed, select_colour, 3.0F * k_);
                }
            }
            for (const pattern::Hole& h : p->holes) {
                if (h.id == s.item) {
                    stroke(dl_, to_screen(view_, pattern::flatten_loop(h.nodes, tolerance_)), true,
                           select_colour, 3.0F * k_);
                }
            }
        }
        for (const editor::Handle& h : e_.handles()) {
            const ImVec2 a = im(view_.to_screen(h.anchor));
            const ImVec2 b = im(view_.to_screen(h.position));
            dl_->AddLine(a, b, select_colour, k_);
            dl_->AddCircleFilled(b, r, select_colour);
        }
        if (p->symmetry) {
            stroke(dl_,
                   {im(view_.to_screen(p->symmetry->axis_start)),
                    im(view_.to_screen(p->symmetry->axis_end))},
                   false, select_colour, k_, dash_dot);
        }
    }

    // Every seam (FR-SEW-04): its stretches as thick lines with an arrow for the sewing
    // direction, a tag "1A" / "1B" where each side starts, dashed ties between the points the two
    // sides pair, and a label with the difference in length and "twisted" as text, so neither
    // depends on colour (NFR-UX-03). The selected seam is drawn thicker, with square marks at the
    // ends of its stretches and a frame round its label. `placed` holds the piece names drawn
    // already; tags and labels are added as they are drawn, and labels keep clear of them all.
    void seams(std::vector<Box>& placed) const {
        const pattern::Project& project = e_.display();
        const float gap =
            0.25F * ImGui::GetFontSize(); // the panel behind the text, and a little more
        for (const pattern::Seam& seam : project.seams) {
            const bool chosen =
                e_.selection().kind == SelectionKind::seam && e_.selection().item == seam.id;
            const ImU32 colour = chosen ? select_colour : seam_colour;
            const std::string number = std::to_string(editor::seam_number(project, seam.id));
            for (const bool b : {false, true}) {
                const std::vector<pattern::SeamRun>& side = b ? seam.b : seam.a;
                runs(side, colour, (chosen ? 5.0F : 3.0F) * k_);
                if (chosen) {
                    run_ends(side);
                }
                if (const std::optional<Vec2> start = editor::side_point(project, side, 0.0)) {
                    const ImVec2 at = im(view_.to_screen(*start));
                    const std::string tag =
                        tr_.format("app.seam.tag", {{"number", number}, {"side", letter(b)}});
                    label(dl_, at, tag, colour, chosen);
                    placed.push_back(text_box(at, tag, gap));
                }
            }
            for (const double t : seam_ticks) {
                const std::optional<Vec2> a = editor::side_point(project, seam.a, t);
                const std::optional<Vec2> b = editor::side_point(project, seam.b, t);
                if (a && b) {
                    stroke(dl_, {im(view_.to_screen(*a)), im(view_.to_screen(*b))}, false, colour,
                           k_, dash_short);
                }
            }
        }
        // Labels last, so they keep clear of every seam's tags; the selected seam's first, so it
        // gets the best place, then the others in project order.
        const auto is_selected = [this](const pattern::Seam& seam) {
            return e_.selection().kind == SelectionKind::seam && e_.selection().item == seam.id;
        };
        for (const bool first : {true, false}) {
            for (const pattern::Seam& seam : project.seams) {
                if (is_selected(seam) == first) {
                    seam_label(seam, placed, gap);
                }
            }
        }
    }

    // The Sew tool's stretches so far, tagged "A1", "B1"... and the edge picked with Tab.
    void sew_draft() const {
        const editor::SewDraft& draft = e_.sew_draft();
        for (const bool b : {false, true}) {
            const std::vector<pattern::SeamRun>& side = b ? draft.b : draft.a;
            runs(side, snap_colour, 3.0F * k_);
            for (std::size_t i = 0; i < side.size(); ++i) {
                const Piece* p = pattern::find_piece(e_.display(), side[i].piece);
                if (const std::optional<Vec2> mid =
                        p != nullptr ? editor::run_point(*p, side[i], 0.5) : std::nullopt) {
                    label(dl_, im(view_.to_screen(*mid)),
                          tr_.format("app.seam.draft_tag",
                                     {{"side", letter(b)}, {"index", std::to_string(i + 1)}}),
                          snap_colour);
                }
            }
        }
        if (const std::optional<editor::EdgeHit>& cursor = e_.sew_cursor()) {
            if (const Piece* p = pattern::find_piece(e_.display(), cursor->piece)) {
                stroke(dl_,
                       to_screen(view_,
                                 editor::run_points(*p, editor::whole_segment(p->id, cursor->edge),
                                                    seam_samples)),
                       false, snap_colour, 5.0F * k_, dash_short);
            }
        }
    }

    void tool_feedback(bool hovered) const {
        const float r = 0.4F * ImGui::GetFontSize();
        const std::vector<Vec2>& pending = e_.pending_points();
        const bool show_cursor = hovered || e_.keyboard_cursor();
        if (!pending.empty()) {
            std::vector<Vec2> line = pending;
            if (show_cursor) {
                line.push_back(e_.cursor());
            }
            stroke(dl_, to_screen(view_, line), false, snap_colour, 1.5F * k_, dash_short);
            for (const Vec2 p : pending) {
                const ImVec2 c = im(view_.to_screen(p));
                dl_->AddCircleFilled(c, 0.6F * r, snap_colour);
            }
        }
        if (e_.tool() == editor::Tool::dart && e_.pending_edge()) {
            const ImVec2 c = im(view_.to_screen(e_.pending_edge()->position));
            draw_marker(dl_, c, pattern::SnapKind::edge, r, snap_colour, 2.0F * k_);
            if (show_cursor) {
                stroke(dl_, {c, im(view_.to_screen(e_.cursor()))}, false, snap_colour, 1.5F * k_,
                       dash_short);
            }
        }
        if (const std::optional<editor::TapeReading>& tape = e_.tape()) {
            const ImVec2 a = im(view_.to_screen(tape->start));
            const ImVec2 b = im(view_.to_screen(tape->end));
            dl_->AddLine(a, b, snap_colour, 2.0F * k_);
            std::string text = tr_.format("app.tape.straight",
                                          {{"length", length_text(tr_, tape->straight, e_.unit)}});
            if (tape->along) {
                text += '\n';
                text += tr_.format("app.tape.along",
                                   {{"length", length_text(tr_, *tape->along, e_.unit)}});
            }
            label(dl_, {0.5F * (a.x + b.x), 0.5F * (a.y + b.y)}, text, snap_colour);
        }
        if (const std::optional<pattern::Snap>& snap = e_.snap_marker();
            snap && e_.tool() != editor::Tool::select && show_cursor) {
            draw_marker(dl_, im(view_.to_screen(snap->position)), snap->kind, r, snap_colour,
                        2.0F * k_);
        }
        if (e_.keyboard_cursor() && e_.tool() != editor::Tool::select) {
            const ImVec2 c = im(view_.to_screen(e_.cursor()));
            const float big = 2.0F * r;
            dl_->AddLine({c.x - big, c.y}, {c.x + big, c.y}, snap_colour, 1.5F * k_);
            dl_->AddLine({c.x, c.y - big}, {c.x, c.y + big}, snap_colour, 1.5F * k_);
            dl_->AddCircle(c, 0.5F * big, snap_colour, 0, 1.5F * k_);
        }
    }

private:
    [[nodiscard]] std::string letter(bool side_b) const {
        return std::string(tr_.get(side_b ? "app.seam.letter_b" : "app.seam.letter_a"));
    }

    // Square marks at both ends of each run of a selected seam.
    void run_ends(const std::vector<pattern::SeamRun>& side) const {
        const float r = 0.35F * ImGui::GetFontSize();
        for (const pattern::SeamRun& run : side) {
            const Piece* p = pattern::find_piece(e_.display(), run.piece);
            for (const double s : {0.0, 1.0}) {
                if (const std::optional<Vec2> at =
                        p != nullptr ? editor::run_point(*p, run, s) : std::nullopt) {
                    const ImVec2 c = im(view_.to_screen(*at));
                    dl_->AddRectFilled({c.x - r, c.y - r}, {c.x + r, c.y + r}, select_colour);
                    dl_->AddRect({c.x - r, c.y - r}, {c.x + r, c.y + r}, paper_colour, 0.0F, k_);
                }
            }
        }
    }

    // Runs as lines, each with an arrowhead showing which way it is sewn.
    void runs(const std::vector<pattern::SeamRun>& side, ImU32 colour, float width) const {
        for (const pattern::SeamRun& run : side) {
            const Piece* p = pattern::find_piece(e_.display(), run.piece);
            if (p == nullptr) {
                continue;
            }
            stroke(dl_, to_screen(view_, editor::run_points(*p, run, seam_samples)), false, colour,
                   width);
            const std::optional<Vec2> tail = editor::run_point(*p, run, arrow_tail);
            const std::optional<Vec2> head = editor::run_point(*p, run, arrow_head);
            if (!tail || !head) {
                continue;
            }
            const ImVec2 t = im(view_.to_screen(*tail));
            const ImVec2 h = im(view_.to_screen(*head));
            const float length = std::hypot(h.x - t.x, h.y - t.y);
            if (length <= 0.0F) {
                continue;
            }
            const ImVec2 d((h.x - t.x) / length, (h.y - t.y) / length);
            const float size = 0.5F * ImGui::GetFontSize();
            const ImVec2 back = offset(h, d, -size);
            dl_->AddTriangleFilled(h, offset(back, {-d.y, d.x}, 0.5F * size),
                                   offset(back, {d.y, -d.x}, 0.5F * size), colour);
        }
    }

    // The seam's name, how much longer one side is, and whether it is twisted, placed where it
    // covers no tag, label or piece name in `placed` (see below for when there is no such place).
    void seam_label(const pattern::Seam& seam, std::vector<Box>& placed, float gap) const {
        const pattern::Project& project = e_.display();
        const bool chosen =
            e_.selection().kind == SelectionKind::seam && e_.selection().item == seam.id;
        const ImU32 colour = chosen ? select_colour : seam_colour;
        const std::string number = std::to_string(editor::seam_number(project, seam.id));
        const std::optional<Vec2> a = editor::side_point(project, seam.a, 0.5);
        const std::optional<Vec2> b = editor::side_point(project, seam.b, 0.5);
        const std::optional<pattern::SeamMeasure> m = pattern::measure_seam(project, seam);
        if (!a || !b || !m) {
            return;
        }
        std::string text = tr_.format("app.seam.name", {{"number", number}});
        if (editor::shows_mismatch(m->mismatch)) {
            text += '\n';
            text += tr_.format(m->mismatch > 0.0 ? "app.seam.canvas_a_longer"
                                                 : "app.seam.canvas_b_longer",
                               {{"length", length_text(tr_, std::abs(m->mismatch), e_.unit)}});
        }
        if (m->twisted) {
            text += '\n';
            text += tr_.get("app.seam.canvas_twisted");
        }
        // Between the middles of the sides if that is free; otherwise the first free place of
        // label_fractions x label_rings beside either side's line (see there), with a leader line
        // back to the seam from the farther rings. If none is free at this zoom the label is left
        // out, as edge lengths are, unless the seam is selected: then it takes the place that
        // covers least. Its tags still name it, and Properties shows it in full.
        const Box first = text_box(im(view_.to_screen(0.5 * (*a + *b))), text, gap);
        const float hw = 0.5F * (first.max.x - first.min.x);
        const float hh = 0.5F * (first.max.y - first.min.y);
        const ImVec2 lo = im(view_.canvas_min());
        const ImVec2 hi = im(view_.canvas_min() + view_.canvas_size());
        const auto inside = [&lo, &hi](const Box& box) {
            return box.min.x >= lo.x && box.max.x <= hi.x && box.min.y >= lo.y && box.max.y <= hi.y;
        };
        const auto covered = [&placed](const Box& box) {
            float area = 0.0F;
            for (const Box& other : placed) {
                const float w = std::min(box.max.x, other.max.x) - std::max(box.min.x, other.min.x);
                const float h = std::min(box.max.y, other.max.y) - std::max(box.min.y, other.min.y);
                area += std::max(w, 0.0F) * std::max(h, 0.0F);
            }
            return area;
        };
        struct Place {
            Box box;
            ImVec2 anchor; // where a leader line meets the seam
            bool leader = false;
        };
        std::vector<Place> places{{first, {}, false}};
        for (const float ring : label_rings) {
            for (const std::vector<pattern::SeamRun>* side : {&seam.a, &seam.b}) {
                for (const double f : label_fractions) {
                    const std::optional<Vec2> p = editor::side_point(project, *side, f);
                    const std::optional<Vec2> p0 = editor::side_point(project, *side, f - 0.02);
                    const std::optional<Vec2> p1 = editor::side_point(project, *side, f + 0.02);
                    if (!p || !p0 || !p1) {
                        continue;
                    }
                    const ImVec2 at = im(view_.to_screen(*p));
                    const ImVec2 d0 = im(view_.to_screen(*p0));
                    const ImVec2 d1 = im(view_.to_screen(*p1));
                    const float length = std::hypot(d1.x - d0.x, d1.y - d0.y);
                    if (length <= 0.0F) {
                        continue;
                    }
                    const ImVec2 n(-(d1.y - d0.y) / length, (d1.x - d0.x) / length);
                    // Far enough along the normal that the box just clears the line, plus the ring.
                    const float clear = std::abs(n.x) * hw + std::abs(n.y) * hh + 2.0F * k_ +
                                        ring * ImGui::GetFontSize();
                    for (const float sign : {1.0F, -1.0F}) {
                        const ImVec2 c = offset(at, n, sign * clear);
                        places.push_back(
                            {{{c.x - hw, c.y - hh}, {c.x + hw, c.y + hh}}, at, ring > 0.0F});
                    }
                }
            }
        }
        const Place* chosen_place = nullptr;
        for (const Place& place : places) {
            if (inside(place.box) &&
                std::none_of(placed.begin(), placed.end(),
                             [&place](const Box& other) { return overlap(place.box, other); })) {
                chosen_place = &place;
                break;
            }
        }
        if (chosen_place == nullptr && !chosen) {
            return;
        }
        if (chosen_place == nullptr) {
            float least = 0.0F;
            for (const Place& place : places) {
                const float area = covered(place.box);
                if (inside(place.box) && (chosen_place == nullptr || area < least)) {
                    chosen_place = &place;
                    least = area;
                }
            }
        }
        const Place& place = chosen_place != nullptr ? *chosen_place : places.front();
        const ImVec2 centre(0.5F * (place.box.min.x + place.box.max.x),
                            0.5F * (place.box.min.y + place.box.max.y));
        if (place.leader) {
            dl_->AddLine(place.anchor, centre, colour, 1.5F * k_);
            dl_->AddCircleFilled(place.anchor, 2.5F * k_, colour);
        }
        placed.push_back(place.box);
        label(dl_, centre, text, colour, chosen);
    }

    ImDrawList* dl_;
    const Editor& e_;
    const i18n::Translator& tr_;
    const View& view_;
    float k_;
    double tolerance_;
};

editor::Modifiers modifiers() {
    const ImGuiIO& io = ImGui::GetIO();
    return {.shift = io.KeyShift, .ctrl = io.KeyCtrl};
}

void forward_keys(Editor& e) {
    struct Binding {
        ImGuiKey key;
        editor::Key editor_key;
        bool repeat;
    };
    static constexpr std::array<Binding, 17> bindings{{
        {ImGuiKey_Escape, editor::Key::escape, false},
        {ImGuiKey_Enter, editor::Key::enter, false},
        {ImGuiKey_KeypadEnter, editor::Key::enter, false},
        {ImGuiKey_Space, editor::Key::space, false},
        {ImGuiKey_Backspace, editor::Key::backspace, true},
        {ImGuiKey_Delete, editor::Key::del, false},
        {ImGuiKey_Tab, editor::Key::tab, true},
        {ImGuiKey_LeftArrow, editor::Key::left, true},
        {ImGuiKey_RightArrow, editor::Key::right, true},
        {ImGuiKey_UpArrow, editor::Key::up, true},
        {ImGuiKey_DownArrow, editor::Key::down, true},
        {ImGuiKey_Equal, editor::Key::zoom_in, true},
        {ImGuiKey_KeypadAdd, editor::Key::zoom_in, true},
        {ImGuiKey_Minus, editor::Key::zoom_out, true},
        {ImGuiKey_KeypadSubtract, editor::Key::zoom_out, true},
        {ImGuiKey_Home, editor::Key::fit_all, false},
        {ImGuiKey_Keypad0, editor::Key::fit_all, false},
    }};
    if (ImGui::GetIO().KeyCtrl) {
        return; // Ctrl chords belong to the menus
    }
    for (const Binding& b : bindings) {
        if (ImGui::IsKeyPressed(b.key, b.repeat)) {
            e.key_press(b.editor_key, modifiers());
        }
    }
}

} // namespace

void draw_pattern_canvas(Editor& editor, const i18n::Translator& tr, CanvasState& state,
                         float reserve_height) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImVec2 size = ImGui::GetContentRegionAvail();
    size.y -= reserve_height;
    if (size.x <= 0.0F || size.y <= 0.0F) {
        return;
    }
    editor.view().set_canvas({origin.x, origin.y}, {size.x, size.y});
    editor.set_hit_radius(0.75 * ImGui::GetFontSize());
    editor.fit_if_pending();

    // The canvas is one invisible button: it takes the mouse, and keys while its window has focus.
    // ImGui's flag type is a plain int, so the bitwise OR is on signed values by design.
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    const int buttons = ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle;
    ImGui::InvisibleButton("###pattern_canvas", size, buttons);
    const bool hovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    const Vec2 mouse_screen{io.MousePos.x, io.MousePos.y};
    const Vec2 mouse = editor.view().to_pattern(mouse_screen);

    if (hovered && io.MouseWheel != 0.0F) {
        editor.view().zoom_at(mouse_screen, std::pow(1.25, static_cast<double>(io.MouseWheel)));
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0F)) {
        editor.view().pan_pixels({io.MouseDelta.x, io.MouseDelta.y});
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        if (ImGui::IsKeyDown(ImGuiKey_Space)) {
            state.panning = true;
        } else {
            state.pointer_down = true;
            editor.pointer_down(mouse, modifiers());
        }
    }
    if (state.panning) {
        editor.view().pan_pixels({io.MouseDelta.x, io.MouseDelta.y});
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            state.panning = false;
        }
    } else if (state.pointer_down) {
        if (io.MouseDelta.x != 0.0F || io.MouseDelta.y != 0.0F) {
            editor.pointer_move(mouse, modifiers());
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            state.pointer_down = false;
            editor.pointer_up(mouse, modifiers());
        }
    } else if (hovered && (io.MouseDelta.x != 0.0F || io.MouseDelta.y != 0.0F)) {
        editor.pointer_move(mouse, modifiers());
    }
    const bool focused = ImGui::IsWindowFocused();
    if (focused && !io.WantTextInput) {
        forward_keys(editor);
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    dl->PushClipRect(origin, end, true);
    dl->AddRectFilled(origin, end, paper_colour);
    const Painter painter(dl, editor, tr);
    painter.grid();
    std::vector<Box> placed; // piece names, seam tags and labels, which seam labels keep clear of
    for (const Piece& p : editor.display().pieces) {
        painter.piece(p, placed);
    }
    painter.seams(placed);
    painter.selection();
    painter.sew_draft();
    painter.tool_feedback(hovered);
    if (editor.display().pieces.empty()) {
        const std::string hint(tr.get("app.pattern.empty"));
        const float margin = ImGui::GetFontSize();
        const float wrap = std::max(size.x - 2.0F * margin, margin);
        const ImVec2 text = ImGui::CalcTextSize(hint.c_str(), nullptr, false, wrap);
        dl->AddText(nullptr, 0.0F,
                    {std::floor(origin.x + (size.x - text.x) * 0.5F),
                     std::floor(origin.y + (size.y - text.y) * 0.5F)},
                    ink_colour, hint.c_str(), nullptr, wrap);
    }
    if (focused) {
        // The canvas takes no ImGui navigation, so it draws its own focus frame (3:1 or more).
        const float w = 2.0F * unit_px();
        dl->AddRect({origin.x + 0.5F * w, origin.y + 0.5F * w},
                    {end.x - 0.5F * w, end.y - 0.5F * w}, select_colour, 0.0F, w);
    }
    dl->PopClipRect();
}

} // namespace fuail::app
