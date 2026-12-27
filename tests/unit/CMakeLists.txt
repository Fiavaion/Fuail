add_executable(fuail-unit-tests avatar_import_test.cpp avatar_test.cpp cloth_test.cpp commands_test.cpp
    blocks_test.cpp construction_test.cpp digitise_test.cpp drafting_test.cpp samples_test.cpp alterations_test.cpp
    body_data_test.cpp body_test.cpp container_test.cpp credits_test.cpp dxf_test.cpp obj_import_test.cpp obj_test.cpp
    fabric_test.cpp fabric_tests_test.cpp garmentcode_test.cpp i18n_test.cpp live_test.cpp machine_config_test.cpp measure_test.cpp mesh_test.cpp motion_test.cpp pattern_test.cpp pdf_import_test.cpp
    image_test.cpp paper_test.cpp print_test.cpp
    property_maps_test.cpp
    runway_test.cpp
    sewing_test.cpp sim_test.cpp svg_test.cpp tutor_test.cpp tutor_answers_test.cpp endpoint_test.cpp)
target_link_libraries(fuail-unit-tests PRIVATE fuail::core doctest::doctest_with_main
    nlohmann_json::nlohmann_json miniz cgltf)
# sim_test.cpp checks the solver's element energies, which are internal to fuail-core.
target_include_directories(fuail-unit-tests PRIVATE ${PROJECT_SOURCE_DIR}/fuail-core/src/sim
                                                    ${PROJECT_SOURCE_DIR}/fuail-core/src/pattern)
target_compile_definitions(fuail-unit-tests PRIVATE
    FUAIL_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    FUAIL_MANIFEST_FILE="${PROJECT_SOURCE_DIR}/third_party/dependencies.json"
    FUAIL_AVATAR_FILE="${PROJECT_SOURCE_DIR}/assets/avatar/body.fuavatar"
    FUAIL_AVATAR_CORPUS_DIR="${PROJECT_SOURCE_DIR}/tests/corpus/avatars"
    FUAIL_FABRIC_DIR="${PROJECT_SOURCE_DIR}/fuail-core/fabrics"
    FUAIL_DXF_CORPUS_DIR="${PROJECT_SOURCE_DIR}/tests/corpus/dxf"
    FUAIL_GARMENTCODE_CORPUS_DIR="${PROJECT_SOURCE_DIR}/tests/corpus/garmentcode"
    FUAIL_MOTION_CORPUS_DIR="${PROJECT_SOURCE_DIR}/tests/corpus/motion"
    FUAIL_PDF_CORPUS_DIR="${PROJECT_SOURCE_DIR}/tests/corpus/pdf"
    FUAIL_SAMPLE_DIR="${PROJECT_SOURCE_DIR}/fuail-core/samples"
    FUAIL_TUTOR_DIR="${PROJECT_SOURCE_DIR}/tests/golden/tutor"
    FUAIL_SVG_CORPUS_DIR="${PROJECT_SOURCE_DIR}/tests/corpus/svg")
if(WIN32) # endpoint_test.cpp listens as a server; tutor_answers_test.cpp reads the environment
    set_source_files_properties(tutor_answers_test.cpp PROPERTIES
        COMPILE_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
    target_compile_definitions(fuail-unit-tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(fuail-unit-tests PRIVATE ws2_32)
endif()
fuail_first_party_options(fuail-unit-tests)
# doctest always includes <ciso646> under Clang, and libstdc++ 15 / libc++ flag that header with a
# #warning in C++20; -Werror would turn it into an error. Test target only.
target_compile_options(fuail-unit-tests PRIVATE "$<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-#warnings>")

include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
# A name CTest cannot pass on, such as one with a semicolon, selects no test, which doctest counts as
# a success: such an entry fails.
doctest_discover_tests(fuail-unit-tests PROPERTIES FAIL_REGULAR_EXPRESSION "test cases: +0 ")

# fuail-render: headless clear and readback (FR-VIS-05). Exit code 77 means no GPU adapter.
add_executable(fuail-render-clear-test render_clear_test.cpp)
target_link_libraries(fuail-render-clear-test PRIVATE fuail::render)
fuail_first_party_options(fuail-render-clear-test)
add_test(NAME FR-VIS-05.render_clear_readback COMMAND fuail-render-clear-test)
set_tests_properties(FR-VIS-05.render_clear_readback PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 60
    LABELS gpu)

# fuail-render: the folder of compiled shaders. shader_cache.hpp is internal to fuail-render.
add_executable(fuail-shader-cache-test shader_cache_test.cpp)
target_link_libraries(fuail-shader-cache-test PRIVATE fuail::render)
target_include_directories(fuail-shader-cache-test PRIVATE ${PROJECT_SOURCE_DIR}/fuail-render/src)
fuail_first_party_options(fuail-shader-cache-test)
add_test(NAME FR-SIM-11.shader_cache COMMAND fuail-shader-cache-test)

# fuail-render: the 3D view's scene pass, offscreen (FR-VIS-01, 02, 04; M4 criterion C14).
add_executable(fuail-render-scene-test render_scene_test.cpp)
target_link_libraries(fuail-render-scene-test PRIVATE fuail::render)
fuail_first_party_options(fuail-render-scene-test)
add_test(NAME FR-VIS-01.render_scene COMMAND fuail-render-scene-test)
set_tests_properties(FR-VIS-01.render_scene PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 60
    LABELS gpu)
