add_executable(fuail-unit-tests i18n_test.cpp)
target_link_libraries(fuail-unit-tests PRIVATE fuail::core doctest::doctest_with_main)
fuail_first_party_options(fuail-unit-tests)
# doctest always includes <ciso646> under Clang, and libstdc++ 15 / libc++ flag that header with a
# #warning in C++20; -Werror would turn it into an error. Test target only.
target_compile_options(fuail-unit-tests PRIVATE "$<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-#warnings>")

include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
doctest_discover_tests(fuail-unit-tests)
