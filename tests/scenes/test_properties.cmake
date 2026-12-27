# Read by CTest, after the discovered tests: the properties doctest_discover_tests cannot pass on. It
# flattens a list of labels, which shifts every property after it.

# Whole garments draped to rest take from minutes to over an hour each on a laptop, and reading
# eleven drapes back from photos takes ten minutes. Their label runs
# them or leaves them out (ctest -L garment, -LE garment), and they get longer than CTest's 25 minutes.
foreach(test IN LISTS fuail-scene-tests_TESTS)
    if(test MATCHES "settles on the built-in body from|\\((M3 C(9|10|11)|M5 C15|M6 C7)[,)]")
        set_tests_properties("${test}" PROPERTIES LABELS "scene;garment" TIMEOUT 21600)
    endif()
endforeach()

# "SKIP:" in the output means no adapter to test on. The timeout leaves room for the shaders'
# compilation, minutes on their first run on Windows.
foreach(test IN LISTS fuail-gpu-scene-tests_TESTS)
    set_tests_properties("${test}" PROPERTIES LABELS "scene;gpu" SKIP_REGULAR_EXPRESSION "SKIP:"
        TIMEOUT 1200)
    if(test MATCHES "on the runway")
        set_tests_properties("${test}" PROPERTIES LABELS "scene;gpu;garment" TIMEOUT 7200)
    endif()
endforeach()
