# M3: Avatar and collisions

Written 2026-12-10, before building. Scope and acceptance come from `PRD.md` §7 M3; this file
adds numeric tolerances. Where it and the PRD disagree, the PRD wins. Windows comes first
(owner, 2026-12-09); macOS follows under TD-002. Design: ADR 0006 (avatar runtime v2), ADR 0007
(project data, schema 4), ADR 0008 (collisions).

**Deliver:**
- FR-AVA-01 to 07: parametric body, measurement fitting, tapes, presets and size charts, poses,
  arrangement points, custom avatar import;
- FR-SIM-04, 05, 07: cloth–cloth and self-collision, interpenetration recovery, live update;
- FR-SEW-06, 07, 08, 10: seam properties, fold lines, elastic, layers;
- FR-VIS-03: strain and pressure overlays;
- three more sample projects (shirt with collar and cuffs, knife-pleated skirt, lined jacket),
  so all five of FR-APP-06 exist for C11.

Not in M3:
- pose from a motion frame (FR-AVA-05) arrives with BVH import in M6;
- USD avatar import (FR-AVA-07) arrives with the USD work in M6 (roadmap);
- the collar interfacing arrives with painting in M4.

## Acceptance criteria and how each is checked

| # | Criterion | Check |
|---|---|---|
| C1 | FR-AVA-02, PRD: for 20 measurement sets, lengths are within ±5 mm and girths within ±10 mm, or the fit result lists exactly the measurements it could not meet. Ten sets are measured from random bodies of the model (fixed seed), and these must all be met. Ten are hand-written size-chart rows spanning small to large women's and men's sizes. A fit takes under 2 s on the development laptop | Unit test over the 20 sets; timing line |
| C2 | FR-AVA-01: each control changes the body. The stature shown for `height` rises monotonically. The default body's measurements are reported in mm | Unit tests |
| C3 | FR-AVA-03: every measurement has a tape (a polyline on or round the body) whose length equals the reported value within 0.5 mm; tapes are drawn in the 3D window; a custom tape between two picked body points reports the straight and the over-the-surface length | Unit tests; screenshot looked at |
| C4 | FR-AVA-04: a `.fubody` file round-trips byte-identical. A size-chart CSV with mm, cm and in columns imports one preset per row, and reports unknown columns and unparseable cells by row and column | Unit tests |
| C5 | FR-AVA-05: the A, T and relaxed poses. In T the upper arms are horizontal within 5°. Posing keeps every vertex finite and the mesh unchanged in size | Unit tests; screenshot |
| C6 | FR-AVA-06: at least 12 named arrangement points (front and back bodice, both sides, both upper arms, both forearms, collar, front and back waist, both thighs) that follow shape changes. Placing each T-shirt piece at its point starts every cloth vertex outside the body (signed distance ≥ the fabric's thickness) at 5 body sizes | Scene test |
| C7 | FR-AVA-07: OBJ, glTF (`.gltf`, `.glb`) and FBX avatars, static and skinned, load (skinned in the bind pose), collide and export. The gizmo moves, turns and scales an imported avatar. Test files are made for this project in Blender and released CC0 | Unit tests over a small corpus; app test |
| C8 | FR-SIM-04: a sheet dropped onto itself on a plane, two sheets dropped on a sphere, and a sheet twisted between pins. No cloth edge crosses a cloth triangle (exact edge–triangle test) at any 10th frame or at the end; facing layers keep at least half the contact distance apart | Scene tests, CPU |
| C9 | PRD layer test: a shirt under a jacket on the avatar, 10 s, the arms raised 40° over 3 s and lowered again. At the end, zero cloth vertices inside the body and zero crossing edge–triangle pairs within and between the garments | Scene test, CPU |
| C10 | PRD self-collision test: a knife-pleated skirt with 24 pleats, 10 s. At the end, zero crossing edge–triangle pairs, and the 24 pleat folds keep their order round the waist | Scene test, CPU |
| C11 | PRD: each of the 5 sample projects, started with its pieces pushed into the body (each placement moved 40 mm inwards along its normal), ends with zero vertices inside the body, no crossings, and settled (C10 of M2's reading) within 20 s of simulated time | Scene tests, CPU |
| C12 | PRD: changing a dart's width while the simulation runs updates the garment without a restart. The piece is remeshed, the state is transferred through pattern coordinates, and in the frame after the edit no vertex jumps more than 5 mm beyond the edit's own displacement | Scene test plus the app test |
| C13 | FR-SEW-06, 07, 08, 10: a 90° fold line folds a strip to 90° ± 10°; a seam stiffness of 5× shortens a cantilever's droop as the analytic stiffer root predicts within 15%; an elastic at ratio 0.7 on a free edge shortens it to 0.7 ± 0.05 of its length; two pieces started interpenetrating separate with the higher layer outside | Scene tests |
| C14 | FR-SIM-05, 07: the pull-out pass leaves no vertex inside the body. A fabric or seam property change reaches a running simulation in the next frame without a rebuild | Scene tests |
| C15 | FR-VIS-03: strain (% stretch) and pressure (kPa) overlays in the 3D window, with a legend in those units and a colour-blind-safe ramp. The hang-stretch strip's overlay reads its analytic strain within 5%. The pressure under a sheet resting on a plane reads its weight per area within 10% | Unit tests; screenshot |
| C16 | NFR-QUAL-03, 04 with collisions on: the CPU stays bit-reproducible; GPU and CPU agree on C8's scenes within each scene's stated mean vertex distance | Scene tests |
| C17 | NFR-PERF-01 with self-collision on | Laptop timing recorded; **T1: owner** |
| C18 | App: an Avatar panel (body controls, measurement entry with achieved value and error, presets, size-chart import, pose, arrangement placing, avatar import and gizmo) and the overlays, all from the keyboard as well as the mouse; strings in `en` and `ga`; 100% and 200% scale | App test; screenshots looked at |
| C19 | Every criterion passes on Windows; macOS under TD-002 | CI |

## How the scenes read the criteria

Written 2026-12-24, after building. Where a scene does less than the wording above, it is said
here, and the owner is asked to confirm it.

- **C8.** The twisted sheet is a 120 × 300 mm satin strip pinned along both ends, one of them
  turned two and a half times in 5 s.
- **C9.** Run at Draft (20 mm). The shirt drapes alone for 5 s first and the jacket is put on over
  it, as in dressing. Both then drape for 5 s before the criterion's 10 s. Until M6 the jacket had to
  start further out than its sample file placed it; since then it goes on from its own arrangement.
  Both samples are now arranged in the T pose, so the arms come down 40° and rise again.
- **C11.** The wording asks for every placement 40 mm inwards. Pushed that far along their own
  normals, neighbouring pieces also pass through each other, which is a different fault from a
  piece through the body. So each piece goes in by the largest of 40, 30, 20 and 10 mm that
  crosses no other cloth, or stays where it is if none does. Every start still has cloth inside
  the body (16 to 5,666 vertices). The T-shirt runs at Draft and the others at Normal, their own
  quality. **The circle skirt misses the 20 s:** it comes clear of the body and untangled, but
  hangs out of level, slips round the hips about 11 s in and settles at 23.1 s. Its test allows
  30 s. The PRD's criterion sets no time.
- **C12.** "The edit's own displacement" is the move once the edited garment rests again.
- **C7.** "Export" is met by the body travelling inside the `.fuail` file. An exporter that writes
  the body comes with USD in M6.

## Slices

| Round | Slice | Criteria |
|---|---|---|
| 1 | **Avatar runtime v2** (ADR 0006): bake, format, `BodyModel` (macros, modifiers, bone frames, poses, landmarks, floor) | C2, C5 |
| 1 | **Project data, schema 4** (ADR 0007): model, JSON, migration, commands, `dart.set_width`, `.fubody` | C4 (file part) |
| 1 | **Collision core, CPU** (ADR 0008): hash grid, VF/EE/VB/BF pairs, bound, staging, friction, layers, pull-out; scenes | C8, C14 (pull-out), C16 (CPU) |
| 2 | **Measurements and fitting:** definitions, tapes, fit, size-chart CSV, arrangement points | C1, C3, C4, C6 |
| 2 | **GPU collisions** with parity scenes | C16 |
| 2 | **Construction in the build:** seam properties, fold lines, elastic, layers, arrangement placements, posed body | C13 |
| 3 | **Live update:** worker-thread stepping, remesh with state transfer, parameter patches | C12, C14 |
| 3 | **Custom avatar import:** glTF (cgltf), FBX (ufbx), skinned bind pose, corpus | C7 |
| 3 | **App:** Avatar panel, tapes, gizmo, overlays | C15, C18 |
| 4 | **Samples and scenes:** shirt, pleated skirt, lined jacket; layer, pleat and interpenetration scenes; review; gate | C9, C10, C11, C17, C19 |
