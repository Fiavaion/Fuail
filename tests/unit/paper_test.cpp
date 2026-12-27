// Patterns out: the paper pattern as a PDF (FR-EXP-05; M5 criterion C9) and DXF-AAMA export
// (FR-EXP-06; M5 criterion C11). The PDF is read back from its bytes, as a printer would.
#include <fuail/core/construction.hpp>
#include <fuail/core/digitise.hpp>
#include <fuail/core/dxf.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/pattern_pdf.hpp>
#include <fuail/core/project_json.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <miniz.h>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace digitise = fuail::digitise;
namespace i18n = fuail::i18n;

using fuail::Message;
using fuail::UuidSource;
using namespace fuail::pattern;
using fuail::io::export_pattern_pdf;
using fuail::io::Paper;
using fuail::io::PatternPdf;
using fuail::io::PatternPdfOptions;

namespace {

double length(Vec2 v) {
    return std::hypot(v.x, v.y);
}

std::map<std::string, Project> samples() {
    std::map<std::string, Project> out;
    for (const auto& entry : std::filesystem::directory_iterator(FUAIL_SAMPLE_DIR)) {
        if (!entry.is_directory()) {
            continue;
        }
        std::ifstream in(entry.path() / "project.json", std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        Message error;
        const std::optional<Project> project = from_json(text, error);
        REQUIRE_MESSAGE(project, error.key);
        out.emplace(entry.path().filename().string(), *project);
    }
    REQUIRE(out.size() >= 5);
    return out;
}

// The furthest any point of `a` is from the loop `b`.
double apart(const std::vector<Vec2>& a, const std::vector<Vec2>& b) {
    double most = 0.0;
    for (const Vec2 p : a) {
        double least = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < b.size(); ++i) {
            const Vec2 q = b[i];
            const Vec2 d = b[(i + 1) % b.size()] - q;
            const double dd = dot(d, d);
            const double t = dd == 0.0 ? 0.0 : std::clamp(dot(p - q, d) / dd, 0.0, 1.0);
            least = std::min(least, length(p - q - t * d));
        }
        most = std::max(most, least);
    }
    return most;
}

// --- a reader for the PDFs made here -----------------------------------------------------------

struct Drawn {
    std::vector<Node> nodes; // in page millimetres
    bool closed = false;
    bool filled = false;
};

struct Words {
    std::string text;
    Vec2 at;
};

struct Page {
    Vec2 size; // mm
    std::vector<Drawn> paths;
    std::vector<Words> words;
    Vec2 clip_low;
    Vec2 clip_high;

