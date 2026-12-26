#include "editor.hpp"

#include "body.hpp"
#include "project_file.hpp"
#include "seams.hpp"

#include <fuail/core/geometry.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/samples.hpp>
#include <fuail/core/sewing.hpp>
#include <fuail/core/svg.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace fuail::app::editor {

using nlohmann::json;
using pattern::Node;
using pattern::Piece;
using pattern::Project;

namespace {

// A pointer that moves less than this many pixels between press and release has clicked.
constexpr double drag_threshold_px = 4.0;
// Zoom step of the keyboard and of one wheel notch.
constexpr double zoom_step = 1.25;
// Arrow keys pan the view by this share of the canvas when nothing is selected.
constexpr double pan_share = 0.1;
// Shift with an arrow key moves ten grid steps.
constexpr double big_step = 10.0;
// Flattening tolerance for hit tests, mm.
constexpr double hit_flatness = 0.25;
// A point inserted this close to either end of an edge (as a fraction) is refused.
constexpr double edge_end_margin = 0.001;
// Fitting leaves this many pointer radii (about three lines of text) around the pattern, for
// edge-length labels.
constexpr double fit_margin_radii = 4.0;

// Between the pieces already drawn and imported ones.
constexpr double import_gap_mm = 50.0;

constexpr std::array<ToolInfo, 18> tool_list{{
    {Tool::select, "app.tool.select", 'V'},
    {Tool::rectangle, "app.tool.rectangle", 'R'},
    {Tool::circle, "app.tool.circle", 'C'},
    {Tool::polygon, "app.tool.polygon", 'P'},
    {Tool::add_point, "app.tool.add_point", 'A'},
    {Tool::dart, "app.tool.dart", 'D'},
    {Tool::slash, "app.tool.slash", 'X'},
    {Tool::pleat, "app.tool.pleat", 'E'},
    {Tool::notch, "app.tool.notch", 'N'},
    {Tool::grainline, "app.tool.grainline", 'G'},
    {Tool::internal_line, "app.tool.internal_line", 'L'},
    {Tool::internal_point, "app.tool.internal_point", 'I'},
    {Tool::hole, "app.tool.hole", 'H'},
    {Tool::fold, "app.tool.fold", 'F'},
    {Tool::mirror, "app.tool.mirror", 'M'},
    {Tool::tape, "app.tool.tape", 'T'},
    {Tool::sew, "app.tool.sew", 'S'},
    {Tool::paint, "app.tool.paint", 'B'},
}};

constexpr std::array<const char*, 5> path_kind_names{"mark", "fold", "pleat", "placement",
                                                     "region"};
constexpr std::array<const char*, 2> point_kind_names{"drill", "mark"};
constexpr std::array<const char*, 2> notch_kind_names{"slit", "v"};

json pt(Vec2 p) {
    return json::array({p.x, p.y});
}

double distance(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

bool inside_polygon(const std::vector<Vec2>& poly, Vec2 p) {
    bool in = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const Vec2 a = poly[i];
        const Vec2 b = poly[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) {
            in = !in;
        }
    }
    return in;
}

// The node list holding `id`, with its index and whether it is closed.
struct NodeSpot {
    const std::vector<Node>* nodes = nullptr;
    std::size_t index = 0;
    bool closed = true;
    bool outline = false;
};

NodeSpot locate(const Piece& piece, const Uuid& id) {
    const auto in = [&id](const std::vector<Node>& nodes, bool closed, bool outline) {
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].id == id) {
                return NodeSpot{&nodes, i, closed, outline};
            }
        }
        return NodeSpot{};
    };
    if (NodeSpot s = in(piece.outline, true, true); s.nodes != nullptr) {
        return s;
    }
    for (const pattern::Hole& h : piece.holes) {
        if (NodeSpot s = in(h.nodes, true, false); s.nodes != nullptr) {
            return s;
        }
    }
    for (const pattern::Path& path : piece.internals) {
        if (NodeSpot s = in(path.nodes, path.closed, false); s.nodes != nullptr) {
            return s;
        }
    }
    return {};
}

template <typename T>
bool has_id(const std::vector<T>& list, const Uuid& id) {
    return std::any_of(list.begin(), list.end(), [&id](const T& x) { return x.id == id; });
}

const Piece* piece_of(const Project& project, const Selection& s) {
    return s.kind == SelectionKind::none ? nullptr : pattern::find_piece(project, s.piece);
}

} // namespace

std::span<const ToolInfo> tools() {
    return tool_list;
}

const Node* find_any_node(const Piece& piece, const Uuid& id) {
    const NodeSpot s = locate(piece, id);
    return s.nodes == nullptr ? nullptr : &(*s.nodes)[s.index];
}

Vec2 notch_position(const Piece& piece, const pattern::Notch& notch) {
    for (std::size_t i = 0; i < piece.outline.size(); ++i) {
        if (piece.outline[i].id == notch.edge) {
            const pattern::Cubic c = pattern::loop_segment(piece.outline, i);
            return pattern::point_at(c, pattern::parameter_at_fraction(c, notch.fraction));
        }
    }
    return {};
}

bool inside_piece(const Piece& piece, Vec2 p) {
    if (!inside_polygon(pattern::flatten_loop(piece.outline, hit_flatness), p)) {
        return false;
    }
    return std::none_of(piece.holes.begin(), piece.holes.end(), [p](const pattern::Hole& h) {
        return inside_polygon(pattern::flatten_loop(h.nodes, hit_flatness), p);
    });
}

Editor::Editor() = default;

const Project& Editor::display() const {
    return preview_ ? *preview_ : doc_.project();
}

// --- document ----------------------------------------------------------------------------------

namespace {

// A refused command's reason in garment-making words (NFR-UX-01): the core's messages name
// commands and project paths, which suit the command line, not the pattern window.
Message refusal(const Message& error) {
    // Anything wrong with a seam's stretches (ADR 0003) gets one plain explanation.
    for (const auto& [name, value] : error.args) {
        if (name == "path" && value.starts_with("seams[")) {
            return Message{"app.refusal.seam", {}};
        }
    }
    static constexpr std::array<std::pair<std::string_view, const char*>, 11> plain{{
        {"command.error.cut_end", "app.refusal.cut_end"},
        {"command.error.cut_line", "app.refusal.cut_line"},
        {"command.error.cut_width", "app.refusal.cut_width"},
        {"command.error.dart", "app.refusal.dart"},
        {"command.error.fold", "app.refusal.fold"},
        {"command.error.not_cubic", "app.refusal.curve"},
        {"project.error.degenerate", "app.refusal.shape"},
        {"project.error.winding", "app.refusal.shape"},
        {"command.error.bad_value", "app.refusal.value"},
        {"project.error.bad_value", "app.refusal.value"},
        {"project.error.bad_reference", "app.refusal.value"},
    }};
    if (error.key.starts_with("map.error.") || error.key.starts_with("fabric.measure.error.")) {
        return error; // written for the user already
    }
    for (const auto& [core, app] : plain) {
        if (core == error.key) {
            return Message{app, {}};
        }
    }
    return Message{"app.refusal.other", {}};
}

} // namespace

bool Editor::alter(const fit::Alteration& alteration) {
    return run("pattern.steps", fit::steps_json(alteration));
}

