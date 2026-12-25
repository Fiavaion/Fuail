// What ships in Fuáil and by whom (FR-APP-07): every library, font and data set of
// third_party/dependencies.json that is in use at run time, with its licence and attribution.
#pragma once

#include <span>
#include <string_view>

namespace fuail {

struct Credit {
    std::string_view name; // in the manifest
    std::string_view version;
    std::string_view licence; // SPDX
    std::string_view source;  // its web address
    std::string_view text;    // the licence and attribution, in English as its authors wrote it
};

// Fuáil's own licence first, then the others in the manifest's order.
[[nodiscard]] std::span<const Credit> credits();

} // namespace fuail
