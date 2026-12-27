// Starter blocks (FR-PAT-10): close-fitting patterns drafted from the built-in body as it is now,
// sewn up and placed round it ready to drape. How each is drafted: docs/formats/blocks.md. Written
// for this project and released CC0.
#pragma once

#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fuail::pattern {

enum class BlockKind : std::uint8_t {
    bodice,         // front and back, to the waist
    bodice_sleeves, // the same with a pair of set-in sleeves, to just above the elbow
    skirt,          // front and back, to the knee
    trousers,       // two fronts and two backs, to the ankle
};

struct Block {
    std::vector<Piece> pieces;
    std::vector<Seam> seams;
    std::vector<Elastic> elastics;
    std::vector<Placement> placements;
};

struct BlockNames {
    std::string front = "Front";
    std::string back = "Back";
    std::string sleeve = "Sleeve";
};

// Drafts a block for a built-in body, its pieces side by side with their lower left corner at
// `corner`. Every id in it is made from `seed`, a version 4 UUID: the same seed, the same ids.
// Nullopt if the body is not the built-in one or cannot be measured.
[[nodiscard]] std::optional<Block> draft_block(const Body& body, BlockKind kind, const Uuid& seed,
                                               const BlockNames& names = {}, Vec2 corner = {});

} // namespace fuail::pattern
