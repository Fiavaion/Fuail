#include "shader_cache.hpp"

#include <fuail/render/gpu.hpp>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <format>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace fuail::render {

namespace {

// FNV-1a.
std::uint64_t hash(std::span<const std::uint8_t> bytes) {
    std::uint64_t h = 0xcbf29ce484222325U;
    for (const std::uint8_t b : bytes) {
        h = (h ^ b) * 0x100000001b3U;
    }
    return h;
}

std::filesystem::path entry_name(std::span<const std::uint8_t> key) {
    return std::format("{:016x}.shader", hash(key));
}

// A file: these, then the key, then the value.
struct Header {
    std::uint64_t key_size = 0;
    std::uint64_t value_size = 0;
    std::uint64_t value_hash = 0;
};

} // namespace

std::size_t ShaderCache::load(std::span<const std::uint8_t> key,
                              std::span<std::uint8_t> value) const {
    const std::filesystem::path path = folder_ / entry_name(key);
    std::error_code gone;
    const std::uintmax_t size = std::filesystem::file_size(path, gone);
    std::ifstream in(path, std::ios::binary);
    Header header;
    if (gone || !in.read(reinterpret_cast<char*>(&header), sizeof(header)) ||
        header.key_size != key.size() || size < sizeof(header) + key.size() ||
        header.value_size != size - sizeof(header) - key.size()) {
        return 0;
    }
    std::vector<std::uint8_t> rest(static_cast<std::size_t>(size) - sizeof(header));
    if (!in.read(reinterpret_cast<char*>(rest.data()), static_cast<std::streamsize>(rest.size())) ||
        !std::equal(key.begin(), key.end(), rest.begin())) {
        return 0;
    }
    const std::span<const std::uint8_t> stored = std::span(rest).subspan(key.size());
    if (hash(stored) != header.value_hash) {
        return 0;
    }
    if (!value.empty()) {
        if (value.size() < stored.size()) {
            return 0; // another process has replaced it since its size was read
        }
        std::copy(stored.begin(), stored.end(), value.begin());
    }
    return stored.size();
}

void ShaderCache::store(std::span<const std::uint8_t> key,
                        std::span<const std::uint8_t> value) const {
    std::error_code error;
    std::filesystem::create_directories(folder_, error);
    // Written beside its place and moved there whole, under a name no other writer uses.
    static std::atomic<unsigned> count = 0;
#ifdef _WIN32
    const unsigned long process = GetCurrentProcessId();
#else
    const long process = getpid();
#endif
    const std::filesystem::path path = folder_ / entry_name(key);
    std::filesystem::path part = path;
    part += std::format(".{}-{}", process, count++);
    {
        std::ofstream out(part, std::ios::binary);
        const Header header{key.size(), value.size(), hash(value)};
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));
        out.write(reinterpret_cast<const char*>(key.data()),
                  static_cast<std::streamsize>(key.size()));
        out.write(reinterpret_cast<const char*>(value.data()),
                  static_cast<std::streamsize>(value.size()));
        out.close();
        if (!out) {
            std::filesystem::remove(part, error);
            return;
        }
    }
    std::filesystem::rename(part, path, error);
    if (error) {
        std::filesystem::remove(part, error);
    }
}

std::filesystem::path user_shader_cache() {
#ifdef _WIN32
    std::array<wchar_t, 32768> buffer{};
    const DWORD length =
        GetEnvironmentVariableW(L"LOCALAPPDATA", buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return {};
    }
    return std::filesystem::path(buffer.data()) / "fuail" / "shaders";
#else
    const char* home = std::getenv("HOME");
    if (home == nullptr || *home == '\0') {
        return {};
    }
#ifdef __APPLE__
    return std::filesystem::path(home) / "Library" / "Caches" / "fuail" / "shaders";
#else
    return std::filesystem::path(home) / ".cache" / "fuail" / "shaders";
#endif
#endif
}

} // namespace fuail::render
