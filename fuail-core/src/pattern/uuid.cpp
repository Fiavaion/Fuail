#include <fuail/core/uuid.hpp>

#include <algorithm>
#include <cstddef>

namespace fuail {

namespace {

constexpr std::string_view hex_digits = "0123456789abcdef";

// Positions of the dashes in the 36-character form.
constexpr bool is_dash_position(std::size_t i) {
    return i == 8 || i == 13 || i == 18 || i == 23;
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

} // namespace

std::string Uuid::to_string() const {
    std::string text;
    text.reserve(36);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            text.push_back('-');
        }
        text.push_back(hex_digits[bytes[i] >> 4U]);
        text.push_back(hex_digits[bytes[i] & 0xFU]);
    }
    return text;
}

std::optional<Uuid> Uuid::parse(std::string_view text) {
    if (text.size() != 36) {
        return std::nullopt;
    }
    Uuid id;
    std::size_t byte = 0;
    int high = -1;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (is_dash_position(i)) {
            if (text[i] != '-') {
                return std::nullopt;
            }
            continue;
        }
        const int value = hex_value(text[i]);
        if (value < 0) {
            return std::nullopt;
        }
        if (high < 0) {
            high = value;
        } else {
            id.bytes[byte++] = static_cast<std::uint8_t>((static_cast<unsigned>(high) << 4U) |
                                                         static_cast<unsigned>(value));
            high = -1;
        }
    }
    return id;
}

bool Uuid::is_nil() const {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t b) { return b == 0; });
}

namespace {

std::mt19937_64 random_engine() {
    std::random_device device;
    std::seed_seq seed{device(), device(), device(), device(),
                       device(), device(), device(), device()};
    return std::mt19937_64(seed);
}

} // namespace

UuidSource::UuidSource() : engine_(random_engine()) {
}

Uuid UuidSource::next() {
    Uuid id;
    for (std::size_t i = 0; i < id.bytes.size(); i += 8) {
        const std::uint64_t word = engine_();
        for (std::size_t k = 0; k < 8; ++k) {
            id.bytes[i + k] = static_cast<std::uint8_t>(word >> (8 * k));
        }
    }
    id.bytes[6] = static_cast<std::uint8_t>((id.bytes[6] & 0x0FU) | 0x40U); // version 4
    id.bytes[8] = static_cast<std::uint8_t>((id.bytes[8] & 0x3FU) | 0x80U); // RFC 9562 variant
    return id;
}

} // namespace fuail
