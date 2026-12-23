// The PNG images of property maps (D13, FR-PNT-03): 16-bit greyscale only. Written by hand because
// miniz writes 8-bit PNG only, and stb_image is not meant for files from strangers.
#include <fuail/core/property_maps.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <miniz.h>

namespace fuail::fabric {

using pattern::Texels;

namespace {

constexpr std::array<std::uint8_t, 8> signature{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};

void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>(v >> static_cast<unsigned>(shift)));
    }
}

std::uint32_t get32(std::span<const std::uint8_t> b) {
    return (std::uint32_t{b[0]} << 24U) | (std::uint32_t{b[1]} << 16U) |
           (std::uint32_t{b[2]} << 8U) | b[3];
}

std::uint32_t crc(std::span<const std::uint8_t> type_and_data) {
    return static_cast<std::uint32_t>(
        mz_crc32(MZ_CRC32_INIT, type_and_data.data(), type_and_data.size()));
}

void put_chunk(std::vector<std::uint8_t>& out, std::string_view type,
               std::span<const std::uint8_t> data) {
    put32(out, static_cast<std::uint32_t>(data.size()));
    const std::size_t start = out.size();
    out.insert(out.end(), type.begin(), type.end());
    out.insert(out.end(), data.begin(), data.end());
    put32(out, crc(std::span(out).subspan(start)));
}

int paeth(int a, int b, int c) {
    const int p = a + b - c;
    const int pa = std::abs(p - a);
    const int pb = std::abs(p - b);
    const int pc = std::abs(p - c);
    return pa <= pb && pa <= pc ? a : (pb <= pc ? b : c);
}

} // namespace

std::vector<std::uint8_t> encode_png16(const Texels& texels) {
    const std::size_t stride = std::size_t{texels.width} * 2;
    // Each row holds its differences from the row above (filter 2), which smooth maps pack well.
    std::vector<std::uint8_t> raw;
    raw.reserve((stride + 1) * texels.height);
    std::vector<std::uint8_t> above(stride, 0);
    std::vector<std::uint8_t> row(stride, 0);
    for (std::uint32_t r = 0; r < texels.height; ++r) {
        const std::size_t first = std::size_t{texels.height - 1 - r} * texels.width;
        raw.push_back(2);
        for (std::uint32_t i = 0; i < texels.width; ++i) {
            const std::uint16_t v = texels.values[first + i];
            row[2 * std::size_t{i}] = static_cast<std::uint8_t>(v >> 8U);
            row[2 * std::size_t{i} + 1] = static_cast<std::uint8_t>(v & 0xffU);
        }
        for (std::size_t k = 0; k < stride; ++k) {
            raw.push_back(static_cast<std::uint8_t>(row[k] - above[k]));
        }
        std::swap(row, above);
    }
    mz_ulong packed_size = mz_compressBound(static_cast<mz_ulong>(raw.size()));
    std::vector<std::uint8_t> packed(packed_size);
    // Cannot fail: the buffer has the bound's size.
    mz_compress(packed.data(), &packed_size, raw.data(), static_cast<mz_ulong>(raw.size()));
    packed.resize(packed_size);

    std::vector<std::uint8_t> out(signature.begin(), signature.end());
    std::vector<std::uint8_t> header;
    put32(header, texels.width);
    put32(header, texels.height);
    header.insert(header.end(),
                  {16, 0, 0, 0, 0}); // depth, greyscale, deflate, filters, no interlace
    put_chunk(out, "IHDR", header);
    put_chunk(out, "IDAT", packed);
    put_chunk(out, "IEND", {});
    return out;
}

std::optional<Texels> decode_png16(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < signature.size() ||
        !std::equal(signature.begin(), signature.end(), bytes.begin())) {
        return std::nullopt;
    }
    bytes = bytes.subspan(signature.size());
    Texels out;
    std::vector<std::uint8_t> packed;
    bool ended = false;
    while (!ended) {
        if (bytes.size() < 12) {
            return std::nullopt;
        }
        const std::size_t length = get32(bytes);
        if (length > bytes.size() - 12 ||
            crc(bytes.subspan(4, length + 4)) != get32(bytes.subspan(8 + length))) {
            return std::nullopt;
        }
        const std::string_view type(reinterpret_cast<const char*>(bytes.data()) + 4, 4);
        const std::span<const std::uint8_t> data = bytes.subspan(8, length);
        if ((out.width == 0) != (type == "IHDR")) {
            return std::nullopt; // the header comes first, once
        }
        if (type == "IHDR") {
            constexpr std::array<std::uint8_t, 5> grey16{16, 0, 0, 0, 0};
            if (length != 13 || !std::equal(grey16.begin(), grey16.end(), data.begin() + 8)) {
                return std::nullopt;
            }
            out.width = get32(data);
            out.height = get32(data.subspan(4));
            if (out.width < 1 || out.width > pattern::max_map_side || out.height < 1 ||
                out.height > pattern::max_map_side) {
                return std::nullopt;
            }
        } else if (type == "IDAT") {
            packed.insert(packed.end(), data.begin(), data.end());
        } else if (type == "IEND") {
            ended = true;
        } else if (type[0] >= 'A' && type[0] <= 'Z') {
            return std::nullopt; // a critical chunk this reader does not know
        }
        bytes = bytes.subspan(12 + length);
    }
    const std::size_t stride = std::size_t{out.width} * 2;
    const std::size_t size = (stride + 1) * out.height;
    // Deflate packs at most about 1032 to 1, so a larger claim is refused before allocating it.
    if (size / 1032 > packed.size()) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> raw(size);
    auto raw_size = static_cast<mz_ulong>(size);
    if (mz_uncompress(raw.data(), &raw_size, packed.data(), static_cast<mz_ulong>(packed.size())) !=
            MZ_OK ||
        raw_size != size) {
        return std::nullopt;
    }
    out.values.resize(std::size_t{out.width} * out.height);
    const std::vector<std::uint8_t> zeros(stride, 0);
    std::span<const std::uint8_t> above = zeros;
    for (std::uint32_t r = 0; r < out.height; ++r) {
        const std::uint8_t filter = raw[r * (stride + 1)];
        if (filter > 4) {
            return std::nullopt;
        }
        const std::span<std::uint8_t> row = std::span(raw).subspan(r * (stride + 1) + 1, stride);
        for (std::size_t k = 0; k < stride; ++k) {
            const int left = k >= 2 ? row[k - 2] : 0;
            const int up = above[k];
            const int corner = k >= 2 ? above[k - 2] : 0;
            const std::array<int, 5> guess{0, left, up, (left + up) / 2, paeth(left, up, corner)};
            row[k] = static_cast<std::uint8_t>(row[k] + guess[filter]);
        }
        above = row;
        const std::size_t first = std::size_t{out.height - 1 - r} * out.width;
        for (std::uint32_t i = 0; i < out.width; ++i) {
            const unsigned v =
                (unsigned{row[2 * std::size_t{i}]} << 8U) | row[2 * std::size_t{i} + 1];
            out.values[first + i] = static_cast<std::uint16_t>(std::max(v, 1U));
        }
    }
    return out;
}

} // namespace fuail::fabric
