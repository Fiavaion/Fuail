#include "editor.hpp"

#include <fuail/core/geometry.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fuail::app::editor {

using nlohmann::json;
using pattern::Piece;

namespace {

json pt(Vec2 p) {
    return json::array({p.x, p.y});
}

const char* operation_name(fabric::BrushOperation operation) {
    switch (operation) {
    case fabric::BrushOperation::add:
        return "add";
    case fabric::BrushOperation::subtract:
        return "subtract";
    case fabric::BrushOperation::set:
        return "set";
    case fabric::BrushOperation::smooth:
        break;
    }
    return "smooth";
}

std::string channel_text(const PaintOptions& o) {
    return o.channel ? std::string(fabric::channel_name(*o.channel)) : "stiffness";
}

// The smallest closed region of the piece round a point; nullptr where there is none.
const pattern::Path* region_at(const Piece& piece, Vec2 at) {
    const pattern::Path* best = nullptr;
    double smallest = std::numeric_limits<double>::max();
    for (const pattern::Path& path : piece.internals) {
        if (path.kind != pattern::PathKind::region || !fabric::RegionTest(path).contains(at)) {
            continue;
        }
        const double area = std::abs(pattern::signed_area(path.nodes));
        if (area < smallest) {
            smallest = area;
            best = &path;
        }
    }
    return best;
}

} // namespace

const pattern::Project& Editor::live() const {
    return paint_ ? display() : project();
}

pattern::Channel Editor::painted_channel() const {
    return options_.paint.channel.value_or(pattern::Channel::bending_warp);
}

std::array<Vec2, 2> Editor::middle_line(const Piece& piece) {
    const Vec2 centre = pattern::outline_centre(piece);
    Vec2 along{0.0, 1.0};
    if (piece.grainline) {
        const Vec2 d = piece.grainline->end - piece.grainline->start;
        if (const double length = std::hypot(d.x, d.y); length > 0.0) {
            along = (1.0 / length) * d;
        }
    }
    constexpr double apart_mm = 1000.0;
    return {centre, centre + apart_mm * along};
}

std::string Editor::stroke_args(const Paint& paint) const {
    const PaintOptions& o = options_.paint;
    json points = json::array();
    for (const Vec2 p : paint.points) {
        points.push_back(pt(p));
    }
    json args{{"piece", paint.piece.to_string()},
              {"channel", channel_text(o)},
              {"operation", operation_name(o.operation)},
              {"points", std::move(points)},
              {"radius_mm", o.radius_mm},
              {"hardness", o.hardness},
              {"strength", o.strength}};
    if (o.operation != fabric::BrushOperation::smooth) {
        args["value"] = o.value;
    }
    if (const Piece* piece = pattern::find_piece(project(), paint.piece)) {
        if (o.mirror) {
            const std::array<Vec2, 2> line = middle_line(*piece);
            args["mirror_line"] = json::array({pt(line[0]), pt(line[1])});
        }
        if (o.partner && piece->symmetry) {
            args["partner"] = true;
        }
    }
    return args.dump();
}

bool Editor::paint_gradient(const Uuid& piece, Vec2 from, Vec2 to) {
    const PaintOptions& o = options_.paint;
    json args{{"piece", piece.to_string()}, {"channel", channel_text(o)},
              {"from", pt(from)},           {"to", pt(to)},
              {"from_value", o.from_value}, {"to_value", o.to_value}};
    if (const Piece* p = pattern::find_piece(project(), piece)) {
        if (const pattern::Path* region = region_at(*p, from)) {
            args["region"] = region->id.to_string();
        }
    }
    return run("map.gradient", args.dump());
}

