#include "text_encoding.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>

namespace fuail::io {

namespace {

constexpr std::uint32_t replacement = 0xFFFD;

// The code points of bytes 0x80 to 0x9F; every other byte is the code point of the same value.
constexpr std::array<std::uint16_t, 32> high{
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD, 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};

void append_utf8(std::string& out, std::uint32_t code) {
    const auto tail = [&out, code](unsigned shift) {
        out.push_back(static_cast<char>(0x80U | ((code >> shift) & 0x3FU)));
    };
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0U | (code >> 6U)));
        tail(0);
    } else if (code < 0x10000) {
        out.push_back(static_cast<char>(0xE0U | (code >> 12U)));
        tail(6);
        tail(0);
    } else {
        out.push_back(static_cast<char>(0xF0U | (code >> 18U)));
        tail(12);
        tail(6);
        tail(0);
    }
}

// The character at `at`, moving `at` past it. The project's text is valid UTF-8
// (pattern::validate); a stray byte would read as U+FFFD.
std::uint32_t next_code(std::string_view text, std::size_t& at) {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned first = byte(at++);
    if (first < 0x80) {
        return first;
    }
    const std::size_t more = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
    if (more == 0 || at + more > text.size()) {
        return replacement;
    }
    std::uint32_t code = first & (0x3FU >> more);
    for (std::size_t i = 0; i < more; ++i) {
        code = (code << 6U) | (byte(at++) & 0x3FU);
    }
    return code;
}

void append_escape(std::string& out, std::uint32_t unit) {
    out += "\\U+";
    for (int shift = 12; shift >= 0; shift -= 4) {
        out += "0123456789ABCDEF"[(unit >> static_cast<unsigned>(shift)) & 0xFU];
    }
}

// The four hexadecimal digits of an escape at `at`, or nullopt.
std::optional<std::uint32_t> escape_at(std::string_view text, std::size_t at) {
    if (text.substr(at, 3) != "\\U+" || text.size() < at + 7) {
        return std::nullopt;
    }
    std::uint32_t value = 0;
    const char* const digits = text.data() + at + 3;
    const auto result = std::from_chars(digits, digits + 4, value, 16);
    return result.ptr == digits + 4 ? std::optional(value) : std::nullopt;
}

} // namespace

std::string from_windows_1252(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        append_utf8(out, byte >= 0x80 && byte < 0xA0 ? high.at(byte - 0x80U) : byte);
    }
    return out;
}

std::string to_windows_1252(std::string_view utf8, std::optional<char> other) {
    std::string out;
    out.reserve(utf8.size());
    for (std::size_t at = 0; at < utf8.size();) {
        const std::uint32_t code = next_code(utf8, at);
        if (code < 0x80 || (code >= 0xA0 && code < 0x100)) {
            out.push_back(static_cast<char>(code));
            continue;
        }
        const auto found = std::find(high.begin(), high.end(), code);
        if (found != high.end() && code != replacement) {
            out.push_back(static_cast<char>(0x80 + (found - high.begin())));
        } else if (other) {
            out.push_back(*other);
        } else if (code < 0x10000) {
            append_escape(out, code);
        } else {
            append_escape(out, 0xD800U + ((code - 0x10000U) >> 10U));
            append_escape(out, 0xDC00U + ((code - 0x10000U) & 0x3FFU));
        }
    }
    return out;
}

std::string decode_dxf_escapes(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t at = 0; at < text.size();) {
        const std::optional<std::uint32_t> unit = escape_at(text, at);
        if (!unit) {
            out.push_back(text[at++]);
            continue;
        }
        at += 7;
        const bool leads = *unit >= 0xD800 && *unit < 0xDC00;
        const std::optional<std::uint32_t> next = leads ? escape_at(text, at) : std::nullopt;
        if (next && *next >= 0xDC00 && *next < 0xE000) {
            append_utf8(out, 0x10000U + ((*unit - 0xD800U) << 10U) + (*next - 0xDC00U));
            at += 7;
        } else {
            append_utf8(out, *unit >= 0xD800 && *unit < 0xE000 ? replacement : *unit);
        }
    }
    return out;
}

} // namespace fuail::io
