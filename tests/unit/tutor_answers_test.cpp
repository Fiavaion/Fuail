// The tutor's check over what real language models wrote (FR-AI-02 stage 2; M6 C21): at least 200
// recorded answers about the garments of tests/golden/fit/, in tests/golden/tutor/. How they were
// recorded: README.md there.
#include <fuail/core/endpoint.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/tutor.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace fuail;
using nlohmann::json;

const std::filesystem::path folder(FUAIL_TUTOR_DIR);
const std::filesystem::path recorded = folder / "answers.jsonl";

// By name: "waist_small.en".
std::map<std::string, std::string> questions() {
    std::map<std::string, std::string> out;
    for (const auto& file : std::filesystem::directory_iterator(folder)) {
        if (file.path().extension() == ".json") {
            std::ifstream in(file.path(), std::ios::binary);
            out[file.path().stem().string()] = {std::istreambuf_iterator<char>(in),
                                                std::istreambuf_iterator<char>()};
        }
    }
    return out;
}

std::string lowered(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

// The check made again in the plainest way, by looking for bits of text, so that a slip in the
// core's reading of words does not hide itself here.
bool only_what_is_there(const json& question, const std::string& text, std::string& what) {
    json without = question;
    without.erase("knowledge");
    const std::string facts = lowered(without.dump(-1, ' ', false));
    const std::string said = lowered(text);
    for (const char* part :
         {"collar",    "cuff",   "sleeve", "armhole",  "bodice",   "skirt",    "trouser",
          "waistband", "yoke",   "pocket", "lining ",  "placket",  "hood",     "gusset",
          "ruffle",    "peplum", "lapel",  "strap",    "dart",     "zip",      "button",
          "pleat",     "godet",  "crotch", "neck",     "bust",     "waist",    "hip",
          "thigh",     "bicep",  "wrist",  "shoulder", "neckband", "neckline", "flap",
          "sash",      "knee",   "elbow",  "ankle",    "princess", "bóna",     "cufa",
          "uinchille", "póca",   "dairt",  "coim",     "cromá",    "brollach", "ualainn",
          "glúin",     "uillinn"}) {
        // "interlining", "hipster" and the like would be false alarms, and have not come up.
        if (said.find(part) != std::string::npos && facts.find(part) == std::string::npos) {
            what = part;
            return false;
        }
    }
    for (std::size_t i = 0; i < said.size();) {
        if (std::isdigit(static_cast<unsigned char>(said[i])) == 0) {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < said.size() && std::isdigit(static_cast<unsigned char>(said[end])) != 0) {
            ++end;
        }
        const std::string number = said.substr(i, end - i);
        if (facts.find(number) == std::string::npos) {
            what = number;
            return false;
        }
        i = end;
    }
    return true;
}

} // namespace

TEST_CASE("FR-AI-02: of 200 answers, nothing is shown that is not in the project (M6 C21)") {
    const std::map<std::string, std::string> asked = questions();
    REQUIRE(asked.size() == 18); // nine garments, in two languages
    std::ifstream in(recorded, std::ios::binary);
    std::string line;
    int answers = 0;
    int refused = 0;
    int shown = 0;
    std::size_t dropped = 0;
    while (std::getline(in, line)) {
        ++answers;
        CAPTURE(answers);
        const json record = json::parse(line);
        const std::string& question = asked.at(record.at("question").get<std::string>());
        const json facts = json::parse(question);
        const std::string reply = record.at("reply").dump();
        Message error;
        const std::optional<tutor::Answer> answer = tutor::read_answer(question, reply, error);
        if (!answer) {
            ++refused;
            continue;
        }
        dropped += answer->dropped;
        std::string what;
        const auto look = [&](const std::string& text) {
            ++shown;
            CAPTURE(text);
            CHECK_MESSAGE(only_what_is_there(facts, text, what), what);
        };
        for (const auto* list : {&answer->together, &answer->causes}) {
            for (const tutor::Statement& s : *list) {
                look(s.text);
                REQUIRE_FALSE(s.findings.empty());
                for (const std::size_t f : s.findings) {
                    CHECK(f < facts.at("findings").size());
                }
                // The same statement with a part or a finding this garment does not have.
                tutor::Statement wrong = s;
                wrong.text += " The gusset is short.";
                CHECK(tutor::check(question, wrong) == tutor::Fault::unknown_part);
                wrong = s;
                wrong.findings.push_back(facts.at("findings").size());
                CHECK(tutor::check(question, wrong) == tutor::Fault::no_finding);
            }
        }
        CHECK(answer->choices.size() <= 3);
        CHECK(answer->choices.empty() == facts.at("alterations").empty());
        for (const tutor::Choice& c : answer->choices) {
            if (!c.reason.empty()) {
                look(c.reason);
            }
        }
    }
    MESSAGE(answers << " answers: " << shown << " statements shown, " << dropped
                    << " dropped, nothing left of " << refused);
    CHECK(answers >= 200);
    CHECK(refused <= answers / 20); // the check leaves a student something to read
}

// Asks the model FUAIL_TUTOR_MODEL at FUAIL_TUTOR_URL each question FUAIL_TUTOR_TIMES times, and
// adds the replies to answers.jsonl.
TEST_CASE("record the tutor's answers" * doctest::skip()) {
    const char* url = std::getenv("FUAIL_TUTOR_URL");
    const char* model = std::getenv("FUAIL_TUTOR_MODEL");
    const char* times = std::getenv("FUAIL_TUTOR_TIMES");
    REQUIRE(url != nullptr);
    REQUIRE(model != nullptr);
    REQUIRE(times != nullptr);
    const std::atomic<bool> stop{false};
    std::ofstream out(recorded, std::ios::binary | std::ios::app);
    for (int i = 0; i < std::atoi(times); ++i) {
        for (const auto& [name, question] : questions()) {
            CAPTURE(name);
            Message error;
            const std::optional<std::string> reply =
                ask_endpoint({url, model}, tutor::request(question, model), stop, 300.0, error);
            REQUIRE_MESSAGE(reply, error.key);
            // Only what the model wrote; the rest of a reply is the server's bookkeeping.
            const json message = json::parse(*reply).at("choices").at(0).at("message");
            const json kept{{"choices", {{{"message", {{"content", message.at("content")}}}}}}};
            out << json{{"model", model}, {"question", name}, {"reply", kept}}.dump() << '\n'
                << std::flush;
        }
    }
}
