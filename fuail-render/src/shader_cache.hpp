// Compiled shaders on disk, so that a machine compiles each of them once: the solver's take tens of
// seconds (docs/formats/simulation.md).
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>

namespace fuail::render {

// One file per entry, holding its key, so a clash of names is a miss, and a checksum, so a damaged
// file is too. Entries can be read and written from several threads and processes at once; a folder
// that cannot be written leaves the cache empty.
class ShaderCache {
public:
    explicit ShaderCache(std::filesystem::path folder) : folder_(std::move(folder)) {}

    // The size of the value stored for `key`, 0 when there is none; copies it to `value` when it
    // fits.
    std::size_t load(std::span<const std::uint8_t> key, std::span<std::uint8_t> value) const;
    void store(std::span<const std::uint8_t> key, std::span<const std::uint8_t> value) const;

private:
    std::filesystem::path folder_;
};

} // namespace fuail::render
