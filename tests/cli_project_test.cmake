# Drives fuail-cli through a project's life (FR-APP-09, FR-APP-10, FR-APP-01): run a script into a
# new project, add to it, describe it, and check that a failing script saves nothing; list and
# check fabrics (FR-FAB-03, FR-FAB-06); export the mesh as OBJ (FR-EXP-01).
# Usage: cmake -DCLI=<fuail-cli> -DWORK=<scratch dir> -DPRESETS=<fuail-core/fabrics>
#        -P cli_project_test.cmake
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

# The drape set-up from the command line (ADR 0005, FR-SEW-05, FR-SEW-09, FR-SIM-02, 06, 08): the
# commands are listed with their schemas, and a script welds the seam, pins and tacks the skirt,
# places it, freezes the band and sets the simulation.
cli(0 commands)
string(JSON count LENGTH "${out}")
math(EXPR last "${count} - 1")
set(listed "")
foreach(i RANGE ${last})
    string(JSON name GET "${out}" ${i} name)
    list(APPEND listed ${name})
    if(name STREQUAL "scene.set_simulation")
        string(JSON maximum GET "${out}" ${i} arguments properties particle_distance_mm maximum)
        if(NOT maximum EQUAL 30)
            message(FATAL_ERROR "scene.set_simulation's schema lacks the particle distance range")
        endif()
    endif()
endforeach()
foreach(name seam.set_welded pin.add pin.delete tack.add tack.delete piece.place piece.freeze
             body.import body.set_parameters scene.set_simulation)
    if(NOT name IN_LIST listed)
        message(FATAL_ERROR "command list lacks ${name}")
    endif()
endforeach()
file(WRITE "${WORK}/drape.json" [=[
[{"command": "seam.set_welded",
  "args": {"seam": "c0000000-0000-4000-8000-000000000001", "welded": true}},
 {"command": "pin.add",
  "args": {"id": "d0000000-0000-4000-8000-000000000001",
           "at": {"piece": "a0000000-0000-4000-8000-000000000001", "point_mm": [0, 200]},
           "world_mm": [-150, 1400, 120]}},
 {"command": "tack.add",
  "args": {"id": "d0000000-0000-4000-8000-000000000002",
           "a": {"piece": "a0000000-0000-4000-8000-000000000001", "point_mm": [150, 190]},
           "b": {"body_mm": [0, 1050, 110]}}},
 {"command": "piece.place",
  "args": {"piece": "a0000000-0000-4000-8000-000000000001", "position_mm": [0, 900, 150],
           "rotation_deg": [0, 0, 0], "wrap_radius_mm": 170}},
 {"command": "piece.freeze", "args": {"piece": "b0000000-0000-4000-8000-000000000001", "frozen": true}},
 {"command": "scene.set_simulation",
  "args": {"quality": "fine", "solver": "cpu", "substeps": 10, "iterations": 20}}]
]=])
cli(0 run "${WORK}/drape.json" --in "${WORK}/gather.fuail" --out "${WORK}/drape.fuail")
file(ARCHIVE_EXTRACT INPUT "${WORK}/drape.fuail" DESTINATION "${WORK}/drape" PATTERNS project.json)
file(READ "${WORK}/drape/project.json" project)
string(JSON schema GET "${project}" schema)
string(JSON welded GET "${project}" seams 0 welded)
string(JSON pin_y GET "${project}" pins 0 world_mm 1)
string(JSON body_z GET "${project}" tacks 0 b body_mm 2)
string(JSON wrap GET "${project}" scene placements 0 wrap_radius_mm)
string(JSON frozen GET "${project}" scene frozen 0)
string(JSON quality GET "${project}" scene simulation quality)
string(JSON substeps GET "${project}" scene simulation overrides substeps)
string(JSON body GET "${project}" scene body source)
if(NOT schema EQUAL 5 OR NOT welded STREQUAL "ON" OR NOT pin_y EQUAL 1400 OR NOT body_z EQUAL 110
   OR NOT wrap EQUAL 170 OR NOT frozen STREQUAL "b0000000-0000-4000-8000-000000000001"
   OR NOT quality STREQUAL "fine" OR NOT substeps EQUAL 10 OR NOT body STREQUAL "default")
    message(FATAL_ERROR "the drape script did not reach the project:\n${project}")
