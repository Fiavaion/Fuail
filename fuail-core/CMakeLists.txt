# fuail-core: headless library. Links nothing but nlohmann_json, miniz, pugixml, fast_float, CDT,
# cgltf, ufbx and the platform's threads (D2, NFR-ENG-02).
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

# The fabric presets, compiled in for the same reason (FR-FAB-03).
set(preset_sources "")
foreach(preset IN ITEMS calico poplin linen denim wool_suiting wool_coating satin chiffon organza
        viscose_lining cotton_jersey scuba)
    set(preset_file ${CMAKE_CURRENT_SOURCE_DIR}/fabrics/${preset}.fufab)
    set(preset_cpp ${generated_dir}/preset_${preset}.cpp)
    add_custom_command(
        OUTPUT ${preset_cpp}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${preset_file} -DOUTPUT=${preset_cpp}
                -DHEADER=embedded_fabrics.hpp -DNAMESPACE=fuail::fabric::detail
                -DFUNCTION=preset_${preset} -P ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        DEPENDS ${preset_file} ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        COMMENT "Embedding fabric preset ${preset}.fufab"
        VERBATIM)
    list(APPEND preset_sources ${preset_cpp})
endforeach()

# The sample garments (FR-APP-06), compiled in for the same reason.
set(sample_sources "")
foreach(sample IN ITEMS t_shirt shirt lined_jacket circle_skirt pleated_skirt)
    set(sample_file ${PROJECT_SOURCE_DIR}/fuail-core/samples/${sample}/project.json)
    set(sample_cpp ${generated_dir}/sample_${sample}.cpp)
    add_custom_command(
        OUTPUT ${sample_cpp}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${sample_file} -DOUTPUT=${sample_cpp}
                -DHEADER=embedded_samples.hpp -DNAMESPACE=fuail::pattern::detail
                -DFUNCTION=sample_${sample} -P ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        DEPENDS ${sample_file} ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        COMMENT "Embedding the sample ${sample}"
        VERBATIM)
    list(APPEND sample_sources ${sample_cpp})
endforeach()

