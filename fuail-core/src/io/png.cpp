#include "png.hpp"

#include <fuail/core/image.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <miniz.h>
#include <string_view>

namespace fuail::io::png {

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

std::vector<std::uint8_t> encode(const Header& header, std::span<const std::uint8_t> rows) {
    const std::size_t stride = header.stride();
    // Each row holds its differences from the row above (filter 2), which smooth images pack well.
    std::vector<std::uint8_t> raw;
    raw.reserve((stride + 1) * header.height);
    for (std::size_t r = 0; r < header.height; ++r) {
        raw.push_back(2);
        for (std::size_t k = 0; k < stride; ++k) {
            const std::uint8_t above = r > 0 ? rows[(r - 1) * stride + k] : std::uint8_t{0};
            raw.push_back(static_cast<std::uint8_t>(rows[r * stride + k] - above));
        }
    }
    mz_ulong packed_size = mz_compressBound(static_cast<mz_ulong>(raw.size()));
    std::vector<std::uint8_t> packed(packed_size);
    // Cannot fail: the buffer has the bound's size.
    mz_compress(packed.data(), &packed_size, raw.data(), static_cast<mz_ulong>(raw.size()));
    packed.resize(packed_size);

    std::vector<std::uint8_t> out(signature.begin(), signature.end());
    std::vector<std::uint8_t> head;
    put32(head, header.width);
    put32(head, header.height);
    head.insert(head.end(), {header.depth, header.colour, 0, 0, 0}); // deflate, not interlaced
    put_chunk(out, "IHDR", head);
    put_chunk(out, "IDAT", packed);
    put_chunk(out, "IEND", {});
    return out;
}

std::optional<Decoded> decode(std::span<const std::uint8_t> bytes, std::uint32_t max_side,
                              std::uint8_t depth, std::span<const std::uint8_t> colours) {
    if (bytes.size() < signature.size() ||
        !std::equal(signature.begin(), signature.end(), bytes.begin())) {
        return std::nullopt;
    }
    bytes = bytes.subspan(signature.size());
    Decoded out;
    Header& header = out.header;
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
        if ((header.width == 0) != (type == "IHDR")) {
            return std::nullopt; // the header comes first, once
        }
        if (type == "IHDR") {
            if (length != 13 || data[8] != depth ||
                std::ranges::find(colours, data[9]) == colours.end() || data[10] != 0 ||
                data[11] != 0 || data[12] != 0) {
                return std::nullopt;
            }
            header = {get32(data), get32(data.subspan(4)), depth, data[9]};
            if (header.width < 1 || header.width > max_side || header.height < 1 ||
                header.height > max_side) {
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
    const std::size_t stride = header.stride();
    const std::size_t size = (stride + 1) * header.height;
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
    out.rows.resize(stride * header.height);
    const std::size_t pixel = header.pixel_bytes();
    const std::vector<std::uint8_t> zeros(stride, 0);
    std::span<const std::uint8_t> above = zeros;
    for (std::size_t r = 0; r < header.height; ++r) {
        const std::uint8_t filter = raw[r * (stride + 1)];
        if (filter > 4) {
            return std::nullopt;
        }
        const std::span<const std::uint8_t> packed_row =
            std::span(raw).subspan(r * (stride + 1) + 1, stride);
        const std::span<std::uint8_t> row = std::span(out.rows).subspan(r * stride, stride);
        for (std::size_t k = 0; k < stride; ++k) {
            const int left = k >= pixel ? row[k - pixel] : 0;
            const int up = above[k];
            const int corner = k >= pixel ? above[k - pixel] : 0;
            const std::array<int, 5> guess{0, left, up, (left + up) / 2, paeth(left, up, corner)};
            row[k] = static_cast<std::uint8_t>(packed_row[k] + guess[filter]);
        }
        above = row;
    }
    return out;
}

} // namespace fuail::io::png

namespace fuail::io {

std::optional<ImageSize> png_size(std::span<const std::uint8_t> bytes) {
    // The signature, then the header chunk: its length, "IHDR", the width and the height.
    if (bytes.size() < 24 ||
        !std::equal(png::signature.begin(), png::signature.end(), bytes.begin())) {
        return std::nullopt;
    }
    const ImageSize size{png::get32(bytes.subspan(16)), png::get32(bytes.subspan(20))};
    return size.width > 0 && size.height > 0 ? std::optional(size) : std::nullopt;
}

} // namespace fuail::io
