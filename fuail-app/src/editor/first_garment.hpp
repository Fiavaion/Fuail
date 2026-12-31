// The steps from a pattern to a garment on the body (FR-APP-08), and which of them the project has
// been taken through. No ImGui, so tests can walk it.
#pragma once

#include <fuail/core/pattern.hpp>

#include <cstddef>
#include <span>

namespace fuail::app::editor {

// What the project alone does not tell.
struct Progress {
    bool draped = false;   // draping, or paused
    bool fit_read = false; // the Fit panel has read this drape
    bool saved = false;    // the file is up to date
};

struct FirstGarmentStep {
    const char* title_key;
    const char* text_key; // names menus and panels by {placeholders}, so they follow the language
    bool (*done)(const pattern::Project&, const Progress&);
};

// Every piece has a place round the body, and there is at least one.
[[nodiscard]] bool all_placed(const pattern::Project& project);
// What the Garment panel says before the first Play: place the pieces, unless they all are.
[[nodiscard]] const char* ready_key(const pattern::Project& project);

[[nodiscard]] std::span<const FirstGarmentStep> first_garment_steps();
// The first step not done yet; their number when all are.
[[nodiscard]] std::size_t next_step(const pattern::Project& project, const Progress& progress);

} // namespace fuail::app::editor
