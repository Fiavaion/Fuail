// The JSON form of a fabric, shared by .fufab files and the fabrics in project.json.
#pragma once

#include <fuail/core/fabric.hpp>
#include <fuail/core/message.hpp>

#include <nlohmann/json.hpp>

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

namespace fuail::fabric::detail {

// The fabric's keys: name, measured and parameters, and appearance unless it is the default.
// `images` keeps the names of its image files.
[[nodiscard]] nlohmann::json to_json(const Fabric& fabric, bool images);

// Reads a fabric from the object `j`, which must hold exactly the fabric's keys plus `extra`
// (read by the caller). Errors are "<prefix>.error.*" keys with a {path} under `path`. Checks
// types only; the caller validates. Without `images`, an appearance naming an image is refused.
// With `one_provenance` the fabric is in the older form (.fufab schema 1, project schemas 2 to 4),
// with one provenance for all its values in place of measured.
[[nodiscard]] std::optional<Fabric> from_json(const nlohmann::json& j, std::string_view prefix,
                                              const std::string& path,
                                              std::initializer_list<const char*> extra,
                                              bool one_provenance, bool images, Message& error);

} // namespace fuail::fabric::detail
