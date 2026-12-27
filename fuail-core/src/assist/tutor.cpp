#include "embedded_knowledge.hpp"

#include <fuail/core/fabric.hpp>
#include <fuail/core/sewing.hpp>
#include <fuail/core/tutor.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <format>
#include <iterator>
#include <set>
#include <utility>

namespace fuail::tutor {

namespace {

using nlohmann::json;

// ---- The knowledge base -------------------------------------------------------------------------

std::vector<Entry> read_entries() {
    std::vector<Entry> out;
    for (const detail::EmbeddedEntry& e : detail::embedded_entries) {
        const std::string text(e.text());
        constexpr std::string_view mark = "\nCovers: ";
        const std::size_t title_end = text.find('\n');
        const std::size_t covers = text.find(mark) + mark.size();
        const std::size_t covers_end = text.find('\n', covers);
        out.push_back({e.id, text.substr(2, title_end - 2),
                       text.substr(covers, covers_end - covers), text.substr(covers_end + 2)});
    }
    return out;
}

const char* kind_name(fit::FindingKind kind) {
    switch (kind) {
    case fit::FindingKind::tight:
        return "tight";
    case fit::FindingKind::strain:
        return "strain";
    case fit::FindingKind::pressure:
        return "pressure";
    case fit::FindingKind::drag_lines:
        return "drag_lines";
    case fit::FindingKind::extra_length:
        return "extra_length";
    case fit::FindingKind::side_seam:
        return "side_seam";
    case fit::FindingKind::hem:
        return "hem";
    case fit::FindingKind::plumb:
        return "plumb";
    case fit::FindingKind::collapse:
        return "collapse";
    }
    return "";
}

// ---- Reading a text for the check ---------------------------------------------------------------

// The words and numbers of a text in lower case. Every byte above ASCII counts as a letter; of
// those only the Irish capitals are lowered.
std::vector<std::string> tokens(std::string_view text) {
    std::vector<std::string> out;
    std::string word;
    const auto end = [&] {
        if (!word.empty()) {
            out.push_back(std::move(word));
            word.clear();
        }
    };
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const auto byte = static_cast<unsigned char>(c);
        const bool in_number = !word.empty() && digit(word.back()) && (c == '.' || c == ',') &&
                               i + 1 < text.size() && digit(text[i + 1]);
        if (in_number) {
            word += '.';
        } else if (byte == 0xE2) { // punctuation: dashes and quotation marks
            end();
            i += 2;
        } else if (byte == 0xC2) { // the degree sign and others like it
            end();
            i += 1;
        } else if (byte == 0xC3 && i + 1 < text.size()) {
            const auto next = static_cast<unsigned char>(text[++i]);
            word += c;
            word += static_cast<char>(next < 0xA0 ? next + 0x20 : next);
        } else if (digit(c) || std::isalpha(byte) != 0 || byte > 0x7F) {
            // "13mm" is a number and its unit; "f2" stays one word.
            if (!word.empty() && digit(word.back()) && !digit(c)) {
                end();
            }
            word += static_cast<char>(std::tolower(byte));
        } else {
            end();
        }
    }
    end();
    return out;
}

// A word without what Irish puts before it: "mhuinchille", "gcába" and "n-uaim" (its n is a word
// of its own already).
std::string plain(const std::string& word) {
    if (word.size() > 2 && word[1] == 'h' && word[0] != 'h') {
        return word[0] + word.substr(2);
    }
    if (word.starts_with("bhf")) {
        return word.substr(2);
    }
    constexpr std::array<std::string_view, 7> eclipsed{"mb", "gc", "nd", "ng", "bp", "dt", "ts"};
    if (std::ranges::any_of(eclipsed, [&](std::string_view e) { return word.starts_with(e); })) {
        return word.substr(1);
    }
    return word;
}

// What a pattern piece, a part of one or a measurement is called. A statement may use a word of a
// row only when the question does.
constexpr std::array<std::string_view, 49> parts{
    "collar collars bóna bónaí",
    "cuff cuffs cufa cufaí",
    "sleeve sleeves armhole armholes armscye muinchille muinchillí",
    "bodice bodices cabhail cabhlach cabhlacha",
    "skirt skirts sciorta sciortaí",
    "trouser trousers pants bríste brístí",
    "waistband waistbands coimbhanda",
    "yoke yokes cuing",
    "pocket pockets póca pócaí",
    "lining linings líneáil",
    "facings",
    "placket plackets",
    "hood hoods cochall",
    "belt belts crios",
    "gusset gussets",
    "flounce flounces ruffle ruffles frill frills",
    "peplum peplums",
    "lapel lapels liopa",
    "strap straps strapa strapaí",
    "dart darts dairt dairte dairteanna",
    "zip zips zipper zippers",
    "button buttons buttonhole buttonholes cnaipe cnaipí",
    "pleat pleats pléata pléataí",
    "godet godets",
    "crotch gabhal",
    "neck muineál muiníl",
    "neckline necklines",
    "neckband neckbands",
    "wristband wristbands",
    "flap flaps",
    "tab tabs",
    "tie ties",
    "bow bows",
    "sash sashes",
    "bib bibs",
    "vent vents",
    "bust chest brollach cliabhrach",
    "underbust",
    "waist waistline coim coime",
    "hip hips cromán cromáin",
    "thigh thighs ceathrú",
    "calf calves colpa colpaí",
    "bicep biceps",
    "wrist wrists rosta",
    "shoulder shoulders gualainn guaillí nguaillí",
    "inseam",
    "knee knees glúin glúine",
    "elbow elbows uillinn uillinne",
    "ankle ankles rúitín rúitíní",
};
// Seams called by name rather than number.
constexpr std::array<std::string_view, 21> seam_names{
    "side",  "shoulder", "centre", "center", "back",    "front",  "underarm",
    "waist", "neck",     "crotch", "inside", "outside", "inner",  "outer",
    "leg",   "princess", "hem",    "hip",    "bust",    "sleeve", "armhole"};

// What a text speaks of.
struct Facts {
    std::set<std::size_t> parts;
    std::set<std::string> seams; // names, and numbers
    std::set<std::string> numbers;
};

bool number(const std::string& token) {
    return token.front() >= '0' && token.front() <= '9';
}

// A number written as a word, in digits; empty for any other word. "One" and "two" are said of much
// that is not counted, so these are read only after "seam" and before a unit.
std::string spelled(const std::string& word) {
    constexpr std::array<std::string_view, 31> numbers{
        "one 1",        "two 2",     "three 3",   "four 4",   "five 5",    "six 6",
        "seven 7",      "eight 8",   "nine 9",    "ten 10",   "eleven 11", "twelve 12",
        "fifteen 15",   "twenty 20", "thirty 30", "forty 40", "fifty 50",  "half 0.5",
        "quarter 0.25", "haon 1",    "dó 2",      "dhá 2",    "trí 3",     "ceathair 4",
        "ceithre 4",    "cúig 5",    "sé 6",      "seacht 7", "ocht 8",    "naoi 9",
        "deich 10"};
    for (const std::string_view n : numbers) {
        const std::size_t space = n.find(' ');
        if (n.substr(0, space) == word) {
            return std::string(n.substr(space + 1));
        }
    }
    return {};
}

bool unit(const std::string& word) {
    constexpr std::array<std::string_view, 9> starts{
        "mm", "cm", "millimet", "centimet", "inch", "degree", "milliméad", "ceintiméad", "orla"};
    const std::string bare = plain(word);
    return std::ranges::any_of(starts, [&](std::string_view s) {
        return s.size() == 2 ? word == s : word.starts_with(s) || bare.starts_with(s);
    });
}

// Whether a word of tokens() is a finding's or an alteration's id.
bool is_id(const std::string& word) {
    return word.size() > 1 && (word[0] == 'f' || word[0] == 'a') && number(word.substr(1));
}

Facts facts(std::string_view text) {
    static const std::vector<std::set<std::string>> rows = [] {
        std::vector<std::set<std::string>> out;
        for (const std::string_view row : parts) {
            const std::vector<std::string> words = tokens(row);
            out.emplace_back(words.begin(), words.end());
        }
        return out;
    }();
    static const auto facings = static_cast<std::size_t>(
        std::ranges::find(parts, std::string_view("facings")) - parts.begin());
    // What may stand between "seams" and a number, as in "seams number 3 and 4".
    constexpr std::array<std::string_view, 10> between{"and", "agus",   "or",      "nó",     "n",
                                                       "no",  "number", "numbers", "uimhir", "a"};
    constexpr std::array<std::string_view, 9> before_facing{
        "the", "a", "its", "neck", "armhole", "hem", "front", "back", "waist"};
    const auto seam = [](const std::string& w) {
        const std::string bare = plain(w);
        return w == "seam" || w == "seams" || bare == "uaim" || bare == "uaimeanna";
    };
    Facts out;
    const std::vector<std::string> words = tokens(text);
    bool counting = false; // the numbers of "seams 3, 4 and 5"
    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::string& w = words[i];
        for (std::size_t r = 0; r < rows.size(); ++r) {
            if (rows[r].contains(w) || rows[r].contains(plain(w))) {
                out.parts.insert(r);
            }
        }
        if (seam(w)) {
            counting = true;
            if (i > 0 && std::ranges::find(seam_names, words[i - 1]) != seam_names.end()) {
                out.seams.insert(words[i - 1]);
            }
            if (i + 1 < words.size() && plain(words[i + 1]).starts_with("taoi")) {
                out.seams.insert("side"); // "uaim taoibh"
            }
        } else if (number(w)) {
            (counting ? out.seams : out.numbers).insert(w);
        } else if (const std::string digits = spelled(w); !digits.empty()) {
            // "half an inch"
            std::size_t next = i + 1;
            while (next < words.size() && (words[next] == "a" || words[next] == "an")) {
                ++next;
            }
            if (next < words.size() && unit(words[next])) {
                out.numbers.insert(digits);
            } else if (counting) {
                out.seams.insert(digits);
            }
        } else if (std::ranges::find(between, w) == between.end()) {
            counting = false;
        }
        // "The side facing you" is no facing.
        if (w == "facing" && i > 0 &&
            std::ranges::find(before_facing, words[i - 1]) != before_facing.end()) {
            out.parts.insert(facings);
        }
    }
    return out;
}

