# fuail-cli simulate (FR-APP-09, M2 criterion C12; FR-SIM-02, FR-SIM-08, FR-EXP-01): a front and a
# back sewn welded along one side, placed upright side by side, drape for 30 frames at Draft and
# are written as OBJ in metres. The OBJ must parse, hold one vertex per mesh vertex, every position
# finite, and every vertex well below where the pieces started: with no body yet they fall freely.
# Usage: cmake -DCLI=<fuail-cli> -DWORK=<scratch dir> -P cli_simulate_test.cmake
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

# Front [0, 200] x [0, 300] mm and Back [300, 500] x [0, 300] mm; Front's right edge sewn to Back's
# left edge. Placed with their centres at (-100, 1150, 0) and (100, 1150, 0) mm, so the seam's two
# sides meet at x = 0 and the garment starts between 1000 and 1300 mm up. The project asks for
# Normal quality; --quality draft overrides it.
file(WRITE "${WORK}/garment.json" [=[
[{"command": "piece.create_rectangle",
  "args": {"id": "a0000000-0000-4000-8000-000000000001", "name": "Front", "origin": [0, 0],
           "width": 200, "height": 300,
           "node_ids": ["a0000000-0000-4000-8000-000000000010", "a0000000-0000-4000-8000-000000000011",
                        "a0000000-0000-4000-8000-000000000012", "a0000000-0000-4000-8000-000000000013"]}},
 {"command": "piece.create_rectangle",
  "args": {"id": "b0000000-0000-4000-8000-000000000001", "name": "Back", "origin": [300, 0],
           "width": 200, "height": 300,
           "node_ids": ["b0000000-0000-4000-8000-000000000010", "b0000000-0000-4000-8000-000000000011",
                        "b0000000-0000-4000-8000-000000000012", "b0000000-0000-4000-8000-000000000013"]}},
 {"command": "seam.create",
  "args": {"id": "c0000000-0000-4000-8000-000000000001",
           "a": [{"piece": "a0000000-0000-4000-8000-000000000001",
                  "from": {"edge": "a0000000-0000-4000-8000-000000000011", "fraction": 0},
                  "to": {"edge": "a0000000-0000-4000-8000-000000000011", "fraction": 1}}],
           "b": [{"piece": "b0000000-0000-4000-8000-000000000001",
                  "from": {"edge": "b0000000-0000-4000-8000-000000000013", "fraction": 0},
                  "to": {"edge": "b0000000-0000-4000-8000-000000000013", "fraction": 1},
                  "reversed": true}]}},
 {"command": "seam.set_welded",
  "args": {"seam": "c0000000-0000-4000-8000-000000000001", "welded": true}},
 {"command": "piece.place",
  "args": {"piece": "a0000000-0000-4000-8000-000000000001", "position_mm": [-100, 1150, 0],
           "rotation_deg": [0, 0, 0]}},
 {"command": "piece.place",
  "args": {"piece": "b0000000-0000-4000-8000-000000000001", "position_mm": [100, 1150, 0],
           "rotation_deg": [0, 0, 0]}},
 {"command": "scene.set_simulation", "args": {"quality": "normal", "solver": "auto"}}]
]=])
cli(0 run "${WORK}/garment.json" --out "${WORK}/garment.fuail")

# The mesh at Draft's 20 mm particle distance: one OBJ vertex per mesh vertex, unwelded.
cli(0 mesh "${WORK}/garment.fuail" --distance 20)
string(REGEX MATCH "Front: ([0-9]+) vertices" unused "${out}")
set(front ${CMAKE_MATCH_1})
string(REGEX MATCH "Back: ([0-9]+) vertices" unused "${out}")
math(EXPR expected "${front} + ${CMAKE_MATCH_1}")

cli(0 simulate "${WORK}/garment.fuail" --frames 30 --quality draft --solver cpu
    --export-obj "${WORK}/draped.obj" --units m)
if(NOT out MATCHES "without a body"
   OR NOT out MATCHES "2 pieces, ${expected} points, meshed at 20.0 mm, draft quality"
   OR NOT out MATCHES "frame 30 of 30: 1.00 s of cloth time"
   OR NOT out MATCHES "Simulated 30 frames [(]1.00 s of cloth time[)] in [0-9.]+ s"
   OR NOT out MATCHES "Wrote .*draped.obj [(]2 pieces, ${expected} vertices, [0-9]+ faces[)]")
    message(FATAL_ERROR "unexpected simulate output:\n${out}")
endif()

