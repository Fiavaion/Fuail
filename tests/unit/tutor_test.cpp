// The fit tutor without a model (FR-AI-02 stage 2; M6 C20, C21, C23): what is asked, and what of an
// answer is kept.
#include <fuail/core/alterations.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/fit_words.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/samples.hpp>
#include <fuail/core/tutor.hpp>
#include <fuail/core/uuid.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace fuail;
using nlohmann::json;
using tutor::Fault;

constexpr std::array girths{"neck", "bust",  "underbust", "waist", "high_hip",
                            "hip",  "bicep", "wrist",     "thigh", "calf"};

fit::Finding finding(fit::FindingKind kind, const char* text, const char* place) {
    fit::Finding f;
    f.kind = kind;
    f.severity = 3.0;
    f.text = {text, {{"mm", "13"}, {"more", "28"}, {"degrees", "7"}}};
    f.place = std::string("fit.place.") + place;
    return f;
}

// The T-shirt, too tight at the waist and with a hem that hangs lower on one side.
struct Fixture {
    pattern::Project project = pattern::sample("t_shirt");
    fit::Report report;
    std::vector<fit::Alteration> changes;
    i18n::Translator tr;

    Fixture() {
        const std::vector<Uuid> both{project.pieces[0].id, project.pieces[1].id};
        report.findings = {
            finding(fit::FindingKind::tight, "fit.finding.tight", "waist"),
            finding(fit::FindingKind::hem, "fit.finding.hem", "hem"),
        };
        for (fit::Finding& f : report.findings) {
            f.pieces = both;
        }
        report.ease = {{"waist", 0, 700.0, 687.0, 15.0}};
        changes = {{.kind = fit::AlterationKind::let_out,
                    .findings = {0},
                    .pieces = both,
                    .seams = {project.seams[0].id},
                    .amount = 28.0},
                   {.kind = fit::AlterationKind::level_hem,
                    .findings = {1},
                    .pieces = {both[0]},
                    .seams = {},
                    .amount = 13.0}};
    }

    [[nodiscard]] std::string question() const {
        const std::vector<tutor::BodyLength> body{{"waist", 700.0}, {"inseam", 780.0}};
        return tutor::question(project, report, changes, body, tr, {});
    }
};

std::string reply(const json& answer) {
    return json{{"choices", {{{"message", {{"role", "assistant"}, {"content", answer.dump()}}}}}}}
        .dump();
}

} // namespace

TEST_CASE("FR-AI-02: every finding has an entry in the fitting knowledge base (M6 C23)") {
    const std::vector<tutor::Entry>& entries = tutor::knowledge();
    CHECK(entries.size() >= 14);
    std::set<std::string> used;
    const auto covered = [&](fit::FindingKind kind, const char* place) {
        const tutor::Entry* e = tutor::entry_for(finding(kind, "", place));
        CAPTURE(static_cast<int>(kind));
        CAPTURE(place);
        REQUIRE(e != nullptr);
        used.insert(e->id);
    };
    for (const char* girth : girths) {
        covered(fit::FindingKind::tight, girth);
    }
    for (const fit::FindingKind kind :
         {fit::FindingKind::strain, fit::FindingKind::pressure, fit::FindingKind::drag_lines,
          fit::FindingKind::extra_length, fit::FindingKind::side_seam, fit::FindingKind::hem,
          fit::FindingKind::plumb, fit::FindingKind::collapse}) {
        covered(kind, "garment");
    }
    CHECK(used.size() == entries.size()); // none that nothing leads to
    for (const tutor::Entry& e : entries) {
        CAPTURE(e.id);
        CHECK_FALSE(e.title.empty());
        CHECK(e.text.starts_with("## What you see\n"));
        CHECK(e.text.find("\n## Likely causes\n") != std::string::npos);
        CHECK(e.text.find("\n## What to try\n") != std::string::npos);
    }
}