bool Editor::run(std::string_view name, const std::string& args_json) {
    if (const std::optional<Message> error = doc_.run(name, args_json)) {
        status_ = refusal(*error);
        return false;
    }
    status_.reset();
    after_change();
    return true;
}

void Editor::after_change() {
    preview_.reset();
    const Project& p = doc_.project();
    if (sew_cursor_) {
        const Piece* piece = pattern::find_piece(p, sew_cursor_->piece);
        if (piece == nullptr || !pattern::find_segment(*piece, sew_cursor_->edge)) {
            sew_cursor_.reset();
        }
    }
    if (selection_.kind == SelectionKind::seam) {
        if (selected_seam() == nullptr) {
            selection_ = {};
        }
        return;
    }
    const Piece* piece = piece_of(p, selection_);
    if (piece == nullptr) {
        selection_ = {};
        return;
    }
    bool exists = true;
    switch (selection_.kind) {
    case SelectionKind::none:
    case SelectionKind::piece:
    case SelectionKind::seam: // kept or cleared above
        break;
    case SelectionKind::node:
        exists = find_any_node(*piece, selection_.item) != nullptr;
        break;
    case SelectionKind::edge:
        exists = pattern::find_outline_node(*piece, selection_.item) != nullptr;
        break;
    case SelectionKind::notch:
        exists = has_id(piece->notches, selection_.item);
        break;
    case SelectionKind::point:
        exists = has_id(piece->points, selection_.item);
        break;
    case SelectionKind::internal:
        exists = has_id(piece->internals, selection_.item);
        break;
    case SelectionKind::hole:
        exists = has_id(piece->holes, selection_.item);
        break;
    }
    if (!exists) {
        selection_ = {SelectionKind::piece, piece->id, {}};
    }
}

bool Editor::undo() {
    cancel_tool();
    if (!doc_.undo()) {
        return false;
    }
    status_.reset();
    after_change();
    return true;
}

bool Editor::redo() {
    cancel_tool();
    if (!doc_.redo()) {
        return false;
    }
    status_.reset();
    after_change();
    return true;
}

void Editor::new_project() {
    doc_ = pattern::Document();
    ++project_number_;
    files_.clear();
    saved_ = {};
    path_.reset();
    selection_ = {};
    status_.reset();
    cancel_tool();
    view_.reset({300.0, 250.0}, 1.5);
}

std::optional<Message> Editor::open(const std::string& path) {
    Message error;
    std::optional<pattern::ProjectFile> file = load_project_file(path, error);
    if (!file) {
        return error;
    }
    doc_ = pattern::Document(file->project);
    ++project_number_;
    files_ = std::move(file->files);
    saved_ = doc_.project();
    path_ = path;
    selection_ = {};
    status_.reset();
    cancel_tool();
    fit_all();
    return std::nullopt;
}

std::optional<Message> Editor::recover(const std::string& file,
                                       const std::optional<std::string>& project) {
    if (std::optional<Message> error = open(file)) {
        return error;
    }
    // Compared with what is on the disk, as after an open or a save.
    std::optional<pattern::ProjectFile> on_disk;
    if (Message unreadable; project) {
        on_disk = load_project_file(*project, unreadable);
    }
    saved_ = on_disk ? on_disk->project : pattern::Project();
    path_ = project;
    return std::nullopt;
}

pattern::ProjectFile Editor::contents() const {
    // An avatar mesh the body no longer uses, a picture no fabric or background shows, or a
    // recording no longer in the project stays in memory, for undo, but is not written.
    std::map<std::string, std::vector<std::uint8_t>> written = files_;
    std::set<std::string> used = body_entries(doc_.project().scene.body, files_);
    for (const pattern::ProjectFabric& f : doc_.project().fabrics) {
        for (std::string& image : fabric::images_of(f.fabric)) {
            used.insert(std::move(image));
        }
    }
    for (const pattern::Background& b : doc_.project().backgrounds) {
        used.insert(b.image);
    }
    for (const pattern::Recording& r : doc_.project().motion.recordings) {
        used.insert(r.file);
    }
    std::erase_if(written, [&](const auto& entry) {
        return (entry.first.starts_with("bodies/") || entry.first.starts_with("images/") ||
                entry.first.starts_with("motion/")) &&
               !used.contains(entry.first);
    });
    return {doc_.project(), std::move(written)};
}

std::optional<Message> Editor::save(const std::string& path) {
    Message error;
    if (!save_project_file(path, contents(), error)) {
        return error;
    }
    saved_ = doc_.project();
    path_ = path;
    return std::nullopt;
}

bool Editor::add_pattern(std::vector<Piece> pieces, std::vector<pattern::Background> backgrounds,
                         std::vector<pattern::Seam> seams) {
    // Beside the pieces already here, level with the foot of the pattern.
    const auto reach = [](const std::vector<Piece>& of, Vec2& lo, Vec2& hi) {
        lo = {std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};
        hi = {std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest()};
        for (const Piece& piece : of) {
            for (const Vec2 p : pattern::cut_line(piece)) {
                lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
                hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
            }
        }
    };
    if (!doc_.project().pieces.empty() && !pieces.empty()) {
        Vec2 here_lo;
        Vec2 here_hi;
        Vec2 new_lo;
        Vec2 new_hi;
        reach(doc_.project().pieces, here_lo, here_hi);
        reach(pieces, new_lo, new_hi);
        for (const pattern::Background& b : backgrounds) {
            new_lo.x = std::min(new_lo.x, b.origin.x);
        }
        const Vec2 shift{here_hi.x + import_gap_mm - new_lo.x, here_lo.y - new_lo.y};
        io::translate(pieces, shift);
        for (pattern::Background& b : backgrounds) {
            b.origin = b.origin + shift;
        }
    }
    Project imported;
    imported.pieces = std::move(pieces);
    imported.backgrounds = std::move(backgrounds);
    imported.seams = std::move(seams);
    const json text = json::parse(pattern::to_json(imported));
    if (!run("pattern.add", json{{"pieces", text.at("pieces")},
                                 {"seams", text.at("seams")},
                                 {"backgrounds", text.at("backgrounds")}}
                                .dump())) {
        return false;
    }
    fit_all();
    return true;
}

bool Editor::add_block(std::string_view kind, const pattern::BlockNames& names) {
    if (!run("block.add", json{{"kind", kind},
                               {"front", names.front},
                               {"back", names.back},
                               {"sleeve", names.sleeve}}
                              .dump())) {
        return false;
    }
    fit_all();
    return true;
}

void Editor::open_sample(std::string_view id) {
    new_project();
    doc_ = pattern::Document(pattern::sample(id));
    saved_ = doc_.project();
    fit_all();
}

bool Editor::add_sample(std::string_view id) {
    if (!run("sample.add", json{{"sample", id}}.dump())) {
        return false;
    }
    fit_all();
    const pattern::Body& body = doc_.project().scene.body;
    if (body.source != pattern::BodySource::builtin ||
        body.pose != pattern::sample(id).scene.body.pose) {
        status_ = Message{"app.note.sample_pose", {}};
    }
    return true;
}

std::string Editor::new_piece_name() const {
    const std::string number = std::to_string(doc_.project().pieces.size() + 1);
    return i18n::substitute(piece_name_format_, {{"number", number}});
}

// --- tools and view ----------------------------------------------------------------------------

void Editor::set_tool(Tool tool) {
    cancel_tool();
    tool_ = tool;
    tape_.reset();
    status_.reset();
}

