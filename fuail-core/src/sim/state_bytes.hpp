// A solver's state as bytes (ISolver::saveState): plain values one after another, as they lie in
// memory. It is read back only by the program that wrote it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace fuail::sim::detail {

class StateWriter {
public:
    template <typename T>
    void put(std::span<const T> values) {
        static_assert(std::is_trivially_copyable_v<T>);
        const std::size_t at = bytes_.size();
        bytes_.resize(at + values.size_bytes());
        if (!values.empty()) {
            std::memcpy(bytes_.data() + at, values.data(), values.size_bytes());
        }
    }
    template <typename T>
    void put(const std::vector<T>& values) {
        put(std::span<const T>(values));
    }
    template <typename T>
    void put_one(const T& value) {
        put(std::span<const T>(&value, 1));
    }
    [[nodiscard]] std::vector<std::uint8_t> take() { return std::move(bytes_); }

private:
    std::vector<std::uint8_t> bytes_;
};

class StateReader {
public:
    // Throws std::invalid_argument unless the state has exactly `size` bytes, so that what is
    // read into is not half changed.
    StateReader(std::span<const std::uint8_t> bytes, std::size_t size) : bytes_(bytes) {
        if (bytes.size() != size) {
            throw std::invalid_argument("sim: the saved state does not fit this garment");
        }
    }
    // Fills `values` at its present size.
    template <typename T>
    void get(std::vector<T>& values) {
        read(values.data(), values.size() * sizeof(T));
    }
    template <typename T>
    void get_one(T& value) {
        read(&value, sizeof(T));
    }

private:
    void read(void* to, std::size_t size) {
        if (size > 0) {
            std::memcpy(to, bytes_.data() + at_, size);
        }
        at_ += size;
    }

    std::span<const std::uint8_t> bytes_;
    std::size_t at_ = 0;
};

} // namespace fuail::sim::detail
