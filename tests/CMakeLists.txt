add_subdirectory(unit)

# fuail-cli smoke tests (FR-APP-09, FR-APP-03).
add_test(NAME FR-APP-09.cli_version COMMAND fuail-cli --version)
set_tests_properties(FR-APP-09.cli_version PROPERTIES
    PASS_REGULAR_EXPRESSION "^Fu.*il ${PROJECT_VERSION}")

add_test(NAME FR-APP-03.cli_help_in_irish COMMAND fuail-cli --lang ga --help)
# "Roghanna" ("Options") appears only in the ga table, so this fails if --lang is ignored.
set_tests_properties(FR-APP-03.cli_help_in_irish PROPERTIES PASS_REGULAR_EXPRESSION "Roghanna")

add_test(NAME FR-APP-09.cli_unknown_option_fails COMMAND fuail-cli --no-such-option)
set_tests_properties(FR-APP-09.cli_unknown_option_fails PROPERTIES WILL_FAIL TRUE)

# fuail-app (FR-APP-02, FR-APP-03). Both open a window on the GPU; exit code 77 or "SKIP:" means
# the machine has no display or no GPU adapter, which CTest reports as skipped.
add_test(NAME FR-APP-03.app_smoke_test COMMAND fuail-app --lang en --smoke-test)
set_tests_properties(FR-APP-03.app_smoke_test PROPERTIES
    SKIP_RETURN_CODE 77
    LABELS "gui;gpu")

add_test(NAME FR-APP-02.app_screenshot
    COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:fuail-app>
            -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/app_screenshot.png
            -P ${CMAKE_CURRENT_SOURCE_DIR}/app_screenshot_test.cmake)
set_tests_properties(FR-APP-02.app_screenshot PROPERTIES
    SKIP_REGULAR_EXPRESSION "SKIP:"
    LABELS "gui;gpu")
