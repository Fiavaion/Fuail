// Built-in string tables, generated at build time from fuail-core/i18n/*.json by
// cmake/embed_file.cmake. Each function returns the table's UTF-8 JSON text.
#pragma once

#include <string_view>

namespace fuail::i18n::detail {
std::string_view table_en();
std::string_view table_ga();
} // namespace fuail::i18n::detail
