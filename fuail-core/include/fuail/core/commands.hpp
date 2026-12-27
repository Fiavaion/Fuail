// Edit commands, the command registry and unlimited undo (ADR 0002, FR-PAT-02, FR-PAT-11,
// FR-APP-10). Every edit is a named command with a JSON object of arguments. The registry checks
// the arguments against the command's schema, fills in UUIDs for new objects, runs the command on
// a copy of the project and commits the copy only if it still validates.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <array>
#include <cstddef>
#include <map>
#include <memory>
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

// A project with its edit history. Undo has no step limit. The history keeps each piece once
// for as long as it is unchanged, so a step costs only the pieces it changed; if those copies
// pass `history_budget` bytes, the oldest steps are forgotten (never the latest), so a long
// session on very large pieces cannot exhaust memory.
class Document {
public:
    static constexpr std::size_t default_history_budget = std::size_t{512} << 20U; // 512 MiB

    Document() = default;
    // `project` must pass validate().
    explicit Document(Project project, UuidSource ids = UuidSource{},
                      std::size_t history_budget = default_history_budget);

    // A pointer or reference to something inside a list here (a piece, a seam, a fabric) stays
    // readable, with its old contents, through the next kept_projects changes: a panel can go on
    // drawing the piece it holds after one of its fields has changed it.
    static constexpr std::size_t kept_projects = 8;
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
    // A project as the history keeps it: pieces unchanged between snapshots are shared.
    struct Snapshot {
        std::vector<std::shared_ptr<const Piece>> pieces;
        std::vector<Background> backgrounds;
        std::vector<Seam> seams;
        std::vector<ProjectFabric> fabrics;
        std::map<Uuid, Uuid> assignments;
        std::vector<Pin> pins;
        std::vector<Tack> tacks;
        Scene scene;
        std::vector<Elastic> elastics;
        std::vector<PropertyMap> maps; // these share their texels
        std::vector<Interfacing> interfacing;
        std::vector<Print> prints;
        Movement motion;
    };
    // The project after each command; the project before command k is entry k - 1's, or base_
    // (ADR 0002: undo restores a snapshot).
    struct Entry {
        CommandRecord record;
        Snapshot after;
        std::size_t bytes = 0; // the pieces it holds that the one before did not, and the rest
    };

    // `project` as a snapshot sharing each piece unchanged since `previous`; adds the size of
    // the new copies to `added`.
    static Snapshot share(const Project& project, const Snapshot& previous, std::size_t& added);
    static Project restore(const Snapshot& snapshot);
    void replace_project(Project next);

    Snapshot base_;
    Project project_;
    std::array<Project, kept_projects> replaced_; // the latest ones, oldest overwritten first
    std::size_t next_replaced_ = 0;
    UuidSource ids_;
    std::vector<Entry> history_;
    std::size_t position_ = 0;
    std::size_t history_bytes_ = 0;
    std::size_t history_budget_ = default_history_budget;
};

} // namespace fuail::pattern
