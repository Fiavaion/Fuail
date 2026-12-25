#include <fuail/core/machine_config.hpp>
#include <fuail/core/paths.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <cstdlib>
#include <fstream>
#include <ios>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fuail {

namespace {

using nlohmann::json;
namespace fs = std::filesystem;

// A value of the wrong type or meaning, named by its place in the file.
struct Wrong : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string string_at(const json& object, const char* key, const std::string& name) {
    const auto it = object.find(key);
    if (it == object.end()) {
        return {};
    }
    if (!it->is_string()) {
        throw Wrong{name};
    }
    return it->get<std::string>();
}

bool flag_at(const json& object, const char* key, const std::string& name) {
    const auto it = object.find(key);
    if (it == object.end()) {
        return true;
    }
    if (!it->is_boolean()) {
        throw Wrong{name};
    }
    return it->get<bool>();
}

MachineConfig from_json(const json& root) {
    if (!root.is_object() || root.value("schema", json()) != json(1)) {
        throw Wrong{"schema"};
    }
    MachineConfig out;
    out.shared_library = string_at(root, "shared_library", "shared_library");
    out.ffmpeg = string_at(root, "ffmpeg", "ffmpeg");
    if (root.contains("language")) {
        out.language = i18n::parse_language(string_at(root, "language", "language"));
        if (!out.language) {
            throw Wrong{"language"};
        }
    }
    out.update_notices = flag_at(root, "update_notices", "update_notices");
    if (const auto it = root.find("ai"); it != root.end()) {
        if (!it->is_object()) {
            throw Wrong{"ai"};
        }
        AiEndpoint ai{.url = string_at(*it, "url", "ai.url"),
                      .model = string_at(*it, "model", "ai.model"),
                      .ask_first = flag_at(*it, "ask_first", "ai.ask_first")};
        while (ai.url.ends_with('/')) {
            ai.url.pop_back();
        }
        const std::string_view url = ai.url;
        const bool http = (url.starts_with("http://") && url.size() > 7) ||
                          (url.starts_with("https://") && url.size() > 8);
        if (!http || url.find_first_of(" \t\r\n\"<>") != std::string_view::npos) {
            throw Wrong{"ai.url"};
        }
        if (ai.model.empty()) {
            throw Wrong{"ai.model"};
        }
        out.ai = std::move(ai);
    }
    return out;
}

fs::path machine_folder() {
#ifdef _WIN32
    std::array<wchar_t, 32768> buffer{};
    const DWORD length =
        GetEnvironmentVariableW(L"ProgramData", buffer.data(), static_cast<DWORD>(buffer.size()));
    return length == 0 || length >= buffer.size() ? fs::path() : fs::path(buffer.data()) / "Fuail";
#elif defined(__APPLE__)
    return "/Library/Application Support/Fuail";
#else
    return "/etc/fuail";
#endif
}

} // namespace

std::optional<MachineConfig> parse_machine_config(std::string_view text, Message& error) {
    try {
        // Comments are allowed: a technician can note what a value is for.
        return from_json(json::parse(text, nullptr, true, true));
    } catch (const Wrong& wrong) {
        error = {"config.error.value", {{"key", wrong.what()}}};
    } catch (const json::exception&) {
        error = {"config.error.json", {}};
    }
    return std::nullopt;
}

std::optional<fs::path> find_machine_config(const fs::path& program_folder) {
    for (const fs::path& folder : {program_folder, machine_folder()}) {
        std::error_code error;
        if (fs::path file = folder / "machine.json";
            !folder.empty() && fs::is_regular_file(file, error)) {
            return file;
        }
    }
    return std::nullopt;
}

MachineConfig read_machine_config(const std::optional<fs::path>& file, Message& error) {
    if (!file) {
        return {};
    }
    std::ifstream in(*file, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in.is_open() || in.bad()) {
        error = {"config.error.read", {{"path", path_text(*file)}}};
        return {};
    }
    Message why;
    if (std::optional<MachineConfig> read = parse_machine_config(text, why)) {
        return *std::move(read);
    }
    why.args.push_back({"path", path_text(*file)});
    error = std::move(why);
    return {};
}

} // namespace fuail