endif()
# A pin off its piece is refused with the reason, and nothing is saved.
file(WRITE "${WORK}/off.json" [=[
[{"command": "pin.add",
  "args": {"at": {"piece": "a0000000-0000-4000-8000-000000000001", "point_mm": [-20, 50]}}}]
]=])
cli(1 run "${WORK}/off.json" --in "${WORK}/drape.fuail" --out "${WORK}/off.fuail")
if(EXISTS "${WORK}/off.fuail" OR NOT out MATCHES "Step 1 \\(pin.add\\)")
    message(FATAL_ERROR "a pin off its piece must be refused:\n${out}")
endif()
# Deleting the skirt takes its pin, tack and placement with it.
file(WRITE "${WORK}/cut.json" [=[
[{"command": "piece.delete", "args": {"piece": "a0000000-0000-4000-8000-000000000001"}}]
]=])
cli(0 run "${WORK}/cut.json" --in "${WORK}/drape.fuail" --out "${WORK}/cut.fuail")
file(ARCHIVE_EXTRACT INPUT "${WORK}/cut.fuail" DESTINATION "${WORK}/cut" PATTERNS project.json)
file(READ "${WORK}/cut/project.json" project)
string(JSON pins LENGTH "${project}" pins)
string(JSON tacks LENGTH "${project}" tacks)
string(JSON placements LENGTH "${project}" scene placements)
string(JSON frozen LENGTH "${project}" scene frozen)
if(NOT pins EQUAL 0 OR NOT tacks EQUAL 0 OR NOT placements EQUAL 0 OR NOT frozen EQUAL 1)
    message(FATAL_ERROR "deleting a piece must take its drape data with it:\n${project}")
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
cli(0 export-dxf "${WORK}/imported.fuail" --out "${WORK}/exported.dxf")
cli(0 import "${WORK}/exported.dxf" --out "${WORK}/round_dxf.fuail")
cli(0 info "${WORK}/round_dxf.fuail")
if(NOT out MATCHES "area 5000.0 mm" OR NOT out MATCHES "area 20000.0 mm")
    message(FATAL_ERROR "DXF export then import changed the pieces:\n${out}")
endif()
# GarmentCode (FR-IMP-06): two panels sewn along one edge.
file(WRITE "${WORK}/pair.json" [=[{"properties": {"units_in_meter": 100}, "pattern": {"panels": {
"front": {"vertices": [[0,0],[10,0],[10,20],[0,20]], "edges": [{"endpoints": [0,1]},
{"endpoints": [1,2]}, {"endpoints": [2,3]}, {"endpoints": [3,0]}]},
"back": {"vertices": [[0,0],[10,0],[10,20],[0,20]], "edges": [{"endpoints": [0,1]},
{"endpoints": [1,2]}, {"endpoints": [2,3]}, {"endpoints": [3,0]}]}},
"stitches": [[{"panel": "front", "edge": 1}, {"panel": "back", "edge": 3}]]}}
]=])
cli(0 import "${WORK}/pair.json" --out "${WORK}/pair.fuail")
cli(0 mesh "${WORK}/pair.fuail")
cli(0 info "${WORK}/pair.fuail")
if(NOT out MATCHES "front: cut 1, 4 points, area 20000.0 mm" OR NOT out MATCHES "side B 200.0 mm, mismatch 0.0 mm")
    message(FATAL_ERROR "unexpected info after a GarmentCode import:\n${out}")
endif()
cli(0 export-pdf "${WORK}/imported.fuail" --out "${WORK}/exported.pdf" --paper a3)
if(NOT out MATCHES "2 pieces on 2 pages")
    message(FATAL_ERROR "unexpected paper pattern:\n${out}")
endif()
cli(1 export-pdf "${WORK}/imported.fuail" --out "${WORK}/narrow.pdf" --paper 20)
cli(2 export-svg "${WORK}/imported.fuail" --out "${WORK}/paper.svg" --paper a4)

