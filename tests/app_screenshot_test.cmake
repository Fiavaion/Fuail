# FR-APP-02: fuail-app --screenshot writes a non-empty PNG whose size is the window's.
# Script mode: cmake -DAPP=<fuail-app> -DOUTPUT=<file.png> -DLANG=<en|ga> -DSCALE=<1.0..2.0>
#              -P app_screenshot_test.cmake
# Prints "SKIP:" (the test's SKIP_REGULAR_EXPRESSION) when the app exits 77: no display or GPU.
foreach(var APP OUTPUT LANG SCALE)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "app_screenshot_test.cmake: ${var} is not set")
    endif()
endforeach()

file(REMOVE "${OUTPUT}")
execute_process(
    COMMAND "${APP}" --lang ${LANG} --ui-scale ${SCALE} --screenshot "${OUTPUT}" --frames 3
    RESULT_VARIABLE result
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr
    # The app writes UTF-8 ("×", Irish text); the default decodes with the console code page.
    ENCODING UTF8)
message("${stdout}${stderr}")
if(result EQUAL 77)
    message("SKIP: fuail-app found no display or GPU adapter")
    return()
endif()
if(NOT result EQUAL 0)
    message(FATAL_ERROR "fuail-app exited with ${result}")
endif()

# The app reports the size of the frame it captured: "... a 2560 × 1600 pixel screenshot ...".
if(NOT stdout MATCHES "([0-9]+) × ([0-9]+)")
    message(FATAL_ERROR "fuail-app did not report the screenshot size")
endif()
set(reported_width ${CMAKE_MATCH_1})
set(reported_height ${CMAKE_MATCH_2})

if(NOT EXISTS "${OUTPUT}")
    message(FATAL_ERROR "${OUTPUT} was not written")
endif()
file(SIZE "${OUTPUT}" size)
# The PNG signature, then the IHDR chunk with big-endian width and height at bytes 16 to 23.
file(READ "${OUTPUT}" header LIMIT 24 HEX)
string(SUBSTRING "${header}" 0 32 signature)
if(NOT signature STREQUAL "89504e470d0a1a0a0000000d49484452")
    message(FATAL_ERROR "${OUTPUT} is not a PNG file")
endif()
string(SUBSTRING "${header}" 32 8 width_hex)
string(SUBSTRING "${header}" 40 8 height_hex)
math(EXPR width "0x${width_hex}")
math(EXPR height "0x${height_hex}")
if(NOT width EQUAL reported_width OR NOT height EQUAL reported_height)
    message(FATAL_ERROR "PNG is ${width}x${height}; the window was "
                        "${reported_width}x${reported_height}")
endif()
# A blank PNG of this size compresses to a few kilobytes; a drawn UI with text does not.
if(size LESS 8192)
    message(FATAL_ERROR "${OUTPUT} is only ${size} bytes; the frame looks empty")
endif()
message("PASS: ${width}x${height} PNG, ${size} bytes")
