# Headless solver scenes on the CPU solver (D22, PRD §8): analytic checks in analytic/, and body
# contact (contact_test.cpp), the sample garments (samples_test.cpp, pleat_test.cpp,
# pushed_in_test.cpp) and the layer test (layer_test.cpp).
add_executable(fuail-scene-tests
    scene_support.cpp
    analytic/cantilever_test.cpp
    analytic/hang_test.cpp
    analytic/weld_test.cpp
    analytic/determinism_test.cpp
    analytic/constraints_test.cpp
    analytic/rigid_test.cpp
    analytic/friction_test.cpp
    analytic/gather_test.cpp
    analytic/buckle_test.cpp
    analytic/moving_test.cpp
    collar_test.cpp
    contact_test.cpp
    collision_test.cpp
    construction_test.cpp
    dress_test.cpp
    fabric_photo_test.cpp
    fit_findings_test.cpp
    fit_maps_test.cpp
    blocks_test.cpp
    fit_report_test.cpp
    hold_test.cpp
    live_test.cpp
    paint_test.cpp
    samples_test.cpp
    swatch_test.cpp
    layer_test.cpp
    pleat_test.cpp
    pleat_tool_test.cpp
    pushed_in_test.cpp
    runway_scene.cpp
    runway_test.cpp
    bench_test.cpp
    oracle/oracle_test.cpp)
target_link_libraries(fuail-scene-tests PRIVATE fuail::core doctest::doctest_with_main
    nlohmann_json::nlohmann_json)
target_include_directories(fuail-scene-tests PRIVATE ${PROJECT_SOURCE_DIR}/fuail-core/src/sim
    ${PROJECT_SOURCE_DIR}/tests/unit) # synthetic_camera.hpp
target_compile_definitions(fuail-scene-tests PRIVATE
    FUAIL_ORACLE_DIR="${PROJECT_SOURCE_DIR}/tests/golden/oracle"
    FUAIL_SAMPLES_DIR="${PROJECT_SOURCE_DIR}/fuail-core/samples"
    FUAIL_GARMENT_GOLDEN_DIR="${PROJECT_SOURCE_DIR}/tests/golden/garments"
    FUAIL_FIT_DIR="${PROJECT_SOURCE_DIR}/tests/golden/fit"
    FUAIL_TUTOR_DIR="${PROJECT_SOURCE_DIR}/tests/golden/tutor"
    FUAIL_DRAPE_GOLDEN_DIR="${PROJECT_SOURCE_DIR}/tests/golden/drapes"
    FUAIL_NECK_TO_HEM_GOLDEN="${PROJECT_SOURCE_DIR}/tests/golden/scenes/neck_to_hem.json")
fuail_first_party_options(fuail-scene-tests)
# doctest always includes <ciso646> under Clang, and libstdc++ 15 / libc++ flag that header with a
# #warning in C++20; -Werror would turn it into an error. Test target only.
target_compile_options(fuail-scene-tests PRIVATE "$<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-#warnings>")

include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
# A name CTest cannot pass on, such as one with a semicolon, selects no test, which doctest counts as
# a success: such an entry fails.
doctest_discover_tests(fuail-scene-tests PROPERTIES LABELS scene
    FAIL_REGULAR_EXPRESSION "test cases: +0 ")

# NFR-QUAL-04 (C5): the GPU solver against the CPU reference on the same scenes. A separate
# executable, since only it links Dawn. "SKIP:" means no WebGPU adapter, or a software one for the
# heavy scenes, reported as skipped (test_properties.cmake).
add_executable(fuail-gpu-scene-tests
    scene_support.cpp
    gpu_support.cpp
    gpu_parity_test.cpp
    runway_scene.cpp
    gpu_runway_test.cpp)
target_link_libraries(fuail-gpu-scene-tests PRIVATE fuail::core fuail::sim_gpu fuail::render
    doctest::doctest_with_main)
target_include_directories(fuail-gpu-scene-tests PRIVATE ${PROJECT_SOURCE_DIR}/fuail-core/src/sim)
target_compile_definitions(fuail-gpu-scene-tests PRIVATE
    FUAIL_AVATAR_FILE="${PROJECT_SOURCE_DIR}/assets/avatar/body.fuavatar"
    FUAIL_SAMPLES_DIR="${PROJECT_SOURCE_DIR}/fuail-core/samples")
fuail_first_party_options(fuail-gpu-scene-tests)
target_compile_options(fuail-gpu-scene-tests PRIVATE
    "$<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-#warnings>")
doctest_discover_tests(fuail-gpu-scene-tests PROPERTIES FAIL_REGULAR_EXPRESSION "test cases: +0 ")

# After both discoveries, whose lists of tests it reads.
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/test_properties.cmake")

# NFR-PERF-01, indicative: GPU and CPU frame times, run by hand (docs/formats/simulation.md).
add_executable(fuail-gpu-bench scene_support.cpp gpu_bench.cpp)
target_link_libraries(fuail-gpu-bench PRIVATE fuail::core fuail::sim_gpu fuail::render
    doctest::doctest_with_main)
target_include_directories(fuail-gpu-bench PRIVATE ${PROJECT_SOURCE_DIR}/fuail-core/src/sim)
target_compile_definitions(fuail-gpu-bench PRIVATE
    FUAIL_AVATAR_FILE="${PROJECT_SOURCE_DIR}/assets/avatar/body.fuavatar"
    FUAIL_SAMPLES_DIR="${PROJECT_SOURCE_DIR}/fuail-core/samples")
fuail_first_party_options(fuail-gpu-bench)
target_compile_options(fuail-gpu-bench PRIVATE
    "$<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-#warnings>")
