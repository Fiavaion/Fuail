add_subdirectory(unit)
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
