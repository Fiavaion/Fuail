#include "settings.hpp"

#include "project_file.hpp"

#include <fuail/core/paths.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fuail::app::editor {

namespace {

using nlohmann::json;
namespace fs = std::filesystem;

constexpr std::array<LayoutInfo, 6> layout_list{{
    {Layout::pattern, "pattern", "app.layout.pattern"},
    {Layout::sew, "sew", "app.layout.sew"},
    {Layout::drape, "drape", "app.layout.drape"},
    {Layout::fabric, "fabric", "app.layout.fabric"},
    {Layout::motion, "motion", "app.layout.motion"},
    {Layout::present, "present", "app.layout.present"},
}};

constexpr std::array<std::pair<Unit, const char*>, 3> units{
    {{Unit::mm, "mm"}, {Unit::cm, "cm"}, {Unit::inch, "inch"}}};
constexpr std::array<std::pair<Navigation, const char*>, 2> navigations{
    {{Navigation::blender, "blender"}, {Navigation::maya, "maya"}}};
constexpr std::array<std::pair<Theme, const char*>, 2> themes{
    {{Theme::dark, "dark"}, {Theme::high_contrast, "high_contrast"}}};

template <typename E, std::size_t N>
const char* name_of(const std::array<std::pair<E, const char*>, N>& names, E value) {
    return std::ranges::find(names, value, &std::pair<E, const char*>::first)->second;
}

std::string string_of(const json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

template <typename E, std::size_t N>
void read_name(const json& object, const char* key,
               const std::array<std::pair<E, const char*>, N>& names, E& value) {
    const std::string name = string_of(object, key);
    for (const auto& [e, text] : names) {
        if (name == text) {
            value = e;
        }
    }
}

void read_flag(const json& object, const char* key, bool& value) {
    if (const auto it = object.find(key); it != object.end() && it->is_boolean()) {
        value = it->get<bool>();
    }
}

} // namespace

std::span<const LayoutInfo> layouts() {
    return layout_list;
}

std::string settings_json(const Settings& s) {
    json root{{"schema", 1},
              {"ui_scale", s.ui_scale},
              {"theme", name_of(themes, s.theme)},
              {"units", name_of(units, s.unit)},
              {"navigation", name_of(navigations, s.navigation)},
              {"snap",
               {{"points", s.snap.points},
                {"edges", s.snap.edges},
                {"grid", s.snap.grid},
                {"angle", s.snap.angle},
                {"grid_mm", s.snap.grid_mm}}},
              {"keys", json::object()},
              {"layout", std::ranges::find(layout_list, s.layout, &LayoutInfo::layout)->id},
              {"arrangements", s.arrangements}};
    if (s.language) {
        root["language"] = *s.language == i18n::Language::ga ? "ga" : "en";
    }
    for (const auto& [id, chord] : s.keys.changed()) {
        root["keys"][id] = chord_text(chord);
    }
    return root.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

Settings parse_settings(std::string_view text) {
    Settings out;
    const json root = json::parse(text, nullptr, false);
    if (!root.is_object()) {
        return out;
    }
    out.language = i18n::parse_language(string_of(root, "language"));
    if (const auto it = root.find("ui_scale"); it != root.end() && it->is_number()) {
        if (const double scale = it->get<double>();
            scale >= min_ui_scale && scale <= max_ui_scale) {
            out.ui_scale = scale;
        }
    }
    read_name(root, "theme", themes, out.theme);
    read_name(root, "units", units, out.unit);
    read_name(root, "navigation", navigations, out.navigation);
    if (const auto it = root.find("snap"); it != root.end() && it->is_object()) {
        read_flag(*it, "points", out.snap.points);
        read_flag(*it, "edges", out.snap.edges);
        read_flag(*it, "grid", out.snap.grid);
        read_flag(*it, "angle", out.snap.angle);
        if (const auto grid = it->find("grid_mm"); grid != it->end() && grid->is_number()) {
            if (const double mm = grid->get<double>(); mm >= 0.1 && mm <= 1000.0) {
                out.snap.grid_mm = mm;
            }
        }
    }
    if (const auto keys = root.find("keys"); keys != root.end() && keys->is_object()) {
        // First every changed action without a key: two that have swapped theirs do not clash.
        std::vector<std::pair<std::string, Chord>> wanted;
        for (const Action& action : actions()) {
            const auto it = keys->find(action.id);
            if (it == keys->end() || !it->is_string()) {
                continue;
            }
            if (std::optional<Chord> chord = parse_chord(it->get<std::string>())) {
                out.keys.set(action.id, {});
                wanted.emplace_back(action.id, *std::move(chord));
            }
        }
        for (const auto& [id, chord] : wanted) {
            if (!out.keys.set(id, chord)) { // taken
                out.keys.set(id, std::ranges::find(actions(), id, &Action::id)->standard);
            }
        }
    }
    const std::string layout = string_of(root, "layout");
    const auto arrangements = root.find("arrangements");
    for (const LayoutInfo& info : layout_list) {
        if (layout == info.id) {
            out.layout = info.layout;
        }
        if (arrangements != root.end() && arrangements->is_object()) {
            if (std::string kept = string_of(*arrangements, info.id); !kept.empty()) {
                out.arrangements.emplace(info.id, std::move(kept));
            }
        }
    }
    return out;
}

fs::path user_folder() {
#ifdef _WIN32
    std::array<wchar_t, 32768> buffer{};
    const DWORD length =
        GetEnvironmentVariableW(L"APPDATA", buffer.data(), static_cast<DWORD>(buffer.size()));
    return length == 0 || length >= buffer.size() ? fs::path() : fs::path(buffer.data()) / "Fuail";
#else
    const char* home = std::getenv("HOME");
    if (home == nullptr || *home == '\0') {
        return {};
    }
#ifdef __APPLE__
    return fs::path(home) / "Library" / "Application Support" / "Fuail";
#else
    return fs::path(home) / ".config" / "fuail";
#endif
#endif
}

Settings read_settings(const fs::path& folder) {
    return parse_settings(read_file(path_text(folder / "settings.json")).value_or(""));
}

std::optional<Message> write_settings(const fs::path& folder, const Settings& settings) {
    std::error_code error;
    fs::create_directories(folder, error);
    const fs::path file = folder / "settings.json";
    fs::path part = file;
    part += ".partial";
    if (const std::optional<Message> failed =
            write_file(path_text(part), settings_json(settings))) {
        fs::remove(part, error);
        return Message{"app.file.error.write", {{"path", path_text(file)}}};
    }
    fs::rename(part, file, error);
    if (error) {
        fs::remove(part, error);
        return Message{"app.file.error.write", {{"path", path_text(file)}}};
    }
    return std::nullopt;
}

} // namespace fuail::app::editor