    [[nodiscard]] bool says(std::string_view text) const {
        return std::ranges::any_of(
            words, [text](const Words& w) { return w.text.find(text) != std::string::npos; });
    }
};

std::string inflated(std::string_view data) {
    std::string out(1U << 24U, '\0');
    auto size = static_cast<mz_ulong>(out.size());
    REQUIRE(mz_uncompress(reinterpret_cast<unsigned char*>(out.data()), &size,
                          reinterpret_cast<const unsigned char*>(data.data()),
                          static_cast<mz_ulong>(data.size())) == MZ_OK);
    out.resize(size);
    return out;
}

// The numbers after `key`, up to `count` of them.
std::vector<double> numbers_after(std::string_view text, std::string_view key, std::size_t count) {
    std::vector<double> out;
    const std::size_t found = text.find(key);
    if (found == std::string_view::npos) {
        return out;
    }
    const std::string rest(text.substr(found + key.size(), 200));
    const char* at = rest.c_str();
    while (*at == ' ' || *at == '[') {
        ++at;
    }
    while (out.size() < count) {
        char* end = nullptr;
        out.push_back(std::strtod(at, &end));
        REQUIRE(end != at);
        at = end;
    }
    return out;
}

void draw(Page& page, const std::string& content, double user_unit) {
    constexpr double mm = 25.4 / 72.0;
    double scale = 1.0;
    Vec2 offset;
    std::vector<std::pair<double, Vec2>> saved;
    std::vector<double> stack;
    std::string text;
    Vec2 text_at;
    Drawn path;
    const auto arg = [&stack](std::size_t from_end) {
        REQUIRE(stack.size() >= from_end);
        return stack[stack.size() - from_end];
    };
    const auto place = [&](double x, double y) {
        return (user_unit * mm) * (offset + scale * Vec2{x, y});
    };
    const auto finish = [&](bool filled) {
        path.filled = filled;
        page.paths.push_back(std::exchange(path, {}));
    };
    for (std::size_t i = 0; i < content.size();) {
        const char c = content[i];
        if (c == ' ' || c == '\n' || c == '[' || c == ']') {
            ++i;
            continue;
        }
        if (c == '(') {
            text.clear();
            for (++i; content[i] != ')'; ++i) {
                i += content[i] == '\\' ? 1 : 0;
                text.push_back(content[i]);
            }
            ++i;
            continue;
        }
        const std::size_t end = content.find_first_of(" \n", i);
        const std::string word = content.substr(i, end - i);
        i = end;
        if (word[0] == '-' || word[0] == '.' || (word[0] >= '0' && word[0] <= '9')) {
            stack.push_back(std::strtod(word.c_str(), nullptr));
            continue;
        }
        if (word == "q") {
            saved.emplace_back(scale, offset);
        } else if (word == "Q") {
            std::tie(scale, offset) = saved.back();
            saved.pop_back();
        } else if (word == "cm") {
            REQUIRE(arg(6) == arg(3));
            REQUIRE(arg(5) == 0.0);
            offset = offset + scale * Vec2{arg(2), arg(1)};
            scale *= arg(6);
        } else if (word == "re") {
            const Vec2 low = place(arg(4), arg(3));
            const Vec2 high = place(arg(4) + arg(2), arg(3) + arg(1));
            for (const Vec2 p : {low, {high.x, low.y}, high, {low.x, high.y}}) {
                path.nodes.push_back({.id = {}, .position = p, .handle_out = {}, .handle_in = {}});
            }
            path.closed = true;
        } else if (word == "W") {
            page.clip_low = path.nodes[0].position;
            page.clip_high = path.nodes[2].position;
        } else if (word == "n") {
            path = {};
        } else if (word == "m" || word == "l") {
            path.nodes.push_back(
                {.id = {}, .position = place(arg(2), arg(1)), .handle_out = {}, .handle_in = {}});
        } else if (word == "c") {
            path.nodes.back().segment = SegmentKind::cubic;
            path.nodes.back().handle_out = place(arg(6), arg(5));
            path.nodes.back().handle_in = place(arg(4), arg(3));
            path.nodes.push_back(
                {.id = {}, .position = place(arg(2), arg(1)), .handle_out = {}, .handle_in = {}});
        } else if (word == "h") {
            path.closed = true;
            if (path.nodes.size() > 1 &&
                length(path.nodes.back().position - path.nodes.front().position) < 1e-4) {
                path.nodes.pop_back();
            }
        } else if (word == "S" || word == "f") {
            finish(word == "f");
        } else if (word == "Td") {
            text_at = place(arg(2), arg(1));
        } else if (word == "Tj") {
            page.words.push_back({text, text_at});
        } else {
            const std::array<std::string_view, 9> other{"w", "d",  "g",  "G", "J",
                                                        "j", "BT", "ET", "Tf"};
            const bool known = word == "/F" || std::ranges::find(other, word) != other.end();
            REQUIRE_MESSAGE(known, word);
        }
        stack.clear();
    }
}

std::vector<Page> read_pdf(const std::string& bytes) {
    REQUIRE(bytes.starts_with("%PDF-1.7"));
    REQUIRE(bytes.ends_with("%%EOF\n"));
    // Every entry of the cross-reference table points at its object.
    const std::size_t table = bytes.rfind("xref\n0 ", bytes.rfind("startxref") - 1);
    REQUIRE(static_cast<double>(table) == numbers_after(bytes, "startxref\n", 1)[0]);
    const auto objects = static_cast<std::size_t>(numbers_after(bytes, "xref\n0 ", 1)[0]);
    std::size_t line = bytes.find('\n', table + 5) + 21;
    for (std::size_t i = 1; i < objects; ++i, line += 20) {
        const std::size_t offset = std::stoul(bytes.substr(line, 10));
        const std::string name = std::to_string(i) + " 0 obj\n";
        REQUIRE(bytes.compare(offset, name.size(), name) == 0);
    }
    std::vector<Page> pages;
    for (std::size_t at = bytes.find("/Type /Page /"); at != std::string::npos;
         at = bytes.find("/Type /Page /", at + 1)) {
        const std::string_view page_object =
            std::string_view(bytes).substr(at, bytes.find("endobj", at) - at);
        const std::vector<double> unit = numbers_after(page_object, "/UserUnit", 1);
        const double user_unit = unit.empty() ? 1.0 : unit[0];
        const std::vector<double> box = numbers_after(page_object, "/MediaBox", 4);
        REQUIRE(std::max(box[2], box[3]) <= 14400.0);
        Page page;
        page.size = (user_unit * 25.4 / 72.0) * Vec2{box[2], box[3]};
        const std::size_t start = bytes.find("stream\n", at) + 7;
        const auto size = static_cast<std::size_t>(
            numbers_after(std::string_view(bytes).substr(at), "/Length", 1)[0]);
        draw(page, inflated(std::string_view(bytes).substr(start, size)), user_unit);
        pages.push_back(std::move(page));
    }
    return pages;
}

// The centres of a page's registration marks.
std::vector<Vec2> marks(const Page& page) {
    std::vector<Vec2> out;
    for (const Drawn& d : page.paths) {
        if (d.closed && !d.filled && d.nodes.size() == 4) {
            const Vec2 c = 0.5 * (d.nodes[0].position + d.nodes[2].position);
            if (std::ranges::all_of(d.nodes, [c](const Node& n) {
                    return std::abs(length(n.position - c) - 4.0) < 1e-3;
                })) {
                out.push_back(c);
            }
        }
    }
    return out;
}

bool has_test_square(const Page& page) {
    return std::ranges::any_of(page.paths, [](const Drawn& d) {
        return d.closed && d.nodes.size() == 4 &&
               std::abs(length(d.nodes[1].position - d.nodes[0].position) - 100.0) < 0.01 &&
               std::abs(length(d.nodes[3].position - d.nodes[0].position) - 100.0) < 0.01 &&
               std::abs(length(d.nodes[2].position - d.nodes[0].position) -
                        100.0 * std::sqrt(2.0)) < 0.01;
    });
}

// Where a page has a piece's stitch line, or that of a piece just like it: how far each was moved.
// Every node and handle is within 0.01 mm of the piece's own.
std::vector<Vec2> find_outlines(const Page& page, const Piece& piece) {
    std::vector<Vec2> out;
    for (const Drawn& d : page.paths) {
        if (!d.closed || d.nodes.size() != piece.outline.size()) {
            continue;
        }
        const Vec2 by = d.nodes[0].position - piece.outline[0].position;
        bool same = true;
        for (std::size_t i = 0; i < d.nodes.size() && same; ++i) {
            const Cubic a = loop_segment(d.nodes, i);
            const Cubic b = loop_segment(piece.outline, i);
            for (const auto& [p, q] :
                 {std::pair{a.p0, b.p0}, {a.p1, b.p1}, {a.p2, b.p2}, {a.p3, b.p3}}) {
                same = same && length(p - q - by) < 0.01;
            }
        }
        if (same) {
            out.push_back(by);
        }
    }
    return out;
}

// A piece's outline and those of the pieces just like it, itself included.
std::size_t alike(const Project& project, const Piece& piece) {
    Page all;
    for (const Piece& p : project.pieces) {
        all.paths.push_back({.nodes = p.outline, .closed = true});
    }
    return find_outlines(all, piece).size();
}

} // namespace

