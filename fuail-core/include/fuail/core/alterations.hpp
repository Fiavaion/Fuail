// What to try on the pattern for each finding of the fit report (FR-AI-02 stage 2): the standard
// alterations of a fitting, worked out on the pieces the finding names. The fit tutor chooses from
// these and never makes up its own, so every piece, seam and length in one exists in the project.
// No model is involved. How each is worked out: docs/formats/fit-tutor.md.
#pragma once

#include <fuail/core/commands.hpp>
#include <fuail/core/fit.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace fuail::fit {

enum class AlterationKind : std::uint8_t {
    let_out,    // more width at one height, shared between the seams there
    shorten,    // fold out length across a piece
    level_hem,  // raise the hem where it hangs low
    balance,    // move width across a side seam, from nothing at its top to its full at the hem
    straighten, // turn the grainline to hang straight
    interface,  // fuse interfacing to a piece, or a firmer one
    release,    // open the nearest seam on the body and measure; for the student's own hands
};

struct Alteration {
    AlterationKind kind = AlterationKind::let_out;
    std::vector<std::size_t> findings{}; // what it answers, by place in the report
    std::vector<Uuid> pieces{};          // `balance`: in pairs, the one that loses width first
    std::vector<Uuid> seams{};           // whose edges it moves
    double amount = 0.0;                 // mm; `straighten`, degrees
    std::string interfacing{};           // `interface`: the preset's id
    // The edit, as commands that together are one step (pattern.steps). Empty: the program cannot
    // make it, only the student can.
    std::vector<pattern::CommandRecord> steps{};
};

// The alterations for a report on this project, in the order of its findings. Each edit was tried
// on a copy of the project and is accepted there. `ids` gives the new points their identities.
[[nodiscard]] std::vector<Alteration>
alterations(const pattern::Project& project, const Report& report, UuidSource ids = UuidSource{});

// The arguments of pattern.steps for an alteration with steps.
[[nodiscard]] std::string steps_json(const Alteration& alteration);

// The seam with an edge nearest to a place on a piece; nullptr when the piece is not sewn.
[[nodiscard]] const pattern::Seam* seam_near(const pattern::Project& project,
                                             const pattern::ClothPoint& at);

} // namespace fuail::fit
