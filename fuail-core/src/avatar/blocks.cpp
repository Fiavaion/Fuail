// The starter blocks' drafts (FR-PAT-10). The rules and their reasons: docs/formats/blocks.md; keep
// the two in step. Millimetres; the body stands on y = 0 and faces +z.
#include "../sim/body.hpp"

#include <fuail/core/avatar.hpp>
#include <fuail/core/blocks.hpp>
#include <fuail/core/construction.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/measure.hpp>
#include <fuail/core/svg.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <string_view>
#include <utility>

namespace fuail::pattern {

namespace {

constexpr double mm_per_m = 1000.0;

Point3 operator-(Point3 a, Point3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Point3 operator+(Point3 a, Point3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Point3 operator*(double s, Point3 v) {
    return {s * v.x, s * v.y, s * v.z};
}
double size(Point3 v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}
Point3 cross(Point3 a, Point3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double size(Vec2 v) {
    return std::hypot(v.x, v.y);
}

// What the drafts read off the body.
class Measures {
public:
    static std::optional<Measures> of(const Body& body) {
        std::string reason;
        const auto model = avatar::BodyModel::builtin(reason);
        const auto shape = model && body.source == BodySource::builtin
                               ? model->shape(sim::detail::builtin_values(*model, body))
                               : std::nullopt;
        const auto taken = shape ? avatar::measure(*model, *shape) : std::nullopt;
        if (!taken) {
            return std::nullopt;
        }
        Measures out;
        const auto point = [](const avatar::Vec3& v) {
            return Point3{mm_per_m * v.x, mm_per_m * v.y, mm_per_m * v.z};
        };
        for (const avatar::Measurement& m : *taken) {
            out.lengths_[std::string(m.name)] = m.value_mm;
            for (const avatar::Vec3& p : m.tape.points) {
                out.tapes_[std::string(m.name)].push_back(point(p));
            }
        }
        for (const avatar::Landmark& l : model->landmarks()) {
            out.points_[l.name] = point(shape->vertices[l.vertex]);
        }
        for (const char* joint : {"upperarm01.L", "lowerarm01.L", "upperleg01.L", "foot.L"}) {
            const auto i = model->find_joint(joint);
            if (!i) {
                return std::nullopt;
            }
            out.points_[joint] = point(shape->heads[*i]);
        }
        // The side seams lie in the plane through the middle of the body, front to back.
        double middle = 0.0;
        for (const char* tape : {"bust", "waist", "hip"}) {
            const auto [low, high] = std::ranges::minmax(out.tapes_.at(tape), {}, &Point3::z);
            middle += (low.z + high.z) / 6.0;
        }
        out.side_z_ = middle;
        return out;
    }

    [[nodiscard]] double length(const char* name) const { return lengths_.at(name); }
    [[nodiscard]] Point3 at(const char* name) const { return points_.at(name); }
    [[nodiscard]] double side_z() const { return side_z_; }

    // How much of a tape round the body lies before the side seams, or behind them.
    [[nodiscard]] double arc(const char* name, bool front) const {
        const std::vector<Point3>& tape = tapes_.at(name);
        double total = 0.0;
        for (std::size_t i = 0; i < tape.size(); ++i) {
            const Point3 a = tape[i];
            const Point3 b = tape[(i + 1) % tape.size()];
            const double da = front ? a.z - side_z_ : side_z_ - a.z;
            const double db = front ? b.z - side_z_ : side_z_ - b.z;
            const double inside =
                da >= 0.0 && db >= 0.0
                    ? 1.0
                    : (da < 0.0 && db < 0.0 ? 0.0 : std::max(da, db) / std::abs(da - db));
            total += inside * size(b - a);
        }
        return total;
    }

    // Where a tape crosses the plane x, at its front or its back.
    [[nodiscard]] Point3 on_tape(const char* name, double x, bool front) const {
        const std::vector<Point3>& tape = tapes_.at(name);
        const auto [low, high] = std::ranges::minmax(tape, {}, &Point3::z);
        const double middle = 0.5 * (low.z + high.z);
        Point3 best = tape.front();
        double nearest = 1e9;
        for (std::size_t i = 0; i < tape.size(); ++i) {
            const Point3 a = tape[i];
            const Point3 b = tape[(i + 1) % tape.size()];
            const double t = a.x == b.x ? 0.0 : std::clamp((x - a.x) / (b.x - a.x), 0.0, 1.0);
            const Point3 p = a + t * (b - a);
            if ((p.z > middle) == front && std::abs(p.x - x) < nearest) {
                nearest = std::abs(p.x - x);
                best = p;
            }
        }
        return best;
    }

private:
    std::map<std::string, double> lengths_;
    std::map<std::string, std::vector<Point3>> tapes_;
    std::map<std::string, Point3> points_;
    double side_z_ = 0.0;
};

// Draws pieces whose nodes have labels, so that seams can name their ends.
class Drawing {
public:
    explicit Drawing(const Uuid& seed) : seed_(seed) {}

    Uuid id() {
        // Mixed from the seed (SplitMix64) and marked version 4, so that ids are as unlike each
        // other as random ones: a linked pair's are made by XOR-ing them.
        Uuid out;
        ++made_;
        for (std::size_t half = 0; half < 2; ++half) {
            std::uint64_t v = 0;
            for (std::size_t i = 0; i < 8; ++i) {
                v = (v << 8U) | seed_.bytes[8 * half + i];
            }
            v += made_ * 0x9e3779b97f4a7c15ULL;
            v = (v ^ (v >> 30U)) * 0xbf58476d1ce4e5b9ULL;
            v = (v ^ (v >> 27U)) * 0x94d049bb133111ebULL;
            v ^= v >> 31U;
            for (std::size_t i = 0; i < 8; ++i) {
                out.bytes[8 * half + i] = static_cast<std::uint8_t>(v >> (8U * i));
            }
        }
        out.bytes[6] = static_cast<std::uint8_t>((out.bytes[6] & 0x0fU) | 0x40U);
        out.bytes[8] = static_cast<std::uint8_t>((out.bytes[8] & 0x3fU) | 0x80U);
        return out;
    }

    struct Mark { // a node of a piece being drawn
        std::string label;
        Vec2 at;
        // Handles of a curve that starts here.
        std::optional<std::array<Vec2, 2>> curve = std::nullopt;
    };

    Piece& piece(const std::string& name, const std::vector<Mark>& marks) {
        Piece p;
        p.id = id();
        p.name = name;
        for (const Mark& m : marks) {
            Node n;
            n.id = id();
            n.position = m.at;
            if (m.curve) {
                n.segment = SegmentKind::cubic;
                n.handle_out = (*m.curve)[0];
                n.handle_in = (*m.curve)[1];
            }
            if (!m.label.empty()) {
                labels_[{p.id, m.label}] = n.id;
            }
            p.outline.push_back(n);
        }
        block_.pieces.push_back(std::move(p));
        return block_.pieces.back();
    }

    // A dart whose legs start and end at the nodes `label`/a, /tip and /b.
    void dart(Piece& p, const std::string& label) {
        p.darts.push_back({.id = id(),
                           .leg_a = node(p.id, label + "/a"),
                           .apex = node(p.id, label + "/tip"),
                           .leg_b = node(p.id, label + "/b")});
    }

    [[nodiscard]] Uuid node(const Uuid& piece, const std::string& label) const {
        return labels_.at({piece, label});
    }

    // The outline from one labelled node on to another.
    [[nodiscard]] SeamRun run(const Piece& p, const std::string& from, const std::string& to,
                              bool reversed = false) const {
        const Uuid end = node(p.id, to);
        const auto i = static_cast<std::size_t>(std::ranges::find(p.outline, end, &Node::id) -
                                                p.outline.begin());
        const Uuid last = p.outline[(i + p.outline.size() - 1) % p.outline.size()].id;
        return {p.id, {node(p.id, from), 0.0}, {last, 1.0}, reversed};
    }

    void sew(std::vector<SeamRun> a, std::vector<SeamRun> b) {
        Seam seam;
        seam.id = id();
        seam.a = std::move(a);
        seam.b = std::move(b);
        block_.seams.push_back(std::move(seam));
    }

    // The other half of a pair, its mirror image, linked to it.
    Piece& pair(std::size_t index) {
        const Uuid first = block_.pieces[index].id;
        const Uuid mask = uuid_mask(id());
        const Vec2 a{0.0, 0.0};
        const Vec2 b{0.0, 1.0};
        Piece other = mirrored(block_.pieces[index], a, b, mask);
        other.symmetry = Symmetry{first, a, b};
        block_.pieces[index].symmetry = Symmetry{other.id, a, b};
        // An edge from one label to the next starts, in the image, at the second's.
        for (const auto& [key, value] : std::map(labels_)) {
            if (key.first == first) {
                for (const Node& n : other.outline) {
                    const Node& was =
                        *std::ranges::find(block_.pieces[index].outline, value, &Node::id);
                    if (size(n.position - Vec2{-was.position.x, was.position.y}) < 1e-6) {
                        labels_[{other.id, key.second}] = n.id;
                    }
                }
            }
        }
        block_.pieces.push_back(std::move(other));
        return block_.pieces.back();
    }

    Block& block() { return block_; }

private:
    Uuid seed_;
    std::uint64_t made_ = 0;
    std::map<std::pair<Uuid, std::string>, Uuid> labels_;
    Block block_;
};

using Mark = Drawing::Mark;

double curve_length(Vec2 a, Vec2 h1, Vec2 h2, Vec2 b) {
    return length(Cubic{a, h1, h2, b});
}

// Marks with a mirror image in x = 0 put after them: a whole front or back from its right half,
// drawn upwards from the centre of the hem. Labels get "r/" and "l/"; each dart turns round.
std::vector<Mark> both_halves(const std::vector<Mark>& right) {
    std::vector<Mark> out;
    out.reserve(2 * right.size());
    for (const Mark& m : right) {
        out.push_back({"r/" + m.label, m.at, m.curve});
    }
    const auto flip = [](Vec2 v) { return Vec2{-v.x, v.y}; };
    for (std::size_t i = right.size(); i-- > 0;) {
        Mark m{"l/" + right[i].label, flip(right[i].at), std::nullopt};
        if (m.label.ends_with("/a")) {
            m.label.back() = 'b';
        } else if (m.label.ends_with("/b")) {
            m.label.back() = 'a';
        }
        if (const auto before = i > 0 ? right[i - 1].curve : std::nullopt) {
            m.curve = {flip((*before)[1]), flip((*before)[0])};
        }
        out.push_back(m);
    }
    return out;
}

// The three nodes of a dart `width` wide across `from`-`to`, its middle at `fraction` along, its
// tip `depth` in to the left.
std::array<Mark, 3> dart_marks(const std::string& label, Vec2 from, Vec2 to, double fraction,
                               double width, double depth) {
    const Vec2 along = (1.0 / size(to - from)) * (to - from);
    const Vec2 middle = from + fraction * (to - from);
    return {Mark{label + "/a", middle - 0.5 * width * along},
            Mark{label + "/tip", middle + depth * Vec2{-along.y, along.x}},
            Mark{label + "/b", middle + 0.5 * width * along}};
}

void grain(Piece& p, double x, double from, double to) {
    p.grainline = Grainline{{x, from}, {x, to}};
}

// --- bodice --------------------------------------------------------------------------------------

struct Panel {
    double half_bust = 0.0; // across, to the side seam, at the armhole
    double half_waist = 0.0;
    double neck_y = 0.0; // of the shoulder's neck end above the waist
    double neck_depth = 0.0;
    double bust_dart = 0.0; // in the side seam
    double dart_x = 0.0;    // the waist dart's middle
    double dart_tip = 0.0;  // above the waist
    double bust_y = 0.0;
};

void draft_bodice(const Measures& m, Drawing& d, const BlockNames& names, bool sleeves) {
    const double bust_ease = (sleeves ? 0.165 : 0.12) * m.length("bust");
    constexpr double waist_ease = 60.0;
    const double below_armpit = sleeves ? 35.0 : 25.0;
    const double over_body =
        sleeves ? 20.0 : 10.0; // the cloth's way over the chest and shoulder blades
    const Point3 side_neck = m.at("neck_side_l");
    const Point3 shoulder = m.at("acromion_l");
    const Point3 bust = m.at("bust_l");
    const double neck_half = side_neck.x + (sleeves ? 15.0 : 10.0);
    const double drop = side_neck.y - shoulder.y;
    const double shoulder_half =
        neck_half + (sleeves ? 15.0 : 0.0) +
        std::sqrt(std::max(1.0, std::pow(size(shoulder - side_neck), 2) - drop * drop));
    const double armhole = side_neck.y - m.at("armpit_l").y + below_armpit;

    const auto over = [&](Point3 by, bool front) {
        return size(by - side_neck) + size(m.on_tape("waist", by.x, front) - by) + over_body;
    };
    Panel front;
    Panel back;
    front.neck_y = over(bust, true);
    back.neck_y = over(m.on_tape("bust", bust.x, false), false);
    // What the bust takes up in length goes into a dart in the side seam.
    front.bust_dart = front.neck_y - back.neck_y;
    if (front.bust_dart < 10.0) {
        front.neck_y = back.neck_y = 0.5 * (front.neck_y + back.neck_y);
        front.bust_dart = 0.0;
    }
    front.neck_depth = side_neck.y - m.at("neck_front").y + 10.0;
    back.neck_depth = std::max(15.0, side_neck.y - m.at("nape").y + 10.0);
    front.bust_y = front.neck_y - over_body - size(bust - side_neck);

    for (Panel* p : {&front, &back}) {
        const bool is_front = p == &front;
        p->half_bust =
            std::max(0.5 * m.arc("bust", is_front) + 0.25 * bust_ease, shoulder_half + 20.0);
        p->half_waist = 0.5 * m.arc("waist", is_front) + 0.25 * waist_ease;
        p->dart_x = std::min(bust.x, 0.5 * p->half_waist);
        p->dart_tip = is_front ? front.bust_y - 25.0 : p->neck_y - armhole - 10.0;
    }

    std::array<std::size_t, 2> index{};
    for (const Panel* p : {&front, &back}) {
        const double underarm = p->neck_y - armhole;
        const double spare = std::max(0.0, p->half_bust - p->half_waist);
        // The side seam takes some of the shaping, one dart the rest.
        double dart = std::min(spare - std::min(0.4 * spare, 25.0), 45.0);
        dart = dart < 8.0 ? 0.0 : dart;
        const Vec2 waist{p->half_waist + dart, 0.0};
        const Vec2 arm{p->half_bust, underarm};
        const double tip = p->neck_y - drop;
        std::vector<Mark> marks;
        if (dart > 0.0) {
            const auto s = dart_marks("waist_dart", {0.0, 0.0}, waist,
                                      (p->dart_x + 0.5 * dart) / waist.x, dart, p->dart_tip);
            marks.insert(marks.end(), s.begin(), s.end());
        }
        marks.push_back({"waist", waist});
        if (p->bust_dart > 0.0) {
            const double long_ = size(arm - waist);
            const double width = p->bust_dart;
            const double centre =
                std::clamp(p->bust_y - 10.0, 0.5 * width + 15.0, long_ - 0.5 * width - 15.0);
            const auto s = dart_marks("bust_dart", waist, arm, centre / long_, width,
                                      p->half_bust - bust.x - 25.0);
            marks.insert(marks.end(), s.begin(), s.end());
        }
        const double rise = 0.45 * (tip - underarm);
        marks.push_back({"arm", arm,
                         std::array{Vec2{arm.x - 0.55 * (arm.x - shoulder_half), underarm},
                                    Vec2{shoulder_half, underarm + rise}}});
        marks.push_back({"shoulder", {shoulder_half, tip}});
        marks.push_back({"neck", {neck_half, p->neck_y}});
        std::vector<Mark> whole = both_halves(marks);
        const double k = 4.0 / 3.0 * p->neck_depth;
        std::ranges::find(whole, "r/neck", &Mark::label)->curve =
            std::array{Vec2{neck_half, p->neck_y - k}, Vec2{-neck_half, p->neck_y - k}};
        const bool is_front = p == &front;
        Piece& piece = d.piece(is_front ? names.front : names.back, whole);
        for (const char* hand : {"r/", "l/"}) {
            if (dart > 0.0) {
                d.dart(piece, std::string(hand) + "waist_dart");
            }
            if (p->bust_dart > 0.0) {
                d.dart(piece, std::string(hand) + "bust_dart");
            }
        }
        grain(piece, 0.0, 0.2 * p->neck_y, 0.6 * p->neck_y);
        index[is_front ? 0 : 1] = d.block().pieces.size() - 1;
    }

    const double round = m.length("bust") / (2.0 * std::numbers::pi) + 45.0;
    for (const bool is_front : {true, false}) {
        const Piece& p = d.block().pieces[index[is_front ? 0 : 1]];
        const double top = is_front ? front.neck_y : back.neck_y;
        // Bent over the shoulders by a turn that ends at the neck points, front and back almost
        // meeting there and at the shoulder points. Upright or turned less, it slid down the body
        // before the shoulder seams had closed; turned further, the waist starts too high and
        // bunches.
        constexpr double turn = 65.0 * std::numbers::pi / 180.0;
        const double ahead = is_front ? m.side_z() - side_neck.z : side_neck.z - m.side_z();
        const double deep =
            ahead + std::min(round * std::cos(neck_half / round) - 10.0,
                             round * std::cos(shoulder_half / round) + drop * std::sin(turn) - 5.0);
        const double radius = deep / (1.0 - std::cos(turn));
        const double start = top - radius * turn;
        Placement at;
        at.piece = p.id;
        at.bend = pattern::Bend{start - outline_centre(p).y, radius};
        at.position_mm = {
            0.0, side_neck.y + 20.0 - (start + radius * std::sin(turn)) + outline_centre(p).y,
            m.side_z() + (is_front ? round : -round)};
        at.rotation_deg = {0.0, is_front ? 0.0 : 180.0, 0.0};
        at.wrap_radius_mm = round;
        d.block().placements.push_back(at);
    }

    if (sleeves) {
        const Piece& f = d.block().pieces[index[0]];
        const auto arm = std::ranges::find(f.outline, d.node(f.id, "r/arm"), &Node::id);
        const Piece& b = d.block().pieces[index[1]];
        const auto arm_b = std::ranges::find(b.outline, d.node(b.id, "r/arm"), &Node::id);
        const auto hole = [](auto node) {
            return curve_length(node->position, node->handle_out, node->handle_in,
                                (node + 1)->position);
        };
        // Half the cap for half the armhole, and a little eased in.
        const double half_hole = 0.5 * (hole(arm) + hole(arm_b)) * 1.03;
        const double half = std::min(0.5 * m.length("bicep") + 32.0, 0.94 * half_hole);
        const auto cap = [&](double height) {
            return std::array{Vec2{half, 0.0}, Vec2{0.55 * half, 0.0}, Vec2{0.5 * half, height},
                              Vec2{0.0, height}};
        };
        double low = 0.0;
        double high = 2.0 * half_hole;
        for (int i = 0; i < 60; ++i) {
            const double middle = 0.5 * (low + high);
            const auto c = cap(middle);
            (curve_length(c[0], c[1], c[2], c[3]) < half_hole ? low : high) = middle;
        }
        const auto c = cap(low);
        const Point3 joint = m.at("upperarm01.L");
        const Point3 elbow = m.at("lowerarm01.L");
        const double hem = std::max(60.0, size(elbow - joint) - 0.75 * low - 30.0);
        const double hem_half = 0.94 * half;
        const auto flip = [](Vec2 v) { return Vec2{-v.x, v.y}; };
        Piece& left = d.piece(names.sleeve, {{"hem_a", {-hem_half, -hem}},
                                             {"hem_b", {hem_half, -hem}},
                                             {"front", c[0], std::array{c[1], c[2]}},
                                             {"top", c[3], std::array{flip(c[2]), flip(c[1])}},
                                             {"back", flip(c[0])}});
        grain(left, 0.0, -0.6 * hem, 0.2 * low);
        const std::size_t first = d.block().pieces.size() - 1;
        d.pair(first);
        const auto pieces = [&](std::size_t i) -> const Piece& { return d.block().pieces[i]; };
        const Piece& l = pieces(first);
        const Piece& r = pieces(first + 1);
        const Piece& fr = pieces(index[0]);
        const Piece& bk = pieces(index[1]);
        d.sew({d.run(fr, "r/arm", "r/shoulder"), d.run(bk, "l/shoulder", "l/arm")},
              {d.run(l, "front", "back", true)});
        d.sew({d.run(bk, "r/arm", "r/shoulder"), d.run(fr, "l/shoulder", "l/arm")},
              {d.run(r, "back", "front", true)});
        d.sew({d.run(l, "hem_b", "front")}, {d.run(l, "back", "hem_a", true)});
        d.sew({d.run(r, "hem_a", "back")}, {d.run(r, "front", "hem_b", true)});
        // Each is rolled into a tube round its arm, the middle of the cap on top.
        for (const double side : {1.0, -1.0}) {
            const Piece& p = side > 0.0 ? l : r;
            Point3 down = elbow - joint;
            down = (1.0 / size(down)) * Point3{side * down.x, down.y, down.z};
            const Point3 up = -1.0 * down;
            Point3 out = cross(cross(down, {0.0, 1.0, 0.0}), down);
            out = (1.0 / size(out)) * out;
            const Point3 across = cross(up, out);
            const double radius = half / std::numbers::pi;
            const double from_joint = 0.75 * low - outline_centre(p).y;
            Placement at;
            at.piece = p.id;
            at.position_mm =
                Point3{side * joint.x, joint.y, joint.z} + from_joint * down + radius * out;
            at.rotation_deg = turn_of(across, up, out);
            at.wrap_radius_mm = radius;
            d.block().placements.push_back(at);
        }
    }
    const Piece& f = d.block().pieces[index[0]];
    const Piece& b = d.block().pieces[index[1]];
    for (const auto& [one, other] : {std::pair{&f, &b}, std::pair{&b, &f}}) {
        d.sew({d.run(*one, "r/shoulder", "r/neck")}, {d.run(*other, "l/neck", "l/shoulder", true)});
        d.sew({d.run(*one, "r/waist", "r/arm")}, {d.run(*other, "l/arm", "l/waist", true)});
    }
}

// --- skirt and trousers --------------------------------------------------------------------------

constexpr double grip_n = 30.0; // of the elastic that holds a waist up

// The waist's shaping: how much a panel narrows from the hip, shared between side seam and darts.
struct Waist {
    double width = 0.0; // darts included
    int darts = 0;
    double dart = 0.0; // each
};

Waist shape_waist(double hip, double waist, double most_side) {
    const double spare = std::max(0.0, hip - waist);
    const double left = spare - std::min(0.5 * spare, most_side);
    Waist out;
    if (left >= 8.0) {
        out.darts = left > 32.0 ? 2 : 1;
        out.dart = std::min(left / out.darts, 32.0);
    }
    out.width = waist + out.darts * out.dart;
    return out;
}

void hold_waist(const Measures& m, Drawing& d, const Piece& p, const std::string& from,
                const std::string& to, double cut) {
    // Drawn in to the body's own waist, as a petersham or a waistband would hold it.
    Elastic e;
    e.id = d.id();
    e.run = d.run(p, from, to);
    e.ratio = std::clamp(m.length("waist") / cut, 0.7, 1.0);
    e.strength_n = grip_n;
    d.block().elastics.push_back(e);
}

void draft_skirt(const Measures& m, Drawing& d, const BlockNames& names) {
    constexpr double hip_ease = 60.0;
    constexpr double waist_ease = 24.0;
    constexpr double side_rise = 10.0; // the waistline climbs over the hip
    const double waist_y = m.at("waist_front").y;
    const double to_hip = waist_y - m.at("hip_back").y;
    const double to_hem = waist_y - m.at("knee_l").y;
    std::array<std::size_t, 2> index{};
    const double cut = m.length("waist") + waist_ease;
    for (const bool front : {true, false}) {
        const double hip = 0.5 * m.arc("hip", front) + 0.25 * hip_ease;
        const double narrow = 0.5 * m.arc("waist", front) + 0.25 * waist_ease;
        const Waist w = shape_waist(hip, narrow, 30.0);
        // From the hem's centre round to the waist's; the hem has no node on the centre line.
        std::vector<Mark> marks{{"hem", {hip, -to_hem}},
                                {"hip",
                                 {hip, -to_hip},
                                 std::array{Vec2{hip, -0.6 * to_hip},
                                            Vec2{w.width + 0.3 * (hip - w.width), -0.25 * to_hip}}},
                                {"waist", {w.width, side_rise}}};
        for (int k = w.darts; k-- > 0;) {
            const double x = w.width * (k + 1.0) / (w.darts + 1.0);
            const double depth = to_hip * (front ? 0.5 : 0.7);
            const auto s = dart_marks("dart" + std::to_string(k), {w.width, side_rise}, {0.0, 0.0},
                                      1.0 - x / w.width, w.dart, depth);
            marks.insert(marks.end(), s.begin(), s.end());
        }
        Piece& piece = d.piece(front ? names.front : names.back, both_halves(marks));
        for (const char* hand : {"r/", "l/"}) {
            for (int k = 0; k < w.darts; ++k) {
                d.dart(piece, std::string(hand) + "dart" + std::to_string(k));
            }
        }
        grain(piece, 0.0, -0.7 * to_hem, -0.4 * to_hem);
        index[front ? 0 : 1] = d.block().pieces.size() - 1;
        hold_waist(m, d, piece, "r/waist", "l/waist", cut);
    }
    const double round = m.length("hip") / (2.0 * std::numbers::pi) + 40.0;
    for (const bool front : {true, false}) {
        const Piece& p = d.block().pieces[index[front ? 0 : 1]];
        Placement at;
        at.piece = p.id;
        at.position_mm = {0.0, waist_y + 5.0 + outline_centre(p).y,
                          m.side_z() + (front ? round : -round)};
        at.rotation_deg = {0.0, front ? 0.0 : 180.0, 0.0};
        at.wrap_radius_mm = round;
        d.block().placements.push_back(at);
    }
    const Piece& f = d.block().pieces[index[0]];
    const Piece& b = d.block().pieces[index[1]];
    for (const auto& [one, other] : {std::pair{&f, &b}, std::pair{&b, &f}}) {
        d.sew({d.run(*one, "r/hem", "r/waist")}, {d.run(*other, "l/waist", "l/hem", true)});
    }
}

void draft_trousers(const Measures& m, Drawing& d, const BlockNames& names) {
    constexpr double hip_ease = 80.0;
    constexpr double waist_ease = 24.0;
    constexpr double crotch_ease = 10.0; // below the body
    constexpr double above_ankle = 90.0; // clear of the foot, which would catch the hem
    const Point3 ankle = m.at("foot.L");
    const double waist_y = m.at("waist_front").y;
    const double to_hip = waist_y - m.at("hip_back").y;
    const double rise = waist_y - m.at("crotch").y + crotch_ease;
    const double leg = m.at("crotch").y - crotch_ease - ankle.y - above_ankle;
    // The body stands with its feet apart, and the trouser legs slope out with its own.
    const Point3 hip_joint = m.at("upperleg01.L");
    const double slope = leg * (ankle.x - hip_joint.x) / (hip_joint.y - ankle.y);
    const double hem_quarter = 0.25 * m.length("calf") + 50.0;
    const double cut = m.length("waist") + waist_ease;
    // The calf stands behind the hip: the back leg is the wider by enough to keep the seam plumb.
    const double calf_z =
        0.5 * (m.on_tape("calf", ankle.x, true).z + m.on_tape("calf", ankle.x, false).z);
    const double shift = std::clamp(1.2 * (m.side_z() - calf_z), 0.0, 50.0);
    // Each is drawn for the wearer's left leg, seen from outside: the front's side seam to the
    // right of its crotch, the back's to the left.
    std::array<std::size_t, 2> index{};
    double front_inside = 0.0;
    for (const bool front : {true, false}) {
        const double hip = 0.5 * m.arc("hip", front) + 0.25 * hip_ease;
        const double narrow = 0.5 * m.arc("waist", front) + 0.25 * waist_ease;
        const double fork = m.length("hip") * (front ? 0.05 : 0.11);
        const double lean = front ? 0.0 : 20.0;   // the seat seam slants in at the waist
        const double raised = front ? 0.0 : 10.0; // and is longer, over the seat
        // Over a hip whose leg goes out to the side there is less to cover.
        const double side_drop = 0.4 * hip * slope / leg;
        const Waist w = shape_waist(hip - lean, narrow, 25.0);
        const double crease = 0.5 * (hip - fork);
        const double foot = crease + slope; // the middle of the hem
        const double hem_half = hem_quarter + (front ? -shift : shift);
        const Vec2 inner_hem{foot - hem_half, -rise - leg};
        // The back's fork sits lower, so that the two inside legs are as long.
        Vec2 point{-fork, -rise};
        if (front) {
            front_inside = size(point - inner_hem);
        } else {
            const double across = point.x - inner_hem.x;
            point.y = inner_hem.y + std::sqrt(front_inside * front_inside - across * across);
        }
        const Vec2 centre{lean, raised};
        const Vec2 side{lean + w.width, -side_drop};
        std::vector<Mark> marks{{"hem_in", inner_hem},
                                {"hem_out", {foot + hem_half, -rise - leg - side_drop}},
                                {"thigh", {hip, -rise}},
                                {"hip",
                                 {hip, -to_hip},
                                 std::array{Vec2{hip, -0.6 * to_hip},
                                            Vec2{side.x + 0.7 * (hip - side.x), -0.25 * to_hip}}},
                                {"waist_out", side}};
        for (int k = w.darts; k-- > 0;) {
            const double depth = to_hip * (front ? 0.35 : 0.55);
            const auto s = dart_marks("dart" + std::to_string(k), side, centre,
                                      1.0 - (k + 1.0) / (w.darts + 1.0), w.dart, depth);
            marks.insert(marks.end(), s.begin(), s.end());
        }
        marks.push_back({"waist_in", centre});
        // Down the centre seam to where it curves out to the fork.
        const Vec2 bend{0.0, -to_hip * 0.9};
        const double deep = point.y - bend.y; // negative
        marks.push_back(
            {"seat", bend,
             std::array{Vec2{0.0, bend.y + 0.65 * deep}, Vec2{point.x * 0.35, point.y}}});
        marks.push_back({"fork", point});
        if (!front) {
            for (Mark& k : marks) { // the back is seen from behind
                k.at.x = -k.at.x;
                if (k.curve) {
                    for (Vec2& h : *k.curve) {
                        h.x = -h.x;
                    }
                }
            }
            // Turned over, it runs clockwise: drawn the other way round.
            std::vector<Mark> turned;
            for (std::size_t i = marks.size(); i-- > 0;) {
                Mark k{marks[i].label, marks[i].at, std::nullopt};
                if (k.label.ends_with("/a")) {
                    k.label.back() = 'b';
                } else if (k.label.ends_with("/b")) {
                    k.label.back() = 'a';
                }
                const std::size_t before = (i + marks.size() - 1) % marks.size();
                if (marks[before].curve) {
                    k.curve = {(*marks[before].curve)[1], (*marks[before].curve)[0]};
                }
                turned.push_back(k);
            }
            marks = std::move(turned);
        }
        Piece& piece = d.piece(front ? names.front : names.back, marks);
        for (int k = 0; k < w.darts; ++k) {
            d.dart(piece, "dart" + std::to_string(k));
        }
        const double x = front ? crease : -crease;
        grain(piece, x, -rise - 0.7 * leg, -rise - 0.3 * leg);
        index[front ? 0 : 1] = d.block().pieces.size() - 1;
    }
    for (const std::size_t i : index) {
        d.pair(i);
    }
    const auto piece = [&](std::size_t i) -> const Piece& { return d.block().pieces[i]; };
    const Piece& fl = piece(0);
    const Piece& bl = piece(1);
    const Piece& fr = piece(2);
    const Piece& br = piece(3);
    // On the front of the left leg and the back of the right the outline climbs the side seam.
    const auto climb = [&](const Piece& p) { return d.run(p, "hem_out", "waist_out"); };
    const auto descend = [&](const Piece& p) { return d.run(p, "waist_out", "hem_out", true); };
    const auto inside_down = [&](const Piece& p) { return d.run(p, "fork", "hem_in"); };
    const auto inside_up = [&](const Piece& p) { return d.run(p, "hem_in", "fork", true); };
    const auto centre_down = [&](const Piece& p) { return d.run(p, "waist_in", "fork"); };
    const auto centre_up = [&](const Piece& p) { return d.run(p, "fork", "waist_in", true); };
    d.sew({climb(fl)}, {descend(bl)});
    d.sew({climb(br)}, {descend(fr)});
    d.sew({inside_down(fl)}, {inside_up(bl)});
    d.sew({inside_down(br)}, {inside_up(fr)});
    d.sew({centre_down(fl)}, {centre_up(fr)});
    d.sew({centre_down(br)}, {centre_up(bl)});
    hold_waist(m, d, fl, "waist_out", "waist_in", cut);
    hold_waist(m, d, br, "waist_out", "waist_in", cut);
    hold_waist(m, d, bl, "waist_in", "waist_out", cut);
    hold_waist(m, d, fr, "waist_in", "waist_out", cut);

    const auto deepest = [&](bool front) {
        double z = m.side_z();
        for (const char* tape : {"hip", "high_hip", "waist"}) {
            for (const double x : {0.0, 60.0, 100.0}) {
                const double at = m.on_tape(tape, x, front).z;
                z = front ? std::max(z, at) : std::min(z, at);
            }
        }
        return z;
    };
    const std::array<const Piece*, 4> all{&fl, &bl, &fr, &br};
    for (std::size_t i = 0; i < all.size(); ++i) {
        const bool front = i % 2 == 0;
        const double hand = i < 2 ? 1.0 : -1.0;
        const Vec2 centre = outline_centre(*all[i]);
        // Flat before and behind the leg, the two sides just clear of each other at the fork.
        const double fork = m.length("hip") * (front ? 0.05 : 0.11) + 5.0;
        const double from_middle = std::abs(centre.x) + fork;
        // Leaning in towards the calf, so that the leg closes without rubbing far down it.
        const Extent box = outline_bounds(*all[i]);
        const double length = box.high.y - box.low.y;
        const double waist_drop = 0.5 * length;
        const double off = front ? 15.0 : -15.0;
        const double top_z = deepest(front) + off;
        const double hem_z = m.on_tape("calf", ankle.x, front).z + 2.0 * off;
        const double lean = std::asin(std::abs(top_z - hem_z) / length) * 180.0 / std::numbers::pi;
        Placement at;
        at.piece = all[i]->id;
        at.position_mm = {hand * from_middle, waist_y + centre.y,
                          top_z + (waist_drop / length) * (hem_z - top_z)};
        at.rotation_deg = {lean, front ? 0.0 : 180.0, 0.0};
        d.block().placements.push_back(at);
    }
}

// Sets the pieces out side by side, from the lower left corner at `corner` to the right.
void lay_out(std::vector<Piece>& pieces, Vec2 corner) {
    constexpr double gap = 60.0;
    std::map<Uuid, Vec2> moved;
    double x = corner.x;
    for (Piece& p : pieces) {
        const Extent box = outline_bounds(p);
        const Vec2 by{x - box.low.x, corner.y - box.low.y};
        std::vector<Piece> one{std::move(p)};
        io::translate(one, by);
        p = std::move(one.front());
        moved[p.id] = by;
        x += box.high.x - box.low.x + gap;
    }
    for (Piece& p : pieces) {
        if (p.symmetry) { // drawn as images in x = 0
            const double axis = 0.5 * (moved.at(p.id).x + moved.at(p.symmetry->partner).x);
            p.symmetry->axis_start = {axis, 0.0};
            p.symmetry->axis_end = {axis, 1.0};
        }
    }
}

} // namespace

std::optional<Block> draft_block(const Body& body, BlockKind kind, const Uuid& seed,
                                 const BlockNames& names, Vec2 corner) {
    const std::optional<Measures> m = Measures::of(body);
    if (!m) {
        return std::nullopt;
    }
    Drawing d(seed);
    d.block().pieces.reserve(4); // the drafts hold references to pieces
    switch (kind) {
    case BlockKind::bodice:
    case BlockKind::bodice_sleeves:
        draft_bodice(*m, d, names, kind == BlockKind::bodice_sleeves);
        break;
    case BlockKind::skirt:
        draft_skirt(*m, d, names);
        break;
    case BlockKind::trousers:
        draft_trousers(*m, d, names);
        break;
    }
    lay_out(d.block().pieces, corner);
    return std::move(d.block());
}

} // namespace fuail::pattern