// Everything in the question but the knowledge base, which speaks of garments in general.
std::string stated(const json& question) {
    std::string out;
    const auto collect = [&](const auto& self, const json& value) -> void {
        if (value.is_string()) {
            out += value.get<std::string>() + ". ";
        } else if (value.is_structured()) {
            for (const json& item : value) {
                self(self, item);
            }
        }
    };
    for (const auto& [key, value] : question.items()) {
        if (key != "knowledge") {
            collect(collect, value);
        }
    }
    return out;
}

// "F3" to 2.
std::optional<std::size_t> place(const json& id, char letter) {
    if (!id.is_string()) {
        return std::nullopt;
    }
    const std::string text = id.get<std::string>();
    if (text.size() < 2 || text.size() > 4 || text[0] != letter ||
        !std::all_of(text.begin() + 1, text.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    const std::size_t n = std::stoul(text.substr(1));
    return n > 0 ? std::optional(n - 1) : std::nullopt;
}

std::set<std::size_t> places(const json& question, const char* list, char letter) {
    std::set<std::size_t> out;
    for (const json& item : question.at(list)) {
        if (const std::optional<std::size_t> at = place(item.at("id"), letter)) {
            out.insert(*at);
        }
    }
    return out;
}

// The checks of one question.
class Checker {
public:
    explicit Checker(const json& question)
        : known_(facts(stated(question))), findings_(places(question, "findings", 'F')),
          alterations_(places(question, "alterations", 'A')) {}

    [[nodiscard]] const std::set<std::size_t>& alterations() const { return alterations_; }

    [[nodiscard]] std::optional<Fault> text(const std::string& text) const {
        if (text.empty()) {
            return Fault::no_text;
        }
        const Facts said = facts(text);
        if (!std::ranges::includes(known_.parts, said.parts)) {
            return Fault::unknown_part;
        }
        if (!std::ranges::includes(known_.seams, said.seams)) {
            return Fault::unknown_seam;
        }
        // "F2" and "A1" in the text have to exist as well.
        for (const std::string& w : tokens(text)) {
            if (is_id(w)) {
                const std::set<std::size_t>& of = w[0] == 'f' ? findings_ : alterations_;
                const auto at = place(
                    static_cast<char>(std::toupper(static_cast<unsigned char>(w[0]))) + w.substr(1),
                    w[0] == 'f' ? 'F' : 'A');
                if (!at || !of.contains(*at)) {
                    return Fault::no_finding;
                }
            }
        }
        return std::ranges::includes(known_.numbers, said.numbers)
                   ? std::nullopt
                   : std::optional(Fault::unknown_number);
    }

    [[nodiscard]] std::optional<Fault> statement(const Statement& s) const {
        if (s.findings.empty() || !std::ranges::all_of(s.findings, [&](std::size_t f) {
                return findings_.contains(f);
            })) {
            return Fault::no_finding;
        }
        return text(s.text);
    }

private:
    Facts known_;
    std::set<std::size_t> findings_;
    std::set<std::size_t> alterations_;
};

std::string trimmed(const json& value) {
    if (!value.is_string()) {
        return {};
    }
    const std::string text = value.get<std::string>();
    const std::size_t from = text.find_first_not_of(" \t\r\n");
    return from == std::string::npos
               ? std::string()
               : text.substr(from, text.find_last_not_of(" \t\r\n") - from + 1);
}

// A checked text as the student reads it. Small models pad: the ids they were told to cite,
// sentences said twice, and a last one cut off by the length limit. Ids in brackets go, and
// sentences with one elsewhere; of the rest the first few whole ones stay.
std::string tidied(const std::string& text) {
    constexpr std::size_t most = 3;
    std::string open;
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t end = text[i] == '(' ? text.find(')', i) : std::string::npos;
        const std::vector<std::string> inside =
            end == std::string::npos ? std::vector<std::string>()
                                     : tokens(std::string_view(text).substr(i, end - i + 1));
        if (!inside.empty() && std::ranges::all_of(inside, is_id)) {
            while (!open.empty() && open.back() == ' ') {
                open.pop_back();
            }
            i = end + 1;
        } else {
            open += text[i++];
        }
    }
    std::string out;
    std::vector<std::vector<std::string>> said;
    for (std::size_t from = open.find_first_not_of(' '); from < open.size() && said.size() < most;
         from = open.find_first_not_of(' ', from)) {
        std::size_t end = from;
        do {
            end = open.find_first_of(".!?", end + 1);
        } while (end < open.size() && end + 1 < open.size() && open[end + 1] != ' ');
        const bool whole = end < open.size();
        const std::string sentence = open.substr(from, whole ? end - from + 1 : end);
        from = whole ? end + 1 : open.size();
        std::vector<std::string> words = tokens(sentence);
        if ((!whole && !said.empty()) || std::ranges::any_of(words, is_id) ||
            std::ranges::find(said, words) != said.end()) {
            continue;
        }
        out += (out.empty() ? "" : " ") + sentence;
        said.push_back(std::move(words));
    }
    return out;
}

// What the model wrote, out of the server's reply: its message's JSON object, past any thinking
// aloud or code fence round it. What is nested deeper than any answer is left out: a value is
// copied level by level on the stack.
json shallow(std::string_view text) {
    return json::parse(
        text,
        [](int depth, json::parse_event_t, const json&) {
            constexpr int deepest = 16;
            return depth < deepest;
        },
        false);
}
json answer_object(std::string_view reply) {
    const json outer = shallow(reply);
    if (!outer.is_object() || !outer.contains("choices") || !outer["choices"].is_array() ||
        outer["choices"].empty() || !outer["choices"][0].is_object()) {
        return {};
    }
    const json message = outer["choices"][0].value("message", json::object());
    if (!message.is_object() || !message.contains("content") || !message["content"].is_string()) {
        return {};
    }
    std::string text = message["content"].get<std::string>();
    constexpr std::string_view thought = "</think>";
    if (const std::size_t at = text.rfind(thought); at != std::string::npos) {
        text.erase(0, at + thought.size());
    }
    const std::size_t from = text.find('{');
    const std::size_t to = text.rfind('}');
    if (from == std::string::npos || to == std::string::npos || to < from) {
        return {};
    }
    json inner = shallow(std::string_view(text).substr(from, to - from + 1));
    return inner.is_object() ? inner : json();
}

const pattern::ProjectFabric* fabric_of(const pattern::Project& project, const Uuid& piece) {
    const auto it = project.assignments.find(piece);
    if (it == project.assignments.end()) {
        return nullptr;
    }
    const auto fabric = std::ranges::find(project.fabrics, it->second, &pattern::ProjectFabric::id);
    return fabric == project.fabrics.end() ? nullptr : &*fabric;
}

// The numbers a cutter knows a cloth by.
json fabric_facts(const fabric::Fabric& f) {
    const fabric::Parameters& p = f.parameters;
    return {{"name", f.name},
            {"weight", std::format("{:.0f} g/m²", p.density_g_m2)},
            {"thickness", std::format("{:.2f} mm", p.thickness_mm)},
            {"stretches_at_most", std::format("{:.0f}%", p.strain_limit_percent)},
            {"bending_stiffness_along_grain", std::format("{:.1f} µN·m", p.bending_warp_un_m)},
            {"bending_stiffness_across_grain", std::format("{:.1f} µN·m", p.bending_weft_un_m)}};
}

constexpr const char* instructions =
    R"(You are a pattern-cutting tutor. A fashion student has draped a garment on a body in a simulation, and a program has measured how it fits. You are given its findings and other facts as JSON. Explain them to the student.

Rules:
- Use only the facts given and the "knowledge" entries. Knowledge entries speak of garments in general: do not mention a part of a garment that is not among this garment's pieces.
- Call pieces, seams, measurements and findings by the names given. Never invent one, and never invent a number. It is best to leave numbers out.
- Every statement lists the ids of the findings it rests on.
- "together": one or two statements on what the findings mean taken together. When one fault may cause another, say so.
- "causes": one to three statements, the most likely cause first.
- "alterations": the ids of one to three of the alterations given, the one to try first in front, each with a short reason. Do not describe other alterations.
- Speak to the student as "you", in short, plain sentences in the words of a workroom. At most two sentences for each statement. Say nothing about the person's body beyond the measurements.
- Ids such as F1 and A1 go in their own fields, never in a text.
- Write every text in the language asked for.)";

} // namespace

