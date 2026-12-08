// Fabric files and library folders on disk (FR-FAB-06). Everything here only reads, so a library
// on a read-only network share works (NFR-PLAT-05).
#include <fuail/core/fabric.hpp>
#include <fuail/core/message.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace fuail::fabric {

namespace {

namespace fs = std::filesystem;

std::string utf8(const fs::path& path) {
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

Message problem(const char* key, const fs::path& path) {
    return Message{key, {{"path", utf8(path)}}};
}

bool is_fufab(const fs::path& path) {
    std::string extension = utf8(path.extension());
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension == ".fufab";
}

} // namespace

std::optional<Fabric> read_fufab(const fs::path& file, Message& error) {
    std::error_code ec;
    const std::uintmax_t size = fs::file_size(file, ec);
    if (ec) {
        error = problem("fabric.library.error.read", file);
        return std::nullopt;
    }
    if (size > max_fufab_bytes) {
        error = problem("fabric.library.error.too_large", file);
        return std::nullopt;
    }
    std::ifstream in(file, std::ios::binary);
    std::string text;
    if (in) {
        // At most one byte past the cap, in case the file grew since it was measured.
        text.resize(static_cast<std::size_t>(max_fufab_bytes) + 1);
        in.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(in.gcount()));
    }
    if (!in && !in.eof()) {
        error = problem("fabric.library.error.read", file);
        return std::nullopt;
    }
    if (text.size() > max_fufab_bytes) {
        error = problem("fabric.library.error.too_large", file);
        return std::nullopt;
    }
    return from_fufab(text, error);
}

std::optional<std::vector<LibraryEntry>> read_library(const fs::path& folder, Message& error) {
    std::error_code ec;
    const fs::file_status status = fs::status(folder, ec);
    if (status.type() == fs::file_type::not_found) {
        error = problem("fabric.library.error.missing", folder);
        return std::nullopt;
    }
    if (ec) {
        error = problem("fabric.library.error.unreadable", folder);
        return std::nullopt;
    }
    if (!fs::is_directory(status)) {
        error = problem("fabric.library.error.not_folder", folder);
        return std::nullopt;
    }
    std::vector<fs::path> files;
    fs::directory_iterator it(folder, ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code type_error;
        if (is_fufab(it->path()) && it->is_regular_file(type_error)) {
            files.push_back(it->path());
        }
    }
    if (ec) {
        error = problem("fabric.library.error.unreadable", folder);
        return std::nullopt;
    }
    // By the UTF-8 bytes of the name, so the order is the same on every platform.
    std::sort(files.begin(), files.end(), [](const fs::path& a, const fs::path& b) {
        return a.filename().u8string() < b.filename().u8string();
    });
    std::vector<LibraryEntry> entries;
    entries.reserve(files.size());
    for (fs::path& file : files) {
        LibraryEntry entry;
        entry.fabric = read_fufab(file, entry.error);
        entry.path = std::move(file);
        entries.push_back(std::move(entry));
    }
    return entries;
}

} // namespace fuail::fabric