TEST_CASE("FR-EXP-05, M5 C9: taped together by its marks, a tiled pattern is the project's to "
          "0.1 mm") {
    for (const auto& [name, project] : samples()) {
        for (const Paper paper : {Paper::a4, Paper::a3}) {
            CAPTURE(name);
            CAPTURE(static_cast<int>(paper));
            Message error;
            const std::optional<PatternPdf> pdf =
                export_pattern_pdf(project, {.paper = paper, .title = name}, error);
            REQUIRE_MESSAGE(pdf, error.key);
            const std::vector<Page> pages = read_pdf(pdf->bytes);
            REQUIRE(pages.size() == pdf->pages);
            const Vec2 size = paper == Paper::a4 ? Vec2{210, 297} : Vec2{297, 420};
            CHECK(has_test_square(pages[0]));
            CHECK(pages[0].says(name));

            // The pages by their labels.
            std::map<std::pair<char, int>, std::size_t> grid;
            for (std::size_t i = 0; i < pages.size(); ++i) {
                CHECK(length(pages[i].size - size) < 0.01);
                if (i == 0) {
                    continue;
                }
                const auto label = std::ranges::find_if(
                    pages[i].words, [](const Words& w) { return w.text.starts_with("Page "); });
                REQUIRE(label != pages[i].words.end());
                const std::string number =
                    '(' + std::to_string(i + 1) + " of " + std::to_string(pages.size()) + ')';
                CHECK(label->text.find(number) != std::string::npos);
                grid[{label->text[5], std::stoi(label->text.substr(6))}] = i;
            }
            REQUIRE(grid.size() == pages.size() - 1);

            // Tape: a page's place is its neighbour's plus the difference of the marks they share.
            std::map<std::size_t, Vec2> place{{1, {}}};
            for (bool more = true; more;) {
                more = false;
                for (const auto& [at, i] : grid) {
                    for (const auto& [row, column] : {std::pair{0, 1}, {1, 0}}) {
                        const auto next =
                            grid.find({static_cast<char>(at.first + row), at.second + column});
                        if (next == grid.end() ||
                            place.contains(i) == place.contains(next->second)) {
                            continue;
                        }
                        // This page's right or bottom marks, and the next one's left or top ones.
                        const auto edge = [&, row = row](std::size_t p, bool far) {
                            std::vector<Vec2> out;
                            for (const Vec2 m : marks(pages[p])) {
                                const double x = row == 0 ? m.x : size.y - m.y;
                                const double room = row == 0 ? size.x : size.y;
                                const double y = row == 0 ? m.y : m.x;
                                const double other = row == 0 ? size.y : size.x;
                                const bool on_side =
                                    std::min(y, other - y) > 25.0; // not a mark of the other join
                                if (on_side && (far ? x > 0.85 * room : x < 0.1 * room)) {
                                    out.push_back(m);
                                }
                            }
                            return out;
                        };
                        const std::vector<Vec2> a = edge(i, true);
                        const std::vector<Vec2> b = edge(next->second, false);
                        REQUIRE(a.size() == 2);
                        REQUIRE(b.size() == 2);
                        CHECK(length((a[1] - a[0]) - (b[1] - b[0])) < 0.01);
                        const Vec2 shift = a[0] - b[0];
                        if (place.contains(i)) {
                            place[next->second] = place[i] + shift;
                        } else {
                            place[i] = place[next->second] - shift;
                        }
                        more = true;
                    }
                }
            }
            REQUIRE(place.size() == pages.size() - 1);
            for (const Piece& piece : project.pieces) {
                CAPTURE(piece.name);
                // Where each copy is on the taped sheet, and which points of its cut line show.
                struct Copy {
                    Vec2 at;
                    std::vector<bool> shown;
                };
                std::vector<Copy> copies;
                const std::vector<Vec2> cut = cut_line(piece);
                for (std::size_t i = 1; i < pages.size(); ++i) {
                    for (const Vec2 by : find_outlines(pages[i], piece)) {
                        const Vec2 here = place[i] + by;
                        auto copy = std::ranges::find_if(copies, [here](const Copy& c) {
                            return length(c.at - here) < 0.02; // the same place on every page
                        });
                        if (copy == copies.end()) {
                            copies.push_back({here, std::vector<bool>(cut.size(), false)});
                            copy = copies.end() - 1;
                        }
                        const Vec2 low = pages[i].clip_low - Vec2{0.01, 0.01};
                        const Vec2 high = pages[i].clip_high + Vec2{0.01, 0.01};
                        for (std::size_t k = 0; k < cut.size(); ++k) {
                            const Vec2 p = cut[k] + by;
                            if (p.x > low.x && p.x < high.x && p.y > low.y && p.y < high.y) {
                                copy->shown[k] = true;
                            }
                        }
                    }
                }
                CHECK(copies.size() == alike(project, piece));
                for (const Copy& c : copies) {
                    CHECK(std::ranges::count(c.shown, false) == 0); // all of it is printed
                }
            }
        }
    }
}

