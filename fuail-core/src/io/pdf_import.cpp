// The pages of a PDF joined into one sheet and its lines sorted into pieces (FR-IMP-04).
#include "import_shared.hpp"

#include <fuail/core/pdf_import.hpp>
#include <fuail/core/svg.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <ranges>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace fuail::io::pdf {

namespace {

using pattern::Cubic;
using pattern::Vec2;

constexpr double same_place = 0.15;     // mm: two pages round the same point this closely
constexpr double meet = 0.3;            // mm: ends of lines this close are joined
constexpr double smallest_piece = 10.0; // mm: a smaller shape on its own is a mark

double distance(Vec2 a, Vec2 b) {
    return std::hypot(b.x - a.x, b.y - a.y);
}

std::array<Vec2, 4> controls(const Cubic& c) {
    return {c.p0, c.p1, c.p2, c.p3};
}

struct Box {
    Vec2 low{1e9, 1e9};
    Vec2 high{-1e9, -1e9};

    [[nodiscard]] double around() const { return 2.0 * (high.x - low.x + high.y - low.y); }
};

Box box_of(const Path& path) {
    Box out;
    for (const Subpath& s : path.parts) {
        for (const Cubic& c : s.segments) {
            for (const Vec2 p : controls(c)) {
                out.low = {std::min(out.low.x, p.x), std::min(out.low.y, p.y)};
                out.high = {std::max(out.high.x, p.x), std::max(out.high.y, p.y)};
            }
        }
    }
    return out;
}

// Whether `b` is `a` moved by `offset`.
bool same_shape(const Path& a, const Path& b, Vec2 offset) {
    return a.kind == b.kind &&
           std::ranges::equal(a.parts, b.parts, [offset](const Subpath& s, const Subpath& t) {
               return s.closed == t.closed &&
                      std::ranges::equal(
                          s.segments, t.segments, [offset](const Cubic& c, const Cubic& d) {
                              return std::ranges::equal(
                                  controls(c), controls(d), [offset](Vec2 p, Vec2 q) {
                                      return distance(p + offset, q) <= same_place;
                                  });
                          });
           });
}

// Paths filed by where their lower left corner is, to find one in the same place.
class Places {
public:
    // The number that every path in this place shares.
    std::size_t add(const Path& path) {
        const Box box = box_of(path);
        const auto x = std::lround(box.low.x);
        const auto y = std::lround(box.low.y);
        std::size_t looks = 1000; // more than that in one place is no pattern: taken as new
        for (long i = x - 1; i <= x + 1; ++i) {
            for (long j = y - 1; j <= y + 1; ++j) {
                const auto [first, last] = filed_.equal_range({i, j});
                for (const auto& [at, other] : std::ranges::subrange(first, last)) {
                    if (looks-- == 0) {
                        return file(path, x, y);
                    }
                    if (same_shape(*other.first, path, {})) {
                        return other.second;
                    }
                }
            }
        }
        return file(path, x, y);
    }
    [[nodiscard]] std::size_t size() const { return filed_.size(); }

private:
    std::size_t file(const Path& path, long x, long y) {
        const std::size_t number = filed_.size();
        filed_.emplace(std::pair{x, y}, std::pair{&path, number});
        return number;
    }