void Editor::cancel_tool() {
    drag_ = {};
    preview_.reset();
    paint_.reset();
    press_.reset();
    points_.clear();
    target_piece_ = {};
    pending_edge_.reset();
    sew_ = {};
    sew_cursor_.reset();
}

void Editor::fit_all() {
    fit_pending_ = true;
}

void Editor::fit_if_pending() {
    const double width = view_.canvas_size().x;
    const bool resized = fitted_ && fitted_->width != width && fitted_->scale == view_.scale() &&
                         fitted_->centre == view_.centre();
    if (!fit_pending_ && !resized) {
        return;
    }
    fit_pending_ = false;
    Vec2 lo{std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};
    Vec2 hi{std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest()};
    bool any = false;
    for (const Piece& piece : doc_.project().pieces) {
        for (const Vec2 p : pattern::cut_line(piece)) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
            any = true;
        }
    }
    for (const pattern::Background& b : doc_.project().backgrounds) {
        const std::optional<std::array<Vec2, 4>> corners = background_corners(b);
        if (!b.visible || !corners) {
            continue;
        }
        for (const Vec2 p : *corners) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        any = true;
    }
    if (any) {
        view_.fit(lo, hi, fit_margin_radii * hit_radius_px_);
        fitted_ = Fitted{.width = width, .scale = view_.scale(), .centre = view_.centre()};
    }
}

Vec2 Editor::snapped(Vec2 at, Modifiers mods, std::optional<Vec2> from) {
    snap_.reset();
    if (mods.shift) {
        return at;
    }
    pattern::SnapSettings s;
    s.radius_mm = hit_radius_mm();
    s.points = snapping_.points;
    s.edges = snapping_.edges;
    s.grid = snapping_.grid;
    s.grid_mm = snapping_.grid_mm;
    if (snapping_.angle && from) {
        s.from = from;
    }
    snap_ = pattern::snap(doc_.project(), at, s);
    return snap_ ? snap_->position : at;
}

std::optional<EdgeHit> Editor::edge_at(Vec2 at, bool outline_only) const {
    std::optional<EdgeHit> best;
    double best_distance = hit_radius_mm();
    const auto scan = [&](const Piece& piece, const std::vector<Node>& nodes, bool closed,
                          bool outline, const Uuid& owner) {
        const std::size_t count = closed ? nodes.size() : nodes.size() - 1;
        for (std::size_t i = 0; i < count; ++i) {
            const pattern::Cubic c = pattern::loop_segment(nodes, i);
            const pattern::Closest hit = pattern::closest_point(c, at);
            if (hit.distance <= best_distance) {
                best_distance = hit.distance;
                const double total = pattern::length(c);
                best = EdgeHit{piece.id,
                               nodes[i].id,
                               total > 0.0 ? pattern::length_to(c, hit.t) / total : 0.0,
                               pattern::point_at(c, hit.t),
                               outline,
                               owner};
            }
        }
    };
    const std::vector<Piece>& pieces = doc_.project().pieces;
    for (auto it = pieces.rbegin(); it != pieces.rend(); ++it) {
        scan(*it, it->outline, true, true, {});
        if (outline_only) {
            continue;
        }
        for (const pattern::Hole& h : it->holes) {
            scan(*it, h.nodes, true, false, h.id);
        }
        for (const pattern::Path& path : it->internals) {
            scan(*it, path.nodes, path.closed, false, path.id);
        }
    }
    return best;
}

const Piece* Editor::piece_at(Vec2 at) const {
    const std::vector<Piece>& pieces = doc_.project().pieces;
    for (auto it = pieces.rbegin(); it != pieces.rend(); ++it) {
        if (inside_piece(*it, at)) {
            return &*it;
        }
    }
    return nullptr;
}

std::vector<Handle> Editor::handles() const {
    std::vector<Handle> out;
    if (selection_.kind != SelectionKind::node && selection_.kind != SelectionKind::edge) {
        return out;
    }
    const Piece* piece = piece_of(display(), selection_);
    if (piece == nullptr) {
        return out;
    }
    const NodeSpot s = locate(*piece, selection_.item);
    if (s.nodes == nullptr) {
        return out;
    }
    const std::vector<Node>& nodes = *s.nodes;
    const auto add = [&](std::size_t i) {
        const Node& n = nodes[i];
        const bool has_segment = s.closed || i + 1 < nodes.size();
        if (!has_segment || n.segment != pattern::SegmentKind::cubic) {
            return;
        }
        const Node& next = nodes[(i + 1) % nodes.size()];
        out.push_back({n.id, true, n.handle_out, n.position});
        out.push_back({n.id, false, n.handle_in, next.position});
    };
    add(s.index);
    if (selection_.kind == SelectionKind::node && (s.index > 0 || s.closed)) {
        add(s.index > 0 ? s.index - 1 : nodes.size() - 1);
    }
    return out;
}

Selection Editor::hit_test(Vec2 at, Drag& drag) const {
    const double r = hit_radius_mm();
    for (const Handle& h : handles()) {
        if (distance(h.position, at) <= r) {
            drag.kind = h.out ? DragKind::handle_out : DragKind::handle_in;
            drag.node = h.node;
            return selection_;
        }
    }
    const std::vector<Piece>& pieces = doc_.project().pieces;
    // Nodes, then notches, then internal points: the nearest within reach, topmost piece first.
    std::optional<Selection> best;
    double best_distance = r;
    const auto consider = [&](const Piece& p, Vec2 position, SelectionKind kind, const Uuid& id) {
        const double d = distance(position, at);
        if (d <= best_distance) {
            best_distance = d;
            best = Selection{kind, p.id, id};
        }
    };
    for (auto it = pieces.rbegin(); it != pieces.rend() && !best; ++it) {
        for (const Node& n : it->outline) {
            consider(*it, n.position, SelectionKind::node, n.id);
        }
        for (const pattern::Hole& h : it->holes) {
            for (const Node& n : h.nodes) {
                consider(*it, n.position, SelectionKind::node, n.id);
            }
        }
        for (const pattern::Path& path : it->internals) {
            for (const Node& n : path.nodes) {
                consider(*it, n.position, SelectionKind::node, n.id);
            }
        }
    }
    for (auto it = pieces.rbegin(); it != pieces.rend() && !best; ++it) {
        for (const pattern::Notch& n : it->notches) {
            consider(*it, notch_position(*it, n), SelectionKind::notch, n.id);
        }
    }
    for (auto it = pieces.rbegin(); it != pieces.rend() && !best; ++it) {
        for (const pattern::InternalPoint& p : it->points) {
            consider(*it, p.position, SelectionKind::point, p.id);
        }
    }
    if (best) {
        drag.kind = best->kind == SelectionKind::node    ? DragKind::node
                    : best->kind == SelectionKind::notch ? DragKind::notch
                                                         : DragKind::point;
        return *best;
    }
    if (const std::optional<EdgeHit> e = edge_at(at, false)) {
        drag.kind = DragKind::piece;
        if (e->outline) {
            return {SelectionKind::edge, e->piece, e->edge};
        }
        const Piece* p = pattern::find_piece(doc_.project(), e->piece);
        const bool hole = p != nullptr && has_id(p->holes, e->owner);
        return {hole ? SelectionKind::hole : SelectionKind::internal, e->piece, e->owner};
    }
    if (const std::optional<Uuid> seam = seam_at(at, false)) {
        drag.kind = DragKind::none;
        return {SelectionKind::seam, {}, *seam};
    }
    if (const Piece* p = piece_at(at)) {
        drag.kind = DragKind::piece;
        return {SelectionKind::piece, p->id, {}};
    }
    drag.kind = DragKind::none;
    for (const pattern::Background& b : doc_.project().backgrounds) { // the last is on top
        const std::optional<std::array<Vec2, 4>> corners = background_corners(b);
        if (b.visible && !b.locked && corners &&
            inside_polygon({corners->begin(), corners->end()}, at)) {
            drag.kind = DragKind::background;
            drag.node = b.id;
        }
    }
    return {};
}