bool Editor::paint_down(const pattern::ClothPoint& at) {
    const Piece* piece = pattern::find_piece(project(), at.piece);
    if (piece == nullptr) {
        status_ = Message{"app.error.outside_piece", {}};
        return false;
    }
    const PaintOptions& o = options_.paint;
    selection_ = {SelectionKind::piece, piece->id, {}};
    status_.reset();
    switch (o.mode) {
    case PaintMode::brush:
        paint_ = Paint{piece->id, {at.point_mm}};
        update_preview();
        return true;
    case PaintMode::fill: {
        json args{
            {"piece", piece->id.to_string()}, {"channel", channel_text(o)}, {"value", o.value}};
        if (const pattern::Path* region = region_at(*piece, at.point_mm)) {
            args["region"] = region->id.to_string();
        }
        run("map.fill", args.dump());
        return true;
    }
    case PaintMode::gradient:
        if (!points_.empty() && target_piece_ == piece->id) {
            const Vec2 from = points_.front();
            points_.clear();
            paint_gradient(piece->id, from, at.point_mm);
            return true;
        }
        target_piece_ = piece->id;
        points_ = {at.point_mm};
        paint_ = Paint{piece->id, {at.point_mm, at.point_mm}};
        return true;
    }
    return false;
}

void Editor::paint_move(const pattern::ClothPoint& at) {
    if (!paint_) {
        return;
    }
    if (at.piece != paint_->piece) {
        if (options_.paint.mode == PaintMode::brush &&
            pattern::find_piece(project(), at.piece) != nullptr) {
            paint_up();
            paint_down(at);
        }
        return;
    }
    if (options_.paint.mode == PaintMode::gradient) {
        paint_->points[1] = at.point_mm;
        cursor_ = at.point_mm;
        constexpr double least_mm = 5.0; // a shorter drag is a click
        const Vec2 d = at.point_mm - paint_->points[0];
        paint_->moved = std::hypot(d.x, d.y) > least_mm;
        return;
    }
    // Points no closer than this still follow the pointer smoothly, and keep long strokes quick.
    const Vec2 d = at.point_mm - paint_->points.back();
    if (std::hypot(d.x, d.y) < std::max(0.5, options_.paint.radius_mm / 8.0)) {
        return;
    }
    paint_->points.push_back(at.point_mm);
    update_preview();
}

void Editor::paint_up() {
    if (!paint_) {
        return;
    }
    if (options_.paint.mode == PaintMode::gradient) {
        const Paint drag = *paint_;
        paint_.reset();
        if (drag.moved) {
            points_.clear();
            paint_gradient(drag.piece, drag.points[0], drag.points[1]);
        }
        return; // a click: the other end is still to come
    }
    const std::string args = stroke_args(*paint_);
    paint_.reset();
    if (!run("map.stroke", args)) {
        preview_.reset();
    }
}

bool Editor::clear_paint() {
    const Piece* p = selected_piece();
    return p != nullptr && run("map.clear", json{{"piece", p->id.to_string()},
                                                 {"channel", channel_text(options_.paint)}}
                                                .dump());
}

bool Editor::add_interfacing(std::string_view preset) {
    const Piece* p = selected_piece();
    if (p == nullptr) {
        return false;
    }
    json args{{"piece", p->id.to_string()}, {"preset", preset}};
    if (selection_.kind == SelectionKind::internal) {
        const bool region =
            std::any_of(p->internals.begin(), p->internals.end(), [&](const pattern::Path& path) {
                return path.id == selection_.item && path.kind == pattern::PathKind::region;
            });
        if (!region) {
            return false;
        }
        args["region"] = selection_.item.to_string();
    }
    return run("interfacing.add", args.dump());
}

bool Editor::set_interfacing(const Uuid& interfacing, std::string_view key, double value) {
    json args{{"interfacing", interfacing.to_string()}};
    args[std::string(key)] = value;
    return run("interfacing.set", args.dump());
}

bool Editor::delete_interfacing(const Uuid& interfacing) {
    return run("interfacing.delete", json{{"interfacing", interfacing.to_string()}}.dump());
}

} // namespace fuail::app::editor
