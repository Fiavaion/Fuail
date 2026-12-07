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

# Meshing from the command line (FR-SIM-01): a 250 x 420 mm rectangle at 10 mm is about
# 105000 / 43.3 = 2425 equilateral triangles.
cli(0 mesh "${WORK}/two.fuail")
if(NOT out MATCHES "Front: [0-9]+ vertices, 2[34][0-9][0-9] triangles"
   OR NOT out MATCHES "Sleeve head: [0-9]+ vertices")
    message(FATAL_ERROR "unexpected mesh output:\n${out}")
endif()
cli(1 mesh "${WORK}/two.fuail" --distance 2)
cli(2 info "${WORK}/two.fuail" --distance 5)

# An existing project is never replaced by accident: `new` and `run --out` refuse it unless
# --force is given, except when the output is the input being edited.
cli(1 new "${WORK}/two.fuail")
if(NOT out MATCHES "already exists")
    message(FATAL_ERROR "new over an existing project must refuse:\n${out}")
endif()
cli(1 run "${WORK}/sleeve.json" --out "${WORK}/two.fuail")
file(SHA256 "${WORK}/two.fuail" after)
if(NOT after STREQUAL first)
    message(FATAL_ERROR "a refused run changed the existing project")
endif()
cli(0 run "${WORK}/nothing.json" --in "${WORK}/two.fuail" --out "${WORK}/two.fuail")
cli(0 new "${WORK}/again.fuail" --force)
cli(0 info "${WORK}/again.fuail")
if(NOT out MATCHES "0 pieces")
    message(FATAL_ERROR "new --force must replace the project:\n${out}")
endif()

# A deeply nested script is refused before anything walks it (it used to overflow the stack).
string(REPEAT "[" 20000 open)
string(REPEAT "]" 20000 close)
file(WRITE "${WORK}/deep.json" "[{\"command\": \"piece.delete\", \"args\": {\"piece\": ${open}${close}}}]")
cli(1 run "${WORK}/deep.json" --out "${WORK}/deep.fuail")
if(EXISTS "${WORK}/deep.fuail" OR NOT out MATCHES "nested more than 64")
    message(FATAL_ERROR "a deeply nested script must be refused:\n${out}")
endif()
