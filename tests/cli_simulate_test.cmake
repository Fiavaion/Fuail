# fuail-cli simulate (FR-APP-09, M2 criterion C12; FR-SIM-02, FR-SIM-03, FR-SIM-08, FR-SEW-09,
# FR-EXP-01). A front and a back sewn welded along one side, placed upright side by side in front of
# the built-in body, drape for 30 frames at Draft and are written as OBJ in metres. The OBJ must
# parse, hold one vertex per mesh vertex, every position finite, and every vertex well below where
# the pieces started: clear of the body, they fall freely. A poncho dropped round the built-in
# body's neck drapes for 60 frames at Draft with no point inside the body (M2 criterion C7), and a
# tack to the body simulates.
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
# left edge. Placed with their centres at (-100, 1150, 600) and (100, 1150, 600) mm, so the seam's
# two sides meet at x = 0 and the garment starts between 1000 and 1300 mm up, 600 mm in front of
# the body's centre line (no part of the body reaches 400 mm forward). The project asks for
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
  "args": {"piece": "a0000000-0000-4000-8000-000000000001", "position_mm": [-100, 1150, 600],
           "rotation_deg": [0, 0, 0]}},
 {"command": "piece.place",
  "args": {"piece": "b0000000-0000-4000-8000-000000000001", "position_mm": [100, 1150, 600],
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
if(NOT out MATCHES "2 pieces, ${expected} points, meshed at 20.0 mm, draft quality"
   OR NOT out MATCHES "frame 30 of 30: 1.00 s of cloth time"
   OR NOT out MATCHES "Simulated 30 frames [(]1.00 s of cloth time[)] in [0-9.]+ s"
   OR NOT out MATCHES "Closest point of the garment to the body: [0-9]+[.][0-9][0-9] mm"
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
# The garment as .glb (FR-EXP-02): a binary glTF file, "glTF" and version 2 at its head.
file(REMOVE "${WORK}/draped.glb")
cli(0 simulate "${WORK}/garment.fuail" --frames 1 --quality draft --export-glb "${WORK}/draped.glb"
    --thick)
file(READ "${WORK}/draped.glb" head LIMIT 8 HEX)
if(NOT head STREQUAL "676c544602000000")
    message(FATAL_ERROR "not a .glb file: it starts ${head}")
endif()
cli(1 simulate "${WORK}/garment.fuail" --frames 1 --export-glb "${WORK}/draped.glb")
if(NOT out MATCHES "already exists")
    message(FATAL_ERROR "simulate must not replace a .glb without --force:\n${out}")
endif()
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

# A tack to the body (FR-SEW-09) simulates: a spring from the cloth point to the body point.
file(WRITE "${WORK}/tack.json" [=[
[{"command": "tack.add",
  "args": {"id": "d0000000-0000-4000-8000-000000000002",
           "a": {"piece": "a0000000-0000-4000-8000-000000000001", "point_mm": [100, 290]},
           "b": {"body_mm": [0, 1050, 110]}}}]
]=])
cli(0 run "${WORK}/tack.json" --in "${WORK}/garment.fuail" --out "${WORK}/tacked.fuail")
cli(0 simulate "${WORK}/tacked.fuail" --frames 1 --quality draft)

# A 700 x 500 mm calico poncho with a neck hole 280 mm across (a 16-gon), laid flat round the
# built-in body's neck just above its shoulders (the body stands on y = 0; the neck is at about
# y = 1583 mm, z = 50 mm), drapes for 60 frames (2 s) at Draft. The CLI reports the least signed
# distance of any point to the body; it must be at least 0: no point inside. The draped OBJ is
# kept for viewing beside the body.
file(WRITE "${WORK}/poncho.json" [=[
[{"command": "piece.create_rectangle",
  "args": {"id": "e0000000-0000-4000-8000-000000000001", "name": "Poncho", "origin": [0, 0],
           "width": 700, "height": 500,
           "node_ids": ["e0000000-0000-4000-8000-000000000010", "e0000000-0000-4000-8000-000000000011",
                        "e0000000-0000-4000-8000-000000000012", "e0000000-0000-4000-8000-000000000013"]}},
 {"command": "hole.add",
  "args": {"piece": "e0000000-0000-4000-8000-000000000001", "id": "e0000000-0000-4000-8000-000000000002",
           "points": [[490, 250], [479.343, 196.424], [448.995, 151.005], [403.576, 120.657],
                      [350, 110], [296.424, 120.657], [251.005, 151.005], [220.657, 196.424],
                      [210, 250], [220.657, 303.576], [251.005, 348.995], [296.424, 379.343],
                      [350, 390], [403.576, 379.343], [448.995, 348.995], [479.343, 303.576]],
           "node_ids": ["e0000000-0000-4000-8000-000000000020", "e0000000-0000-4000-8000-000000000021",
                        "e0000000-0000-4000-8000-000000000022", "e0000000-0000-4000-8000-000000000023",
                        "e0000000-0000-4000-8000-000000000024", "e0000000-0000-4000-8000-000000000025",
                        "e0000000-0000-4000-8000-000000000026", "e0000000-0000-4000-8000-000000000027",
                        "e0000000-0000-4000-8000-000000000028", "e0000000-0000-4000-8000-000000000029",
                        "e0000000-0000-4000-8000-00000000002a", "e0000000-0000-4000-8000-00000000002b",
                        "e0000000-0000-4000-8000-00000000002c", "e0000000-0000-4000-8000-00000000002d",
                        "e0000000-0000-4000-8000-00000000002e", "e0000000-0000-4000-8000-00000000002f"]}},
 {"command": "piece.place",
  "args": {"piece": "e0000000-0000-4000-8000-000000000001", "position_mm": [0, 1583, 50],
           "rotation_deg": [-90, 0, 0]}},
 {"command": "scene.set_simulation", "args": {"quality": "draft", "solver": "auto"}}]
]=])
cli(0 run "${WORK}/poncho.json" --out "${WORK}/poncho.fuail")
cli(0 simulate "${WORK}/poncho.fuail" --frames 60 --export-obj "${WORK}/poncho.obj")
message(STATUS "poncho on the built-in body:\n${out}")
if(NOT out MATCHES "Closest point of the garment to the body: (-?[0-9]+[.][0-9][0-9]) mm")
    message(FATAL_ERROR "simulate must report the garment's least distance to the body:\n${out}")
endif()
if(CMAKE_MATCH_1 LESS 0)
    message(FATAL_ERROR "a point of the poncho ended ${CMAKE_MATCH_1} mm inside the body:\n${out}")
endif()
