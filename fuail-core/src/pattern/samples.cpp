// The sample garments (FR-APP-06).
#include "embedded_samples.hpp"

#include <fuail/core/construction.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/project_json.hpp>
#include <fuail/core/samples.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace fuail::pattern {

namespace {

using Json = nlohmann::json;

struct Entry {
    const char* id;
    std::string_view (*text)();
};
constexpr std::array entries{
    Entry{"t_shirt", detail::sample_t_shirt},
    Entry{"shirt", detail::sample_shirt},
    Entry{"lined_jacket", detail::sample_lined_jacket},
    Entry{"circle_skirt", detail::sample_circle_skirt},
    Entry{"pleated_skirt", detail::sample_pleated_skirt},
};

constexpr auto ids = [] {
    std::array<const char*, entries.size()> out{};
    std::ranges::transform(entries, out.begin(), &Entry::id);
    return out;
}();

std::string masked(const std::string& text, const Uuid& mask) {
    const std::optional<Uuid> id = Uuid::parse(text);
    return id ? xor_uuid(*id, mask).to_string() : text;
}

// Every id in the document, as a value or as a key.
Json masked(const Json& value, const Uuid& mask) {
    if (value.is_string()) {
        return masked(value.get<std::string>(), mask);
    }
    if (value.is_array()) {
        Json out = Json::array();
        for (const Json& item : value) {
            out.push_back(masked(item, mask));
        }
        return out;
    }
    if (value.is_object()) {
        Json out = Json::object();
        for (const auto& [key, item] : value.items()) {
            out[masked(key, mask)] = masked(item, mask);
        }
        return out;
    }
    return value;
}

Project parsed(std::string_view text) {
    Message error;
    std::optional<Project> project = from_json(text, error);
    if (!project) {
        throw std::logic_error("pattern: a sample does not read: " + error.key);
    }
    return std::move(*project);
}

} // namespace

std::span<const char* const> sample_ids() {
    return ids;
}

Project sample(std::string_view id) {
    const auto entry =
        std::ranges::find(entries, id, [](const Entry& e) { return std::string_view(e.id); });
    if (entry == entries.end()) {
        throw std::invalid_argument("pattern: no such sample: " + std::string(id));
    }
    return parsed(entry->text());
}

Project with_new_ids(const Project& project, const Uuid& mask) {
    return parsed(masked(Json::parse(to_json(project)), uuid_mask(mask)).dump());
}

} // namespace fuail::pattern