    std::multimap<std::pair<long, long>, std::pair<const Path*, std::size_t>> filed_;
};

// For each path of each page, whether it stands in the same place on most of them, and on three at
// least: a frame, a ruler, a logo. Two alike may well be two pieces.
std::vector<std::vector<bool>> on_most(std::span<const Page* const> pages) {
    Places places;
    std::vector<std::vector<std::size_t>> numbers;
    struct Seen {
        std::size_t pages = 0;
        const Page* last = nullptr;
    };
    std::vector<Seen> seen;
    for (const Page* page : pages) {
        std::vector<std::size_t>& own = numbers.emplace_back();
        for (const Path& path : page->paths) {
            own.push_back(places.add(path));
            seen.resize(places.size());
            Seen& s = seen[own.back()];
            if (std::exchange(s.last, page) != page) {
                ++s.pages;
            }
        }
    }
    std::vector<std::vector<bool>> out;
    for (const std::vector<std::size_t>& own : numbers) {
        std::vector<bool>& most = out.emplace_back();
        for (const std::size_t n : own) {
            most.push_back(seen[n].pages > 2 && 2 * seen[n].pages > pages.size());
        }
    }
    return out;
}

// ---- Joining pages ----------------------------------------------------------------------------

struct Shape {
    const Path* path = nullptr;
    Box box;
};

// Shapes that could be one another moved have the same key, but for rounding.
using ShapeKey = std::tuple<std::size_t, std::size_t, long, long>;

ShapeKey key_of(const Shape& s) {
    std::size_t segments = 0;
    for (const Subpath& part : s.path->parts) {
        segments += part.segments.size();
    }
    return {s.path->kind, segments, std::lround(s.box.high.x - s.box.low.x),
            std::lround(s.box.high.y - s.box.low.y)};
}

struct Step {
    std::size_t from = 0;
    std::size_t to = 0;
    Vec2 by;             // where page `to` lies from page `from`
    double weight = 0.0; // mm of line that agrees
    bool sure = true;    // false: only marks that look alike on every page agree
};

// How page `b` lies beside or above page `a`, from what both show; weight 0 when it does not.
// `steps`: how far one page is known to be from the next, across and up, if it is.
Step beside(const Page& a, const std::multimap<ShapeKey, Shape>& on_a,
            const std::vector<Shape>& on_b, std::optional<Vec2> steps, std::size_t& work) {
    struct Vote {
        Vec2 by;
        double weight = 0.0;
    };
    std::vector<Vote> votes;
    for (const Shape& b : on_b) {
        if (work == 0) {
            return {};
        }
        --work;
        const auto [first, last] = on_a.equal_range(key_of(b));
        for (const auto& [key, s] : std::ranges::subrange(first, last)) {
            if (work == 0) {
                return {};
            }
            --work;
            const Vec2 by = s.box.low - b.box.low;
            const double x = std::abs(by.x);
            const double y = std::abs(by.y);
            // Neighbours share a strip along one side, not half a page.
            const bool next = (y < 2.0 && x > 0.5 * a.width && x < a.width) ||
                              (x < 2.0 && y > 0.5 * a.height && y < a.height);
            const bool known =
                !steps || std::abs(std::max(x, y) - (x > y ? steps->x : steps->y)) < 0.5;
            if (!next || !known || !same_shape(*b.path, *s.path, by)) {
                continue;
            }
            const auto at = std::ranges::find_if(
                votes, [by](const Vote& v) { return distance(v.by, by) < 2.0 * same_place; });
            if (at == votes.end()) {
                votes.push_back({by, s.box.around()});
            } else {
                at->weight += s.box.around();
            }
        }
    }
    const auto best = std::ranges::max_element(votes, {}, &Vote::weight);
    return best == votes.end() ? Step{} : Step{.by = best->by, .weight = best->weight};
}

// The step from page to page along one axis that the most line agrees on.
double usual_step(const std::vector<Step>& steps, double Vec2::* axis, double Vec2::* other) {
    // Every step's size along the axis, and the weight up to each.
    std::vector<std::pair<double, double>> sizes;
    sizes.reserve(steps.size());
    for (const Step& s : steps) {
        sizes.emplace_back(std::abs(s.by.*axis), s.weight);
    }
    std::ranges::sort(sizes);
    std::vector<double> up_to{0.0};
    up_to.reserve(steps.size() + 1);
    for (const auto& [by, weight] : sizes) {
        up_to.push_back(up_to.back() + weight);
    }
    const auto weight_below = [&](double by) {
        const auto at = std::ranges::lower_bound(sizes, by, {}, &std::pair<double, double>::first);
        return up_to[static_cast<std::size_t>(at - sizes.begin())];
    };
    double best = 0.0;
    double most = 0.0;
    for (const Step& s : steps) {
        const double by = std::abs(s.by.*axis);
        if (by < std::abs(s.by.*other)) {
            continue;
        }
        const double weight = weight_below(by + 0.5) - weight_below(by - 0.5);
        if (weight > most * (1.0 + 1e-9)) { // the sums' rounding does not count
            most = weight;
            best = by;
        }
    }
    return best;
}

// ---- Joining lines ----------------------------------------------------------------------------

// Open lines of one kind joined where their ends meet, in the order they were drawn.
class Joiner {
public:
    explicit Joiner(std::vector<Subpath> lines) : lines_(std::move(lines)), used_(lines_.size()) {
        for (std::size_t i = 0; i < lines_.size(); ++i) {
            file(lines_[i].segments.front().p0, i);
            file(lines_[i].segments.back().p3, i);
        }
    }