// --- pointer input -----------------------------------------------------------------------------

void Editor::pointer_down(Vec2 at, Modifiers mods) {
    cursor_ = at;
    if (tool_ == Tool::select) {
        Drag d;
        d.start = at;
        d.current = at;
        selection_ = hit_test(at, d);
        d.target = selection_;
        drag_ = d;
        status_.reset();
        return;
    }
    if (tool_ == Tool::paint) {
        const Piece* piece = piece_at(at);
        paint_down({piece != nullptr ? piece->id : Uuid{}, at});
        return;
    }
    press_ = snapped(at, mods, points_.empty() ? std::nullopt : std::optional(points_.back()));
}

void Editor::pointer_move(Vec2 at, Modifiers mods) {
    cursor_ = at;
    keyboard_cursor_ = false;
    if (tool_ == Tool::select) {
        if (drag_.kind == DragKind::none) {
            return;
        }
        if (!drag_.moved && distance(at, drag_.start) * view_.scale() > drag_threshold_px) {
            drag_.moved = true;
        }
        if (!drag_.moved) {
            return;
        }
        const bool snaps = drag_.kind == DragKind::node || drag_.kind == DragKind::point ||
                           drag_.kind == DragKind::handle_in || drag_.kind == DragKind::handle_out;
        drag_.current = snaps ? snapped(at, mods, std::nullopt) : at;
        update_preview();
        return;
    }
    snap_.reset();
    if (tool_ == Tool::paint) {
        if (paint_) {
            paint_move({paint_->piece, at}); // past the outline too, to paint up to the edge
        }
        return;
    }
    const bool edge_tool = tool_ == Tool::add_point || tool_ == Tool::notch ||
                           tool_ == Tool::fold || tool_ == Tool::sew || tool_ == Tool::slash ||
                           tool_ == Tool::pleat || (tool_ == Tool::dart && !pending_edge_);
    if (edge_tool && !mods.shift) {
        const bool outline_only = tool_ != Tool::add_point && tool_ != Tool::sew;
        if (const std::optional<EdgeHit> e = edge_at(at, outline_only)) {
            snap_ =
                pattern::Snap{e->position, pattern::SnapKind::edge, e->piece, e->edge, e->fraction};
        }
        return;
    }
    cursor_ = snapped(at, mods, points_.empty() ? std::nullopt : std::optional(points_.back()));
}

void Editor::pointer_up(Vec2 at, Modifiers mods) {
    if (tool_ == Tool::select) {
        if (drag_.kind != DragKind::none && drag_.moved) {
            std::string name;
            if (const std::optional<std::string> args = drag_command(name)) {
                run(name, *args);
            }
        }
        drag_ = {};
        preview_.reset();
        return;
    }
    if (tool_ == Tool::paint) {
        paint_up();
        return;
    }
    if (press_) {
        const Vec2 press = *press_;
        press_.reset();
        tool_click(at, press, mods);
    }
}

void Editor::click(Vec2 at, Modifiers mods) {
    pointer_down(at, mods);
    pointer_up(at, mods);
}

std::optional<std::string> Editor::drag_command(std::string& name) const {
    const Project& p = doc_.project();
    if (drag_.kind == DragKind::background) {
        const auto b = std::ranges::find(p.backgrounds, drag_.node, &pattern::Background::id);
        if (b == p.backgrounds.end()) {
            return std::nullopt;
        }
        name = "background.set";
        return json{{"background", b->id.to_string()},
                    {"origin", pt(b->origin + drag_.current - drag_.start)}}
            .dump();
    }
    const Piece* piece = pattern::find_piece(p, drag_.target.piece);
    if (piece == nullptr) {
        return std::nullopt;
    }
    json args{{"piece", piece->id.to_string()}};
    switch (drag_.kind) {
    case DragKind::none:
    case DragKind::background: // above
        return std::nullopt;
    case DragKind::piece:
        name = "piece.move";
        args["offset"] = pt(drag_.current - drag_.start);
        break;
    case DragKind::node:
        name = "node.move";
        args["node"] = drag_.target.item.to_string();
        args["position"] = pt(drag_.current);
        break;
    case DragKind::handle_out:
    case DragKind::handle_in: {
        const Node* n = find_any_node(*piece, drag_.node);
        if (n == nullptr) {
            return std::nullopt;
        }
        const bool out = drag_.kind == DragKind::handle_out;
        name = "segment.set_handles";
        args["node"] = n->id.to_string();
        args["handle_out"] = pt(out ? drag_.current : n->handle_out);
        args["handle_in"] = pt(out ? n->handle_in : drag_.current);
        break;
    }
    case DragKind::notch: {
        // The nearest place on the same piece's outline.
        double best = std::numeric_limits<double>::max();
        for (std::size_t i = 0; i < piece->outline.size(); ++i) {
            const pattern::Cubic c = pattern::loop_segment(piece->outline, i);
            const pattern::Closest hit = pattern::closest_point(c, drag_.current);
            if (hit.distance < best) {
                best = hit.distance;
                const double total = pattern::length(c);
                args["edge"] = piece->outline[i].id.to_string();
                args["fraction"] = total > 0.0 ? pattern::length_to(c, hit.t) / total : 0.0;
            }
        }
        name = "notch.move";
        args["notch"] = drag_.target.item.to_string();
        break;
    }
    case DragKind::point:
        name = "point.move";
        args["point"] = drag_.target.item.to_string();
        args["position"] = pt(drag_.current);
        break;
    }
    return args.dump();
}

void Editor::update_preview() {
    std::string name = "map.stroke";
    const std::optional<std::string> args =
        paint_ ? std::optional(stroke_args(*paint_)) : drag_command(name);
    if (!args) {
        preview_.reset();
        return;
    }
    pattern::Document scratch(doc_.project(), UuidSource(0));
    if (scratch.run(name, *args)) {
        preview_.reset(); // refused: show the project as it is
    } else {
        preview_ = scratch.project();
    }
}

