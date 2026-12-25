#include "project_file.hpp"

#include <fuail/core/paths.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace fuail::app::editor {

namespace {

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

std::optional<std::string> read_file(const std::string& path) {
    const std::ifstream in(to_path(path), std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << in.rdbuf();
    if (in.bad()) {
        return std::nullopt;
    }
    return std::move(text).str();
}

std::optional<Message> write_file(const std::string& path, std::span<const char> bytes) {
    std::ofstream out(to_path(path), std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    return out.fail() ? std::optional(Message{"app.file.error.write", {{"path", path}}})
                      : std::nullopt;
}

} // namespace fuail::app::editor