# The fitting knowledge base (FR-AI-02), compiled in for the same reason, with a table of its entries.
set(knowledge_dir ${PROJECT_SOURCE_DIR}/docs/fitting-kb)
file(GLOB knowledge_files CONFIGURE_DEPENDS ${knowledge_dir}/*.md)
list(REMOVE_ITEM knowledge_files ${knowledge_dir}/README.md)
set(knowledge_sources "")
set(knowledge_declared "")
set(knowledge_listed "")
foreach(entry_file IN LISTS knowledge_files)
    get_filename_component(entry_name ${entry_file} NAME_WE)
    string(MAKE_C_IDENTIFIER ${entry_name} entry_id)
    string(APPEND knowledge_declared "std::string_view ${entry_id}();\n")
    string(APPEND knowledge_listed "    {\"${entry_name}\", ${entry_id}},\n")
    set(entry_cpp ${generated_dir}/knowledge_${entry_id}.cpp)
    add_custom_command(
        OUTPUT ${entry_cpp}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${entry_file} -DOUTPUT=${entry_cpp}
                -DHEADER=embedded_knowledge.hpp -DNAMESPACE=fuail::tutor::detail
                -DFUNCTION=${entry_id} -P ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        DEPENDS ${entry_file} ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        COMMENT "Embedding the fitting entry ${entry_name}"
        VERBATIM)
    list(APPEND knowledge_sources ${entry_cpp})
endforeach()
configure_file(src/assist/embedded_knowledge.hpp.in ${generated_dir}/embedded_knowledge.hpp @ONLY)

# The built-in body (D11, FR-SIM-03), compiled in for the same reason.
set(avatar_file ${PROJECT_SOURCE_DIR}/assets/avatar/body.fuavatar)
set(avatar_cpp ${generated_dir}/builtin_body.cpp)
add_custom_command(
    OUTPUT ${avatar_cpp}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${avatar_file} -DOUTPUT=${avatar_cpp}
            -DHEADER=embedded_body.hpp -DNAMESPACE=fuail::avatar::detail
            -DFUNCTION=builtin_body -P ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
    DEPENDS ${avatar_file} ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
    COMMENT "Embedding the built-in body body.fuavatar"
    VERBATIM)

# The walk library (FR-MOT-03), compiled in for the same reason: whatever tools/bake_motion has made,
# with a table of the clips' names.
set(motion_dir ${PROJECT_SOURCE_DIR}/assets/motion)
file(GLOB motion_files CONFIGURE_DEPENDS ${motion_dir}/*.bvh)
set(motion_sources "")
set(motion_declared "")
set(motion_listed "")
foreach(motion_file IN LISTS motion_files motion_dir)
    get_filename_component(motion_id ${motion_file} NAME_WE)
    if(motion_file STREQUAL motion_dir)
        set(motion_file ${motion_dir}/library.json)
        set(motion_id library_json)
    else()
        string(APPEND motion_listed "    {\"${motion_id}\", ${motion_id}},\n")
    endif()
    string(APPEND motion_declared "std::string_view ${motion_id}();\n")
    set(motion_cpp ${generated_dir}/motion_${motion_id}.cpp)
    add_custom_command(
        OUTPUT ${motion_cpp}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${motion_file} -DOUTPUT=${motion_cpp}
                -DHEADER=embedded_motion.hpp -DNAMESPACE=fuail::motion::detail
                -DFUNCTION=${motion_id} -P ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        DEPENDS ${motion_file} ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        COMMENT "Embedding the clip ${motion_id}"
        VERBATIM)
    list(APPEND motion_sources ${motion_cpp})
endforeach()
configure_file(src/motion/embedded_motion.hpp.in ${generated_dir}/embedded_motion.hpp @ONLY)

# The credits (FR-APP-07): the licence of Fuáil and of every runtime entry of the manifest, whose
# text must be in fuail-core/licences.
set(manifest_file ${PROJECT_SOURCE_DIR}/third_party/dependencies.json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${manifest_file})
file(READ ${manifest_file} manifest)
set(credit_sources "")
set(credit_declared "")
set(credit_listed "")
set(credit_count 0)
function(add_credit name version licence source file)
    if(NOT EXISTS ${file})
        message(FATAL_ERROR "The licence text of ${name} is missing: ${file}")
    endif()
    string(MAKE_C_IDENTIFIER "licence_${name}" id)
    set(cpp ${generated_dir}/${id}.cpp)
    add_custom_command(
        OUTPUT ${cpp}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${file} -DOUTPUT=${cpp}
                -DHEADER=embedded_licences.hpp -DNAMESPACE=fuail::detail
                -DFUNCTION=${id} -P ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        DEPENDS ${file} ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        COMMENT "Embedding the licence of ${name}"
        VERBATIM)
    set(credit_sources ${credit_sources} ${cpp} PARENT_SCOPE)
    set(credit_declared "${credit_declared}std::string_view ${id}();\n" PARENT_SCOPE)
    set(credit_listed "${credit_listed}        {\"${name}\", \"${version}\", \"${licence}\", \"${source}\", ${id}()},\n" PARENT_SCOPE)
    math(EXPR count "${credit_count} + 1")
    set(credit_count ${count} PARENT_SCOPE)
endfunction()
add_credit(fuail ${PROJECT_VERSION} MIT https://github.com/Fiavaion/Fuail
    ${PROJECT_SOURCE_DIR}/LICENSE)
string(JSON manifest_length LENGTH "${manifest}" dependencies)
math(EXPR manifest_last "${manifest_length} - 1")
foreach(i RANGE ${manifest_last})
    string(JSON use GET "${manifest}" dependencies ${i} use)
    if(use STREQUAL "runtime")
        foreach(field name version license source)
            string(JSON ${field} GET "${manifest}" dependencies ${i} ${field})
        endforeach()
        add_credit("${name}" "${version}" "${license}" "${source}"
            ${CMAKE_CURRENT_SOURCE_DIR}/licences/${name}.txt)
    endif()
endforeach()
configure_file(src/credits/embedded_licences.hpp.in ${generated_dir}/embedded_licences.hpp @ONLY)

# miniz, built from its unmodified amalgamated source. Memory only: no stdio, and no clock, so
# zip entries carry a zero timestamp and saving the same project gives the same bytes.
add_library(miniz STATIC ${miniz_SOURCE_DIR}/miniz.c)
target_include_directories(miniz SYSTEM PUBLIC ${miniz_SOURCE_DIR})
target_compile_definitions(miniz PUBLIC MINIZ_NO_STDIO MINIZ_NO_TIME)

# cgltf and ufbx, the glTF and FBX readers for imported avatars (FR-AVA-07), built from their
# unmodified sources as C and kept out of fuail-core's public headers. cgltf is a single header,
# so its implementation is a generated file that only includes it.
file(WRITE ${generated_dir}/cgltf.c "#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
")
add_library(cgltf STATIC ${generated_dir}/cgltf.c)
target_include_directories(cgltf SYSTEM PUBLIC ${cgltf_SOURCE_DIR})
add_library(ufbx STATIC ${ufbx_SOURCE_DIR}/ufbx.c)
target_include_directories(ufbx SYSTEM PUBLIC ${ufbx_SOURCE_DIR})

add_library(fuail-core STATIC
    src/avatar/avatar.cpp
    src/avatar/blocks.cpp
    src/avatar/measure.cpp
    src/cloth/gltf_export.cpp
    src/cloth/surface.cpp
    src/cloth/usd_export.cpp
    src/assist/bending.cpp
    src/assist/swatch_photo.cpp
    src/assist/tutor.cpp
    src/digitise/boards.cpp
    src/digitise/curve_fit.cpp
    src/digitise/flatten.cpp
    src/digitise/trace.cpp
    src/fit/maps.cpp
    src/fit/alterations.cpp
    src/fit/report.cpp
    src/fit/words.cpp
    src/fabric/fabric.cpp
    src/fabric/fabric_tests.cpp
    src/fabric/library.cpp
    src/fabric/map_image.cpp
    src/fabric/presets.cpp
    src/fabric/print.cpp
    src/fabric/property_maps.cpp
    src/i18n/i18n.cpp
    src/io/body_file.cpp
    src/io/bvh.cpp
    src/io/container.cpp
    src/io/garmentcode.cpp
    src/io/image.cpp
    src/io/machine_config.cpp
    src/io/png.cpp
    src/io/dxf_export.cpp
    src/io/dxf_import.cpp
    src/io/fbx_import.cpp
    src/io/fbx_motion.cpp
    src/io/gltf_import.cpp
    src/io/import_shared.cpp
    src/io/obj_export.cpp
    src/io/obj_import.cpp
    src/io/paths.cpp
    src/io/pattern_import.cpp
    src/io/pattern_pdf.cpp
    src/io/pdf_import.cpp
    src/io/pdf_reader.cpp
    src/io/pdf_writer.cpp
    src/io/svg_export.cpp
    src/io/svg_import.cpp
    src/io/text_encoding.cpp
    src/mesh/mesher.cpp
    src/motion/clip.cpp
    src/motion/frame_cache.cpp
    src/motion/library.cpp
    src/motion/mapping.cpp
    src/motion/read.cpp
    src/motion/retarget.cpp
    src/motion/runway.cpp
    src/motion/stage.cpp
    src/pattern/commands.cpp
    src/pattern/construction.cpp
    src/pattern/drafting.cpp
    src/pattern/edit.cpp
    src/pattern/geometry.cpp
    src/pattern/pressed.cpp
    src/pattern/pattern.cpp
    src/pattern/project_json.cpp
    src/pattern/samples.cpp
    src/pattern/sewing.cpp
    src/pattern/uuid.cpp
    src/sim/body.cpp
    src/sim/build.cpp
    src/sim/collision.cpp
    src/sim/cpu_vbd.cpp
    src/sim/hold.cpp
    src/sim/live.cpp
    src/sim/presets.cpp
    src/sim/swatch.cpp
    src/sim/topology.cpp
    ${table_sources}
    ${preset_sources}
    ${sample_sources}
    ${motion_sources}
    ${knowledge_sources}
    ${credit_sources}
    src/credits/credits.cpp
    ${avatar_cpp})
add_library(fuail::core ALIAS fuail-core)

target_include_directories(fuail-core
    PUBLIC include ${generated_dir}/include
    PRIVATE ${generated_dir} src/i18n src/fabric src/avatar src/pattern)
target_link_libraries(fuail-core PRIVATE nlohmann_json::nlohmann_json miniz pugixml::static
    FastFloat::fast_float CDT::CDT cgltf ufbx Threads::Threads
    ${OpenCV_LIBS})
if(WIN32)
    # The UTF-16 command line (paths.cpp, utf8_arguments) needs CommandLineToArgvW.
    target_compile_definitions(fuail-core PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(fuail-core PRIVATE shell32 winhttp)
    target_sources(fuail-core PRIVATE src/assist/endpoint_windows.cpp)
else()
    target_sources(fuail-core PRIVATE src/assist/endpoint_none.cpp)
endif()
fuail_first_party_options(fuail-core)

# The GPU solver, in its own library so this one never depends on Dawn (ADR 0004).
add_subdirectory(src/sim/gpu_vbd)
