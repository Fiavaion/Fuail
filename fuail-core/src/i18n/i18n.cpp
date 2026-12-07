#include "embedded_tables.hpp"

#include <fuail/core/i18n.hpp>
#include <fuail/core/product.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <utility>
#include <vector>

namespace fuail::i18n {

std::string substitute(std::string_view text, std::initializer_list<Arg> args) {
    return substitute(text, std::span<const Arg>(args.begin(), args.size()));
}

std::string substitute(std::string_view text, std::span<const Arg> args) {
    std::string out;
    out.reserve(text.size());
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t open = text.find('{', pos);
        const std::size_t close = open == std::string_view::npos ? open : text.find('}', open + 1);
        if (close == std::string_view::npos) {
            out.append(text.substr(pos));
            break;
        }
        // In "a { b {x}" the first brace is literal text; the placeholder starts at the inner one.
        const std::size_t inner = text.find('{', open + 1);
        if (inner < close) {
            out.append(text.substr(pos, inner - pos));
            pos = inner;
            continue;
        }
        out.append(text.substr(pos, open - pos));
        const std::string_view name = text.substr(open + 1, close - open - 1);
        const auto match = std::find_if(args.begin(), args.end(),
                                        [name](const Arg& arg) { return arg.name == name; });
        out.append(match != args.end() ? match->value : text.substr(open, close - open + 1));
        pos = close + 1;
    }
    return out;
}

namespace {

std::string_view builtin_json(Language language) {
    return language == Language::ga ? detail::table_ga() : detail::table_en();
}

} // namespace

std::optional<Language> parse_language(std::string_view code) {
    if (code == "en") {
        return Language::en;
    }
    if (code == "ga") {
        return Language::ga;
    }
    return std::nullopt;
}

std::optional<StringTable> StringTable::parse(std::string_view json, std::string& error) {
    nlohmann::json root;
    try {
        root = nlohmann::json::parse(json);
    } catch (const nlohmann::json::exception& e) {
        error = e.what();
        return std::nullopt;
    }
    if (!root.is_object()) {
        error = "string table is not a JSON object";
        return std::nullopt;
    }
    StringTable table;
    for (const auto& [key, value] : root.items()) {
        if (!value.is_string() || value.get_ref<const std::string&>().empty()) {
            error = "value of \"" + key + "\" is not a non-empty string";
            return std::nullopt;
        }
        table.entries_.emplace(key, value.get<std::string>());
    }
    return table;
}

std::string_view StringTable::get(std::string_view key) const {
    const auto it = entries_.find(key);
    return it == entries_.end() ? key : std::string_view(it->second);
}

bool StringTable::contains(std::string_view key) const {
    return entries_.contains(key);
}

std::vector<std::string_view> StringTable::keys() const {
    std::vector<std::string_view> result;
    result.reserve(entries_.size());
    for (const auto& entry : entries_) {
        result.emplace_back(entry.first);
    }
    return result;
}

Translator::Translator() {
    for (const Language language : {Language::en, Language::ga}) {
        std::string table_error;
        auto table = StringTable::parse(builtin_json(language), table_error);
        if (table) {
            tables_.at(static_cast<std::size_t>(language)) = std::move(*table);
        } else {
            error_ += (language == Language::ga ? "ga: " : "en: ") + table_error + "\n";
        }
    }
}

std::string_view Translator::get(std::string_view key) const {
    return table(language_).get(key);
}

std::string Translator::format(std::string_view key, std::initializer_list<Arg> args) const {
    return substitute(get(key), args);
}

std::string Translator::format(const Message& message) const {
    std::vector<Arg> args;
    args.reserve(message.args.size() + 1);
    for (const auto& [name, value] : message.args) {
        args.push_back({name, value});
    }
    if (std::none_of(args.begin(), args.end(), [](const Arg& a) { return a.name == "product"; })) {
        args.push_back({"product", product::display_name});
    }
    return substitute(get(message.key), args);
}

const StringTable& Translator::table(Language language) const {
    return tables_.at(static_cast<std::size_t>(language));
}

} // namespace fuail::i18n