file(READ "${WORK}/draped.obj" obj)
if(NOT obj MATCHES "# units: m [(]1 unit = 1000 mm[)]\n"
   OR NOT obj MATCHES "# axes: world; y up" OR NOT obj MATCHES "# uv_scale_mm: 500 "
   OR NOT obj MATCHES "\no Front\n" OR NOT obj MATCHES "\no Back\n")
    message(FATAL_ERROR "unexpected OBJ header or objects:\n${obj}")
endif()
file(STRINGS "${WORK}/draped.obj" vertices REGEX "^v ")
list(LENGTH vertices count)
if(NOT count EQUAL expected)
    message(FATAL_ERROR "the OBJ has ${count} vertices, the mesh ${expected}")
endif()
# Free fall with the presets' damping of 2/s drops about 2.8 m in 1 s; every vertex must be at
# least 0.5 m below the lowest start (1.0 m), and finite.
set(number "-?[0-9]+([.][0-9]+)?(e[-+]?[0-9]+)?")
foreach(line IN LISTS vertices)
    if(NOT line MATCHES "^v (${number}) (${number}) (${number})$")
        message(FATAL_ERROR "not a finite OBJ vertex: ${line}")
    endif()
    if(NOT CMAKE_MATCH_4 LESS 0.5)
        message(FATAL_ERROR "a vertex did not fall: ${line}")
    endif()
endforeach()
file(STRINGS "${WORK}/draped.obj" uvs REGEX "^vt ")
list(LENGTH uvs uv_count)
if(NOT uv_count EQUAL expected)
    message(FATAL_ERROR "the OBJ has ${uv_count} UVs, the mesh ${expected} vertices")
endif()

# The OBJ is not replaced without --force; bad values are refused with the reason; OBJ options
# need --export-obj, and simulate's options belong to simulate.
cli(1 simulate "${WORK}/garment.fuail" --frames 1 --export-obj "${WORK}/draped.obj")
if(NOT out MATCHES "already exists")
    message(FATAL_ERROR "simulate must not replace an OBJ without --force:\n${out}")
endif()
cli(0 simulate "${WORK}/garment.fuail" --frames 1 --quality draft --export-obj "${WORK}/draped.obj"
    --force)
# auto (FR-SIM-11): the GPU solver on a hardware adapter, otherwise the CPU solver with the reason.
cli(0 simulate "${WORK}/garment.fuail" --frames 1 --quality draft --solver auto)
if(NOT out MATCHES "draft quality, GPU solver on "
   AND NOT out MATCHES "graphics card.*so the garment is draped on the CPU solver")
    message(FATAL_ERROR "auto must run on the GPU solver or say why not:\n${out}")
endif()
cli(1 simulate "${WORK}/garment.fuail" --frames 0)
if(NOT out MATCHES "whole number from 1 to")
    message(FATAL_ERROR "a bad frame count must be refused:\n${out}")
endif()
cli(1 simulate "${WORK}/garment.fuail" --quality ultra)
if(NOT out MATCHES "draft, normal or fine, not ultra")
    message(FATAL_ERROR "a bad quality must be refused:\n${out}")
endif()
cli(1 simulate "${WORK}/garment.fuail" --solver gpu)
if(NOT out MATCHES "must be auto or cpu, not gpu")
    message(FATAL_ERROR "a bad solver must be refused:\n${out}")
endif()
cli(2 simulate "${WORK}/garment.fuail" --units m)
cli(2 simulate "${WORK}/garment.fuail" --out "${WORK}/x.obj")
cli(2 info "${WORK}/garment.fuail" --frames 3)
cli(2 export-obj "${WORK}/garment.fuail" --out "${WORK}/flat.obj" --quality fine)

# A tack to the body is refused until body contact reaches the build, with the reason.
file(WRITE "${WORK}/tack.json" [=[
[{"command": "tack.add",
  "args": {"id": "d0000000-0000-4000-8000-000000000002",
           "a": {"piece": "a0000000-0000-4000-8000-000000000001", "point_mm": [100, 290]},
           "b": {"body_mm": [0, 1050, 110]}}}]
]=])
cli(0 run "${WORK}/tack.json" --in "${WORK}/garment.fuail" --out "${WORK}/tacked.fuail")
cli(1 simulate "${WORK}/tacked.fuail" --frames 1)
if(NOT out MATCHES "Tack d0000000-0000-4000-8000-000000000002 holds the cloth to the body")
    message(FATAL_ERROR "a body tack must be refused with its reason:\n${out}")
endif()