TEST_CASE("FR-EXP-05: a plotter roll holds every piece once on one sheet, however long") {
    Project project = samples().at("lined_jacket");
    const std::size_t once = project.pieces.size();
    for (int copy = 0; copy < 6; ++copy) { // longer than 5.08 m, where a PDF needs larger units
        for (std::size_t i = 0; i < once; ++i) {
            project.pieces.push_back(project.pieces[i]);
        }
    }
    Message error;
    const std::optional<PatternPdf> pdf =
        export_pattern_pdf(project, {.paper = Paper::roll, .roll_width_mm = 914.0}, error);
    REQUIRE_MESSAGE(pdf, error.key);
    const std::vector<Page> pages = read_pdf(pdf->bytes);
    REQUIRE(pages.size() == 1);
    CHECK(pages[0].size.x == doctest::Approx(914.0).epsilon(1e-6));
    CHECK(pages[0].size.y > 5080.0);
    CHECK(has_test_square(pages[0]));
    for (const Piece& piece : project.pieces) {
        const std::vector<Vec2> copies = find_outlines(pages[0], piece);
        CHECK(copies.size() == alike(project, piece));
        for (const Vec2 by : copies) {
            for (const Vec2 p : cut_line(piece)) {
                const Vec2 q = p + by;
                REQUIRE(std::min({q.x, q.y, 914.0 - q.x, pages[0].size.y - q.y}) > 9.9);
            }
        }
    }
    CHECK(
        export_pattern_pdf(project, {.paper = Paper::roll, .roll_width_mm = 914.0}, error)->bytes ==
        pdf->bytes);
}

