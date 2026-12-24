// The .fuail project container (D13, FR-APP-01): a zip holding project.json and the files it
// refers to, such as background images (FR-IMP-07) and a body mesh (FR-SIM-03). Format:
// docs/formats/project.md.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::pattern {

// Limits that keep a damaged or hostile file from exhausting memory.
inline constexpr std::size_t container_max_entries = 4096;
inline constexpr std::uint64_t container_max_entry_bytes = 256ULL << 20U; // 256 MiB
inline constexpr std::uint64_t container_max_total_bytes = 1ULL << 30U;   // 1 GiB

struct ProjectFile {
    Project project;
    // Other entries of the container by name, such as "images/front.png". The painted maps'
    // images are not among them: the project holds their texels.
    std::map<std::string, std::vector<std::uint8_t>> files;

    friend bool operator==(const ProjectFile&, const ProjectFile&) = default;
};

// Whether `name` may be used for an entry: a relative path of 1 to 255 bytes, segments split by
// '/', none of them empty, "." or "..", and no backslash, colon or control character.
[[nodiscard]] bool valid_entry_name(std::string_view name);

// The container's bytes: project.json first, then the files in name order, every entry with
// the same zero timestamp, so the same project always gives the same bytes. Fails (nullopt and
// `error`) if the project does not validate, a name is invalid, a background or the body refers
// to a file that is not included, or a limit is exceeded.
[[nodiscard]] std::optional<std::vector<std::uint8_t>> write_container(const ProjectFile& file,
                                                                       Message& error);

// Reads a container. Never throws; on any problem returns nullopt and sets `error`.
[[nodiscard]] std::optional<ProjectFile> read_container(std::span<const std::uint8_t> bytes,
                                                        Message& error);

} // namespace fuail::pattern