TEST_CASE("FR-AI-02: the tutor is told the findings and names, and nothing else (M6 C20, D16)") {
    Fixture f;
    f.project.fabrics.clear();
    f.project.assignments.clear();
    const json q = json::parse(f.question());
    std::set<std::string> keys;
    for (const auto& [key, value] : q.items()) {
        keys.insert(key);
    }
    CHECK(keys == std::set<std::string>{"language", "findings", "knowledge", "alterations",
                                        "pieces", "fabrics", "seams", "body", "ease"});
    CHECK(q["findings"][0]["id"] == "F1");
    CHECK(q["findings"][0]["where"] == "Waist");
    CHECK(q["findings"][0]["what"].get<std::string>().find("13 mm") != std::string::npos);
    CHECK(q["alterations"][1]["id"] == "A2");
    CHECK(q["alterations"][1]["for"] == json{"F2"});
    CHECK(q["pieces"].size() == f.project.pieces.size());
    CHECK(q["seams"].size() == f.project.seams.size());
    CHECK(q["seams"][0]["name"] == "Seam 1");
    CHECK(q["knowledge"].size() == 2);
    CHECK(q["body"][0]["length"] == "700 mm");
    // No identifiers, no files: only words a student could read.
    const std::string text = q.dump();
    CHECK(text.find(f.project.pieces[0].id.to_string()) == std::string::npos);
    CHECK(text.find(f.project.seams[0].id.to_string()) == std::string::npos);
    CHECK(text.find(".png") == std::string::npos);

    f.tr.set_language(i18n::Language::ga);
    const json ga = json::parse(f.question());
    CHECK(ga["findings"][0]["where"] == "Coim");
    CHECK(ga["seams"][0]["name"] == "Uaim 1");

    const json r = json::parse(tutor::request(f.question(), "a-model"));
    CHECK(r["model"] == "a-model");
    CHECK(r["stream"] == false);
    CHECK(r["messages"].size() == 2);
    CHECK(r["messages"][1]["content"].get<std::string>().starts_with(f.question()));
    const json& schema = r["response_format"]["json_schema"]["schema"];
    CHECK(schema["properties"]["alterations"]["items"]["properties"]["id"]["enum"] ==
          json{"A1", "A2"});
}

TEST_CASE("FR-AI-02: the worst findings are told, with the alterations for them") {
    Fixture f;
    f.report.findings.resize(8, f.report.findings[1]);
    f.changes[0].findings = {7};
    const json q = json::parse(f.question());
    CHECK(q["findings"].size() == tutor::most_findings);
    REQUIRE(q["alterations"].size() == 1);
    CHECK(q["alterations"][0]["id"] == "A2");
}

