// Windows-1252, the encoding of older DXF files (FR-IMP-02, FR-EXP-06) and of the text on paper
// patterns (FR-EXP-05).
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace fuail::io {

// Windows-1252 text as UTF-8; its five unassigned bytes become U+FFFD.
[[nodiscard]] std::string from_windows_1252(std::string_view text);

// UTF-8 text as Windows-1252. A character it does not have becomes `other`, or, without one, the
// escape \U+XXXX that AutoCAD writes (two of them, a surrogate pair, beyond U+FFFF).
[[nodiscard]] std::string to_windows_1252(std::string_view utf8, std::optional<char> other);

// `text` with every \U+XXXX replaced by its character, as UTF-8. Anything else is kept as it is.
[[nodiscard]] std::string decode_dxf_escapes(std::string_view text);

} // namespace fuail::io
