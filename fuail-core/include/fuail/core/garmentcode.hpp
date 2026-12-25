// GarmentCode pattern import (FR-IMP-06): panels, curves and stitches from the JSON specification
// that GarmentCode and its dataset write. What is read: docs/formats/garmentcode.md.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <optional>
#include <string_view>
#include <vector>

namespace fuail::pattern {

struct GarmentCodeImport {
    std::vector<Piece> pieces;     // millimetres, set out in rows; each passes validate()
    std::vector<Seam> seams;       // between those pieces
    std::vector<Message> warnings; // things skipped or guessed, for the user to check
    double mm_per_unit = 10.0;     // the file's unit, in mm
    bool units_from_file = false;  // false: the file did not say, centimetres were assumed
};

// Reads a GarmentCode specification. Panels or stitches that cannot be used are left out with a
// warning; a file beyond fixed budgets of panels and edges is refused. On failure returns nullopt
// and sets `error` (a string-table key with its values); never throws.
[[nodiscard]] std::optional<GarmentCodeImport> import_garmentcode(std::string_view text,
                                                                  UuidSource& ids, Message& error);

} // namespace fuail::pattern
