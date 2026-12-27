# The pattern window's editor logic, driven headless through its input events (FR-PAT-02 to 12,
# M1 criterion A2). Links the editor library and fuail-core, not ImGui.
add_executable(fuail-editor-tests body_test.cpp drape_test.cpp editor_test.cpp fabric_test.cpp
    first_garment_test.cpp fit_reader_test.cpp overlay_test.cpp paint_test.cpp
    pattern_files_test.cpp
    present_test.cpp
    settings_test.cpp
    sew_test.cpp
    pictures_job_test.cpp
    tutor_test.cpp
    walk_test.cpp)
target_link_libraries(fuail-editor-tests PRIVATE fuail-editor doctest::doctest_with_main
    nlohmann_json::nlohmann_json)
if(WIN32) # tutor_test.cpp listens as a server
    target_compile_definitions(fuail-editor-tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(fuail-editor-tests PRIVATE ws2_32)
endif()
target_compile_definitions(fuail-editor-tests PRIVATE
    FUAIL_TEST_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    FUAIL_FIT_DIR="${PROJECT_SOURCE_DIR}/tests/golden/fit"
    FUAIL_GARMENTCODE_CORPUS_DIR="${PROJECT_SOURCE_DIR}/tests/corpus/garmentcode"
    FUAIL_MOTION_CORPUS_DIR="${PROJECT_SOURCE_DIR}/tests/corpus/motion"
    FUAIL_PDF_CORPUS_DIR="${PROJECT_SOURCE_DIR}/tests/corpus/pdf"
    FUAIL_AVATAR_CORPUS_DIR="${PROJECT_SOURCE_DIR}/tests/corpus/avatars")
fuail_first_party_options(fuail-editor-tests)
target_compile_options(fuail-editor-tests PRIVATE "$<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-#warnings>")

include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
# A name CTest cannot pass on, such as one with a semicolon, selects no test, which doctest counts as
# a success: such an entry fails.
doctest_discover_tests(fuail-editor-tests PROPERTIES FAIL_REGULAR_EXPRESSION "test cases: +0 ")
