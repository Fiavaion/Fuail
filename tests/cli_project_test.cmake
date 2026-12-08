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

# Sewing from the command line (FR-SEW-01, FR-SEW-03, FR-SEW-04): a skirt's 300 mm top edge
# gathered onto a band's 150 mm lower edge. At 10 mm the seam gets match_counts(300, 150) = 23
# segments, so 24 vertex pairs. Reversing the band's side twists the seam.
file(WRITE "${WORK}/gather.json" [=[
[{"command": "piece.create_rectangle",
  "args": {"id": "a0000000-0000-4000-8000-000000000001", "name": "Skirt", "origin": [0, 0],
           "width": 300, "height": 200,
           "node_ids": ["a0000000-0000-4000-8000-000000000010", "a0000000-0000-4000-8000-000000000011",
                        "a0000000-0000-4000-8000-000000000012", "a0000000-0000-4000-8000-000000000013"]}},
 {"command": "piece.create_rectangle",
  "args": {"id": "b0000000-0000-4000-8000-000000000001", "name": "Band", "origin": [400, 0],
           "width": 150, "height": 60,
           "node_ids": ["b0000000-0000-4000-8000-000000000010", "b0000000-0000-4000-8000-000000000011",
                        "b0000000-0000-4000-8000-000000000012", "b0000000-0000-4000-8000-000000000013"]}},
 {"command": "seam.create",
  "args": {"id": "c0000000-0000-4000-8000-000000000001",
           "a": [{"piece": "a0000000-0000-4000-8000-000000000001",
                  "from": {"edge": "a0000000-0000-4000-8000-000000000012", "fraction": 0},
                  "to": {"edge": "a0000000-0000-4000-8000-000000000012", "fraction": 1}}],
           "b": [{"piece": "b0000000-0000-4000-8000-000000000001",
                  "from": {"edge": "b0000000-0000-4000-8000-000000000010", "fraction": 0},
                  "to": {"edge": "b0000000-0000-4000-8000-000000000010", "fraction": 1},
                  "reversed": true}]}}]
]=])
cli(0 run "${WORK}/gather.json" --out "${WORK}/gather.fuail")
cli(0 info "${WORK}/gather.fuail")
if(NOT out MATCHES "seam c0000000-0000-4000-8000-000000000001: side A 300.0 mm, side B 150.0 mm, mismatch 150.0 mm\n"
   OR out MATCHES "twisted")
    message(FATAL_ERROR "unexpected seam info:\n${out}")
endif()
cli(0 mesh "${WORK}/gather.fuail")
if(NOT out MATCHES "1 seams sewn with 24 vertex pairs; 0 darts closed with 0 vertex pairs")
    message(FATAL_ERROR "unexpected sewn mesh output:\n${out}")
endif()
file(WRITE "${WORK}/twist.json" [=[
[{"command": "seam.reverse", "args": {"seam": "c0000000-0000-4000-8000-000000000001"}}]
]=])
cli(0 run "${WORK}/twist.json" --in "${WORK}/gather.fuail" --out "${WORK}/twisted.fuail")
cli(0 info "${WORK}/twisted.fuail")
if(NOT out MATCHES "mismatch 150.0 mm, twisted")
    message(FATAL_ERROR "a reversed seam must show as twisted:\n${out}")
endif()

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

# Import and export from the command line (FR-IMP-01, FR-IMP-02, FR-EXP-05). The SVG is in
# millimetres, so its scale comes from the file; --scale 2 doubles each length.
file(WRITE "${WORK}/front.svg" [=[<svg xmlns="http://www.w3.org/2000/svg" width="200mm" height="100mm" viewBox="0 0 200 100">
<path id="Yoke" d="M10 10 H110 V60 H10 Z"/></svg>
]=])
cli(0 import "${WORK}/front.svg" --out "${WORK}/imported.fuail")
if(NOT out MATCHES "Imported 1 pieces" OR NOT out MATCHES "Scale: 1 mm per drawing unit\\.")
    message(FATAL_ERROR "unexpected import output:\n${out}")
endif()
cli(0 import "${WORK}/front.svg" --in "${WORK}/imported.fuail" --out "${WORK}/imported.fuail"
    --scale 2)
cli(0 info "${WORK}/imported.fuail")
if(NOT out MATCHES "2 pieces" OR NOT out MATCHES "Yoke: cut 1, 4 points, area 5000.0 mm"
   OR NOT out MATCHES "area 20000.0 mm")
    message(FATAL_ERROR "unexpected info after import:\n${out}")
endif()
cli(0 export-svg "${WORK}/imported.fuail" --out "${WORK}/exported.svg")
cli(0 import "${WORK}/exported.svg" --out "${WORK}/round.fuail")
cli(0 info "${WORK}/round.fuail")
if(NOT out MATCHES "area 5000.0 mm" OR NOT out MATCHES "area 20000.0 mm")
    message(FATAL_ERROR "export then import changed the pieces:\n${out}")
endif()
cli(1 export-svg "${WORK}/imported.fuail" --out "${WORK}/exported.svg")
cli(1 import "${WORK}/sleeve.json" --out "${WORK}/wrong.fuail")
cli(1 import "${WORK}/front.svg" --out "${WORK}/scaled.fuail" --scale -1)
cli(2 info "${WORK}/two.fuail" --scale 2)