void Editor::draft(const EdgeHit& from, const EdgeHit& to) {
    const Piece& piece = *pattern::find_piece(doc_.project(), from.piece);
    // A click close to a corner means the corner.
    const auto place = [&](const EdgeHit& hit) {
        const auto i = static_cast<std::size_t>(
            std::ranges::find(piece.outline, hit.edge, &Node::id) - piece.outline.begin());
        const Node& start = piece.outline[i];
        const Node& end = piece.outline[(i + 1) % piece.outline.size()];
        const double near = 0.5 * hit_radius_mm();
        if (distance(hit.position, start.position) <= near) {
            return json{{"edge", start.id.to_string()}, {"fraction", 0.0}};
        }
        if (distance(hit.position, end.position) <= near) {
            return json{{"edge", end.id.to_string()}, {"fraction", 0.0}};
        }
        return json{{"edge", start.id.to_string()}, {"fraction", hit.fraction}};
    };
    json args{{"piece", from.piece.to_string()}, {"from", place(from)}, {"to", place(to)}};
    const char* name = "piece.slash";
    if (tool_ == Tool::pleat) {
        name = "piece.add_pleats";
        args["kind"] = options_.pleat_kind;
        args["count"] = options_.pleats;
        args["depth_mm"] = options_.pleat_depth;
        args["spacing_mm"] = options_.pleat_spacing;
        args["turned"] = options_.pleats_turned;
    } else {
        args["open_from_mm"] = options_.open_from;
        args["open_to_mm"] = options_.open_to;
        if (options_.cuts > 1) {
            name = "piece.add_fullness";
            args["from"] = from.edge.to_string();
            args["to"] = to.edge.to_string();
            args["count"] = options_.cuts;
        }
    }
    if (run(name, args.dump())) {
        selection_ = {SelectionKind::piece, from.piece, {}};
    }
}

void Editor::tool_click(Vec2 raw, Vec2 press, Modifiers mods) {
    const std::optional<Vec2> from = points_.empty() ? std::nullopt : std::optional(points_.back());
    const Vec2 q = snapped(raw, mods, from);
    const bool dragged = distance(press, q) * view_.scale() > drag_threshold_px;
    const auto fail = [this](const char* key) { status_ = Message{key, {}}; };
    const auto inside_target = [&](Vec2 p) {
        if (points_.empty()) {
            const Piece* piece = piece_at(p);
            if (piece == nullptr) {
                return false;
            }
            target_piece_ = piece->id;
            return true;
        }
        const Piece* piece = pattern::find_piece(doc_.project(), target_piece_);
        return piece != nullptr && inside_piece(*piece, p);
    };

    switch (tool_) {
    case Tool::select:
    case Tool::paint: // paint_down() and paint_up()
        return;
    case Tool::sew:
        sew_click(press, q, dragged);
        return;
    case Tool::rectangle: {
        Vec2 origin = press;
        double w = options_.rectangle_width;
        double h = options_.rectangle_height;
        if (dragged) {
            origin = {std::min(press.x, q.x), std::min(press.y, q.y)};
            w = std::abs(q.x - press.x);
            h = std::abs(q.y - press.y);
        }
        if (!(w > 0.0 && h > 0.0)) {
            fail("app.error.zero_size");
            return;
        }
        const Uuid id = ids_.next();
        if (run("piece.create_rectangle", json{{"id", id.to_string()},
                                               {"name", new_piece_name()},
                                               {"origin", pt(origin)},
                                               {"width", w},
                                               {"height", h}}
                                              .dump())) {
            selection_ = {SelectionKind::piece, id, {}};
        }
        return;
    }
    case Tool::circle: {
        const double r = dragged ? distance(press, q) : options_.circle_radius;
        const Uuid id = ids_.next();
        if (run("piece.create_circle", json{{"id", id.to_string()},
                                            {"name", new_piece_name()},
                                            {"centre", pt(press)},
                                            {"radius", r}}
                                           .dump())) {
            selection_ = {SelectionKind::piece, id, {}};
        }
        return;
    }
    case Tool::polygon:
    case Tool::hole:
    case Tool::internal_line: {
        const bool closes =
            tool_ != Tool::internal_line || options_.line_kind == pattern::PathKind::region;
        if (closes && points_.size() >= 3 && distance(q, points_.front()) <= hit_radius_mm()) {
            finish_path();
            return;
        }
        if (tool_ != Tool::polygon && !inside_target(q)) {
            fail("app.error.outside_piece");
            return;
        }
        points_.push_back(q);
        status_.reset();
        return;
    }
    case Tool::add_point: {
        const std::optional<EdgeHit> e = edge_at(raw, false);
        if (!e) {
            fail("app.error.no_edge");
            return;
        }
        if (e->fraction <= edge_end_margin || e->fraction >= 1.0 - edge_end_margin) {
            fail("app.error.edge_end");
            return;
        }
        const Uuid id = ids_.next();
        if (run("node.insert", json{{"piece", e->piece.to_string()},
                                    {"id", id.to_string()},
                                    {"node", e->edge.to_string()},
                                    {"fraction", e->fraction}}
                                   .dump())) {
            selection_ = {SelectionKind::node, e->piece, id};
        }
        return;
    }
    case Tool::dart: {
        if (!pending_edge_) {
            pending_edge_ = edge_at(raw, true);
            if (!pending_edge_) {
                fail("app.error.no_edge");
            } else {
                status_.reset();
            }
            return;
        }
        const EdgeHit e = *pending_edge_;
        pending_edge_.reset();
        run("dart.add", json{{"piece", e.piece.to_string()},
                             {"edge", e.edge.to_string()},
                             {"fraction", e.fraction},
                             {"width", options_.dart_width},
                             {"apex", pt(q)}}
                            .dump());
        return;
    }
    case Tool::slash:
    case Tool::pleat: {
        const std::optional<EdgeHit> e = edge_at(raw, true);
        if (!e) {
            fail("app.error.no_edge");
        } else if (!pending_edge_) {
            pending_edge_ = e;
            status_.reset();
        } else if (e->piece != pending_edge_->piece) {
            fail("app.error.other_piece");
        } else {
            const EdgeHit start = *pending_edge_;
            pending_edge_.reset();
            draft(start, *e);
        }
        return;
    }
    case Tool::notch: {
        const std::optional<EdgeHit> e = edge_at(raw, true);
        if (!e) {
            fail("app.error.no_edge");
            return;
        }
        const Uuid id = ids_.next();
        if (run("notch.add",
                json{{"piece", e->piece.to_string()},
                     {"id", id.to_string()},
                     {"edge", e->edge.to_string()},
                     {"fraction", e->fraction},
                     {"kind", notch_kind_names.at(static_cast<std::size_t>(options_.notch_kind))}}
                    .dump())) {
            selection_ = {SelectionKind::notch, e->piece, id};
        }
        return;
    }
    case Tool::grainline: {
        if (points_.empty()) {
            if (inside_target(q)) {
                points_.push_back(q);
                status_.reset();
            } else {
                fail("app.error.outside_piece");
            }
            return;
        }
        if (distance(q, points_.front()) * view_.scale() <= drag_threshold_px) {
            fail("app.error.same_point");
            return;
        }
        const Vec2 start = points_.front();
        const Uuid piece = target_piece_;
        cancel_tool();
        run("grainline.set",
            json{{"piece", piece.to_string()}, {"start", pt(start)}, {"end", pt(q)}}.dump());
        return;
    }
    case Tool::internal_point: {
        const Piece* piece = piece_at(q);
        if (piece == nullptr) {
            fail("app.error.outside_piece");
            return;
        }
        const Uuid id = ids_.next();
        const Uuid piece_id = piece->id;
        if (run("point.add",
                json{{"piece", piece_id.to_string()},
                     {"id", id.to_string()},
                     {"position", pt(q)},
                     {"kind", point_kind_names.at(static_cast<std::size_t>(options_.point_kind))}}
                    .dump())) {
            selection_ = {SelectionKind::point, piece_id, id};
        }
        return;
    }
    case Tool::fold: {
        const std::optional<EdgeHit> e = edge_at(raw, true);
        if (!e) {
            fail("app.error.no_edge");
            return;
        }
        run("fold.set",
            json{{"piece", e->piece.to_string()}, {"edge", e->edge.to_string()}}.dump());
        return;
    }
    case Tool::mirror: {
        const Piece* selected = piece_of(doc_.project(), selection_);
        if (selected == nullptr) {
            if (const Piece* p = piece_at(q)) {
                selection_ = {SelectionKind::piece, p->id, {}};
                status_.reset();
            } else {
                fail("app.error.need_piece");
            }
            return;
        }
        if (points_.empty()) {
            points_.push_back(q);
            status_.reset();
            return;
        }
        if (distance(q, points_.front()) * view_.scale() <= drag_threshold_px) {
            fail("app.error.same_point");
            return;
        }
        const Vec2 a = points_.front();
        const Uuid source = selected->id;
        points_.clear();
        const Uuid id = ids_.next();
        if (run("piece.mirror", json{{"piece", source.to_string()},
                                     {"id", id.to_string()},
                                     {"axis_start", pt(a)},
                                     {"axis_end", pt(q)},
                                     {"linked", options_.mirror_linked}}
                                    .dump())) {
            selection_ = {SelectionKind::piece, id, {}};
        }
        return;
    }
    case Tool::tape: {
        const std::optional<EdgeHit> on_outline = edge_at(q, true);
        if (points_.empty()) {
            tape_.reset();
            points_.push_back(q);
            pending_edge_ = on_outline;
            return;
        }
        TapeReading reading{points_.front(), q, distance(points_.front(), q), std::nullopt};
        if (pending_edge_ && on_outline && pending_edge_->piece == on_outline->piece) {
            if (const Piece* piece = pattern::find_piece(doc_.project(), on_outline->piece)) {
                const std::optional<double> d = pattern::outline_distance(
                    *piece, {pending_edge_->edge, pending_edge_->fraction},
                    {on_outline->edge, on_outline->fraction});
                if (d) {
                    const double total = pattern::loop_length(piece->outline);
                    reading.along = std::min(*d, total - *d);
                }
            }
        }
        tape_ = reading;
        points_.clear();
        pending_edge_.reset();
        return;
    }
    }
}