TEST_CASE("FR-AI-02: a statement may speak only of what is in the project (M6 C21)") {
    Fixture f;
    const std::string q = f.question();
    const auto fault = [&](const char* text, std::vector<std::size_t> findings = {0}) {
        CAPTURE(text);
        return tutor::check(q, {text, std::move(findings)});
    };
    // Said in the words of the question.
    CHECK(fault("The waist is cut 13 mm too small, so the hem is pulled up (F1, F2).") ==
          std::nullopt);
    CHECK(fault("Seam 1 joins the Front to the Back; let it out by 28 mm.") == std::nullopt);
    CHECK(fault("Look at the sleeves and seams 1, 2 and 3.") == std::nullopt);
    CHECK(fault("Tá an choim róbheag, agus tarraingíonn sí an fáithim.") == std::nullopt);
    CHECK(fault("Scaoil Uaim 1 amach ar an muinchille.") == std::nullopt);

    CHECK(fault("The waist is too small.", {}) == Fault::no_finding);
    CHECK(fault("The waist is too small.", {2}) == Fault::no_finding);
    CHECK(fault("As F3 says, the waist is too small.") == Fault::no_finding);
    CHECK(fault("A9 would help.") == Fault::no_finding);
    CHECK(fault("") == Fault::no_text);

    CHECK(fault("The collar pulls at the waist.") == Fault::unknown_part);
    CHECK(fault("Open the COLLAR.") == Fault::unknown_part);
    CHECK(fault("Make the waist darts narrower.") == Fault::unknown_part);
    CHECK(fault("The knee is tight.") == Fault::unknown_part);
    CHECK(fault("Tarraingíonn an bóna ar an gcoim.") == Fault::unknown_part);
    CHECK(fault("Scaoil an gcoimbhanda.") == Fault::unknown_part);
    CHECK(fault("An BÓNA.") == Fault::unknown_part);

    // The body has a neck and a wrist, and is asked about; the garment has none of these.
    CHECK(fault("The neckband is too tight.") == Fault::unknown_part);
    CHECK(fault("The wristbands pull.") == Fault::unknown_part);
    CHECK(fault("Turn the facing under.") == Fault::unknown_part);
    CHECK(fault("The side facing you hangs at the waist.") == std::nullopt);

    CHECK(fault("Let out seam twelve.") == Fault::unknown_seam);
    CHECK(fault("Let out seam number 99.") == Fault::unknown_seam);
    CHECK(fault("Let out seam number 1.") == std::nullopt);
    CHECK(fault("Let out seams one and two.") == std::nullopt);
    CHECK(fault("Scaoil Uaim a deich amach.") == Fault::unknown_seam);
    CHECK(fault("The two pieces pull at the waist.") == std::nullopt);
    CHECK(fault("Add two centimetres at the waist.") == Fault::unknown_number);
    CHECK(fault("Add half an inch at the waist.") == Fault::unknown_number);
    CHECK(fault("Let out seam 99.") == Fault::unknown_seam);
    CHECK(fault("Let out seams 1, 2 and 77.") == Fault::unknown_seam);
    CHECK(fault("Let out the princess seam.") == Fault::unknown_seam);
    CHECK(fault("Scaoil Uaim 99 amach.") == Fault::unknown_seam);

    CHECK(fault("Add 35 mm at the waist.") == Fault::unknown_number);
    CHECK(fault("Add 2.8 cm at the waist.") == Fault::unknown_number);
    CHECK(fault("Add 35mm at the waist.") == Fault::unknown_number);
}

TEST_CASE("FR-AI-02: a side seam may be called one when the report found it") {
    Fixture f;
    const tutor::Statement said{"The side seams pull at the waist.", {0}};
    CHECK(tutor::check(f.question(), said) == Fault::unknown_seam);
    // The middle of an edge that is sewn.
    const pattern::Seam& seam = f.project.seams[0];
    const pattern::Piece* piece = pattern::find_piece(f.project, seam.a[0].piece);
    REQUIRE(piece != nullptr);
    const auto node = std::ranges::find(piece->outline, seam.a[0].from.edge, &pattern::Node::id);
    REQUIRE(node != piece->outline.end());
    f.report.side_seams = {{piece->id, node->position}};
    CHECK(tutor::check(f.question(), said) == std::nullopt);
    CHECK(tutor::check(f.question(), {"The shoulder seam pulls.", {0}}) != std::nullopt);
}