    std::vector<Subpath> joined() {
        std::vector<Subpath> out;
        for (std::size_t i = 0; i < lines_.size(); ++i) {
            if (used_[i]) {
                continue;
            }
            used_[i] = true;
            Subpath line = std::move(lines_[i]);
            if (!grow(line)) {
                turn(line);
                grow(line);
            }
            out.push_back(std::move(line));
        }
        return out;
    }

private:
    static std::int64_t cell(double x, double y) {
        return std::llround(std::floor(x / meet)) * 40'000'003 + std::llround(std::floor(y / meet));
    }

    void file(Vec2 end, std::size_t line) { ends_[cell(end.x, end.y)].lines.push_back(line); }

    static void turn(Subpath& line) {
        std::ranges::reverse(line.segments);
        for (Cubic& c : line.segments) {
            std::swap(c.p0, c.p3);
            std::swap(c.p1, c.p2);
        }
    }

    // Adds lines to the end until it meets the start (true) or nothing goes on from it.
    bool grow(Subpath& line) {
        while (true) {
            const Vec2 start = line.segments.front().p0;
            const Vec2 end = line.segments.back().p3;
            if (line.segments.size() > 1 && distance(start, end) <= meet) {
                line.closed = true;
                return true;
            }
            const std::size_t next = at(end);
            if (next == lines_.size()) {
                return false;
            }
            used_[next] = true;
            Subpath more = std::move(lines_[next]);
            if (distance(more.segments.front().p0, end) > meet) {
                turn(more);
            }
            Cubic& first = more.segments.front(); // carries on from the very point
            if (distance(first.p0, first.p1) == 0.0) {
                first.p1 = end;
            }
            first.p0 = end;
            line.segments.insert(line.segments.end(), more.segments.begin(), more.segments.end());
        }
    }

    // The first unused line with an end at `p`; lines_.size() if there is none.
    std::size_t at(Vec2 p) {
        std::size_t best = lines_.size();
        for (const double dx : {-meet, 0.0, meet}) {
            for (const double dy : {-meet, 0.0, meet}) {
                const auto found = ends_.find(cell(p.x + dx, p.y + dy));
                if (found == ends_.end()) {
                    continue;
                }
                auto& [lines, first] = found->second;
                while (first < lines.size() && used_[lines[first]]) {
                    ++first;
                }
                // In drawing order, so the first that fits will do. A pattern has few lines at a
                // point; no more are looked at than that.
                for (std::size_t i = first; i < std::min(lines.size(), first + 1000); ++i) {
                    const std::size_t line = lines[i];
                    if (line >= best) {
                        break;
                    }
                    const Subpath& s = lines_[line];
                    if (!used_[line] && (distance(s.segments.front().p0, p) <= meet ||
                                         distance(s.segments.back().p3, p) <= meet)) {
                        best = line;
                    }
                }
            }
        }
        return best;
    }

