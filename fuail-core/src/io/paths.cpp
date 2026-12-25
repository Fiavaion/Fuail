#include <fuail/core/paths.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <system_error>
#include <vector>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#ifdef _WIN32
#include <windows.h>
// After windows.h, which it needs.
#include <shellapi.h>
#endif

namespace fuail {

std::filesystem::path to_path(const std::string& utf8) {
    return {std::u8string(utf8.begin(), utf8.end())};
}

#ifdef _WIN32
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

} // namespace

// Windows paths are UTF-16: decode by hand so a lone surrogate becomes U+FFFD instead of an
// exception.
std::string path_text(const std::filesystem::path& path) {
    constexpr std::uint32_t replacement = 0xFFFDU;
    const std::wstring& units = path.native();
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
}

std::vector<std::string> utf8_arguments(const wchar_t* command_line) {
    std::vector<std::string> out;
    int count = 0;
    LPWSTR* wide = CommandLineToArgvW(command_line, &count);
    for (int i = 1; wide != nullptr && i < count; ++i) {
        out.push_back(path_text(std::filesystem::path(wide[i])));
    }
    LocalFree(static_cast<HLOCAL>(wide));
    return out;
}

std::vector<std::string> utf8_arguments(int /*argc*/, const char* const* /*argv*/) {
    return utf8_arguments(GetCommandLineW());
}

std::filesystem::path program_folder() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return std::filesystem::path(path).parent_path();
}
#else
// Elsewhere paths are bytes, shown as they are.
std::string path_text(const std::filesystem::path& path) {
    return path.native();
}

std::vector<std::string> utf8_arguments(int argc, const char* const* argv) {
    std::vector<std::string> out;
    for (int i = 1; i < argc; ++i) {
        out.emplace_back(argv[i]);
    }
    return out;
}

std::filesystem::path program_folder() {
#ifdef __APPLE__
    std::array<char, 4096> buffer{};
    auto size = static_cast<std::uint32_t>(buffer.size());
    return _NSGetExecutablePath(buffer.data(), &size) == 0
               ? std::filesystem::path(buffer.data()).parent_path()
               : std::filesystem::path();
#else
    std::error_code error;
    return std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
#endif
}
#endif

} // namespace fuail
