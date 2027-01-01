#include "first_garment.hpp"

#include <algorithm>
#include <array>

namespace fuail::app::editor {
namespace {

using pattern::Project;

constexpr std::array steps{
    FirstGarmentStep{
        "app.first.pattern", "app.first.pattern_text",
        [](const Project& project, const Progress&) { return !project.pieces.empty(); }},
    FirstGarmentStep{
        "app.first.sew", "app.first.sew_text",
        [](const Project& project, const Progress&) { return !project.seams.empty(); }},
    FirstGarmentStep{"app.first.place", "app.first.place_text",
                     [](const Project& project, const Progress&) { return all_placed(project); }},
    // Calico, the cloth of a toile, will do: the step is behind the student once it hangs.
    FirstGarmentStep{"app.first.cloth", "app.first.cloth_text",
                     [](const Project& project, const Progress& progress) {
                         return !project.assignments.empty() || progress.draped;
                     }},
    FirstGarmentStep{"app.first.drape", "app.first.drape_text",
                     [](const Project&, const Progress& progress) { return progress.draped; }},
    FirstGarmentStep{"app.first.fit", "app.first.fit_text",
                     [](const Project&, const Progress& progress) { return progress.fit_read; }},
    FirstGarmentStep{"app.first.save", "app.first.save_text",
                     [](const Project&, const Progress& progress) { return progress.saved; }},
};

} // namespace

bool all_placed(const Project& project) {
    return !project.pieces.empty() &&
           std::ranges::all_of(project.pieces, [&](const pattern::Piece& p) {
               return std::ranges::find(project.scene.placements, p.id,
                                        &pattern::Placement::piece) !=
                      project.scene.placements.end();
           });
}

const char* ready_key(const Project& project) {
    return all_placed(project) ? "app.drape.ready" : "app.drape.ready_to_place";
}

std::span<const FirstGarmentStep> first_garment_steps() {
    return steps;
}

std::size_t next_step(const pattern::Project& project, const Progress& progress) {
    const auto it = std::ranges::find_if(
        steps, [&](const FirstGarmentStep& step) { return !step.done(project, progress); });
    return static_cast<std::size_t>(it - steps.begin());
}

} // namespace fuail::app::editor