TEST_CASE("FR-EXP-05: paper that cannot hold the pattern is refused with the reason") {
    Message error;
    CHECK_FALSE(export_pattern_pdf(Project{}, {}, error));
    CHECK(error.key == "pdf.error.no_pieces");
    Project project = samples().at("circle_skirt");
    CHECK_FALSE(export_pattern_pdf(project, {.paper = Paper::roll, .roll_width_mm = 300.0}, error));
    CHECK(error.key == "pdf.error.too_wide");
    for (Node& n : project.pieces[0].outline) {
        n.position = 1000.0 * n.position;
        n.handle_out = 1000.0 * n.handle_out;
        n.handle_in = 1000.0 * n.handle_in;
    }
    CHECK_FALSE(export_pattern_pdf(project, {}, error));
    CHECK(error.key == "pdf.error.too_large");
}

TEST_CASE("FR-EXP-05, D17: the paper pattern speaks the interface's language") {
    Project project = samples().at("t_shirt");
    project.pieces[0].name = "Cúl (clé) \\ \xE5\x89\x8D"; // the last letter is not in the font
    project.pieces[0].quantity = 3;
    Message error;
    const auto pdf = export_pattern_pdf(project, {.language = fuail::i18n::Language::ga}, error);
    REQUIRE(pdf);
    const std::vector<Page> pages = read_pdf(pdf->bytes);
    CHECK(pages[0].says("Patr\xFAn p\xE1ip\xE9ir"));
    CHECK(std::ranges::any_of(pages, [](const Page& p) { return p.says("C\xFAl (cl\xE9) \\ ?"); }));
    CHECK(std::ranges::any_of(pages, [](const Page& p) { return p.says("Gearr 3"); }));
}