void Editor::finish_path() {
    const auto too_few = [this](int count) {
        status_ = Message{"app.error.too_few_points", {{"count", std::to_string(count)}}};
    };
    json points = json::array();
    for (const Vec2 p : points_) {
        points.push_back(pt(p));
    }
    const Uuid id = ids_.next();
    const Uuid piece = target_piece_;
    if (tool_ == Tool::polygon) {
        if (points_.size() < 3) {
            too_few(3);
            return;
        }
        cancel_tool();
        if (run("piece.create_polygon",
                json{{"id", id.to_string()}, {"name", new_piece_name()}, {"points", points}}
                    .dump())) {
            selection_ = {SelectionKind::piece, id, {}};
        }
    } else if (tool_ == Tool::hole) {
        if (points_.size() < 3) {
            too_few(3);
            return;
        }
        cancel_tool();
        if (run("hole.add",
                json{{"piece", piece.to_string()}, {"id", id.to_string()}, {"points", points}}
                    .dump())) {
            selection_ = {SelectionKind::hole, piece, id};
        }
    } else if (tool_ == Tool::internal_line) {
        const bool region = options_.line_kind == pattern::PathKind::region;
        if (points_.size() < (region ? 3U : 2U)) {
            too_few(region ? 3 : 2);
            return;
        }
        cancel_tool();
        if (run("internal.add",
                json{{"piece", piece.to_string()},
                     {"id", id.to_string()},
                     {"kind", path_kind_names.at(static_cast<std::size_t>(options_.line_kind))},
                     {"points", points}}
                    .dump())) {
            selection_ = {SelectionKind::internal, piece, id};
        }
    }
}

// --- keys --------------------------------------------------------------------------------------

bool Editor::key_press(Key key, Modifiers mods, char letter) {
    switch (key) {
    case Key::letter: {
        const auto upper = static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
        if (mods.ctrl) {
            if (upper == 'Z') {
                if (mods.shift) {
                    redo();
                } else {
                    undo();
                }
                return true;
            }
            if (upper == 'Y') {
                redo();
                return true;
            }
            return false;
        }
        for (const ToolInfo& t : tool_list) {
            if (t.shortcut == upper) {
                set_tool(t.tool);
                return true;
            }
        }
        if (upper == toggle_curve_shortcut) {
            toggle_curve();
            return true;
        }
        if (upper == unfold_shortcut) {
            unfold();
            return true;
        }
        return false;
    }
    case Key::escape:
        if (drag_.kind != DragKind::none) {
            drag_ = {};
            preview_.reset();
        } else if (!points_.empty() || pending_edge_ || press_ || paint_ || !sew_.empty()) {
            cancel_tool();
        } else if ((selection_.kind == SelectionKind::seam &&
                    (tool_ == Tool::select || tool_ == Tool::sew)) ||
                   (selection_.kind == SelectionKind::piece && tool_ == Tool::select)) {
            // A seam picked with the Sew tool too: the next Escape leaves the tool.
            selection_ = {};
        } else if (tool_ != Tool::select) {
            set_tool(Tool::select);
        } else if (selection_.kind != SelectionKind::none) {
            selection_ = {SelectionKind::piece, selection_.piece, {}};
        } else {
            return false;
        }
        return true;
    case Key::enter:
        if (tool_ == Tool::sew) {
            return sew_enter();
        }
        if (!points_.empty() &&
            (tool_ == Tool::polygon || tool_ == Tool::hole || tool_ == Tool::internal_line)) {
            finish_path();
            return true;
        }
        if (tool_ == Tool::select && selection_.kind == SelectionKind::piece) {
            if (const Piece* p = selected_piece(); p != nullptr && !p->outline.empty()) {
                selection_ = {SelectionKind::node, p->id, p->outline.front().id};
                return true;
            }
        }
        return false;
    case Key::space:
        if (tool_ == Tool::sew && sew_cursor_) {
            (sew_.on_b ? sew_.b : sew_.a)
                .push_back(whole_segment(sew_cursor_->piece, sew_cursor_->edge));
            status_.reset();
            return true;
        }
        // A click at the keyboard cursor, once the arrow keys have placed it. Otherwise Space is
        // left for panning with the mouse.
        if (!keyboard_cursor_) {
            return false;
        }
        click(cursor_, {.shift = true, .ctrl = false}); // the cursor is already on the grid
        keyboard_cursor_ = true;
        return true;
    case Key::backspace:
        if (!points_.empty()) {
            points_.pop_back();
            return true;
        }
        if (tool_ == Tool::sew && !sew_.empty()) {
            std::vector<pattern::SeamRun>& side = sew_.on_b ? sew_.b : sew_.a;
            if (side.empty()) {
                sew_.on_b = false; // back to side A
            } else {
                side.pop_back();
            }
            if (sew_.empty()) {
                sew_ = {}; // a fresh start: nothing dragged any more
            }
            return true;
        }
        return false;
    case Key::del:
        return delete_selection();
    case Key::tab:
        if (tool_ == Tool::sew) {
            sew_cycle(mods.shift);
            return true;
        }
        if (tool_ != Tool::select) {
            return false;
        }
        cycle(mods.shift);
        return true;
    case Key::left:
    case Key::right:
    case Key::up:
    case Key::down: {
        const double step = snapping_.grid_mm * (mods.shift ? big_step : 1.0);
        Vec2 d;
        if (key == Key::left) {
            d.x = -step;
        } else if (key == Key::right) {
            d.x = step;
        } else if (key == Key::up) {
            d.y = step;
        } else {
            d.y = -step;
        }
        if (tool_ == Tool::select) {
            if (selection_.kind == SelectionKind::none) {
                // The view looks further in the arrow's direction: the drawing moves the other way.
                const Vec2 size = view_.canvas_size();
                const auto sign = [](double v) { return v > 0.0 ? 1.0 : (v < 0.0 ? -1.0 : 0.0); };
                view_.pan_pixels({-sign(d.x) * pan_share * size.x, sign(d.y) * pan_share * size.y});
            } else {
                nudge(d);
            }
            return true;
        }
        // Drawing tools: the keyboard cursor, starting on the grid nearest the view's centre.
        if (!keyboard_cursor_) {
            const Vec2 c = view_.to_pattern(view_.canvas_min() + 0.5 * view_.canvas_size());
            const double g = snapping_.grid_mm;
            cursor_ = {std::round(c.x / g) * g, std::round(c.y / g) * g};
            keyboard_cursor_ = true;
        }
        cursor_ = cursor_ + d;
        snap_.reset();
        const Vec2 s = view_.to_screen(cursor_);
        const Vec2 lo = view_.canvas_min();
        const Vec2 hi = lo + view_.canvas_size();
        if (s.x < lo.x || s.x > hi.x || s.y < lo.y || s.y > hi.y) {
            view_.reset(cursor_, view_.scale());
        }
        return true;
    }
    case Key::zoom_in:
    case Key::zoom_out:
        view_.zoom_at(view_.canvas_min() + 0.5 * view_.canvas_size(),
                      key == Key::zoom_in ? zoom_step : 1.0 / zoom_step);
        return true;
    case Key::fit_all:
        fit_all();
        fit_if_pending();
        return true;
    }
    return false;
}

