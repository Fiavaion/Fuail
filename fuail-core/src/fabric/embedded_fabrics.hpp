// The preset .fufab files, compiled in by cmake/embed_file.cmake (fuail-core/CMakeLists.txt).
#pragma once

#include <string_view>

namespace fuail::fabric::detail {

std::string_view preset_calico();
std::string_view preset_poplin();
std::string_view preset_linen();
std::string_view preset_denim();
std::string_view preset_wool_suiting();
std::string_view preset_wool_coating();
std::string_view preset_satin();
std::string_view preset_chiffon();
std::string_view preset_organza();
std::string_view preset_viscose_lining();
std::string_view preset_cotton_jersey();
std::string_view preset_scuba();

} // namespace fuail::fabric::detail
