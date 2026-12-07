// Stable identities for pattern objects (ADR 0002): random version 4 UUIDs.
#pragma once

#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <string_view>

namespace fuail {

struct Uuid {
    std::array<std::uint8_t, 16> bytes{};

    // Lower-case 8-4-4-4-12 form.
    [[nodiscard]] std::string to_string() const;
    // Accepts the 8-4-4-4-12 form in either case; nullopt otherwise.
    static std::optional<Uuid> parse(std::string_view text);
    [[nodiscard]] bool is_nil() const;

    friend auto operator<=>(const Uuid&, const Uuid&) = default;
};

// Makes version 4 UUIDs. Seeded sources repeat their sequence, for tests and replays.
class UuidSource {
public:
    UuidSource(); // seeded from std::random_device
    explicit UuidSource(std::uint64_t seed) : engine_(seed) {}

    Uuid next();

private:
    std::mt19937_64 engine_;
};

} // namespace fuail
