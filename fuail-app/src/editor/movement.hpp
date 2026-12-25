// What the Walk panel shows of the project's movement (FR-MOT-01 to 04). The edits themselves are
// the editor's (editor.hpp), one command each.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/motion.hpp>
#include <fuail/core/pattern.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace fuail::app::editor {

// A recording as read from its file in the project.
struct RecordingFacts {
    std::vector<std::string> bones{}; // their names, in the file's order
    double seconds = 0.0;
};
[[nodiscard]] std::optional<RecordingFacts>
recording_facts(const pattern::Recording& recording,
                const std::map<std::string, std::vector<std::uint8_t>>& files);

// The parts that must have a bone and have none yet.
[[nodiscard]] std::vector<motion::Part> parts_missing(const pattern::Recording& recording,
                                                      const RecordingFacts& facts);

// Mapping files (.fubones). Problems as for the other files.
[[nodiscard]] std::optional<std::map<std::string, std::string>> read_bones(const std::string& path,
                                                                           Message& error);
[[nodiscard]] std::optional<Message> write_bones(const std::string& path,
                                                 const pattern::Recording& recording);

} // namespace fuail::app::editor