# PDF (FR-IMP-04): two sizes on one page, told apart by their dashes, and the pages laid by hand.
set(two_sizes "100 100 200 300 re S [6 3] 0 d 90 90 220 330 re S")
string(LENGTH "${two_sizes}" length)
file(WRITE "${WORK}/sizes.pdf" "%PDF-1.7
1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj
2 0 obj<</Type/Pages/Count 1/Kids[3 0 R]/MediaBox[0 0 600 800]>>endobj
3 0 obj<</Type/Page/Parent 2 0 R/Contents 4 0 R>>endobj
4 0 obj<</Length ${length}>>stream
${two_sizes}
endstream endobj
trailer<</Root 1 0 R>>
%%EOF")
cli(0 import "${WORK}/sizes.pdf" --out "${WORK}/size.fuail" --kinds 1 --pages 1,1,10,10)
if(NOT out MATCHES "line kind 1, imported: Black, solid" OR NOT out MATCHES "line kind 2: Black, dashed" OR
   NOT out MATCHES "Imported 1 piece")
    message(FATAL_ERROR "unexpected import of one size from a PDF:\n${out}")
endif()
cli(0 info "${WORK}/size.fuail")
if(NOT out MATCHES "4 points, area 7467.1 mm")
    message(FATAL_ERROR "unexpected size chosen from a PDF:\n${out}")
endif()
cli(1 import "${WORK}/sizes.pdf" --out "${WORK}/wrong.fuail" --kinds 3)
cli(1 import "${WORK}/sizes.pdf" --out "${WORK}/wrong.fuail" --pages sideways)
cli(1 import "${WORK}/front.svg" --out "${WORK}/wrong.fuail" --kinds 1)
cli(2 info "${WORK}/two.fuail" --kinds 1)

cli(1 import "${WORK}/sleeve.json" --out "${WORK}/wrong.fuail")
cli(1 import "${WORK}/front.svg" --out "${WORK}/scaled.fuail" --scale -1)
cli(2 info "${WORK}/two.fuail" --scale 2)

# OBJ export (FR-EXP-01): the gathered skirt and band, flat, welded and thick, in metres. The
# layout runs from x = 0 (the skirt) to 550 mm (the band's right edge), so 550 mm of pattern is one
# UV unit.
cli(0 export-obj "${WORK}/gather.fuail" --out "${WORK}/flat.obj")
if(NOT out MATCHES "Wrote .*flat.obj [(]2 pieces, [0-9]+ vertices, [0-9]+ faces[)]")
    message(FATAL_ERROR "unexpected export-obj output:\n${out}")
endif()
string(REGEX MATCH "[(]2 pieces, ([0-9]+) vertices" unused "${out}")
set(unwelded ${CMAKE_MATCH_1})
cli(0 export-obj "${WORK}/gather.fuail" --out "${WORK}/welded.obj" --weld)
string(REGEX MATCH "[(]2 pieces, ([0-9]+) vertices" unused "${out}")
math(EXPR merged "${unwelded} - ${CMAKE_MATCH_1}")
if(NOT merged EQUAL 24)
    message(FATAL_ERROR "welding the 24 seam pairs merged ${merged} vertices")
endif()
cli(0 export-obj "${WORK}/gather.fuail" --out "${WORK}/thick.obj" --units m --weld --thick
    --distance 20)
file(READ "${WORK}/thick.obj" obj)
if(NOT obj MATCHES "# units: m [(]1 unit = 1000 mm[)]\n" OR NOT obj MATCHES "# seams: welded\n"
   OR NOT obj MATCHES "# shell: thick\n" OR NOT obj MATCHES "# uv_scale_mm: 550 "
   OR NOT obj MATCHES "\no garment\ng Skirt\n" OR NOT obj MATCHES "\ng Band\n")
    message(FATAL_ERROR "unexpected OBJ header or groups:\n${obj}")
endif()
cli(1 export-obj "${WORK}/gather.fuail" --out "${WORK}/flat.obj")
cli(1 export-obj "${WORK}/gather.fuail" --out "${WORK}/inches.obj" --units in)
if(NOT out MATCHES "mm, cm or m, not in")
    message(FATAL_ERROR "a bad unit must be refused:\n${out}")
endif()
cli(1 export-obj "${WORK}/gather.fuail" --out "${WORK}/fine.obj" --distance 1)
cli(2 export-svg "${WORK}/gather.fuail" --out "${WORK}/weld.svg" --weld)
cli(2 mesh "${WORK}/gather.fuail" --units m)

# Fabrics (FR-FAB-03, FR-FAB-06, FR-FAB-02): the presets are listed in the current language; a
# fabric file or a library folder is checked; fabric commands run from a script.
cli(0 fabrics)
if(NOT out MATCHES "calico: Calico, 150 g/m[^,]*, 0\\.35 mm" OR NOT out MATCHES "cotton_jersey: ")
    message(FATAL_ERROR "unexpected fabrics output:\n${out}")
endif()
cli(0 --lang ga fabrics)
if(NOT out MATCHES "calico: Calac")
    message(FATAL_ERROR "fabrics must be named in the chosen language:\n${out}")
endif()
file(MAKE_DIRECTORY "${WORK}/library")
file(READ "${PRESETS}/denim.fufab" denim)
file(WRITE "${WORK}/library/denim.fufab" "${denim}")
cli(0 fabric-check "${WORK}/library/denim.fufab")
if(NOT out MATCHES "Denim \\(12 oz twill\\)")
    message(FATAL_ERROR "unexpected fabric-check output:\n${out}")
endif()
cli(0 fabric-check "${WORK}/library")
string(REPLACE "\"damping\": 0.1" "\"damping\": 7" broken_denim "${denim}")
file(WRITE "${WORK}/library/broken.fufab" "${broken_denim}")
file(WRITE "${WORK}/library/readme.txt" "not a fabric")
cli(1 fabric-check "${WORK}/library")
if(NOT out MATCHES "broken.fufab: .*fabric.parameters.damping"
   OR NOT out MATCHES "1 fabric files are valid, 1 have problems")
    message(FATAL_ERROR "fabric-check must report the bad file and fail:\n${out}")
endif()
cli(1 fabric-check "${WORK}/library/broken.fufab")
cli(1 fabric-check "${WORK}/absent")
cli(0 fabric-check "${PRESETS}")
if(NOT out MATCHES "12 fabric files are valid, 0 have problems")
    message(FATAL_ERROR "the shipped presets must all be valid:\n${out}")
endif()

file(WRITE "${WORK}/fabrics.json" [=[
[{"command": "fabric.add_preset",
  "args": {"id": "5d0c6a1e-2b3f-4a5d-8e7f-9a0b1c2d3e4f", "preset": "denim"}},
 {"command": "fabric.set",
  "args": {"fabric": "5d0c6a1e-2b3f-4a5d-8e7f-9a0b1c2d3e4f", "parameter": "bending_warp_un_m", "value": 110}},
 {"command": "fabric.rename",
  "args": {"fabric": "5d0c6a1e-2b3f-4a5d-8e7f-9a0b1c2d3e4f", "name": "Raw denim"}},
 {"command": "fabric.assign",
  "args": {"pieces": ["0b7a3c5e-1f2d-4c3b-9a8e-7d6c5b4a3f2e"], "fabric": "5d0c6a1e-2b3f-4a5d-8e7f-9a0b1c2d3e4f"}}]
]=])
cli(0 run "${WORK}/fabrics.json" --in "${WORK}/two.fuail" --out "${WORK}/dressed.fuail")
file(ARCHIVE_EXTRACT INPUT "${WORK}/dressed.fuail" DESTINATION "${WORK}/dressed" PATTERNS project.json)
file(READ "${WORK}/dressed/project.json" project)
string(JSON fabric_name GET "${project}" fabrics 0 name)
string(JSON bending GET "${project}" fabrics 0 parameters bending_warp_un_m)
string(JSON assigned GET "${project}" assignments 0b7a3c5e-1f2d-4c3b-9a8e-7d6c5b4a3f2e)
if(NOT fabric_name STREQUAL "Raw denim" OR NOT bending EQUAL 110
   OR NOT assigned STREQUAL "5d0c6a1e-2b3f-4a5d-8e7f-9a0b1c2d3e4f")
    message(FATAL_ERROR "the fabric script did not reach the project:\n${project}")
endif()

# Paper patterns (FR-IMP-03, FR-IMP-05): the sheet to print, and a scan traced into a project. The
# scan is 150 x 120 mm at 50 dots per inch, with paper 100 x 60 mm on a dark table.
cli(0 photo-sheet corners --out "${WORK}/sheet.pdf")
file(READ "${WORK}/sheet.pdf" head LIMIT 5 HEX)
if(NOT head STREQUAL "255044462d") # %PDF-
    message(FATAL_ERROR "photo-sheet must write a PDF, not ${head}")
endif()
cli(1 photo-sheet a5 --out "${WORK}/bad.pdf")
cli(0 trace "${CORPUS}/photos/scan_50dpi.png" --dpi 50 --out "${WORK}/scan.fuail")
if(NOT out MATCHES "Imported 1 pieces")
    message(FATAL_ERROR "unexpected trace output:\n${out}")
endif()
cli(0 info "${WORK}/scan.fuail")
if(NOT out MATCHES "Piece 1: cut 1, 4 points, area (59[0-9][0-9]|60[0-9][0-9])\\.")
    message(FATAL_ERROR "the traced paper is not 100 x 60 mm:\n${out}")
endif()
cli(1 trace "${CORPUS}/photos/scan_50dpi.png" --out "${WORK}/none.fuail")
if(NOT out MATCHES "No printed sheet was found")
    message(FATAL_ERROR "a photo without a sheet must say so:\n${out}")
endif()
cli(1 trace "${CORPUS}/photos/scan_50dpi.png" --dpi 0 --out "${WORK}/none.fuail")
cli(2 trace "${CORPUS}/photos/scan_50dpi.png" --dpi 50 --line 150 --out "${WORK}/none.fuail")

# Fabric from a photo (FR-AI-01): the swatch to cut out, and what is refused before any simulation.
cli(0 swatch-template --out "${WORK}/swatch.pdf")
file(READ "${WORK}/swatch.pdf" head LIMIT 5 HEX)
if(NOT head STREQUAL "255044462d") # %PDF-
    message(FATAL_ERROR "swatch-template must write a PDF, not ${head}")
endif()
file(COPY "${CORPUS}/photos/scan_50dpi.png" DESTINATION "${WORK}")
set(setup [=[
{"photo": "scan_50dpi.png", "preset": "calico", "date": "2026-12-24", "swatch": "Shelf 3",
 "swatch_weight_g": 10.6, "thickness_mm": 0.35, "support_diameter_mm": 180,
 "support_height_mm": 120, "grain_mark": [[100, 100], [200, 100]]}
]=])
file(WRITE "${WORK}/drape.json" "${setup}")
cli(1 drape-photo "${WORK}/drape.json" --out "${WORK}/none.fufab")
if(NOT out MATCHES "No printed sheet was found" OR EXISTS "${WORK}/none.fufab")
    message(FATAL_ERROR "a photo without a sheet must say so:\n${out}")
endif()
string(REPLACE "\"calico\"" "\"tweed\"" bad "${setup}")
file(WRITE "${WORK}/drape.json" "${bad}")
cli(1 drape-photo "${WORK}/drape.json" --out "${WORK}/none.fufab")
if(NOT out MATCHES "tweed")
    message(FATAL_ERROR "an unknown preset must be named:\n${out}")
endif()
string(REPLACE "[200, 100]" "[200]" bad "${setup}")
file(WRITE "${WORK}/drape.json" "${bad}")
cli(1 drape-photo "${WORK}/drape.json" --out "${WORK}/none.fufab")
if(NOT out MATCHES "drape.json")
    message(FATAL_ERROR "a setup file with a missing number must be named:\n${out}")
endif()
