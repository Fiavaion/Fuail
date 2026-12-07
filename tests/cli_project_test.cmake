# Drives fuail-cli through a project's life (FR-APP-09, FR-APP-10, FR-APP-01): run a script into a
# new project, add to it, describe it, and check that a failing script saves nothing.
# Usage: cmake -DCLI=<fuail-cli> -DWORK=<scratch dir> -P cli_project_test.cmake
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

function(cli expect_code)
    execute_process(COMMAND "${CLI}" ${ARGN} RESULT_VARIABLE code OUTPUT_VARIABLE out
                    ERROR_VARIABLE err)
    if(NOT code EQUAL expect_code)
        message(FATAL_ERROR "fuail-cli ${ARGN}: exit ${code}, expected ${expect_code}\n${out}${err}")
    endif()
    set(out "${out}${err}" PARENT_SCOPE)
endfunction()

file(WRITE "${WORK}/front.json" [=[
[{"command": "piece.create_rectangle",
  "args": {"id": "0b7a3c5e-1f2d-4c3b-9a8e-7d6c5b4a3f2e", "name": "Front",
           "origin": [0, 0], "width": 250, "height": 420}},
 {"command": "piece.set_quantity",
  "args": {"piece": "0b7a3c5e-1f2d-4c3b-9a8e-7d6c5b4a3f2e", "quantity": 2}}]
]=])
file(WRITE "${WORK}/sleeve.json" [=[
[{"command": "piece.create_circle", "args": {"name": "Sleeve head", "centre": [600, 0], "radius": 100}}]
]=])
file(WRITE "${WORK}/broken.json" [=[
[{"command": "piece.delete", "args": {"piece": "11111111-2222-4333-8444-555555555555"}}]
]=])

cli(0 run "${WORK}/front.json" --out "${WORK}/one.fuail")
cli(0 run "${WORK}/sleeve.json" --in "${WORK}/one.fuail" --out "${WORK}/two.fuail")
cli(0 info "${WORK}/two.fuail")
if(NOT out MATCHES "2 pieces" OR NOT out MATCHES "Front: cut 2, 4 points, area 105000.0 mm"
   OR NOT out MATCHES "Sleeve head")
    message(FATAL_ERROR "unexpected info output:\n${out}")
endif()

cli(1 run "${WORK}/broken.json" --in "${WORK}/two.fuail" --out "${WORK}/three.fuail")
if(EXISTS "${WORK}/three.fuail" OR NOT out MATCHES "Step 1 \\(piece.delete\\)")
    message(FATAL_ERROR "a failed script must report its step and save nothing:\n${out}")
endif()

cli(0 commands)
if(NOT out MATCHES "\"name\": \"node.insert\"")
    message(FATAL_ERROR "command list lacks node.insert")
endif()

# Re-saving an unchanged project gives the same bytes (D13). (Running a script again does not:
# new objects get new random UUIDs.)
file(WRITE "${WORK}/nothing.json" "[]")
cli(0 run "${WORK}/nothing.json" --in "${WORK}/two.fuail" --out "${WORK}/again.fuail")
file(SHA256 "${WORK}/two.fuail" first)
file(SHA256 "${WORK}/again.fuail" second)
if(NOT first STREQUAL second)
    message(FATAL_ERROR "saving the same project twice gave different bytes")
endif()
