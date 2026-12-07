// DXF-AAMA / ASTM D6673 pattern import (FR-IMP-02). What is read, layer by layer:
// docs/formats/dxf-aama.md.
#pragma once

#include <fuail/core/i18n.hpp>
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

// Reads ASCII DXF text. Pieces without a name in the file are called by the `dxf.piece_name`
// string in `names`. Geometry farther than 1e6 mm from the origin is left out with a warning; a
// file needing more than a fixed budget of points or work is refused (`dxf.error.too_complex`),
// so hostile input cannot exhaust memory or time (NFR-QUAL-05). On failure returns nullopt and
// sets `error` (a string-table key with its values); never throws. All UUIDs come from `ids`.
[[nodiscard]] std::optional<DxfImport> import_dxf(std::string_view text, UuidSource& ids,
                                                  Message& error,
                                                  i18n::Language names = i18n::Language::en);

} // namespace fuail::pattern