TEST_CASE("FR-AI-02: what passes of an answer is kept and the rest dropped (M6 C21)") {
    Fixture f;
    const std::string q = f.question();
    Message error;
    const json good{{"text", "The waist is too small."}, {"findings", {"F1"}}};
    const json wrong{{"text", "The cuffs are too tight."}, {"findings", {"F1"}}};
    const json uncited{{"text", "The hem dips."}, {"findings", json::array()}};
    const json answer{
        {"together", {good, uncited}},
        {"causes", {wrong, {{"text", "The hem was cut unevenly."}, {"findings", {"F2"}}}}},
        {"alterations",
         {{{"id", "A2"}, {"reason", "The hem follows the waist."}},
          {{"id", "A7"}, {"reason", "None."}},
          {{"id", "A2"}, {"reason", "Again."}},
          {{"id", "A1"}, {"reason", "The pocket needs it."}}}}};
    const auto read = tutor::read_answer(q, reply(answer), error);
    REQUIRE(read);
    REQUIRE(read->together.size() == 1);
    CHECK(read->together[0].text == "The waist is too small.");
    CHECK(read->together[0].findings == std::vector<std::size_t>{0});
    REQUIRE(read->causes.size() == 1);
    CHECK(read->causes[0].findings == std::vector<std::size_t>{1});
    REQUIRE(read->choices.size() == 2);
    CHECK(read->choices[0].alteration == 1);
    CHECK(read->choices[1].alteration == 0);
    CHECK(read->choices[1].reason.empty()); // the project has no pocket
    CHECK(read->dropped == 4);

    // Thinking aloud and a code fence round the answer are passed over.
    const std::string fenced =
        json{{"choices",
              {{{"message",
                 {{"content", "<think>{hm}</think>\n```json\n" + answer.dump() + "\n```"}}}}}}}
            .dump();
    CHECK(tutor::read_answer(q, fenced, error).has_value());

    // Without a choice of its own that stands, the first alteration is offered.
    const auto none = tutor::read_answer(q, reply({{"together", {good}}}), error);
    REQUIRE(none);
    REQUIRE(none->choices.size() == 1);
    CHECK(none->choices[0].alteration == 0);

    CHECK_FALSE(tutor::read_answer(q, reply({{"together", {wrong}}}), error));
    CHECK(error.key == "tutor.error.nothing_left");
    for (
        const char* bad :
        {"", "nothing", "[]", "{}", R"({"choices":[]})", R"({"choices":[3]})",
         R"({"choices":[{"message":{"content":null}}]})",
         R"({"choices":[{"message":{"content":"{\"together\":3}"}}]})",
         R"({"choices":[{"message":{"content":"{\"together\":[3,{\"text\":4,\"findings\":\"F1\"}]}"}}]})"}) {
        CAPTURE(bad);
        CHECK_FALSE(tutor::read_answer(q, bad, error));
        CHECK_FALSE(error.empty());
    }
    // Nested deeper than a thread's stack can follow.
    for (const char* open :
         {R"({"choices":[{"message":)", R"({"choices":[{"message":{"content":)"}) {
        CHECK_FALSE(tutor::read_answer(
            q, open + std::string(1'000'000, '[') + std::string(1'000'000, ']') + "}]}", error));
    }
}

TEST_CASE("FR-AI-02: a rambling answer is shown without its padding") {
    Fixture f;
    const auto shown = [&](const char* text) {
        Message error;
        const auto read = tutor::read_answer(
            f.question(), reply({{"together", {{{"text", text}, {"findings", {"F1"}}}}}}), error);
        return read ? read->together.at(0).text : error.key;
    };
    CHECK(shown("The waist is too small (F1). It rides up.") ==
          "The waist is too small. It rides up.");
    CHECK(shown("The waist is too small. This is the main cause of F1. This is a") ==
          "The waist is too small.");
    CHECK(shown("The waist is too small. The waist is too small! Let it out. It pulls. It dips.") ==
          "The waist is too small. Let it out. It pulls.");
    CHECK(shown("The waist is too small") == "The waist is too small");
    CHECK(shown("This is F1.") == "tutor.error.nothing_left");
}

TEST_CASE("FR-AI-02: every alteration has words in both languages, with its pieces and seams") {
    Fixture f;
    fit::Alteration a{.kind = fit::AlterationKind::let_out,
                      .findings = {0},
                      .pieces = {f.project.pieces[0].id, f.project.pieces[1].id},
                      .seams = {f.project.seams[0].id, f.project.seams[2].id},
                      .amount = 25.4,
                      .interfacing = "firm_fusible"};
    for (const i18n::Language language : {i18n::Language::en, i18n::Language::ga}) {
        f.tr.set_language(language);
        for (int k = 0; k <= static_cast<int>(fit::AlterationKind::release); ++k) {
            a.kind = static_cast<fit::AlterationKind>(k);
            const std::string text = fit::words(a, f.project, f.tr, {"in", 1.0 / 25.4, 2});
            CAPTURE(text);
            CHECK(text.find('{') == std::string::npos);
            CHECK(text.find(f.project.pieces[0].name) != std::string::npos);
        }
    }
    f.tr.set_language(i18n::Language::en);
    a.kind = fit::AlterationKind::let_out;
    const std::string text = fit::words(a, f.project, f.tr, {"in", 1.0 / 25.4, 2});
    CHECK(text.find("Seam 1, Seam 3") != std::string::npos);
    CHECK(text.find("0.98 in") != std::string::npos); // 25 mm: whole millimetres
}