const std::vector<Entry>& knowledge() {
    static const std::vector<Entry> entries = read_entries();
    return entries;
}

const Entry* entry_for(const fit::Finding& finding) {
    const std::string covered = kind_name(finding.kind);
    constexpr std::string_view prefix = "fit.place.";
    const bool tight = finding.kind == fit::FindingKind::tight;
    const std::string measured =
        finding.place.starts_with(prefix) ? finding.place.substr(prefix.size()) : finding.place;
    for (const Entry& e : knowledge()) {
        if (!tight) {
            if (e.covers == covered) {
                return &e;
            }
            continue;
        }
        const std::string head = covered + " at ";
        if (!e.covers.starts_with(head)) {
            continue;
        }
        std::string_view rest = std::string_view(e.covers).substr(head.size());
        while (!rest.empty()) {
            const std::size_t comma = rest.find(", ");
            if (rest.substr(0, comma) == measured) {
                return &e;
            }
            rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 2);
        }
    }
    return nullptr;
}

std::string question(const pattern::Project& project, const fit::Report& report,
                     std::span<const fit::Alteration> alterations, std::span<const BodyLength> body,
                     const i18n::Translator& tr, const fit::LengthUnit& unit) {
    const std::size_t count = std::min(report.findings.size(), most_findings);
    json out;
    out["language"] = tr.language() == i18n::Language::ga ? "Irish (Gaeilge)" : "English";

    out["findings"] = json::array();
    std::set<const Entry*> entries;
    out["knowledge"] = json::array();
    for (std::size_t i = 0; i < count; ++i) {
        const fit::Finding& f = report.findings[i];
        out["findings"].push_back({{"id", std::format("F{}", i + 1)},
                                   {"where", fit::where(f, tr)},
                                   {"what", fit::words(f, tr, unit)},
                                   {"how_bad", f.severity >= 2.0 ? "clear" : "slight"},
                                   {"pieces", fit::piece_names(project, f.pieces)}});
        if (const Entry* e = entry_for(f); e != nullptr && entries.insert(e).second) {
            out["knowledge"].push_back({{"title", e->title}, {"text", e->text}});
        }
    }

    out["alterations"] = json::array();
    for (std::size_t i = 0; i < alterations.size(); ++i) {
        const fit::Alteration& a = alterations[i];
        if (std::ranges::any_of(a.findings, [&](std::size_t f) { return f >= count; })) {
            continue;
        }
        json answers = json::array();
        for (const std::size_t f : a.findings) {
            answers.push_back(std::format("F{}", f + 1));
        }
        out["alterations"].push_back({{"id", std::format("A{}", i + 1)},
                                      {"for", std::move(answers)},
                                      {"what", fit::words(a, project, tr, unit)}});
    }

    out["pieces"] = json::array();
    std::set<const pattern::ProjectFabric*> fabrics;
    bool default_used = false;
    for (const pattern::Piece& piece : project.pieces) {
        const pattern::ProjectFabric* fabric = fabric_of(project, piece.id);
        json facts{
            {"name", piece.name},
            {"fabric", fabric != nullptr ? fabric->fabric.name : fabric::default_fabric().name}};
        if (!piece.darts.empty()) {
            facts["darts"] = std::format("darts: {}", piece.darts.size());
        }
        out["pieces"].push_back(std::move(facts));
        if (fabric != nullptr) {
            fabrics.insert(fabric);
        }
        default_used = default_used || fabric == nullptr;
    }
    out["fabrics"] = json::array();
    for (const pattern::ProjectFabric& f : project.fabrics) {
        if (fabrics.contains(&f)) {
            out["fabrics"].push_back(fabric_facts(f.fabric));
        }
    }
    if (default_used) {
        out["fabrics"].push_back(fabric_facts(fabric::default_fabric()));
    }

    std::set<const pattern::Seam*> sides;
    for (const pattern::ClothPoint& at : report.side_seams) {
        sides.insert(fit::seam_near(project, at));
    }
    out["seams"] = json::array();
    for (const pattern::Seam& seam : project.seams) {
        const auto pieces = [&](const std::vector<pattern::SeamRun>& runs) {
            std::vector<Uuid> list;
            for (const pattern::SeamRun& run : runs) {
                if (std::ranges::find(list, run.piece) == list.end()) {
                    list.push_back(run.piece);
                }
            }
            return fit::piece_names(project, list);
        };
        json facts{{"name", fit::seam_names(project, {seam.id}, tr)},
                   {"joins", json::array({pieces(seam.a), pieces(seam.b)})}};
        if (sides.contains(&seam)) {
            facts["also_called"] = tr.get("fit.place.side_seam");
        }
        out["seams"].push_back(std::move(facts));
    }

    out["body"] = json::array();
    for (const BodyLength& b : body) {
        out["body"].push_back({{"id", b.name},
                               {"measurement", tr.get("app.body.measure." + b.name)},
                               {"length", fit::length_words(b.mm, unit) + " " + unit.symbol}});
    }
    out["ease"] = json::array();
    for (const fit::Ease& e : report.ease) {
        std::string at(tr.get("fit.place." + e.tape));
        if (e.side != 0) {
            at += ", " + std::string(tr.get(e.side > 0 ? "fit.side.left" : "fit.side.right"));
        }
        out["ease"].push_back(
            {{"at", std::move(at)},
             {"garment", fit::length_words(e.garment_mm, unit) + " " + unit.symbol},
             {"spare", fit::length_words(e.ease_mm(), unit) + " " + unit.symbol}});
    }
    return out.dump();
}

