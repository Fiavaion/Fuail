// Pictures (FR-FAB-07, FR-VIS-05, NFR-QUAL-05): PNG round trips, a file another program wrote, and
// damaged ones; halving averages light, not numbers.
#include "../fuzz/mutator.hpp"

#include <fuail/core/image.hpp>

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <tuple>
#include <vector>

using fuail::Image;

namespace {

Image noise(std::uint32_t width, std::uint32_t height, bool opaque) {
    std::mt19937 random(width * 31 + height);
    Image out{width, height, {}};
    for (std::size_t i = 0; i < std::size_t{width} * height * 4; ++i) {
        out.rgba.push_back(i % 4 == 3 && opaque ? std::uint8_t{255}
                                                : static_cast<std::uint8_t>(random() & 0xffU));
    }
    return out;
}

} // namespace

TEST_CASE("FR-VIS-05: a picture reads back from its PNG exactly, with or without transparency") {
    for (const bool opaque : {true, false}) {
        for (const auto& [w, h] : {std::array{1U, 1U}, std::array{7U, 3U}, std::array{64U, 40U}}) {
            const Image image = noise(w, h, opaque);
            const std::vector<std::uint8_t> png = fuail::io::encode_png(w, h, image.rgba);
            CHECK(png.at(25) == (opaque ? 2 : 6)); // the colour type
            CHECK(fuail::io::decode_png(png) == image);
        }
    }
}

TEST_CASE("FR-FAB-07: a PNG written by another program, with filters this one does not use") {
    // 4 x 4 RGB, its rows filtered by Sub, Average, Paeth and None, by Python's zlib and struct:
    // pixel (x, y) is (40 x, 60 y, 255 - 10 x y).
    constexpr std::array<std::uint8_t, 110> png{
        137, 80,  78,  71,  13,  10,  26,  10,  0,   0,   0,   13,  73, 72, 68,  82,  0,   0,   0,
        4,   0,   0,   0,   4,   8,   2,   0,   0,   0,   38,  147, 9,  41, 0,   0,   0,   53,  73,
        68,  65,  84,  120, 218, 99,  100, 96,  248, 175, 193, 192, 0,  65, 204, 12,  54,  13,  34,
        114, 223, 68,  228, 62,  138, 200, 189, 97,  97,  176, 97,  96, 96, 248, 198, 192, 240, 6,
        140, 182, 252, 215, 216, 242, 48,  96,  203, 225, 138, 45,  75, 1,  41,  87,  15,  183, 16,
        237, 16,  113, 0,   0,   0,   0,   73,  69,  78,  68,  174, 66, 96, 130};
    const std::optional<Image> image = fuail::io::decode_png(png);
    REQUIRE(image);
    REQUIRE(image->width == 4);
    REQUIRE(image->height == 4);
    for (std::size_t y = 0; y < 4; ++y) {
        for (std::size_t x = 0; x < 4; ++x) {
            const std::size_t i = (y * 4 + x) * 4;
            CHECK(image->rgba[i] == 40 * x);
            CHECK(image->rgba[i + 1] == 60 * y);
            CHECK(image->rgba[i + 2] == 255 - 10 * x * y);
            CHECK(image->rgba[i + 3] == 255);
        }
    }
}

// Puts each chunk's checksum right, so that damage inside it reaches the reader.
void repair_checksums(std::string& png) {
    const auto byte = [&png](std::size_t i) { return static_cast<std::uint8_t>(png[i]); };
    for (std::size_t at = 8; at + 12 <= png.size();) {
        std::size_t length = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            length = length * 256 + byte(at + i);
        }
        if (length > png.size() - at - 12) {
            return;
        }
        std::uint32_t sum = 0xFFFFFFFFU;
        for (std::size_t i = at + 4; i < at + 8 + length; ++i) {
            sum ^= byte(i);
            for (int bit = 0; bit < 8; ++bit) {
                sum = (sum >> 1U) ^ ((sum & 1U) != 0 ? 0xEDB88320U : 0U);
            }
        }
        for (std::size_t i = 0; i < 4; ++i) {
            png[at + 8 + length + i] = static_cast<char>((~sum >> (24 - 8 * i)) & 0xFFU);
        }
        at += 12 + length;
    }
}

TEST_CASE("NFR-QUAL-05: 10,000 mutated PNGs never crash the reader") {
    // M5 criterion C21 for images.
    std::vector<std::string> seeds;
    for (const auto& [width, height, opaque] :
         {std::tuple{9U, 5U, false}, std::tuple{31U, 40U, true}, std::tuple{1U, 1U, true}}) {
        const std::vector<std::uint8_t> png =
            fuail::io::encode_png(width, height, noise(width, height, opaque).rgba);
        seeds.emplace_back(png.begin(), png.end());
    }
    fuail::fuzz::Mutator mutator(20261225);
    int accepted = 0;
    for (int i = 0; i < 10000; ++i) {
        std::string png = mutator.next(seeds);
        if (i % 4 != 0) {
            repair_checksums(png);
        }
        const std::vector<std::uint8_t> bytes(png.begin(), png.end());
        if (const std::optional<Image> image = fuail::io::decode_png(bytes)) {
            ++accepted;
            CHECK(image->rgba.size() == std::size_t{4} * image->width * image->height);
        }
    }
    CHECK(accepted > 0);
    MESSAGE("accepted " << accepted << " of 10000 mutated files");
}

TEST_CASE("NFR-QUAL-05: a damaged or cut-off PNG is refused") {
    const Image image = noise(9, 5, false);
    const std::vector<std::uint8_t> png = fuail::io::encode_png(9, 5, image.rgba);
    for (std::size_t i = 0; i < png.size(); ++i) {
        std::vector<std::uint8_t> damaged = png;
        damaged[i] ^= 0x10U;
        CHECK_FALSE(fuail::io::decode_png(damaged).has_value());
        CHECK_FALSE(fuail::io::decode_png(std::span(png).first(i)).has_value());
    }
}

TEST_CASE("FR-VIS-02: half an image is the mean of its light") {
    // Black and white in equal parts look like 188, not 128, once blurred together.
    const Image checks{2, 2, {0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255}};
    CHECK(fuail::halved(checks, true) == Image{1, 1, {188, 188, 188, 255}});
    CHECK(fuail::halved(checks, false) == Image{1, 1, {128, 128, 128, 255}});
    CHECK(fuail::halved(noise(5, 1, true), true).width == 2);
    CHECK(fuail::halved(noise(5, 1, true), true).height == 1);
}
