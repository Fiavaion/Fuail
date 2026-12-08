# FR-APP-02: fuail-app --screenshot writes a non-empty PNG whose size is the window's.
# Script mode: cmake -DAPP=<fuail-app> -DOUTPUT=<file.png> -DLANG=<en|ga> -DSCALE=<1.0..2.0>
#              -P app_screenshot_test.cmake
# Prints "SKIP:" (the test's SKIP_REGULAR_EXPRESSION) when the app exits 77: no display or GPU.
# With -DCLI=<fuail-cli> -DWORK=<scratch dir> -DPRESETS=<fuail-core/fabrics> it first makes a
# project with a piece and two fabrics, one assigned, and a fabric library folder holding a good
# and a broken .fufab file, and opens both, so the Fabric panel is drawn with content (FR-FAB-01,
# FR-FAB-02, FR-FAB-06). With -DCLI=<fuail-cli> -DWORK=<scratch dir> -DSCENE=seams it instead
# makes three pieces joined by a straight seam, a 1:N seam with a mismatch and a twisted seam, and
# opens that, so the Pattern panel draws seams (FR-SEW-04).
foreach(var APP OUTPUT LANG SCALE)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "app_screenshot_test.cmake: ${var} is not set")
    endif()
endforeach()

set(extra)
if(DEFINED CLI AND SCENE STREQUAL "seams")
    file(REMOVE_RECURSE "${WORK}")
    file(MAKE_DIRECTORY "${WORK}")
    # Rectangle nodes run (x, y), (x + w, y), (x + w, y + h), (x, y + h); each edge is named by
    # the node it starts at. seam.reverse turns the first two the right way round; the third
    # stays twisted.
    file(WRITE "${WORK}/script.json" [=[
[{"command": "piece.create_rectangle",
  "args": {"id": "10000000-0000-4000-8000-000000000001", "name": "Front", "origin": [0, 0],
           "width": 250, "height": 420,
           "node_ids": ["10000000-0000-4000-8000-000000000010",
                        "10000000-0000-4000-8000-000000000011",
                        "10000000-0000-4000-8000-000000000012",
                        "10000000-0000-4000-8000-000000000013"]}},
 {"command": "piece.create_rectangle",
  "args": {"id": "20000000-0000-4000-8000-000000000001", "name": "Back", "origin": [350, 0],
           "width": 250, "height": 420,
           "node_ids": ["20000000-0000-4000-8000-000000000010",
                        "20000000-0000-4000-8000-000000000011",
                        "20000000-0000-4000-8000-000000000012",
                        "20000000-0000-4000-8000-000000000013"]}},
 {"command": "piece.create_rectangle",
  "args": {"id": "30000000-0000-4000-8000-000000000001", "name": "Sleeve", "origin": [700, 0],
           "width": 200, "height": 300,
           "node_ids": ["30000000-0000-4000-8000-000000000010",
                        "30000000-0000-4000-8000-000000000011",
                        "30000000-0000-4000-8000-000000000012",
                        "30000000-0000-4000-8000-000000000013"]}},
 {"command": "seam.create",
  "args": {"id": "40000000-0000-4000-8000-000000000001",
           "a": [{"piece": "10000000-0000-4000-8000-000000000001",
                  "from": {"edge": "10000000-0000-4000-8000-000000000011", "fraction": 0},
                  "to": {"edge": "10000000-0000-4000-8000-000000000011", "fraction": 1}}],
           "b": [{"piece": "20000000-0000-4000-8000-000000000001",
                  "from": {"edge": "20000000-0000-4000-8000-000000000013", "fraction": 0},
                  "to": {"edge": "20000000-0000-4000-8000-000000000013", "fraction": 1}}]}},
 {"command": "seam.create",
  "args": {"id": "40000000-0000-4000-8000-000000000002",
           "a": [{"piece": "30000000-0000-4000-8000-000000000001",
                  "from": {"edge": "30000000-0000-4000-8000-000000000012", "fraction": 0},
                  "to": {"edge": "30000000-0000-4000-8000-000000000012", "fraction": 1}}],
           "b": [{"piece": "20000000-0000-4000-8000-000000000001",
                  "from": {"edge": "20000000-0000-4000-8000-000000000012", "fraction": 0},
                  "to": {"edge": "20000000-0000-4000-8000-000000000012", "fraction": 0.6}},
                 {"piece": "10000000-0000-4000-8000-000000000001",
                  "from": {"edge": "10000000-0000-4000-8000-000000000012", "fraction": 0.4},
                  "to": {"edge": "10000000-0000-4000-8000-000000000012", "fraction": 1}}]}},
 {"command": "seam.create",
  "args": {"id": "40000000-0000-4000-8000-000000000003",
           "a": [{"piece": "20000000-0000-4000-8000-000000000001",
                  "from": {"edge": "20000000-0000-4000-8000-000000000011", "fraction": 0},
                  "to": {"edge": "20000000-0000-4000-8000-000000000011", "fraction": 1}}],
           "b": [{"piece": "30000000-0000-4000-8000-000000000001",
                  "from": {"edge": "30000000-0000-4000-8000-000000000013", "fraction": 0},
                  "to": {"edge": "30000000-0000-4000-8000-000000000013", "fraction": 1}}]}},
 {"command": "seam.reverse", "args": {"seam": "40000000-0000-4000-8000-000000000001"}},
 {"command": "seam.reverse", "args": {"seam": "40000000-0000-4000-8000-000000000002"}}]
]=])
    execute_process(COMMAND "${CLI}" run "${WORK}/script.json" --out "${WORK}/seams.fuail"
                    RESULT_VARIABLE made OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT made EQUAL 0)
        message(FATAL_ERROR "fuail-cli could not make the project:\n${out}${err}")
    endif()
    set(extra --open "${WORK}/seams.fuail")
elseif(DEFINED CLI)
    file(REMOVE_RECURSE "${WORK}")
    file(MAKE_DIRECTORY "${WORK}/library")
    file(COPY "${PRESETS}/satin.fufab" DESTINATION "${WORK}/library")
    file(WRITE "${WORK}/library/broken.fufab" "{")
    file(WRITE "${WORK}/script.json" [=[
[{"command": "piece.create_rectangle",
  "args": {"id": "0b7a3c5e-1f2d-4c3b-9a8e-7d6c5b4a3f2e", "name": "Front",
           "origin": [0, 0], "width": 250, "height": 420}},
 {"command": "fabric.add_preset",
  "args": {"id": "7c1d2e3f-4a5b-4c6d-8e7f-9a0b1c2d3e4f", "preset": "denim"}},
 {"command": "fabric.add_preset", "args": {"preset": "cotton_jersey"}},
 {"command": "fabric.assign",
  "args": {"pieces": ["0b7a3c5e-1f2d-4c3b-9a8e-7d6c5b4a3f2e"],
           "fabric": "7c1d2e3f-4a5b-4c6d-8e7f-9a0b1c2d3e4f"}}]
]=])
    execute_process(COMMAND "${CLI}" run "${WORK}/script.json" --out "${WORK}/fabrics.fuail"
                    RESULT_VARIABLE made OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT made EQUAL 0)
        message(FATAL_ERROR "fuail-cli could not make the project:\n${out}${err}")
    endif()
    set(extra --open "${WORK}/fabrics.fuail" --fabric-library "${WORK}/library")
endif()

file(REMOVE "${OUTPUT}")
execute_process(
    COMMAND "${APP}" --lang ${LANG} --ui-scale ${SCALE} --screenshot "${OUTPUT}" --frames 3
            ${extra}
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
