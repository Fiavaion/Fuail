#include <fuail/core/i18n.hpp>

#include <doctest/doctest.h>

#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string_view needs the definition.
#include <string>

using fuail::i18n::Language;
using fuail::i18n::StringTable;
using fuail::i18n::Translator;

TEST_CASE("D17: both built-in string tables load") {
    const Translator tr;
    CHECK(tr.error().empty());
    CHECK_FALSE(tr.table(Language::en).keys().empty());
    CHECK_FALSE(tr.table(Language::ga).keys().empty());
}

TEST_CASE("D17: lookup in each language") {
    Translator tr;
    CHECK(tr.language() == Language::en);
    CHECK(tr.get("language.ga") == "Irish");
    tr.set_language(Language::ga);
    CHECK(tr.get("language.ga") == "Gaeilge");
}

TEST_CASE("FR-APP-03: switching language at runtime changes lookups") {
    Translator tr;
    const std::string english = std::string(tr.get("cli.options"));
    tr.set_language(Language::ga);
    const std::string irish = std::string(tr.get("cli.options"));
    tr.set_language(Language::en);
    CHECK(english != irish);
    CHECK(tr.get("cli.options") == english);
}

TEST_CASE("D17: language codes parse") {
    CHECK(fuail::i18n::parse_language("en") == Language::en);
    CHECK(fuail::i18n::parse_language("ga") == Language::ga);
    CHECK_FALSE(fuail::i18n::parse_language("fr").has_value());
    CHECK_FALSE(fuail::i18n::parse_language("").has_value());
}

TEST_CASE("D17: placeholders are replaced by name") {
    const Translator tr;
    CHECK(tr.format("cli.error.unknown_option", {{"option", "--x"}}) == "Unknown option: --x");
    CHECK(tr.format("cli.option.lang", {{"irish", "I"}, {"english", "E"}}) ==
          "Language for messages: en (E) or ga (I). Default: en.");
}

TEST_CASE("D17: stray and unbalanced braces stay literal") {
    using fuail::i18n::substitute;
    CHECK(substitute("a { b {x}", {{"x", "1"}}) == "a { b 1");
    CHECK(substitute("{{x}}", {{"x", "1"}}) == "{1}");
    CHECK(substitute("open { only", {{"x", "1"}}) == "open { only");
    CHECK(substitute("close } only {x}", {{"x", "1"}}) == "close } only 1");
    CHECK(substitute("{x}{y}", {{"x", "1"}, {"y", "2"}}) == "12");
}

TEST_CASE("D17: a missing placeholder argument stays visible") {
    const Translator tr;
    CHECK(tr.format("cli.error.unknown_option", {}) == "Unknown option: {option}");
    CHECK(tr.format("cli.error.unknown_option", {{"other", "x"}}) == "Unknown option: {option}");
}

TEST_CASE("D17: a missing key returns the key itself") {
    Translator tr;
    CHECK(tr.get("no.such.key") == "no.such.key");
    tr.set_language(Language::ga);
    CHECK(tr.get("no.such.key") == "no.such.key");
    CHECK(tr.format("no.such.key", {{"a", "b"}}) == "no.such.key");
}

TEST_CASE("NFR-UX-04: Irish characters round-trip as UTF-8 bytes") {
    const std::string vowels = "\xC3\xA1\xC3\xA9\xC3\xAD\xC3\xB3\xC3\xBA"
                               "\xC3\x81\xC3\x89\xC3\x8D\xC3\x93\xC3\x9A";
    std::string error;
    const auto raw = StringTable::parse("{\"k\": \"" + vowels + "\"}", error);
    REQUIRE(raw.has_value());
    CHECK(raw->get("k") == vowels);
    const auto escaped = StringTable::parse(
        R"({"k": "\u00e1\u00e9\u00ed\u00f3\u00fa\u00c1\u00c9\u00cd\u00d3\u00da"})", error);
    REQUIRE(escaped.has_value());
    CHECK(escaped->get("k") == vowels);

    Translator tr;
    tr.set_language(Language::ga);
    CHECK(tr.get("language.en") == "B\xC3\xA9"
                                   "arla");
}

TEST_CASE("D17: malformed table JSON reports an error without throwing") {
    for (const char* bad : {"{", "", "[]", R"({"k": 1})", R"({"k": ""})", R"({"k": {"n": "v"}})"}) {
        std::string error;
        std::optional<StringTable> table;
        CHECK_NOTHROW(table = StringTable::parse(bad, error));
        CHECK_FALSE(table.has_value());
        CHECK_FALSE(error.empty());
    }
}

TEST_CASE("NFR-UX-04: en and ga tables have the same keys") {
    const Translator tr;
    CHECK(tr.table(Language::en).keys() == tr.table(Language::ga).keys());
}