std::string request(const std::string& question, const std::string& model) {
    const json asked = json::parse(question);
    const auto ids = [&](const char* list) {
        json out = json::array();
        for (const json& item : asked.at(list)) {
            out.push_back(item.at("id"));
        }
        return out;
    };
    const auto object = [](json properties) {
        json names = json::array();
        for (const auto& [name, value] : properties.items()) {
            names.push_back(name);
        }
        return json{{"type", "object"},
                    {"properties", std::move(properties)},
                    {"required", std::move(names)},
                    {"additionalProperties", false}};
    };
    const auto list = [](json items, int least, int most) {
        return json{{"type", "array"},
                    {"items", std::move(items)},
                    {"minItems", least},
                    {"maxItems", most}};
    };
    const json text{{"type", "string"}, {"maxLength", 400}};
    const json finding{{"type", "string"}, {"enum", ids("findings")}};
    const json statement = object({{"text", text}, {"findings", list(finding, 1, 6)}});
    json properties{{"together", list(statement, 1, 2)}, {"causes", list(statement, 1, 3)}};
    if (!asked.at("alterations").empty()) {
        properties["alterations"] =
            list(object({{"id", json{{"type", "string"}, {"enum", ids("alterations")}}},
                         {"reason", text}}),
                 1, 3);
    }
    const json body{
        {"model", model},
        {"stream", false},
        {"temperature", 0.2},
        {"max_tokens", 2500}, // a small model may repeat itself until it is stopped
        {"messages",
         json::array({{{"role", "system"}, {"content", instructions}},
                      {{"role", "user"},
                       {"content", question + "\n\nWrite every text in " +
                                       asked.at("language").get<std::string>() + "."}}})},
        {"response_format",
         {{"type", "json_schema"},
          {"json_schema",
           {{"name", "fit_advice"}, {"strict", true}, {"schema", object(properties)}}}}}};
    return body.dump();
}

