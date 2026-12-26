// The fit report's findings and the alterations for them in words, in the language of the
// translator (NFR-UX-01, D17).
#pragma once

#include <fuail/core/alterations.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/i18n.hpp>
#include <fuail/core/pattern.hpp>

#include <string>
#include <vector>

namespace fuail::fit {

// How lengths are written.
struct LengthUnit {
    std::string symbol = "mm";
    double per_mm = 1.0;
    int decimals = 0;
};

[[nodiscard]] std::string length_words(double mm, const LengthUnit& unit);

// "Waist, front".
[[nodiscard]] std::string where(const Finding& finding, const i18n::Translator& tr);
// What is wrong there.
[[nodiscard]] std::string words(const Finding& finding, const i18n::Translator& tr,
                                const LengthUnit& unit);
// "Seam 3, Seam 5": numbered as in the pattern window.
[[nodiscard]] std::string seam_names(const pattern::Project& project,
                                     const std::vector<Uuid>& seams, const i18n::Translator& tr);
[[nodiscard]] std::string piece_names(const pattern::Project& project,
                                      const std::vector<Uuid>& pieces);
// What an alteration on this project does, naming its pieces and seams.
[[nodiscard]] std::string words(const Alteration& alteration, const pattern::Project& project,
                                const i18n::Translator& tr, const LengthUnit& unit);

} // namespace fuail::fit
