// The credits (FR-APP-07; M6 criterion C19).
#include <fuail/core/credits.hpp>
#include <fuail/core/motion.hpp>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <string>
#include <string_view>

TEST_CASE("FR-APP-07: everything of the manifest that ships is credited, with its licence") {
    std::ifstream in(FUAIL_MANIFEST_FILE);
    const auto manifest = nlohmann::json::parse(in);
    const auto all = fuail::credits();
    REQUIRE_FALSE(all.empty());
    CHECK(all.front().name == "fuail");
    std::size_t shipped = 1; // Fuáil itself
    for (const auto& entry : manifest["dependencies"]) {
        const auto name = entry["name"].get<std::string>();
        CAPTURE(name);
        const auto it = std::ranges::find(all, name, &fuail::Credit::name);
        if (entry["use"] != "runtime") {
            CHECK(it == all.end());
            continue;
        }
        ++shipped;
        REQUIRE(it != all.end());
        CHECK(it->version == entry["version"].get<std::string>());
        CHECK(it->licence == entry["license"].get<std::string>());
        CHECK(it->source == entry["source"].get<std::string>());
        CHECK(it->text.size() > 300);
    }
    CHECK(all.size() == shipped);
}

TEST_CASE("FR-APP-07, D12: the walks' author, source and licence are shown") {
    const auto all = fuail::credits();
    const auto walks = std::ranges::find(all, "100style", &fuail::Credit::name);
    REQUIRE(walks != all.end());
    CHECK_FALSE(fuail::motion::library().empty());
    for (const std::string_view needed : {"Ian Mason", "10.5281/zenodo.8127870", "Changed:",
                                          "https://creativecommons.org/licenses/by/4.0/"}) {
        CHECK(walks->text.find(needed) != std::string_view::npos);
    }
}
