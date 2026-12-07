// Edit commands, the command registry and unlimited undo (ADR 0002, FR-PAT-02, FR-PAT-11,
// FR-APP-10). Every edit is a named command with a JSON object of arguments. The registry checks
// the arguments against the command's schema, fills in UUIDs for new objects, runs the command on
// a copy of the project and commits the copy only if it still validates.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::pattern {

struct CommandInfo {
    std::string name;
    // A JSON Schema (draft 2020-12) object describing the command's arguments.
    std::string schema_json;
};

// Every registered command, sorted by name.
[[nodiscard]] std::vector<CommandInfo> list_commands();

// A command as it was run: its name and its arguments with every new UUID filled in, as JSON
// text. Running the same entries on the same project gives the same result, byte for byte.
struct CommandRecord {
    std::string name;
    std::string args_json;

    friend bool operator==(const CommandRecord&, const CommandRecord&) = default;
};

// A project with its edit history.
class Document {
public:
    Document() = default;
    // `project` must pass validate().
    explicit Document(Project project, UuidSource ids = UuidSource{});

    [[nodiscard]] const Project& project() const { return project_; }

    // Runs a command. On failure returns the reason and leaves the project and history unchanged.
    // A successful command discards anything that could have been redone.
    std::optional<Message> run(std::string_view name, std::string_view args_json);

    [[nodiscard]] bool can_undo() const { return position_ > 0; }
    [[nodiscard]] bool can_redo() const { return position_ < history_.size(); }
    // Each returns false, changing nothing, when there is nothing to undo or redo.
    bool undo();
    bool redo();

    // Commands run so far, oldest first; the first undo_count() of them are in effect.
    [[nodiscard]] std::vector<CommandRecord> history() const;
    [[nodiscard]] std::size_t undo_count() const { return position_; }

private:
    // The project after each command; the project before command k is entry k - 1's, or base_
    // (ADR 0002: undo restores a snapshot).
    struct Entry {
        CommandRecord record;
        Project after;
    };

    Project base_;
    Project project_;
    UuidSource ids_;
    std::vector<Entry> history_;
    std::size_t position_ = 0;
};

} // namespace fuail::pattern
