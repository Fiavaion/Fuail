add_executable(fuail-unit-tests i18n_test.cpp)
target_link_libraries(fuail-unit-tests PRIVATE fuail::core doctest::doctest_with_main)
fuail_first_party_options(fuail-unit-tests)

include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
doctest_discover_tests(fuail-unit-tests)