TEST_CASE("FR-EXP-06, M5 C11: a pattern written as DXF-AAMA reads back the same") {
    std::map<std::string, Project> all = samples();
    // What the samples do not have: a hole, a curved internal line, a drill point, notches on a
    // curve, a name outside Windows-1252 and a quantity.
    Project extra;
    UuidSource ids(3);
    const auto node = [&ids](Vec2 p) { return Node{.id = ids.next(), .position = p}; };
    const auto bend = [&ids](Vec2 p, Vec2 out, Vec2 in) {
        return Node{ids.next(), p, SegmentKind::cubic, out, in};
    };
    Piece piece;
    piece.id = ids.next();
    piece.name = "Tosach 前 \xF0\x9F\xA7\xB5 cló";
    piece.quantity = 4;
    piece.outline = {node({0, 0}), bend({300, 0}, {340, 120}, {340, 280}),
                     bend({300, 400}, {260, 520}, {100, 430}), node({0, 400})};
    piece.outline[0].seam_allowance = 10.0;
    piece.outline[1].seam_allowance = 15.0;
    piece.holes = {{ids.next(), {node({100, 100}), node({100, 140}), node({140, 100})}}};
    piece.internals = {{ids.next(),
                        PathKind::mark,
                        false,
                        {bend({50, 200}, {100, 260}, {150, 140}), node({200, 200})}}};
    piece.points = {{ids.next(), {60, 60}}};
    piece.notches = {{ids.next(), piece.outline[1].id, 0.3},
                     {ids.next(), piece.outline[0].id, 0.5}};
    piece.grainline = Grainline{{150, 50}, {150, 350}};
    piece.fold_edge = piece.outline[3].id;
    extra.pieces = {piece};
    REQUIRE_FALSE(validate(extra));
    all.emplace("extra", extra);

    for (const auto& [name, project] : all) {
        CAPTURE(name);
        Message error;
        UuidSource again(5);
        const std::string text = export_dxf(project);
        const std::optional<DxfImport> read = import_dxf(text, again, error);
        REQUIRE_MESSAGE(read, error.key);
        CHECK(read->units_from_file);
        CHECK(read->mm_per_unit == 1.0);
        for (const Message& w : read->warnings) {
            FAIL_CHECK(w.key);
        }
        REQUIRE(read->pieces.size() == project.pieces.size());
        for (std::size_t i = 0; i < project.pieces.size(); ++i) {
            const Piece& a = project.pieces[i];
            const Piece& b = read->pieces[i];
            CAPTURE(a.name);
            CHECK(b.name == a.name);
            CHECK(b.quantity == a.quantity);
            const auto loop = [](const std::vector<Node>& n) { return flatten_loop(n, 0.005); };
            CHECK(apart(loop(a.outline), loop(b.outline)) < 0.1);
            CHECK(apart(loop(b.outline), loop(a.outline)) < 0.1);
            CHECK(loop_length(b.outline) == doctest::Approx(loop_length(a.outline)).epsilon(1e-4));
            // The cut line is drawn again from the allowances. At a corner its tip moves with the
            // last degree of a curve, so it is compared away from them.
            std::vector<Vec2> along;
            for (const Vec2 q : cut_line(b, 0.005)) {
                if (std::ranges::all_of(a.outline, [q](const Node& n) {
                        return length(q - n.position) > 4.0 * std::max(10.0, n.seam_allowance);
                    })) {
                    along.push_back(q);
                }
            }
            CHECK(apart(along, cut_line(a, 0.005)) < 0.1);
            for (std::size_t k = 0; k < a.outline.size(); ++k) {
                const Vec2 middle = point_at(loop_segment(a.outline, k), 0.5);
                double nearest = std::numeric_limits<double>::infinity();
                double allowance = 0.0;
                for (std::size_t j = 0; j < b.outline.size(); ++j) {
                    const Nearest n =
                        nearest_point(loop_segment(b.outline, j), b.outline[j].segment, middle);
                    if (n.distance < nearest) {
                        nearest = n.distance;
                        allowance = b.outline[j].seam_allowance;
                    }
                }
                CHECK(std::abs(allowance - a.outline[k].seam_allowance) < 0.05);
            }
            REQUIRE(b.holes.size() == a.holes.size());
            for (std::size_t k = 0; k < a.holes.size(); ++k) {
                CHECK(apart(loop(a.holes[k].nodes), loop(b.holes[k].nodes)) < 0.1);
            }
            REQUIRE(b.internals.size() == a.internals.size());
            for (std::size_t k = 0; k < a.internals.size(); ++k) {
                CHECK(b.internals[k].closed == a.internals[k].closed);
                const std::vector<Vec2> from = flatten_path(a.internals[k].nodes, 0.005);
                const bool found = std::ranges::any_of(b.internals, [&from](const Path& p) {
                    return apart(from, flatten_path(p.nodes, 0.005)) < 0.1;
                });
                CHECK(found);
            }
            REQUIRE(b.points.size() == a.points.size());
            for (std::size_t k = 0; k < a.points.size(); ++k) {
                CHECK(length(a.points[k].position - b.points[k].position) < 0.01);
            }
            REQUIRE(b.notches.size() == a.notches.size());
            const auto notch_at = [](const Piece& p, const Notch& n) {
                const auto edge = std::ranges::find(p.outline, n.edge, &Node::id);
                const Cubic c =
                    loop_segment(p.outline, static_cast<std::size_t>(edge - p.outline.begin()));
                return point_at(c, parameter_at_fraction(c, n.fraction));
            };
            for (std::size_t k = 0; k < a.notches.size(); ++k) {
                CHECK(length(notch_at(a, a.notches[k]) - notch_at(b, b.notches[k])) < 0.1);
            }
            REQUIRE(b.grainline.has_value() == a.grainline.has_value());
            if (a.grainline) {
                CHECK(length(b.grainline->start - a.grainline->start) < 0.01);
                CHECK(length(b.grainline->end - a.grainline->end) < 0.01);
            }
            CHECK(b.fold_edge.has_value() == a.fold_edge.has_value());
        }
    }
}

