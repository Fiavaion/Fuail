add_subdirectory(unit)
add_subdirectory(scenes)
add_subdirectory(app)
add_subdirectory(tools)

# fuail-cli smoke tests (FR-APP-09, FR-APP-03).
add_test(NAME FR-APP-09.cli_version COMMAND fuail-cli --version)
set_tests_properties(FR-APP-09.cli_version PROPERTIES
    PASS_REGULAR_EXPRESSION "^Fu.*il ${PROJECT_VERSION}")

add_test(NAME FR-APP-03.cli_help_in_irish COMMAND fuail-cli --lang ga --help)
# "Roghanna" ("Options") appears only in the ga table, so this fails if --lang is ignored.
set_tests_properties(FR-APP-03.cli_help_in_irish PROPERTIES PASS_REGULAR_EXPRESSION "Roghanna")

add_test(NAME FR-APP-09.cli_unknown_option_fails COMMAND fuail-cli --no-such-option)
set_tests_properties(FR-APP-09.cli_unknown_option_fails PROPERTIES WILL_FAIL TRUE)

add_test(NAME FR-APP-10.cli_project_script
    COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:fuail-cli> -DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli_project
            -DPRESETS=${PROJECT_SOURCE_DIR}/fuail-core/fabrics
            -DCORPUS=${CMAKE_CURRENT_SOURCE_DIR}/corpus
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cli_project_test.cmake)

add_test(NAME FR-APP-09.cli_simulate
    COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:fuail-cli> -DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli_simulate
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cli_simulate_test.cmake)

# fuail-app (FR-APP-02, FR-APP-03). Both open a window on the GPU; exit code 77 or "SKIP:" means
# the machine has no display or no GPU adapter, which CTest reports as skipped.
add_test(NAME FR-APP-03.app_smoke_test COMMAND fuail-app --lang en --smoke-test)
# A stuck window or GPU wait fails after TIMEOUT seconds instead of holding up the run. The app
# closes once its shaders are compiled, which takes a minute when they are not in the cache.
set_tests_properties(FR-APP-03.app_smoke_test PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 180
    LABELS "gui;gpu")

add_test(NAME FR-APP-02.app_screenshot
    COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:fuail-app>
            -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/app_screenshot.png -DLANG=en -DSCALE=1.0
            -P ${CMAKE_CURRENT_SOURCE_DIR}/app_screenshot_test.cmake)
# Irish at 200%: the screenshot CI keeps shows the fadas and the scaled layout (NFR-UX-03/04).
add_test(NAME NFR-UX-04.app_screenshot_irish_200
    COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:fuail-app>
            -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/app_screenshot_ga_200.png -DLANG=ga -DSCALE=2.0
            -P ${CMAKE_CURRENT_SOURCE_DIR}/app_screenshot_test.cmake)
# The Fabric panel with a project's fabrics and a library folder, in Irish at 200% (P7).
add_test(NAME FR-FAB-01.app_screenshot_fabrics_irish_200
    COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:fuail-app> -DCLI=$<TARGET_FILE:fuail-cli>
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/app_fabrics
            -DPRESETS=${PROJECT_SOURCE_DIR}/fuail-core/fabrics
            -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/app_screenshot_fabrics_ga_200.png -DLANG=ga
            -DSCALE=2.0 -P ${CMAKE_CURRENT_SOURCE_DIR}/app_screenshot_test.cmake)
add_test(NAME FR-SEW-04.app_screenshot_seams_irish_200
    COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:fuail-app> -DCLI=$<TARGET_FILE:fuail-cli>
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/app_seams -DSCENE=seams
            -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/app_screenshot_seams_ga_200.png -DLANG=ga
            -DSCALE=2.0 -P ${CMAKE_CURRENT_SOURCE_DIR}/app_screenshot_test.cmake)
set_tests_properties(FR-APP-02.app_screenshot NFR-UX-04.app_screenshot_irish_200
                     FR-FAB-01.app_screenshot_fabrics_irish_200
                     FR-SEW-04.app_screenshot_seams_irish_200 PROPERTIES
    SKIP_REGULAR_EXPRESSION "SKIP:"
    TIMEOUT 60
    LABELS "gui;gpu")
