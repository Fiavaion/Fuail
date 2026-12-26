// The sample garments' project.json files, compiled in by cmake/embed_file.cmake
// (fuail-core/CMakeLists.txt).
#pragma once

#include <string_view>

namespace fuail::pattern::detail {

std::string_view sample_t_shirt();
std::string_view sample_shirt();
std::string_view sample_lined_jacket();
std::string_view sample_circle_skirt();
std::string_view sample_pleated_skirt();

} // namespace fuail::pattern::detail
