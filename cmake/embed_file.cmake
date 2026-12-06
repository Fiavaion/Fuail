# Script mode:
#   cmake -DINPUT=<file> -DOUTPUT=<file.cpp> -DHEADER=<header> -DNAMESPACE=<ns> -DFUNCTION=<name>
#         -P embed_file.cmake
# Writes a .cpp that includes HEADER and defines <NAMESPACE>::<FUNCTION>(), which returns the bytes
# of INPUT as a std::string_view. HEADER must declare that function.
# A byte array, not a string literal: MSVC caps string literals at about 16 KB.
foreach(var INPUT OUTPUT HEADER NAMESPACE FUNCTION)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "embed_file.cmake: ${var} is not set")
    endif()
endforeach()

file(READ "${INPUT}" hex HEX)
if(hex STREQUAL "")
    message(FATAL_ERROR "embed_file.cmake: ${INPUT} is empty")
endif()
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
# Sixteen bytes per line; CMake regexes have no {n} repeat count.
string(REPEAT "0x[0-9a-f][0-9a-f]," 16 line_of_bytes)
string(REGEX REPLACE "(${line_of_bytes})" "\\1\n    " bytes "${bytes}")
get_filename_component(input_name "${INPUT}" NAME)

file(WRITE "${OUTPUT}" "// Generated from ${input_name} by cmake/embed_file.cmake. Do not edit.
#include \"${HEADER}\"

namespace ${NAMESPACE} {
namespace {
constexpr unsigned char data[] = {
    ${bytes}
};
} // namespace

std::string_view ${FUNCTION}() {
    return {reinterpret_cast<const char*>(data), sizeof(data)};
}
} // namespace ${NAMESPACE}
")