void Editor::cycle(bool backwards) {
    const std::vector<Piece>& pieces = doc_.project().pieces;
    if (pieces.empty()) {
        return;
    }
    const auto step = [backwards](std::size_t i, std::size_t n) {
        return backwards ? (i + n - 1) % n : (i + 1) % n;
    };
    if (selection_.kind == SelectionKind::node) {
        if (const Piece* p = selected_piece()) {
            const NodeSpot s = locate(*p, selection_.item);
            if (s.nodes != nullptr && s.outline) {
                selection_.item = (*s.nodes)[step(s.index, s.nodes->size())].id;
                return;
            }
        }
    }
    std::size_t next = backwards ? pieces.size() - 1 : 0;
    if (selection_.kind != SelectionKind::none) {
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            if (pieces[i].id == selection_.piece) {
                next = step(i, pieces.size());
            }
        }
    }
    selection_ = {SelectionKind::piece, pieces[next].id, {}};
}

void Editor::nudge(Vec2 d) {
    const Piece* p = selected_piece();
    if (p == nullptr) {
        return;
    }
    const std::string piece = p->id.to_string();
    switch (selection_.kind) {
    case SelectionKind::none:
    case SelectionKind::notch:
    case SelectionKind::seam:
        return;
    case SelectionKind::node:
        if (const Node* n = find_any_node(*p, selection_.item)) {
            run("node.move", json{{"piece", piece},
                                  {"node", n->id.to_string()},
                                  {"position", pt(n->position + d)}}
                                 .dump());
        }
        return;
    case SelectionKind::point:
        for (const pattern::InternalPoint& point : p->points) {
            if (point.id == selection_.item) {
                run("point.move", json{{"piece", piece},
                                       {"point", point.id.to_string()},
                                       {"position", pt(point.position + d)}}
                                      .dump());
            }
        }
        return;
    case SelectionKind::piece:
    case SelectionKind::edge:
    case SelectionKind::internal:
    case SelectionKind::hole:
        run("piece.move", json{{"piece", piece}, {"offset", pt(d)}}.dump());
        return;
    }
}

// --- selection and properties ------------------------------------------------------------------

void Editor::select(Selection s) {
    selection_ = s;
    after_change();
}

const Piece* Editor::selected_piece() const {
    return piece_of(doc_.project(), selection_);
}

std::optional<Uuid> Editor::selected_edge() const {
    const Piece* p = selected_piece();
    if (p == nullptr) {
        return std::nullopt;
    }
    if ((selection_.kind == SelectionKind::edge || selection_.kind == SelectionKind::node) &&
        pattern::find_outline_node(*p, selection_.item) != nullptr) {
        return selection_.item;
    }
    return std::nullopt;
}

const pattern::Dart* Editor::selected_dart() const {
    const Piece* p = selected_piece();
    if (p == nullptr || selection_.kind != SelectionKind::node) {
        return nullptr;
    }
    for (const pattern::Dart& d : p->darts) {
        if (d.apex == selection_.item || d.leg_a == selection_.item || d.leg_b == selection_.item) {
            return &d;
        }
    }
    return nullptr;
}

bool Editor::set_piece_name(const std::string& name) {
    const Piece* p = selected_piece();
    return p != nullptr &&
           run("piece.set_name", json{{"piece", p->id.to_string()}, {"name", name}}.dump());
}

bool Editor::set_piece_quantity(int quantity) {
    const Piece* p = selected_piece();
    return p != nullptr && run("piece.set_quantity",
                               json{{"piece", p->id.to_string()}, {"quantity", quantity}}.dump());
}

bool Editor::set_piece_seam_allowance(double mm) {
    const Piece* p = selected_piece();
    return p != nullptr && run("piece.set_seam_allowance",
                               json{{"piece", p->id.to_string()}, {"seam_allowance", mm}}.dump());
}

bool Editor::set_edge_seam_allowance(double mm) {
    const Piece* p = selected_piece();
    const std::optional<Uuid> edge = selected_edge();
    return p != nullptr && edge &&
           run("edge.set_seam_allowance", json{{"piece", p->id.to_string()},
                                               {"edge", edge->to_string()},
                                               {"seam_allowance", mm}}
                                              .dump());
}

bool Editor::set_edge_length(double mm) {
    const Piece* p = selected_piece();
    const std::optional<Uuid> edge = selected_edge();
    return p != nullptr && edge &&
           run("edge.set_length",
               json{{"piece", p->id.to_string()}, {"node", edge->to_string()}, {"length", mm}}
                   .dump());
}

bool Editor::set_node_position(Vec2 position) {
    const Piece* p = selected_piece();
    return p != nullptr && selection_.kind == SelectionKind::node &&
           run("node.move", json{{"piece", p->id.to_string()},
                                 {"node", selection_.item.to_string()},
                                 {"position", pt(position)}}
                                .dump());
}

bool Editor::set_point_position(Vec2 position) {
    const Piece* p = selected_piece();
    return p != nullptr && selection_.kind == SelectionKind::point &&
           run("point.move", json{{"piece", p->id.to_string()},
                                  {"point", selection_.item.to_string()},
                                  {"position", pt(position)}}
                                 .dump());
}

