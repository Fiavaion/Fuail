// What a technician sets for everyone on a machine (FR-APP-04): one JSON file that users can only
// read, described in docs/formats/settings.md. Nothing here writes it.
#pragma once

#include <fuail/core/i18n.hpp>
#include <fuail/core/message.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace fuail {

// The language model behind the fit tutor (D23): an OpenAI-compatible server. The only address the
// program ever connects to (D16), and only when it is named here.
struct AiEndpoint {
    std::string url;   // http:// or https://, up to and including /v1
    std::string model; // the name the server knows it by
    // Ask students what they think before giving a reading of the fit.
    bool ask_first = true;

    friend bool operator==(const AiEndpoint&, const AiEndpoint&) = default;
};

struct MachineConfig {
    // A folder with the subfolders below. May be a read-only network share (NFR-PLAT-05).
    std::string shared_library{};
    std::string ffmpeg{};                     // its full path (D18)
    std::optional<i18n::Language> language{}; // for users who have not chosen one
    bool update_notices = true;               // say in About where new versions are announced
    std::optional<AiEndpoint> ai{};           // none: no AI features and no connection at all

    friend bool operator==(const MachineConfig&, const MachineConfig&) = default;
};

// The shared library's subfolders.
inline constexpr std::string_view shared_fabrics = "fabrics"; // .fufab
inline constexpr std::string_view shared_bodies = "bodies";   // body presets and size charts
inline constexpr std::string_view shared_motion = "motion";   // recordings and bone mappings

// Reads the file's text. On failure returns nullopt and sets `error`.
[[nodiscard]] std::optional<MachineConfig> parse_machine_config(std::string_view json,
                                                                Message& error);

// Where it is looked for: beside the program, for a portable copy, then in the machine's own
// folder for all users. The first that exists counts.
[[nodiscard]] std::optional<std::filesystem::path>
find_machine_config(const std::filesystem::path& program_folder);

// A missing file is an empty config; one that cannot be read or understood sets `error`.
[[nodiscard]] MachineConfig read_machine_config(const std::optional<std::filesystem::path>& file,
                                                Message& error);

} // namespace fuail
