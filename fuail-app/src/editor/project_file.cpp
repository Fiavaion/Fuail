#include "project_file.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace fuail::app::editor {

namespace {

// Paths arrive as UTF-8 on every platform.
std::filesystem::path to_path(const std::string& utf8) {
    return {std::u8string(utf8.begin(), utf8.end())};
}

Message with_path(const char* key, const std::string& path) {
    return Message{key, {{"path", path}}};
}

} // namespace

std::optional<pattern::ProjectFile> load_project_file(const std::string& path, Message& error) {
    std::ifstream in(to_path(path), std::ios::binary);
    if (!in) {
        error = with_path("app.file.error.read", path);
        return std::nullopt;
    }
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                          std::istreambuf_iterator<char>());
    if (in.bad()) {
        error = with_path("app.file.error.read", path);
        return std::nullopt;
    }
    return pattern::read_container(bytes, error);
}

bool save_project_file(const std::string& path, const pattern::ProjectFile& file, Message& error) {
    const std::optional<std::vector<std::uint8_t>> bytes = pattern::write_container(file, error);
    if (!bytes) {
        return false;
    }
    const std::filesystem::path target = to_path(path);
    std::filesystem::path partial = target;
    partial += ".partial";
    {
        std::ofstream out(partial, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes->data()),
                  static_cast<std::streamsize>(bytes->size()));
        if (!out.flush()) {
            std::error_code ignored;
            std::filesystem::remove(partial, ignored);
            error = with_path("app.file.error.write", path);
            return false;
        }
    }
    std::error_code failed;
    std::filesystem::rename(partial, target, failed);
    if (failed) {
        std::filesystem::remove(partial, failed);
        error = with_path("app.file.error.write", path);
        return false;
    }
    return true;
}

} // namespace fuail::app::editor
