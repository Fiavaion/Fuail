// String tables and runtime language selection (D17, FR-APP-03).
//
// Not thread-safe: use a Translator from the UI thread only. Lookups are cheap enough to call
// every frame. Nothing here throws on bad input: a missing key comes back as the key itself and
// a missing placeholder argument stays as "{name}" in the output, so gaps are visible on screen.
#pragma once

#include <fuail/core/message.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::i18n {

enum class Language : std::uint8_t { en, ga };

inline constexpr std::size_t language_count = 2;

// "en" -> Language::en, "ga" -> Language::ga; anything else -> nullopt.
std::optional<Language> parse_language(std::string_view code);

// A flat key -> UTF-8 text table.
class StringTable {
public:
    // Parses a JSON object whose values are all non-empty strings. On failure returns nullopt
    // and writes a description to `error`; never throws.
    static std::optional<StringTable> parse(std::string_view json, std::string& error);

    // The text for `key`, or `key` itself when it is missing. The result views either this
    // table's storage or the caller's `key`, so it must not outlive both.
    [[nodiscard]] std::string_view get(std::string_view key) const;
    [[nodiscard]] bool contains(std::string_view key) const;
    [[nodiscard]] std::vector<std::string_view> keys() const;

private:
    std::map<std::string, std::string, std::less<>> entries_;
};

// A placeholder value for Translator::format: {name} is replaced by value.
struct Arg {
    std::string_view name;
    std::string_view value;
};

// `text` with each {name} replaced by the matching argument. Unmatched placeholders and
// unbalanced braces are kept as written, so gaps stay visible.
[[nodiscard]] std::string substitute(std::string_view text, std::span<const Arg> args);
[[nodiscard]] std::string substitute(std::string_view text, std::initializer_list<Arg> args);

// Holds the built-in en and ga tables and the current language.
class Translator {
public:
    // Loads the built-in tables. If one fails to parse, error() says why and lookups in that
    // language return keys.
    Translator();

    void set_language(Language language) { language_ = language; }
    [[nodiscard]] Language language() const { return language_; }

    // Text for `key` in the current language (the key itself when missing; see StringTable::get
    // for the lifetime of the result).
    [[nodiscard]] std::string_view get(std::string_view key) const;
    // substitute(get(key), args).
    [[nodiscard]] std::string format(std::string_view key, std::initializer_list<Arg> args) const;
    // A message from the core in the current language. {product} is filled in unless the
    // message gives it.
    [[nodiscard]] std::string format(const Message& message) const;

    [[nodiscard]] const StringTable& table(Language language) const;
    // Empty when both built-in tables loaded.
    [[nodiscard]] const std::string& error() const { return error_; }

private:
    std::array<StringTable, language_count> tables_;
    Language language_ = Language::en;
    std::string error_;
};

} // namespace fuail::i18n