TEST_CASE("PRD 4.2.1, M5 C1: the printed sheets hold the boards at their true size, and the line") {
    for (const digitise::Sheet sheet :
         {digitise::Sheet::a4, digitise::Sheet::a3, digitise::Sheet::corners}) {
        const digitise::PrintedSheet printed = digitise::printed_sheet(sheet);
        for (const i18n::Language language : {i18n::Language::en, i18n::Language::ga}) {
            const std::vector<Page> pages = read_pdf(digitise::sheet_pdf(sheet, language));
            REQUIRE(pages.size() == 1);
            CHECK(length(pages[0].size - printed.size) < 0.01);
            std::size_t shapes = 0;
            double worst = 0.0;
            double check_line = 0.0;
            for (const Drawn& d : pages[0].paths) {
                if (d.filled) {
                    REQUIRE(shapes < printed.black.size());
                    const auto& [low, high] = printed.black[shapes++];
                    worst = std::max({worst, length(d.nodes.at(0).position - low),
                                      length(d.nodes.at(2).position - high)});
                } else if (d.nodes.size() == 2) {
                    check_line = std::max(check_line,
                                          std::abs(d.nodes[1].position.x - d.nodes[0].position.x));
                }
            }
            CHECK(shapes == printed.black.size());
            CHECK(worst < 0.01);
            CHECK(check_line == doctest::Approx(digitise::check_line_mm).epsilon(1e-4));
        }
    }
}