std::optional<Fault> check(const std::string& question, const Statement& statement) {
    return Checker(json::parse(question)).statement(statement);
}

std::optional<Answer> read_answer(const std::string& question, std::string_view reply,
                                  Message& error) {
    const Checker checker(json::parse(question));
    const json given = answer_object(reply);
    if (!given.is_object()) {
        error = {"tutor.error.unreadable", {}};
        return std::nullopt;
    }
    const auto items = [&](const char* key) {
        const auto it = given.find(key);
        return it != given.end() && it->is_array() ? *it : json::array();
    };
    Answer out;
    const auto statements = [&](const char* key, std::vector<Statement>& to) {
        for (const json& item : items(key)) {
            Statement s;
            if (item.is_object()) {
                s.text = trimmed(item.value("text", json()));
                const json cited = item.value("findings", json::array());
                for (const json& id : cited) {
                    // One that cannot be read counts as one that does not exist.
                    const std::size_t at = place(id, 'F').value_or(most_findings);
                    if (std::ranges::find(s.findings, at) == s.findings.end()) {
                        s.findings.push_back(at);
                    }
                }
            }
            const bool passes = !checker.statement(s);
            s.text = tidied(s.text);
            if (!passes || s.text.empty()) {
                ++out.dropped;
            } else {
                to.push_back(std::move(s));
            }
        }
    };
    statements("together", out.together);
    statements("causes", out.causes);
    for (const json& item : items("alterations")) {
        const std::optional<std::size_t> at =
            item.is_object() ? place(item.value("id", json()), 'A') : std::nullopt;
        if (!at || !checker.alterations().contains(*at)) {
            ++out.dropped;
            continue;
        }
        if (out.choices.size() == 3 ||
            std::ranges::find(out.choices, *at, &Choice::alteration) != out.choices.end()) {
            continue;
        }
        Choice choice{*at, trimmed(item.value("reason", json()))};
        if (checker.text(choice.reason)) {
            choice.reason.clear();
            ++out.dropped;
        }
        choice.reason = tidied(choice.reason);
        out.choices.push_back(std::move(choice));
    }
    if (out.together.empty() && out.causes.empty()) {
        error = {"tutor.error.nothing_left", {}};
        return std::nullopt;
    }
    if (out.choices.empty() && !checker.alterations().empty()) {
        out.choices.push_back({*checker.alterations().begin(), {}}); // for the worst finding
    }
    return out;
}

} // namespace fuail::tutor