    std::vector<Subpath> lines_;
    std::vector<bool> used_;
    struct Ends {
        std::vector<std::size_t> lines;
        std::size_t first = 0; // of those not used yet
    };
    std::unordered_map<std::int64_t, Ends> ends_;
};

// ---- To pieces --------------------------------------------------------------------------------

void append(std::string& out, const char* command, std::span<const Vec2> points, double top) {
    out += command;
    for (const Vec2 p : points) {
        std::array<char, 80> text{};
        const int size = std::snprintf(text.data(), text.size(), " %.6f %.6f", p.x, top - p.y);
        out.append(text.data(), static_cast<std::size_t>(size));
    }
}

std::string svg_path(std::span<const Subpath> parts, double top) {
    std::string out = "<path d=\"";
    for (const Subpath& s : parts) {
        append(out, "M", std::array{s.segments.front().p0}, top);
        for (const Cubic& c : s.segments) {
            const bool straight = distance(c.p0, c.p1) == 0.0 && distance(c.p2, c.p3) == 0.0;
            if (straight) {
                append(out, "L", std::array{c.p3}, top);
            } else {
                append(out, "C", std::array{c.p1, c.p2, c.p3}, top);
            }
        }
        if (s.closed) {
            out += 'Z';
        }
    }
    out += "\"/>";
    return out;
}

Layout in_grid(const Drawing& drawing, const Grid& grid) {
    Layout out(drawing.pages.size());
    if (grid.first_page >= out.size()) {
        return out;
    }
    const std::size_t used = out.size() - grid.first_page;
    const std::size_t columns = std::clamp<std::size_t>(grid.columns, 1, used);
    const std::size_t rows = (used + columns - 1) / columns;
    const Page& first = drawing.pages[grid.first_page];
    const Vec2 step = Vec2{first.width, first.height} - grid.overlap;
    for (std::size_t i = 0; i < used; ++i) {
        const std::size_t column = grid.down_first ? i / rows : i % columns;
        const std::size_t row = grid.down_first ? i % rows : i / columns;
        out[grid.first_page + i] =
            Vec2{static_cast<double>(column) * step.x, -static_cast<double>(row) * step.y};
    }
    return out;
}

Layout apart(const Drawing& drawing) {
    Layout out;
    double x = 0.0;
    for (const Page& page : drawing.pages) {
        out.emplace_back(Vec2{x, 0.0});
        x += page.width + 50.0;
    }
    return out;
}

// The everyday name of a colour, as a string-table key.
std::string colour_key(const std::array<double, 3>& rgb) {
    const auto [low, high] = std::ranges::minmax(rgb);
    if (high < 0.2) {
        return "pdf_import.colour.black";
    }
    if (high - low < 0.12) {
        return high > 0.95 ? "pdf_import.colour.white" : "pdf_import.colour.grey";
    }
    const auto [r, g, b] = rgb;
    const double sixth = high == r   ? std::fmod((g - b) / (high - low) + 6.0, 6.0)
                         : high == g ? (b - r) / (high - low) + 2.0
                                     : (r - g) / (high - low) + 4.0;
    constexpr std::array<std::pair<double, const char*>, 8> names{{{0.3, "red"},
                                                                   {0.8, "orange"},
                                                                   {1.3, "yellow"},
                                                                   {2.6, "green"},
                                                                   {3.4, "turquoise"},
                                                                   {4.3, "blue"},
                                                                   {5.0, "purple"},
                                                                   {5.7, "pink"}}};
    const auto name =
        std::ranges::find_if(names, [sixth](const auto& n) { return sixth < n.first; });
    return std::string("pdf_import.colour.") + (name == names.end() ? "red" : name->second);
}

// A pen in words: "red, dashed, 0.4 mm".
std::string pen(const LineKind& kind, const i18n::Translator& tr) {
    const std::string colour(tr.get(colour_key(kind.colour)));
    if (kind.filled) {
        return tr.format("pdf_import.pen.filled", {{"colour", colour}});
    }
    std::array<char, 32> width{};
    std::snprintf(width.data(), width.size(), "%.2f", kind.width);
    // The first dash and gap tell dashes, dots and mixed lines apart.
    const char* line = kind.dash.empty()      ? "solid"
                       : kind.dash.size() > 2 ? "mixed"
                       : kind.dash[0] < 1.0   ? "dotted"
                                              : "dashed";
    return tr.format("pdf_import.pen.line",
                     {{"colour", colour},
                      {"line", tr.get(std::string("pdf_import.line.") + line)},
                      {"width", width.data()}});
}

} // namespace

