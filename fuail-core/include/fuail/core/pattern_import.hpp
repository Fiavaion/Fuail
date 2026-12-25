// Reading a pattern file of any format the program imports (FR-IMP-01, 02, 04 and 06), for
// the desktop app and the command line alike.
#pragma once

#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/pdf_import.hpp>
#include <fuail/core/uuid.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::io {

struct PatternImport {
    std::vector<pattern::Piece> pieces{}; // millimetres, y up; each passes pattern::validate
    std::vector<pattern::Seam> seams{};   // sewing between them, if the format has it
    std::vector<Message> warnings{};      // what was skipped or guessed, for the user to check
    double mm_per_unit = 1.0;             // the scale used
    bool scale_from_file = false;         // false: the file did not say, so it was assumed
};

// The endings import_pattern() reads, without the dot.
[[nodiscard]] std::vector<std::string> pattern_extensions();

// Whether `name` ends in .pdf, in any case: such a file has choices to make, see import_pdf().
[[nodiscard]] bool is_pdf(std::string_view name);

// Reads a pattern file's `bytes`; the ending of `name` says the format. Unnamed pieces are called
// by the string table of `names`. On failure returns nullopt and sets `error`; never throws.
[[nodiscard]] std::optional<PatternImport>
import_pattern(std::string_view name, std::string_view bytes, UuidSource& ids, Message& error,
               i18n::Language names = i18n::Language::en);

// The chosen lines of a PDF that pdf::read() has read, as import_pattern() gives them.
[[nodiscard]] std::optional<PatternImport> import_pdf(const pdf::Drawing& drawing,
                                                      const pdf::Choice& choice, UuidSource& ids,
                                                      Message& error,
                                                      i18n::Language names = i18n::Language::en);

} // namespace fuail::io
