// The runway (PRD §7 M6, criteria C7 and C9; FR-MOT-03 to 06, FR-SIM-03, FR-SIM-04): a knee-length
// jersey dress, draped on the built-in body, sets off from the drape pose, walks out, turns, holds
// a pose and walks back. The dress is the sample T-shirt lengthened and flared. At Draft quality:
// what is checked is that contact keeps hold of the moving body, which coarse cloth makes harder.
#pragma once

#include <fuail/core/sim.hpp>

#include <memory>
#include <optional>
#include <string>

namespace scene {

// Walks in the library's walk `character` on this solver, and checks the dress in every frame.
// The first `seconds` after setting off, or the whole runway.
void walk_in(const std::string& character, std::unique_ptr<fuail::sim::ISolver> solver,
             std::optional<double> seconds = std::nullopt);

} // namespace scene
