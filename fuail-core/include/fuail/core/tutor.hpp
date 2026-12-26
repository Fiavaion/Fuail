// The fit tutor (FR-AI-02 stage 2, D23): what is asked of the language model about a fit report,
// and what of its answer is shown. The model sees text the program wrote and nothing else: the
// findings, the possible alterations, the names of pieces and seams, the fabrics, the body's
// measurements and entries of the fitting knowledge base. It explains, and chooses among the
// alterations; it never writes one. Every statement of an answer is checked against what was
// asked before it is shown. Described in docs/formats/fit-tutor.md.
#pragma once

#include <fuail/core/alterations.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/fit_words.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::tutor {

// An entry of docs/fitting-kb, compiled in.
struct Entry {
    std::string id; // the file's name without its ending
    std::string title;
    std::string covers; // its "Covers:" line
    std::string text;   // the rest
};
[[nodiscard]] const std::vector<Entry>& knowledge();
// The entry for a finding, by its kind and, of a tight place, the measurement; nullptr if none.
[[nodiscard]] const Entry* entry_for(const fit::Finding& finding);

// A length of the body, by its name (pattern::measurement_names).
struct BodyLength {
    std::string name;
    double mm = 0.0;
};

// The findings told to the model at most, the most severe first.
inline constexpr std::size_t most_findings = 6;

// What is asked, as the JSON text the model is given: findings F1.. and alterations A1.., in the
// report's and the list's order, and what they are about. An alteration for a finding left out is
// left out too, and the others keep their numbers. `body` is empty for an imported body.
[[nodiscard]] std::string question(const pattern::Project& project, const fit::Report& report,
                                   std::span<const fit::Alteration> alterations,
                                   std::span<const BodyLength> body, const i18n::Translator& tr,
                                   const fit::LengthUnit& unit);

// The body of the request to an OpenAI-compatible server's /chat/completions.
[[nodiscard]] std::string request(const std::string& question, const std::string& model);

struct Statement {
    std::string text;
    std::vector<std::size_t> findings; // it is about, from 0
};
struct Choice {
    std::size_t alteration = 0; // from 0
    std::string reason;         // empty when what the model gave was dropped
};
struct Answer {
    std::vector<Statement> together; // what the findings mean together
    std::vector<Statement> causes;   // the likely causes
    std::vector<Choice> choices;     // one to three, or none when there are no alterations
    std::size_t dropped = 0;         // statements that failed the check
};

// Why a statement may not be shown: it cites no finding there is, or it names a garment part, a
// seam, a measurement or a number that is not in the question. nullopt when it may.
enum class Fault : std::uint8_t { no_finding, unknown_part, unknown_seam, unknown_number, no_text };
[[nodiscard]] std::optional<Fault> check(const std::string& question, const Statement& statement);

// Reads the server's reply to request(question) and keeps what passes the check. nullopt when the
// reply cannot be read or nothing of it is left; `error` says which.
[[nodiscard]] std::optional<Answer> read_answer(const std::string& question, std::string_view reply,
                                                Message& error);

} // namespace fuail::tutor
