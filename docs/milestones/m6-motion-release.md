# M6: Motion, export and release

Written 2026-12-25, before building. Scope and acceptance come from `PRD.md` §7 M6; this file adds
numeric tolerances and says how each criterion is checked. Where it and the PRD disagree, the PRD
wins. Windows comes first; macOS follows under TD-002.

**Deliver:** FR-MOT-01 to 08; FR-EXP-03, 07; FR-APP-02 to 08; FR-AI-02 stage 2 with the fitting knowledge
base; complete `ga`; the Windows installer and portable zip; documentation. Also TD-003, TD-004 and
TD-005, the sample projects' debts.

FR-EXP-04 (Alembic) is S and waits for Q8: USD carries the same animation. FR-APP-08 (help) is S and
comes last.

## Acceptance criteria and how each is checked

"Owner" marks what needs people, other hardware or accounts. It stays open until the owner supplies it.

| # | Criterion | Check |
|---|---|---|
| C1 | FR-MOT-01: BVH and FBX animations load; joint positions of every frame are within 0.1 mm of an independent reader's | Unit tests on small files made for the tests and on trimmed library clips; Blender as the other reader |
| C2 | Damaged BVH files are refused with a message and never crash (NFR-QUAL-05), 10,000 cases | Fuzz test |
| C3 | FR-MOT-02, PRD: the mapping presets for 100STYLE/Xsens, CMU and Mixamo names put an unmodified file on the body with each foot within 20 mm of the floor, above or below, through its stance | Unit tests on three bodies: feet from the skinned sole, stance from the source clip |
| C4 | FR-MOT-02: a file with other bone names is mapped by hand in the app; the mapping is saved, reloaded and found again for the same skeleton | App test; screenshots looked at |
| C5 | FR-MOT-03: at least 10 bundled clips (Neutral, Confident, Pompous, Introverted, Hurried, Elderly, Stiff, Graceful, Elated, Angry), each looping with no joint jumping more than 10 mm or 5° at the join, each with its source, original style and licence | Unit test on the shipped library; clips looked at |
| C6 | FR-MOT-04: a runway sequence of walk out, turn, pose, walk back plays from a timeline of clips with crossfades; feet stay as in C3 outside the fades | Unit test; looked at |
| C7 | FR-MOT-05: from the draped pose to the first frame the body blends, with no joint faster than 1.5 m/s relative to the hips, and the garment keeps its strain within its fabric's limit | Scene test |
| C8 | FR-MOT-06: frames are kept in a cache beside the project; scrubbing reads any frame back exactly; a run restarted from frame N gives the frames of the first run on the CPU solver | Unit and scene tests |
| C9 | PRD: with each bundled style, 10 s of runway at 30 fps in the sample dress ends with no solver failure and no cloth vertex deeper than 2 mm in the body, or through other cloth, for more than 10 frames. Where the body is folded on itself, as at the armpit of a hanging arm, its skins overlap and cloth has no room to be outside: vertices held there are reported, not counted | Scene test per style on the GPU solver, labelled `garment`; the CPU solver walks the first 1.5 s |
| C10 | FR-MOT-07: speed, 24/25/30/60 fps and the camera presets front, side, follow and orbit | App tests; looked at |
| C11 | FR-MOT-08: masculine- and feminine-coded catwalk clips recorded in-house, with releases | **Owner:** the capture. The tools that trim, loop and tag them are tested on library clips |
| C12 | FR-EXP-03: a `.usda` with garment, body, UVs, materials, piece and seam data, and the garment's animation as time samples opens in Blender with positions within 0.1 mm, the right axis, scale and frame rate | Unit test on the text; Blender's importer |
| C13 | C12 in Maya and Unreal | **Owner:** those applications |
| C14 | FR-EXP-07: axis and scale presets for Blender, Maya, Unreal and Unity on every 3D export | Unit test: a known corner lands where each application expects it |
| C15 | FR-APP-02: the layouts Pattern, Sew, Drape, Fabric, Motion and Present; one chosen by menu or key; the user's own changes come back after a restart | App test; screenshots of each |
| C16 | FR-APP-04: the machine config sets the shared library, FFmpeg, the language, the AI endpoint and update notices; a read-only file and a read-only share both work (NFR-PLAT-05); user settings stay in the profile | Unit and app tests |
| C17 | FR-APP-05, NFR-PLAT-03, 04: the installer runs silently, the app starts as a standard user with no network, and nothing unique to the machine is written at install | Smoke script on this PC with the portable zip and a silent install; **Owner:** a clean Windows 11 image and its clone |
| C18 | FR-APP-06: five sample projects open and drape with no penetration, every sewn pair closed to 1 mm as in M2 C6, or 2 mm on the lined jacket (single stitches under the arm) and the pleated skirt (one at the top of the side seam); the pleated skirt is one folded piece (TD-003); the shirt has long sleeves, cuffs and interfacing (TD-004); the jacket goes on over the shirt from the sample's own arrangement (TD-005) | Garment scenes |
| C19 | FR-APP-07: the credits list every library, font and data set that ships, with licence text and attribution | A check that compares the screen's data with `third_party/dependencies.json` and the clip library |
| C20 | FR-AI-02 stage 2: the tutor sends only findings, names, seams, fabric, measurements and knowledge base passages, to the endpoint of the machine config and nowhere else | Unit test on the request; a test server on this PC |
| C21 | PRD: over 200 answers no piece, seam or measurement is mentioned that is not in the project, and every statement cites a finding | Automatic check over recorded and deliberately wrong answers; a run on a local model if one is installed |
| C22 | PRD: an accepted alteration changes the pattern exactly as previewed and one undo takes it back. With no endpoint, the stage 1 report and a note, no error | App tests; screenshots |
| C23 | The knowledge base covers every kind of finding the fit report makes, in short entries of symptom, causes and alterations | A check; **Owner:** a fashion tutor's review (Q10) and the 80% judgement |
| C24 | 100% `ga` | String check; **Owner:** a fluent reader |
| C25 | macOS: signed, notarised, runs on a clean machine | **Owner:** hold lifted, a Mac, a developer account |
| C26 | Lab pilot with five students | **Owner** |

## Slices

| Slice | Criteria |
|---|---|
| **Moving body:** contact against a body in motion at walking speed, on the CPU and the GPU | C7, C9 |
| **Motion in:** BVH, FBX, skeletons, retargeting, mapping presets and files | C1 to C4 |
| **Walk library:** `tools/bake_motion`, clips, credits | C5, C11 |
| **Runway:** sequence, blend, cache, timeline panel, cameras | C6 to C10 |
| **Out:** USD, axis presets | C12 to C14 |
| **Samples:** folded skirt, long sleeves, jacket over shirt | C18 |
| **Application:** layouts, machine config, credits, installer, help | C15 to C17, C19 |
| **Fit tutor:** endpoint, request, checks, proposed edits, knowledge base | C20 to C23 |
| Review; gate | all |
