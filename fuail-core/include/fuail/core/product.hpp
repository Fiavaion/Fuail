// Product identity: the one place the display name lives. Strings refer to it as {product}.
#pragma once

#include <fuail/core/version.hpp>

#include <string_view>

namespace fuail::product {
// Shown to users in the UI and docs.
inline constexpr std::string_view display_name = "Fuáil";
// Used in code, binaries, files and the repository.
inline constexpr std::string_view identifier = "fuail";
} // namespace fuail::product
