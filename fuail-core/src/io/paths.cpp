#include <fuail/core/paths.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

namespace fuail {

std::filesystem::path to_path(const std::string& utf8) {
    return {std::u8string(utf8.begin(), utf8.end())};
}

namespace {

void append_utf8(std::string& out, std::uint32_t c) {
    if (c < 0x80U) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (c >> 6U)));
        out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
    } else if (c < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (c >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((c >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (c >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((c >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((c >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (c & 0x3FU)));
    }
}

// A template on the native string type, so only the branch for this platform is compiled.
template <typename Native>
std::string native_text(const Native& units) {
    if constexpr (std::is_same_v<Native, std::wstring>) {
        // UTF-16: decode by hand so a lone surrogate becomes U+FFFD instead of an exception.
        constexpr std::uint32_t replacement = 0xFFFDU;
        std::string out;
        out.reserve(units.size());
        for (std::size_t i = 0; i < units.size(); ++i) {
            const auto unit = static_cast<std::uint32_t>(units[i]);
            if (unit >= 0xD800U && unit < 0xDC00U && i + 1 < units.size()) {
                const auto low = static_cast<std::uint32_t>(units[i + 1]);
                if (low >= 0xDC00U && low < 0xE000U) {
                    append_utf8(out, 0x10000U + ((unit - 0xD800U) << 10U) + (low - 0xDC00U));
                    ++i;
                    continue;
                }
            }
            append_utf8(out, unit >= 0xD800U && unit < 0xE000U ? replacement : unit);
        }
        return out;
    } else {
        // Bytes, shown as they are.
        return units;
    }
}

} // namespace

std::string path_text(const std::filesystem::path& path) {
    return native_text(path.native());
}

} // namespace fuail
