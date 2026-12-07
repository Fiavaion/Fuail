# fuail-core: headless library. Links nothing but nlohmann_json and pugixml (D2, NFR-ENG-02).
set(generated_dir ${CMAKE_CURRENT_BINARY_DIR}/generated)

configure_file(version.hpp.in ${generated_dir}/include/fuail/core/version.hpp @ONLY)

# String tables are compiled in so they load from a read-only install (D17, NFR-PLAT-05).
set(table_sources "")
foreach(lang IN ITEMS en ga)
    set(table_json ${CMAKE_CURRENT_SOURCE_DIR}/i18n/${lang}.json)
    set(table_cpp ${generated_dir}/table_${lang}.cpp)
    add_custom_command(
        OUTPUT ${table_cpp}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${table_json} -DOUTPUT=${table_cpp}
                -DHEADER=embedded_tables.hpp -DNAMESPACE=fuail::i18n::detail
                -DFUNCTION=table_${lang} -P ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        DEPENDS ${table_json} ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        COMMENT "Embedding string table ${lang}.json"
        VERBATIM)
    list(APPEND table_sources ${table_cpp})
endforeach()

add_library(fuail-core STATIC
    src/avatar/avatar.cpp
    src/i18n/i18n.cpp
    src/io/svg_export.cpp
    src/io/svg_import.cpp
    src/pattern/geometry.cpp
    src/pattern/pattern.cpp
    src/pattern/project_json.cpp
    src/pattern/uuid.cpp
    ${table_sources})
add_library(fuail::core ALIAS fuail-core)

target_include_directories(fuail-core
    PUBLIC include ${generated_dir}/include
    PRIVATE src/i18n)
target_link_libraries(fuail-core PRIVATE nlohmann_json::nlohmann_json pugixml::static)
fuail_first_party_options(fuail-core)
