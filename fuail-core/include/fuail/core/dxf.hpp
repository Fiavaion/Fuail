// DXF-AAMA / ASTM D6673 pattern import (FR-IMP-02). What is read, layer by layer:
// docs/formats/dxf-aama.md.
#pragma once

#include <fuail/core/message.hpp>
#include <fuail/core/pattern.hpp>
#include <fuail/core/uuid.hpp>

#include <optional>
#include <string_view>
#include <vector>

namespace fuail::pattern {

struct DxfImport {
    std::vector<Piece> pieces;     // millimetres, y up; each passes validate()
    std::vector<Message> warnings; // things skipped or guessed, for the user to check
    double mm_per_unit = 1.0;      // the file's drawing unit, in mm
    bool units_from_file = false;  // false: the file did not say, millimetres were assumed
};

// Reads ASCII DXF text. On failure returns nullopt and sets `error` (a string-table key with
// its values); never throws. All UUIDs come from `ids`.
[[nodiscard]] std::optional<DxfImport> import_dxf(std::string_view text, UuidSource& ids,
                                                  Message& error);

} // namespace fuail::pattern