std::optional<Layout> join_on_marks(const Drawing& drawing) {
    const std::size_t count = drawing.pages.size();
    if (count < 2) {
        return std::nullopt;
    }
    std::vector<const Page*> pages;
    pages.reserve(count);
    for (const Page& page : drawing.pages) {
        pages.push_back(&page);
    }
    // What is on most pages says little: a ruler agrees with itself at every step.
    const std::vector<std::vector<bool>> usual = on_most(pages);
    std::size_t work = 20'000'000;
    const auto compare = [&](bool with_usual, std::optional<Vec2> known) {
        std::vector<std::vector<Shape>> shapes(count);
        std::vector<std::multimap<ShapeKey, Shape>> filed(count);
        for (std::size_t i = 0; i < count; ++i) {
            for (std::size_t k = 0; k < pages[i]->paths.size(); ++k) {
                if (with_usual || !usual[i][k]) {
                    const Shape s{&pages[i]->paths[k], box_of(pages[i]->paths[k])};
                    shapes[i].push_back(s);
                    filed[i].emplace(key_of(s), s);
                }
            }
        }
        std::vector<Step> out;
        for (std::size_t i = 0; i < count; ++i) {
            for (std::size_t j = i + 1; j < count; ++j) {
                if (std::abs(pages[i]->width - pages[j]->width) > 1.0 ||
                    std::abs(pages[i]->height - pages[j]->height) > 1.0) {
                    continue;
                }
                Step s = beside(*pages[i], filed[i], shapes[j], known, work);
                if (s.weight > 0.0) {
                    s.from = i;
                    s.to = j;
                    s.sure = !with_usual;
                    out.push_back(s);
                }
            }
        }
        return out;
    };
    std::vector<Step> steps = compare(false, std::nullopt);
    // A chance likeness (two cuffs a page apart) does not keep to the step of the true joins.
    const Vec2 usual_steps{usual_step(steps, &Vec2::x, &Vec2::y),
                           usual_step(steps, &Vec2::y, &Vec2::x)};
    std::erase_if(steps, [&](const Step& s) {
        const bool level = std::abs(s.by.x) > std::abs(s.by.y);
        return std::abs(level ? std::abs(s.by.x) - usual_steps.x
                              : std::abs(s.by.y) - usual_steps.y) > 0.5;
    });
    // Pages that no line of the pattern runs between are joined by their marks at the same step.
    std::ranges::copy(compare(true, usual_steps), std::back_inserter(steps));
    // Strongest first; of equals, the pages that follow on.
    std::ranges::sort(steps, [](const Step& s, const Step& t) {
        return std::tuple(!s.sure, -s.weight, s.to - s.from, s.from) <
               std::tuple(!t.sure, -t.weight, t.to - t.from, t.from);
    });

    // Groups of pages that hang together, each with the pages' places in it.
    using Group = std::vector<std::pair<std::size_t, Vec2>>;
    std::vector<Group> groups;
    std::vector<std::size_t> group_of(count);
    for (std::size_t i = 0; i < count; ++i) {
        groups.push_back({{i, Vec2{}}});
        group_of[i] = i;
    }
    std::vector<Vec2> place(count);
    std::size_t checks = 20'000'000;
    for (const Step& s : steps) {
        const std::size_t into = group_of[s.from];
        const std::size_t from = group_of[s.to];
        if (into == from) {
            continue;
        }
        const Vec2 by = place[s.from] + s.by - place[s.to];
        const std::size_t pairs = groups[from].size() * groups[into].size();
        if (checks < pairs) {
            break;
        }
        checks -= pairs;
        // The marks on the joins all look alike: no two pages can have the same place.
        const bool clash = std::ranges::any_of(groups[from], [&](const auto& moved) {
            return std::ranges::any_of(groups[into], [&](const auto& there) {
                const Vec2 apart = moved.second + by - there.second;
                const Page& page = drawing.pages[there.first];
                return std::abs(apart.x) < 0.5 * page.width &&
                       std::abs(apart.y) < 0.5 * page.height;
            });
        });
        if (clash) {
            continue;
        }
        for (const auto& [page, at] : groups[from]) {
            groups[into].emplace_back(page, at + by);
            group_of[page] = into;
            place[page] = at + by;
        }
        groups[from].clear();
    }
    const Group& largest = *std::ranges::max_element(groups, {}, &Group::size);
    if (largest.size() < 2) {
        return std::nullopt;
    }
    Layout out(count);
    for (const auto& [page, at] : largest) {
        out[page] = at;
    }
    return out;
}

Choice usual_choice(const Drawing& drawing) {
    Choice out;
    out.pages = drawing.joined ? Pages::joined : Pages::apart;
    // About as wide as it is high.
    out.grid.columns =
        static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<double>(drawing.pages.size()))));
    for (const LineKind& kind : drawing.kinds) {
        out.kinds.push_back(kind.shown && !kind.filled);
    }
    return out;
}

