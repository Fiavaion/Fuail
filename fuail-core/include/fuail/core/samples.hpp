// The sample garments (FR-APP-06), compiled in: fuail-core/samples, drafted for Fuáil and CC0.
#pragma once

#include <fuail/core/pattern.hpp>

#include <span>
#include <string_view>

namespace fuail::pattern {

// Their ids, which name their folders: "t_shirt", ... in the order a list shows them.
[[nodiscard]] std::span<const char* const> sample_ids();

// A sample's project; the id must be one of sample_ids().
[[nodiscard]] Project sample(std::string_view id);

// A copy of a project whose every object has an id of its own: each id is masked with the same
// value (uuid_mask), so pieces linked by symmetry stay linked. Maps lose their texels.
[[nodiscard]] Project with_new_ids(const Project& project, const Uuid& mask);

} // namespace fuail::pattern