bool Editor::set_notch_fraction(double fraction) {
    const Piece* p = selected_piece();
    if (p == nullptr || selection_.kind != SelectionKind::notch) {
        return false;
    }
    for (const pattern::Notch& n : p->notches) {
        if (n.id == selection_.item) {
            return run("notch.move", json{{"piece", p->id.to_string()},
                                          {"notch", n.id.to_string()},
                                          {"edge", n.edge.to_string()},
                                          {"fraction", fraction}}
                                         .dump());
        }
    }
    return false;
}

bool Editor::delete_selection() {
    if (const pattern::Seam* seam = selected_seam()) {
        return run("seam.delete", json{{"seam", seam->id.to_string()}}.dump());
    }
    const Piece* p = selected_piece();
    if (p == nullptr) {
        return false;
    }
    json args{{"piece", p->id.to_string()}};
    const std::string item = selection_.item.to_string();
    switch (selection_.kind) {
    case SelectionKind::none:
    case SelectionKind::edge:
    case SelectionKind::seam:
        return false;
    case SelectionKind::piece:
        return run("piece.delete", args.dump());
    case SelectionKind::node:
        // A dart's point or leg: deleting it removes the dart.
        if (const pattern::Dart* d = selected_dart()) {
            args["dart"] = d->id.to_string();
            return run("dart.delete", args.dump());
        }
        args["node"] = item;
        return run("node.delete", args.dump());
    case SelectionKind::notch:
        args["notch"] = item;
        return run("notch.delete", args.dump());
    case SelectionKind::point:
        args["point"] = item;
        return run("point.delete", args.dump());
    case SelectionKind::internal:
        args["internal"] = item;
        return run("internal.delete", args.dump());
    case SelectionKind::hole:
        args["hole"] = item;
        return run("hole.delete", args.dump());
    }
    return false;
}

bool Editor::toggle_curve() {
    const Piece* p = selected_piece();
    if (p == nullptr ||
        (selection_.kind != SelectionKind::edge && selection_.kind != SelectionKind::node)) {
        return false;
    }
    const Node* n = find_any_node(*p, selection_.item);
    if (n == nullptr) {
        return false;
    }
    const bool curve = n->segment == pattern::SegmentKind::cubic;
    return run("segment.set_kind", json{{"piece", p->id.to_string()},
                                        {"node", n->id.to_string()},
                                        {"kind", curve ? "line" : "cubic"}}
                                       .dump());
}

bool Editor::unfold() {
    const Piece* p = selected_piece();
    return p != nullptr && run("piece.unfold", json{{"piece", p->id.to_string()}}.dump());
}

bool Editor::clear_fold() {
    const Piece* p = selected_piece();
    return p != nullptr && run("fold.clear", json{{"piece", p->id.to_string()}}.dump());
}

bool Editor::clear_grainline() {
    const Piece* p = selected_piece();
    return p != nullptr && run("grainline.clear", json{{"piece", p->id.to_string()}}.dump());
}

bool Editor::unlink() {
    const Piece* p = selected_piece();
    return p != nullptr && run("piece.unlink", json{{"piece", p->id.to_string()}}.dump());
}

const char* Editor::hint() const {
    const bool started = !points_.empty();
    switch (tool_) {
    case Tool::select:
        return "app.hint.select";
    case Tool::rectangle:
        return "app.hint.rectangle";
    case Tool::circle:
        return "app.hint.circle";
    case Tool::polygon:
        return started ? "app.hint.polygon_next" : "app.hint.polygon";
    case Tool::add_point:
        return "app.hint.add_point";
    case Tool::dart:
        return pending_edge_ ? "app.hint.dart_apex" : "app.hint.dart";
    case Tool::slash:
        return pending_edge_ ? "app.hint.slash_end" : "app.hint.slash";
    case Tool::pleat:
        return pending_edge_ ? "app.hint.pleat_end" : "app.hint.pleat";
    case Tool::notch:
        return "app.hint.notch";
    case Tool::grainline:
        return started ? "app.hint.grainline_end" : "app.hint.grainline";
    case Tool::internal_line:
        return started ? "app.hint.line_next" : "app.hint.line";
    case Tool::internal_point:
        return "app.hint.internal_point";
    case Tool::hole:
        return started ? "app.hint.hole_next" : "app.hint.hole";
    case Tool::fold:
        return "app.hint.fold";
    case Tool::mirror:
        if (selected_piece() == nullptr) {
            return "app.hint.mirror_piece";
        }
        return started ? "app.hint.mirror_end" : "app.hint.mirror";
    case Tool::tape:
        return started ? "app.hint.tape_end" : "app.hint.tape";
    case Tool::sew:
        return sew_.on_b ? "app.hint.sew_b" : "app.hint.sew";
    case Tool::paint:
        switch (options_.paint.mode) {
        case PaintMode::brush:
            return "app.hint.paint";
        case PaintMode::fill:
            return "app.hint.paint_fill";
        case PaintMode::gradient:
            return started ? "app.hint.paint_gradient_end" : "app.hint.paint_gradient";
        }
        break;
    }
    return "app.hint.select";
}

// --- draping -----------------------------------------------------------------------------------

namespace {

json point3(const pattern::Point3& p) {
    return json::array({p.x, p.y, p.z});
}

} // namespace

bool Editor::place_piece(const pattern::Placement& placement) {
    json args{{"piece", placement.piece.to_string()},
              {"position_mm", point3(placement.position_mm)},
              {"rotation_deg", point3(placement.rotation_deg)}};
    if (placement.wrap_radius_mm) {
        args["wrap_radius_mm"] = *placement.wrap_radius_mm;
    }
    if (placement.bend) {
        args["bend_height_mm"] = placement.bend->height_mm;
        args["bend_radius_mm"] = placement.bend->radius_mm;
    }
    if (placement.arrangement) {
        args["arrangement"] = *placement.arrangement;
    }
    args["layer"] = placement.layer;
    return run("piece.place", args.dump());
}

bool Editor::freeze_piece(const Uuid& piece, bool frozen) {
    return run("piece.freeze", json{{"piece", piece.to_string()}, {"frozen", frozen}}.dump());
}

bool Editor::add_pin(const pattern::ClothPoint& at,
                     const std::optional<pattern::Point3>& world_mm) {
    json args{{"id", ids_.next().to_string()},
              {"at",
               {{"piece", at.piece.to_string()},
                {"point_mm", json::array({at.point_mm.x, at.point_mm.y})}}}};
    if (world_mm) {
        args["world_mm"] = point3(*world_mm);
    }
    return run("pin.add", args.dump());
}

bool Editor::set_simulation(pattern::Quality quality, pattern::SolverChoice solver) {
    const auto quality_name = [quality] {
        switch (quality) {
        case pattern::Quality::draft:
            return "draft";
        case pattern::Quality::normal:
            return "normal";
        case pattern::Quality::fine:
            return "fine";
        }
        return "normal";
    };
    json args{{"quality", quality_name()},
              {"solver", solver == pattern::SolverChoice::cpu ? "cpu" : "auto"}};
    const pattern::SimulationOverrides& o = project().scene.simulation.overrides;
    const auto keep = [&args](const char* name, const auto& value) {
        if (value) {
            args[name] = *value;
        }
    };
    keep("particle_distance_mm", o.particle_distance_mm);
    keep("substeps", o.substeps);
    keep("iterations", o.iterations);
    keep("gravity_m_s2", o.gravity_m_s2);
    keep("air_damping", o.air_damping);
    keep("global_damping", o.global_damping);
    return run("scene.set_simulation", args.dump());
}

} // namespace fuail::app::editor