std::optional<Pieces> to_pieces(const Drawing& drawing, const Choice& choice, UuidSource& ids,
                                Message& error, i18n::Language names) {
    const Layout layout = choice.pages == Pages::joined && drawing.joined ? *drawing.joined
                          : choice.pages == Pages::by_hand ? in_grid(drawing, choice.grid)
                                                           : apart(drawing);
    const std::vector<bool>& kinds = choice.kinds;
    std::vector<const Page*> pages;
    std::vector<Vec2> corners;
    std::string left_out;
    for (std::size_t i = 0; i < drawing.pages.size(); ++i) {
        if (const std::optional<Vec2>& corner = layout[i]) {
            pages.push_back(&drawing.pages[i]);
            corners.push_back(*corner);
        } else {
            left_out += (left_out.empty() ? "" : ", ") + std::to_string(i + 1);
        }
    }
    const std::vector<std::vector<bool>> usual = on_most(pages);
    std::vector<Path> placed;
    for (std::size_t i = 0; i < pages.size(); ++i) {
        for (std::size_t k = 0; k < pages[i]->paths.size(); ++k) {
            const Path& p = pages[i]->paths[k];
            if (usual[i][k] || p.kind >= kinds.size() || !kinds[p.kind]) {
                continue;
            }
            Path moved = p;
            for (Subpath& s : moved.parts) {
                for (Cubic& c : s.segments) {
                    for (Vec2* q : {&c.p0, &c.p1, &c.p2, &c.p3}) {
                        *q = *q + corners[i];
                    }
                }
            }
            placed.push_back(std::move(moved));
        }
    }

    // Closed shapes of one path stay together (a hole is part of its outline's path); open lines
    // are joined with others of their kind.
    Places places;
    std::vector<std::vector<Subpath>> shapes;
    std::map<std::size_t, std::vector<Subpath>> open;
    double top = -1e9;
    Vec2 low{1e9, 1e9};
    double right = -1e9;
    for (const Path& path : placed) {
        const Box box = box_of(path);
        const std::size_t known = places.size();
        if (places.add(path) < known) {
            continue; // the page beside this one shows it too
        }
        top = std::max(top, box.high.y);
        right = std::max(right, box.high.x);
        low = {std::min(low.x, box.low.x), std::min(low.y, box.low.y)};
        std::vector<Subpath> closed;
        for (const Subpath& s : path.parts) {
            if (s.closed) {
                closed.push_back(s);
            } else {
                open[path.kind].push_back(s);
            }
        }
        if (!closed.empty()) {
            shapes.push_back(std::move(closed));
        }
    }
    for (auto& [kind, lines] : open) {
        for (Subpath& line : Joiner(std::move(lines)).joined()) {
            shapes.push_back({std::move(line)});
        }
    }
    if (shapes.empty()) {
        error = {"pdf_import.error.no_pieces", {}};
        return std::nullopt;
    }

    // The rest is as for an SVG file: which shape is an outline, a stitch line, a hole or a mark.
    std::array<char, 200> head{};
    const double width = std::max(1.0, right - low.x) + 2.0;
    const double height = std::max(1.0, top - low.y) + 2.0;
    const int size = std::snprintf(
        head.data(), head.size(),
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="%.6fmm" height="%.6fmm" viewBox="%.6f -1 %.6f %.6f" fill="none">)",
        width, height, low.x - 1.0, width, height);
    std::string svg(head.data(), static_cast<std::size_t>(size));
    for (const std::vector<Subpath>& shape : shapes) {
        svg += svg_path(shape, top);
    }
    svg += "</svg>";
    std::optional<SvgImport> read = import_svg(svg, ids, error, names);
    if (!read) {
        error.key = error.key == "svg.error.too_complex" ? "pdf_import.error.too_complex"
                                                         : "pdf_import.error.no_pieces";
        return std::nullopt;
    }
    // A pattern sheet has many small lines and marks beside its pieces: how many is enough to say.
    const std::size_t all = read->warnings.size() + read->pieces.size();
    std::erase_if(read->pieces, [](const pattern::Piece& piece) {
        const pattern::Extent box = pattern::outline_bounds(piece);
        return std::max(box.high.x - box.low.x, box.high.y - box.low.y) < smallest_piece;
    });
    if (read->pieces.empty()) {
        error = {"pdf_import.error.no_pieces", {}};
        return std::nullopt;
    }
    std::erase_if(read->warnings, [](const Message& m) {
        return m.key == "svg.warning.outside_piece" || m.key == "svg.warning.degenerate";
    });
    if (const std::size_t loose = all - read->warnings.size() - read->pieces.size(); loose > 0) {
        read->warnings.push_back({"pdf_import.warning.loose", {{"count", std::to_string(loose)}}});
    }
    if (choice.pages == Pages::joined && !left_out.empty()) {
        read->warnings.insert(read->warnings.begin(),
                              {"pdf_import.warning.pages_left_out", {{"pages", left_out}}});
    }
    if (choice.pages == Pages::apart && drawing.pages.size() > 1) {
        read->warnings.insert(read->warnings.begin(), {"pdf_import.warning.pages_apart", {}});
    }
    return Pieces{std::move(read->pieces), std::move(read->warnings)};
}

std::string describe(const LineKind& kind, const i18n::Translator& tr) {
    const std::string count = std::to_string(kind.count);
    if (!kind.layer.empty()) {
        // Pens on one layer are told apart after its name.
        return tr.format("pdf_import.kind.layer",
                         {{"layer", kind.layer}, {"pen", pen(kind, tr)}, {"count", count}});
    }
    return tr.format("pdf_import.kind.plain", {{"pen", pen(kind, tr)}, {"count", count}});
}

} // namespace fuail::io::pdf
