# PRD.md: Fuáil

**Product:** free, open-source desktop application that turns flat garment patterns into simulated 3D garments
**Audience for this document:** Claude Code, building the application milestone by milestone
**Date:** 1 December 2026
**Revision:** r5 (same day). r2: lab GPU confirmed, fabric preset list fixed (4.5.1), in-house catwalk capture added (4.8.1), open questions updated (section 10). r3: development platform fixed (D19), AI principles (D23) and candidate AI features (4.12) added, command registry made a requirement (FR-APP-10). r4: fabric-from-photo (FR-AI-01) and the fit tutor (FR-AI-02) scheduled into v1; remaining AI items moved to a follow-on release. r5: product named Fuáil. r6 (6 December 2026): D14 amended to allow SIL OFL-1.1 for fonts. r7 (9 December 2026): NFR-QUAL-01 limited to particle distances no coarser than the fabric's bending length ÷ 1.2, because a coarser mesh cannot show the bend of a limp fabric (M2 evidence, approved by the product owner)
**Companion:** `RESEARCH.md` (evidence and sources for the decisions here)

> **Fuáil** (Irish: sewing, stitching; said roughly "FOO-awl"). The accented name is used in the UI and documentation. Code identifiers, binaries, repository and file extensions use the unaccented `fuail`. Keep the display name in one constants file.

## 0. How to use this document

1. Section 3 lists **binding design decisions** (D1 to D23). Do not deviate from one without stopping and asking. If a decision proves unworkable, write up the evidence and propose an amendment.
2. Build milestones **in order** (section 7). A milestone is finished only when every acceptance criterion passes and is covered by an automated test where one is possible.
3. Requirement IDs (`FR-…`, `NFR-…`) are stable. Reference them in commits and tests.
4. Where this PRD and `RESEARCH.md` disagree, this PRD wins.
5. Numbers marked **(target)** are provisional until the M0 spikes report. M0 ends by replacing them with measured, agreed values in this file.
6. Items in section 10 are open questions for the product owner. Do not guess at them; build so that either answer works, or ask.

---

## 1. Overview

### 1.1 Problem

Fashion students learn pattern cutting on paper and in 2D. Seeing how a pattern behaves as a garment means sewing a toile, or paying for Marvelous Designer or CLO per student per month. Those tools are also closed, tie the GPU solver to NVIDIA hardware, and cannot be extended when teaching needs change.

### 1.2 Vision

A student photographs or imports the pattern pieces they have cut, sews them on screen, drapes them on a body with their chosen measurements, chooses and adjusts a fabric, paints stiffness where interfacing would go, watches the garment walk a runway, and exports it. The software is free, runs on the lab PCs and on a Mac, and belongs to nobody who can take it away.

### 1.3 Goals

| ID | Goal |
|---|---|
| G1 | Pattern-in, garment-out workflow comparable to Marvelous Designer's core loop |
| G2 | Accept patterns from paper (photo), vector files (SVG, PDF), pattern CAD (DXF-AAMA), and in-app drafting |
| G3 | Fabric behaviour set in **physical units** that a student can measure |
| G4 | **Paintable physical properties** on the fabric, stored so they survive remeshing |
| G5 | Measurement-driven avatar, and import of custom avatars |
| G6 | Animated simulation on motion-capture walks in different styles |
| G7 | In-app viewing and rendering, plus export to Blender, Maya and Unreal |
| G8 | GPU-accelerated on NVIDIA, AMD, Intel and Apple GPUs |
| G9 | MIT-licensed, with only permissively licensed dependencies |
| G10 | Local AI assistance that measures and teaches: fabric parameters from a photo, and a fit tutor. Optional, never required (D23) |

### 1.4 Non-goals for v1

- Grading, marker making, tech packs, PLM integration (the production side of CLO/Browzwear)
- Trims as simulated rigid bodies (functional zips, buttons through buttonholes), fur, knit-structure simulation
- A path tracer; final-quality offline rendering is done in Blender or Unreal from the export
- Cloud services, accounts, collaboration, telemetry
- Reading or writing proprietary `.zprj` / `.zpac` files
- AI pattern generation
- iPad or web builds (the architecture must not preclude them)
- FBX export

### 1.5 Users

| Persona | Needs |
|---|---|
| **Fashion student (primary)** | Little or no 3D experience. Thinks in pattern pieces, grain, seam allowance, interfacing, toile. Needs the shortest path from paper to "does this hang right?" |
| **Fashion tutor** | Demonstrates construction principles; needs repeatable results, sample projects, a fabric library matching the department's real cloth |
| **3D / games / animation student** | Wants clothed characters; cares about export, topology, UVs, animation caches |
| **Technician** | Deploys by disk image to a lab; needs silent install, no licence activation, shared asset path |

### 1.6 Success measures

- After a one-hour induction, a student can take a photographed paper bodice to a draped 3D garment in under 30 minutes **(target, validated in the lab pilot)**.
- A tutor can reproduce a known fabric's drape closely enough to teach from it: simulated cantilever droop within 10% of the physical test.
- Zero paid licences required for any feature.

---

## 2. Core workflow

```
 INPUT                2D PATTERN             SEW & ARRANGE          DRAPE               REFINE                OUTPUT
 photo / SVG / PDF →  edit pieces,       →   seams, darts,      →   simulate on     →   fabric, paint,    →   stills, video,
 DXF-AAMA / draw      grain, notches         place round avatar     avatar              fit maps, motion      OBJ/glTF/USD, PDF
```

The application has two linked main views, as in Marvelous Designer: a **2D pattern window** and a **3D garment window**. Selecting a piece, seam or point in one highlights it in the other. Editing the 2D pattern while simulation runs updates the 3D garment live.

---

## 3. Binding design decisions

| # | Decision | Rationale |
|---|---|---|
| **D1** | **Standalone desktop application**, not an add-on to Blender or any host | A purpose-built interface for fashion students; no dependence on a host's API or release cycle; free choice of licence |
| **D2** | **C++20 core library (`fuail-core`) with no UI or windowing dependencies, plus a thin shell (`fuail-app`)**; CMake build | Testable headless; a different shell (tablet, CLI batch) can be added later; matches the company's existing shared-core/thin-shell pattern |
| **D3** | **WebGPU through Dawn for all rendering and GPU compute; shaders in WGSL. No CUDA, no vendor-specific API.** | One codebase runs on D3D12, Vulkan and Metal. NVIDIA-only acceleration is the main technical limitation of Marvelous Designer and of the nearest open-source alternatives |
| **D4** | **UI: Dear ImGui (docking) on GLFW**, with custom-drawn 2D and 3D canvases | MIT, single GPU context, fast to iterate. Known trade-off: weak screen-reader accessibility; mitigated by D2 |
| **D5** | **Cloth is an energy-based model solved by Vertex Block Descent (VBD)**, implemented twice behind one interface: a deterministic multithreaded CPU version (reference) and a GPU compute version (default). **XPBD is the sanctioned fallback** if the M0 gate fails | VBD is stable at low iteration counts, works with arbitrary energies, parallelises by colouring, and has an Apache-2.0 reference in Newton. Painted stiffness is a plain buffer update |
| **D6** | **Material model:** orthotropic membrane (independent warp stretch, weft stretch, shear; soft in compression) + hinge bending (warp/weft-interpolated stiffness, optional rest angle and angle-dependent stiffening) + damping + friction + strain limit | Matches how fabric is measured and how CLO and Style3D parameterise it |
| **D7** | **All fabric parameters are stored and shown in physical units** (g/m², N/m, µN·m, mm, dimensionless µ). No abstract 0–100 sliders as the source of truth; sliders may exist as a view over the physical value | Students can measure real cloth; presets are portable; results are checkable against analytic tests |
| **D8** | **The 2D pattern is the single source of truth. The simulation mesh is derived and disposable.** Anything a user authors (seams, paint, pins, interfacing) is stored against pattern geometry, never against mesh vertex indices | Lets the user change mesh resolution or edit a piece without losing work |
| **D9** | **Painted property maps are per-piece textures in pattern space, holding multipliers on the base fabric value** | Maya nCloth's proven model; the pattern is a distortion-free UV space; survives remeshing (D8) |
| **D10** | **Pattern coordinates are millimetres in files and UI. The solver uses SI.** Convert at the core boundary only | Pattern cutters work in mm/cm; physics formulae are in SI |
| **D11** | **Avatar body data is baked offline from CC0 MakeHuman assets (using Anny's Apache-2.0 parameterisation) into a runtime format evaluated in C++. SMPL and derivatives are forbidden.** | SMPL's licence is non-commercial; MakeHuman data is CC0 |
| **D12** | **Motion input is BVH (primary) and FBX (via ufbx). The bundled walk library contains only data licensed CC0, CC BY, or equivalent "free for all uses"**, with attribution shown in-app | Non-commercial datasets cannot ship in an MIT product |
| **D13** | **Native project file: a zip container (`.fuail`) holding `project.json` (versioned, documented schema) plus PNG/EXR maps. Simulation caches live beside the project, not inside it.** | Open, diffable, recoverable; small files to hand in |
| **D14** | **Dependency licence allowlist:** MIT, BSD-2/3, Apache-2.0, zlib, ISC, BSL-1.0, public domain/CC0, MPL-2.0 (unmodified files only). Assets: CC0 or CC BY. Fonts: SIL OFL-1.1, CC0, CC BY or a licence on the code list (amended 2026-12-06 by the product owner, for Irish-glyph UI fonts, NFR-UX-04). **Denied:** GPL, AGPL, LGPL unless dynamically linked and approved, any non-commercial or no-derivatives terms. CI fails on violation | Keeps the product MIT |
| **D15** | **Project licence MIT; contributions under DCO sign-off** | Simple for outside contributors; no CLA to administer |
| **D16** | **Fully offline by default. No telemetry, no accounts, no licence activation. The only permitted network use is an AI model endpoint that the machine config names explicitly (D23); none is set by default** | Lab deployment by image; student privacy |
| **D17** | **Every user-facing string comes from a string table. English (`en`) and Irish (`ga`) ship; language switches at runtime without restart.** No string literals in UI code | An Irish-language option is planned for every new application from the company; building it in from M0 is far cheaper than retrofitting |
| **D18** | **Video encoding shells out to an FFmpeg executable located via settings or `PATH`. FFmpeg is not bundled.** Image-sequence export works without it | Avoids bundling GPL/LGPL binaries; lab machines reference a shared FFmpeg install instead of per-app copies |
| **D19** | **Develop and debug on Windows 11 x64 with an NVIDIA GPU. macOS 14+ on Apple Silicon is built and smoke-tested from the same commit in CI from M0. Neither platform is a later "port".** A milestone is not finished until its acceptance criteria pass on both | The users, the reference GPU (T1), the Newton oracle (CUDA-only) and the better GPU debugging tools are all on the PC. Building the Mac from day one is what keeps it cheap: the solver's GPU code is where Metal and D3D12 differ, and those differences are easy to fix the week they appear and expensive a year later |
| **D20** | **USD export uses an in-house minimal USDA writer (meshes, UVs, materials, time-sampled points). No dependency on OpenUSD.** TinyUSDZ may be used for import | OpenUSD is a very heavy dependency; the subset needed is small |
| **D21** | **Newton (Python, NVIDIA GPU) is a development-time oracle only**, living in `tools/oracle/`. It is never linked or shipped | Gives ground-truth drapes for regression tests without constraining the product |
| **D22** | **Every simulation feature lands with a test scene** in `tests/scenes/` that runs headless on the CPU solver and compares against stored expected results within a stated tolerance | Cloth bugs are otherwise found by eye, late |
| **D23** | **AI features are optional assistants. The application is complete and fully usable with every AI feature switched off. Inference runs locally: vision models through ONNX Runtime (CUDA on Windows, Core ML on macOS); language-model features through an OpenAI-compatible endpoint named in the machine config (for example a lab Ollama server). No public cloud service is a default. Models and their weights must meet D14, checked per model. AI output is always a suggestion the user accepts, edits or rejects; it is never applied silently and never part of the deterministic simulation path** | Keeps the product free, private and usable on any machine; keeps students doing the pattern cutting; avoids the non-commercial licences most research models carry |

---

## 4. Functional requirements

Priority: **M** must (v1), **S** should (v1 if time allows), **L** later.

### 4.1 Pattern model and 2D editor (`FR-PAT`)

| ID | Requirement | Pri |
|---|---|---|
| FR-PAT-01 | A pattern **piece** is a closed outline of straight and cubic Bézier segments, with optional holes, internal lines, internal points, notches, a grainline, a name, a quantity, and a mirror/fold line | M |
| FR-PAT-02 | Tools: create rectangle, circle, polygon; add/move/delete points; convert segment line↔curve; edit curve handles; split and merge edges; numeric entry of lengths and positions | M |
| FR-PAT-03 | Internal lines and shapes (for fold lines, pleats, dart legs, pocket placement, interfacing regions) | M |
| FR-PAT-04 | Darts: create by picking apex and width; show as cut-and-sewn | M |
| FR-PAT-05 | Symmetry: mirror a piece; linked symmetric pairs (edit one, the other follows); unfold on a fold line | M |
| FR-PAT-06 | Seam allowance per edge, displayed as an offset outline. Simulation uses the stitch line, not the cut line | M |
| FR-PAT-07 | Measuring: edge lengths always visible on selection; tape tool; seam-pair length mismatch shown in mm | M |
| FR-PAT-08 | Grainline per piece sets the warp direction for simulation and the texture orientation | M |
| FR-PAT-09 | Slash-and-spread, add fullness, walk seams | S |
| FR-PAT-10 | Starter blocks (bodice, sleeve, skirt, trouser) generated from the current avatar's measurements, authored for this project and released CC0 | S |
| FR-PAT-11 | Unlimited undo/redo across 2D and 3D edits (command pattern); autosave with recovery | M |
| FR-PAT-12 | Snap to points, edges, grid, angles; guides | M |

### 4.2 Import (`FR-IMP`)

| ID | Requirement | Pri |
|---|---|---|
| FR-IMP-01 | **SVG:** paths, groups, layers, transforms. After import, a mandatory **scale confirmation** step: user clicks two points and types the real distance, or accepts the detected scale | M |
| FR-IMP-02 | **DXF-AAMA / ASTM D6673:** one piece per block; boundary, turn/curve points, notches, grainline, internal lines, drill holes, sew lines and text read from their layers. Tolerant of vendor variation; unknown layers imported as internal lines with a warning. Units read from the file, confirmable by the user | M |
| FR-IMP-03 | **Photo digitiser:** from one photo of a paper piece laid on or beside printed calibration markers, produce a 1:1 rectified image and an auto-traced outline; see 4.2.1 | M |
| FR-IMP-04 | **PDF:** vector path extraction, multi-page tile assembly, choose one size line from nested multi-size patterns | S |
| FR-IMP-05 | Scanned image with known DPI (flatbed or large-format scanner) as a 1:1 background layer with auto-trace | S |
| FR-IMP-06 | GarmentCode JSON patterns, including stitches | S |
| FR-IMP-07 | Any imported raster stays as a lockable 1:1 **background layer** in the 2D window for manual tracing | M |

#### 4.2.1 Photo digitiser detail

1. The app ships printable calibration sheets (A4 and A3 PDFs, ChArUco pattern) and a set of four corner markers for large pieces.
2. Detect markers; estimate camera pose and lens distortion; rectify to a fronto-parallel image at a known mm/pixel.
3. Report the residual calibration error in mm and warn above 1 mm.
4. Segment paper from background; extract the outer contour; detect corners; fit lines and cubic Béziers.
5. Present the result over the rectified photo for clean-up with the normal 2D tools.
6. Internal markings (grainline, darts, notches) are traced by the user over the background in v1. Automatic detection is **L**.

### 4.3 Sewing and construction (`FR-SEW`)

| ID | Requirement | Pri |
|---|---|---|
| FR-SEW-01 | **Segment sewing:** edge to edge, 1:1 | M |
| FR-SEW-02 | **Free sewing:** arbitrary sub-ranges of edges or internal lines | M |
| FR-SEW-03 | **1:N and M:N sewing**; unequal lengths produce gathering or easing; mismatch shown | M |
| FR-SEW-04 | Reverse seam direction; visual seam lines between pieces in 2D and 3D; detect twisted seams | M |
| FR-SEW-05 | Seams are sewing constraints while draping and can be **welded** so bending is continuous across the seam | M |
| FR-SEW-06 | Per-seam properties: **stiffness multiplier** (seam allowance/topstitch stiffening), fold angle, fold strength | M |
| FR-SEW-07 | Fold lines with rest angle and strength (pressed creases, pleats, collar roll line) | M |
| FR-SEW-08 | Elastic: rest-length ratio on an edge or internal line | M |
| FR-SEW-09 | Pins (to world), tacks (cloth to cloth, cloth to avatar) | M |
| FR-SEW-10 | Layer index per piece to order overlapping pieces at start | M |
| FR-SEW-11 | Pleat and tuck tools that generate fold lines and sewing | S |
| FR-SEW-12 | Buttons, zips, lacing as visual trims with tack behaviour | L |

### 4.4 Simulation (`FR-SIM`)

| ID | Requirement | Pri |
|---|---|---|
| FR-SIM-01 | Triangulate each piece to a target edge length ("particle distance", default 10 mm, range 3–30 mm), conforming to internal lines and matched along sewn edges | M |
| FR-SIM-02 | Solver per D5/D6 with gravity, air drag, global damping, substeps and iteration count exposed in an advanced panel | M |
| FR-SIM-03 | Cloth–avatar collision with thickness offset and Coulomb friction | M |
| FR-SIM-04 | Cloth–cloth and self-collision (vertex–triangle and edge–edge) with thickness and friction | M |
| FR-SIM-05 | Recovery from initial interpenetration: layer-ordered push-out, and a "pull out of body" pass | M |
| FR-SIM-06 | Interactive tools while simulating: grab and drag cloth, pin, freeze piece, **Strengthen** (temporary stiffness boost) and **Solidify** (hold current shape with a strength) per piece | M |
| FR-SIM-07 | Live update: editing pattern geometry, sewing, fabric values or painted maps while the simulation runs updates the garment without restart wherever topology is unchanged; otherwise remesh and transfer state | M |
| FR-SIM-08 | Simulation quality presets: Draft, Normal, Fine (mesh density, iterations, collision passes) | M |
| FR-SIM-09 | Strain limiting per fabric | M |
| FR-SIM-10 | Pressure (inflate) per piece; wind | S |
| FR-SIM-11 | Deterministic CPU mode selectable by the user; automatic fallback to it when no suitable GPU is present | M |
| FR-SIM-12 | Optional "final quality" offline backend on NVIDIA GPUs (candidate: ZOZO's Apache-2.0 contact solver) for penetration-free hero frames. An extra for the PC side, never a second primary solver | L |

### 4.5 Fabric (`FR-FAB`)

**Base parameters per fabric (D7):**

| Parameter | Unit | Notes |
|---|---|---|
| Areal density | g/m² | |
| Thickness | mm | collision offset and render thickness |
| Stretch stiffness, warp and weft | N/m | |
| Shear stiffness | N/m | |
| Compression ratio | 0–1 | fraction of stretch stiffness applied in compression |
| Bending stiffness, warp and weft | µN·m | bias interpolated; optional explicit bias value |
| Bend angle stiffening | 0–1 | |
| Strain limit | % | |
| Internal damping | dimensionless | |
| Friction, cloth–body and cloth–cloth | µ | |
| Air drag | dimensionless | |

| ID | Requirement | Pri |
|---|---|---|
| FR-FAB-01 | Fabric editor showing every parameter with units, sensible ranges, and a plain-language tooltip | M |
| FR-FAB-02 | Assign fabric per piece; multiple fabrics per project | M |
| FR-FAB-03 | Preset library of the 12 core fabrics in 4.5.1. Every value carries a provenance tag: `provisional` or `measured` (with date and swatch reference), shown in the fabric editor | M |
| FR-FAB-04 | **Fabric measurement wizard:** guided cantilever test (per direction), hang-stretch test, weigh test, tilt friction test; computes parameters from the student's readings | M |
| FR-FAB-05 | **Virtual swatch tests:** run the same cantilever, hang and circular-drape tests in simulation on the current fabric and display the result beside the entered measurement | M |
| FR-FAB-06 | Fabric files (`.fufab`, JSON) import/export; a shared library folder configurable per machine | M |
| FR-FAB-07 | Appearance: base colour, texture, normal, roughness, sheen colour/roughness, opacity; front and back | M |

#### 4.5.1 Core preset library

Chosen to span the range of behaviour a student meets, so that each fabric teaches something different, and to cover the sample projects. Calico comes first because every student already handles it as toile cloth, which makes it the reference for checking the simulator against reality.

| # | Fabric | Weight g/m² | Thickness mm | Bending warp / weft µN·m | Stretch behaviour | Why it is in the set |
|---|---|---|---|---|---|---|
| 1 | Calico (unbleached cotton, medium) | 150 | 0.35 | 15 / 12 | Firm on grain, gives on the bias | The toile cloth; validation reference |
| 2 | Cotton poplin | 115 | 0.20 | 6 / 4 | Firm | Shirting; collar and cuff interfacing demos |
| 3 | Linen (medium) | 190 | 0.40 | 25 / 20 | Firm | Crisp, angular folds |
| 4 | Denim (12 oz twill) | 400 | 0.80 | 120 / 70 | Firm; warp much stiffer than weft | Heavy, stiff, strongly directional |
| 5 | Wool suiting (worsted) | 260 | 0.45 | 12 / 10 | Slight give | Tailoring; soft roll |
| 6 | Wool coating (melton) | 500 | 1.8 | 150 / 130 | Slight give | Thickness: bulk at seams, layered collision |
| 7 | Satin (polyester or silk charmeuse) | 90 | 0.15 | 2 / 1.5 | Firm on grain, very mobile on the bias | Fluid drape, low friction, bias cutting |
| 8 | Chiffon | 35 | 0.08 | 0.6 / 0.5 | Open weave, shears easily | The limpest case; stresses the solver at low stiffness |
| 9 | Organza | 45 | 0.10 | 10 / 8 | Firm | Light but stiff: weight and stiffness are independent |
| 10 | Viscose lining | 80 | 0.10 | 2 / 1.5 | Firm | Needed by the lined-jacket sample; slippery inner layer |
| 11 | Cotton single jersey | 160 | 0.50 | 2 / 3 | Knit: stretches far more across than along | First stretch fabric; negative ease; strain map |
| 12 | Scuba (polyester/elastane double knit) | 300 | 1.3 | 50 / 50 | Knit: moderate two-way stretch, springy | Sculptural volume without interfacing |

**Second wave (S):** leather (about 1 mm, no grain direction), tulle, elastane jersey with four-way stretch, velvet, cotton canvas, power mesh.

**Status of the numbers.** Every figure above is a `provisional` starting value from general textile ranges, not a measurement. They exist so that M2 has something sensible to simulate. Stretch and shear stiffness start from per-class defaults (firm woven, slight-give woven, knit) to be set during M2 against the hang test. Before release, each preset is replaced by values measured from real swatches with the FR-FAB-04 wizard and re-tagged `measured`. Published instrument data can be entered directly: 1 gf·cm²/cm of Kawabata bending rigidity is about 98 µN·m.

### 4.6 Property painting (`FR-PNT`)

| ID | Requirement | Pri |
|---|---|---|
| FR-PNT-01 | Paintable channels: stretch warp, stretch weft, shear, bending warp, bending weft, density, thickness, friction, damping, shrink (rest-length scale), pin weight. A "stiffness (all)" convenience channel paints stretch and bending together | M |
| FR-PNT-02 | Values are **multipliers** on the fabric's base value, range 0.05× to 20×, edited on a logarithmic scale, default 1× | M |
| FR-PNT-03 | Maps stored per piece in pattern space (D9), default 2 mm per texel, 16-bit | M |
| FR-PNT-04 | Brush painting in **both** the 2D and 3D windows: radius in mm, hardness, strength, add/subtract/set/smooth, flood fill, gradient along a line, symmetry across the piece's mirror line and to its symmetric partner | M |
| FR-PNT-05 | **Interfacing regions:** any closed internal shape, or a whole piece, can be assigned an interfacing preset (name, stiffness multipliers, added g/m², added thickness). Presets library with at least light, medium, firm fusible, and canvas | M |
| FR-PNT-06 | False-colour overlay of any channel in 2D and 3D, with a legend in real units (base × multiplier) | M |
| FR-PNT-07 | Painting takes effect in a running simulation within one frame | M |
| FR-PNT-08 | Maps are preserved through remeshing and through edits to the piece outline (resampled, not discarded) | M |
| FR-PNT-09 | Import/export a channel as a greyscale image | S |

### 4.7 Avatar (`FR-AVA`)

| ID | Requirement | Pri |
|---|---|---|
| FR-AVA-01 | Parametric body (D11) with high-level controls (height, build, age, sex-linked proportions as continuous sliders) | M |
| FR-AVA-02 | **Measurement entry:** height, bust/chest, underbust, waist, high hip, hip, shoulder width, neck, bicep, wrist, arm length, back waist length, inseam, thigh, calf. Solve body parameters to fit; show achieved value and error per measurement | M |
| FR-AVA-03 | Measurement tapes drawn on the body; custom tape tool | M |
| FR-AVA-04 | Avatar presets saved and shared as files; import a size chart from CSV | M |
| FR-AVA-05 | Poses: A-pose, T-pose, relaxed, plus pose from any frame of a loaded motion | M |
| FR-AVA-06 | **Arrangement points:** named anchor locations round the body (front/back bodice, sleeve, collar, waist, leg…) so a piece can be snapped and wrapped into a sensible start position | M |
| FR-AVA-07 | Import custom avatar: OBJ, glTF, FBX, USD; static or skinned. Manual placement gizmo when arrangement points are absent | M |
| FR-AVA-08 | Dress-form mode (torso only, on a stand) | S |
| FR-AVA-09 | Skin, hair cap and simple shoes for presentation | S |

### 4.8 Motion (`FR-MOT`)

| ID | Requirement | Pri |
|---|---|---|
| FR-MOT-01 | Import BVH and FBX animation | M |
| FR-MOT-02 | Retarget to the avatar skeleton: mapping presets for Xsens/100STYLE, CMU and Mixamo naming, and for the export skeleton of the in-house capture system; manual bone-mapping UI; saved mappings | M |
| FR-MOT-03 | **Bundled walk library** (D12): curated, trimmed, loopable clips, each tagged with a character label. Minimum set: Neutral, Confident, Pompous, Introverted, Hurried, Elderly, Stiff, Graceful, Elated, Angry. Each clip records source, original style name and licence | M |
| FR-MOT-04 | **Runway scene:** straight catwalk; sequence = walk out, turn, pause/pose, walk back; clip sequencing with crossfades on a simple timeline | M |
| FR-MOT-05 | Start-of-animation blend from the drape pose to the first frame, so the garment is not torn | M |
| FR-MOT-06 | Simulate over the timeline to a disk cache; scrub and play back from cache; re-simulate from any frame | M |
| FR-MOT-07 | Playback speed, frame rate (24/25/30/60), camera presets (front, side, follow, orbit) | M |
| FR-MOT-08 | Masculine-coded and feminine-coded catwalk clips, recorded in-house to the brief in 4.8.1 and released under CC BY 4.0 with the app | M |
| FR-MOT-09 | Procedural gait modifiers (hip sway, stride width, foot crossover, arm swing, shoulder rotation) | L |

#### 4.8.1 In-house catwalk capture brief

No openly licensed dataset with labelled masculine, feminine or runway walks was found, and motion capture is available in-house, so these clips are recorded for the project. Recording the character variants with the same performers also gives a matched set on one skeleton, which blends more cleanly than mixing sources.

| Item | Requirement |
|---|---|
| Consent | Written performer release permitting publication under CC BY 4.0, signed **before** recording. Kept on file; a clip without one does not ship |
| Calibration | T-pose or A-pose held 5 s at the start and end of every session |
| Walkway | Straight, at least 8 m of clear walking, so each take holds 4 or more steady gait cycles after the first steps |
| Core takes (3 of each) | Neutral walk; feminine-coded catwalk walk; masculine-coded catwalk walk |
| Character variants (2 of each, per coding) | Confident; pompous; reserved/introverted |
| Runway ending | Half turn in each direction; pose held 3 s (two or three different poses); one continuous take of walk out, turn, pose, walk back |
| Footwear | Flat and heeled recorded as separate takes, heel height noted in mm. Heels change gait and how a garment hangs |
| Technical | 60 fps or higher; export BVH and FBX on one consistent skeleton; keep the raw session files |
| Metadata per take | Label, variant, footwear, performer height and inside-leg length (for retarget scaling), take number |
| File naming | `<label>_<variant>_<footwear>_<performer>_<take>.bvh` |
| Performers | Two or more per label where possible |

Labels describe a walking convention chosen by the performer and director. They say nothing about the performer and are not tied to any avatar body.

`tools/bake_motion/` trims, loops and tags these takes into library clips exactly as it does for 100STYLE.

### 4.9 Viewing and rendering (`FR-VIS`)

| ID | Requirement | Pri |
|---|---|---|
| FR-VIS-01 | Real-time PBR viewport with a cloth shading model (sheen), image-based lighting, shadow, cloth thickness, double-sided materials | M |
| FR-VIS-02 | Fabric texture and print placement in pattern space: scale in mm, rotation, offset, per piece; visible in both windows | M |
| FR-VIS-03 | Overlays: mesh, seams, pins, **strain map** (% stretch), **pressure map** (cloth on body), painted channels, penetration warnings | M |
| FR-VIS-04 | Lighting/environment presets (CC0 HDRIs); background colour or gradient | M |
| FR-VIS-05 | Stills to PNG up to 4K with transparent background option; turntable; animation to image sequence; video via FFmpeg (D18) | M |
| FR-VIS-06 | Navigation switchable between Maya-style and Blender-style conventions | M |

### 4.10 Export (`FR-EXP`)

| ID | Requirement | Pri |
|---|---|---|
| FR-EXP-01 | **OBJ**: welded or unwelded at seams; thin or thick (extruded); UVs = pattern layout in a 0–1 atlas with real-scale metadata; unit choice | M |
| FR-EXP-02 | **glTF 2.0** (.glb) with materials including `KHR_materials_sheen` | M |
| FR-EXP-03 | **USD** (.usda) per D20: garment, avatar, materials; animated garments as time-sampled points; piece and seam information as custom attributes | M |
| FR-EXP-04 | **Alembic** point cache | S |
| FR-EXP-05 | **Pattern out:** SVG; **1:1 PDF tiled** for A4/A3 with registration marks, page labels and a 100 mm test square; single-sheet PDF for plotters | M |
| FR-EXP-06 | **DXF-AAMA** pattern export | S |
| FR-EXP-07 | Axis and scale presets for Blender, Maya, Unreal, Unity | M |
| FR-EXP-08 | Optional quad-dominant remesh of the garment for export | L |

### 4.11 Application (`FR-APP`)

| ID | Requirement | Pri |
|---|---|---|
| FR-APP-01 | Project save/load (D13); schema version and migration | M |
| FR-APP-02 | Dockable layout; default layouts: Pattern, Sew, Drape, Fabric, Motion, Present | M |
| FR-APP-03 | Language switch en/ga at runtime (D17) | M |
| FR-APP-04 | Machine-level config file (read-only to users) for: shared library path, FFmpeg path, default language, disabling update notices. User settings in the user profile | M |
| FR-APP-05 | Windows: per-machine installer with silent mode and a portable zip; no admin rights needed at first run; no per-user setup wizard. macOS: signed and notarised `.dmg` | M |
| FR-APP-06 | Sample projects: T-shirt, circle skirt, shirt with collar and cuffs (uses interfacing), pleated skirt, lined jacket (layers), each also a regression scene | M |
| FR-APP-07 | In-app "About/Credits" listing every third-party library and dataset with licence and required attribution | M |
| FR-APP-08 | Built-in help: tooltips everywhere, a "first garment" walkthrough | S |
| FR-APP-09 | Headless CLI (`fuail-cli`) to open a project, simulate N frames, and export; used by tests | M |
| FR-APP-10 | **Command registry:** every user action is a named command with JSON-serialisable arguments (the same objects that drive undo). Any command can be invoked from `fuail-cli` and listed with its schema. This is the hook for scripting and for the agent interface in 4.12 | M |

### 4.12 AI-assisted features (`FR-AI`)

Governed by D23. Two features are in v1. The rest are a follow-on release; the architecture leaves room for them through the command registry (FR-APP-10).

| ID | Feature | Status | Milestone |
|---|---|---|---|
| FR-AI-01 | Fabric from a photo | **v1, M** | M5 |
| FR-AI-02 | Fit tutor | **v1, M** | Stage 1 in M4, stage 2 in M6 |
| FR-AI-03 | Suggested sewing and arrangement | Follow-on | after v1 |
| FR-AI-04 | Smarter paper digitising | Follow-on | after v1 |
| FR-AI-05 | Agent interface (MCP) | Follow-on | after v1 |
| FR-AI-06 to 09 | Avatar from photos; fabric appearance from a photo; text or sketch to starter pattern; walk style blending | Later | unscheduled |

#### 4.12.1 FR-AI-01 Fabric from a photo (v1)

**What the student does**

1. Cuts a circular swatch using the printable template (300 mm diameter, grain direction marked on it) and weighs it. Weight cannot be seen in a photo, so it is always typed in.
2. Centres the swatch on any flat-topped round support of known diameter (a tin, a jar; the diameter is typed in) standing on the printed marker sheet from M5.
3. Photographs it from above. Optionally adds a second photo from the side.
4. Gets back bending stiffness for warp and weft, with a confidence indicator, and a side-by-side of the photo and the simulated drape.

**How it works**

- Marker detection, rectification and silhouette extraction reuse the FR-IMP-03 pipeline.
- **Inverse simulation:** the core runs the same circular-drape scene (already built for FR-FAB-05) and optimises warp and weft bending stiffness until the simulated silhouette matches the photographed one. Density and thickness are fixed from the student's entries.
- The starting guess comes from the nearest preset by weight and silhouette statistics. A learned regressor for the starting guess is optional and must not be required for the feature to work.
- **Scope in v1: bending only.** Stretch and shear stay with the hang test in the measurement wizard (FR-FAB-04) or the fabric's class defaults. The UI says so.
- The result is written into a fabric as `measured (photo)` provenance, with the photo, the residual and the date stored alongside.

**Requirements**

| ID | Requirement |
|---|---|
| FR-AI-01a | Runs entirely on the machine with networking disabled; no language model involved |
| FR-AI-01b | Refuses and asks for a retake, with the reason, when the marker calibration residual exceeds 1 mm, the swatch is off-centre by more than 10 mm, or the best silhouette match is poorer than a stated threshold |
| FR-AI-01c | Reports a confidence band for each estimated value, derived from the fit residual |
| FR-AI-01d | Completes in under 60 seconds on T1 **(target)** |
| FR-AI-01e | The 300 mm template and the support-diameter entry follow the geometry of the standard Cusick drape test where practical; confirm the standard's dimensions when implementing |

#### 4.12.2 FR-AI-02 Fit tutor (v1, two stages)

**Stage 1, fit report (M4). No model involved; works with every AI feature off.**

The core computes fit metrics from the draped garment and the avatar:

- Ease at each body measurement (garment girth minus body girth at bust, waist, hip, bicep, thigh, and so on)
- Regions where strain exceeds the fabric's comfortable range, and regions of high pressure on the body
- Drag lines: clusters of folds with a consistent direction, and the point they radiate from
- Balance: side-seam verticality, hem levelness, centre-front and centre-back plumb
- Collapse: regions sagging under their own weight where structure was probably intended (collar, cuff, waistband)

A **Fit report** panel lists each finding in garment-making language from the string table (`en`/`ga`), ordered by severity. Selecting a finding highlights it in the 3D window and on the pattern pieces involved.

**Stage 2, tutor (M6). Uses a local language model through the D23 endpoint.**

- Input to the model is **structured only**: the stage 1 findings, piece names, seam list, fabric parameters, avatar measurements, and retrieved passages from the fitting knowledge base. No images, no file paths, nothing outside the project.
- Output: an explanation of what the findings mean together, the most likely causes, and one to three pattern alterations a tutor would try, each tied to named pieces and edges.
- Every statement cites the finding that triggered it. Every piece, seam or measurement the model mentions is checked against the project before display; anything that does not exist is dropped.
- An alteration can be offered as a **proposed edit**: a command-registry sequence previewed on the pattern, applied only when the student accepts, and undoable as one step. Nothing is ever applied automatically.
- The tutor answers in the current UI language.
- **Fitting knowledge base:** `docs/fitting-kb/`, short entries of the form symptom, likely causes, standard alterations, written for this project, released CC BY, and reviewed by a fashion tutor before release (Q10). It is the model's only source of fitting advice.
- With no endpoint configured, the panel shows the stage 1 report and a one-line note. Nothing else changes.

**Teaching stance:** the tutor explains and proposes. Its default wording asks the student what they think is happening before it gives its own reading; a setting lets a lab turn that off.

#### 4.12.3 Follow-on and later items

| ID | Feature | What the student gets | Approach | Depends on |
|---|---|---|---|---|
| FR-AI-03 | Suggested sewing and arrangement | After import, proposed seams and a proposed placement round the avatar, shown as ghosts to accept or reject one by one | Geometry first (matching edge lengths, notches, piece labels, symmetry), then a learned matcher if needed | M3 |
| FR-AI-04 | Smarter paper digitising | Reliable cut-out of the paper from a cluttered desk; notches, grainlines and dart legs detected; handwritten labels ("FRONT, CUT 2") read into piece names | Promptable segmentation (SAM 2 class, Apache-2.0) via ONNX Runtime; a local vision-language model for labels | M5 |
| FR-AI-05 | Agent interface | Drive the app from an assistant: "lengthen the skirt 50 mm and re-drape", batch a size run, build a custom teaching workflow | An MCP server over the FR-APP-10 command registry | M1 |
| FR-AI-06 | Avatar from photos | A measurement-matched body from two phone photos, processed on the machine | Human mesh recovery onto the D11 body model. Local only, never stored by default; the recovery model's licence must be cleared first | M3 |
| FR-AI-07 | Fabric appearance from a photo | Tileable texture, normal and roughness maps from one photo of the cloth | Local material-estimation model | M4 |
| FR-AI-08 | Text or sketch to starter pattern | A first-draft pattern to study and alter | Language model emitting GarmentCode-style parametric patterns, imported through FR-IMP-06. Opt-in per lab: it generates the thing the students are there to learn to make | M5 |
| FR-AI-09 | Walk style blending and generation | In-between and new walk styles | Style model trained only on CC BY data (100STYLE, in-house capture) | M6 |

**Acceptance pattern for every FR-AI item:** works with networking disabled when its model is local; its absence or failure never blocks the non-AI path; every suggestion is undoable as one step; the model, its licence and its source are listed in the credits (FR-APP-07).

---

## 5. Non-functional requirements

### 5.1 Performance (all **target** until M0)

Reference tiers: **T1** = lab PC with an NVIDIA RTX 3070 Ti, the confirmed minimum in the labs. **T2** = Apple Silicon Mac with 16 GB or more.

> **Note on T1.** The lab minimum was reported as "3070 Ti 12 GB". The desktop RTX 3070 Ti shipped with 8 GB; the 12 GB cards of that generation are the RTX 3060, 3080 12 GB and 3080 Ti. Design to **8 GB of VRAM**, which is safe for every one of those. Cloth state for 150,000 vertices is well under 1 GB, so memory is not the constraint; compute throughput is. Since the labs are all NVIDIA, the Newton oracle (D21) can run on the same machines the product is tested on.

| ID | Requirement |
|---|---|
| NFR-PERF-01 | 30,000 simulated vertices with body and self-collision at 30 simulated frames per second or better on T1; 20 or better on T2 |
| NFR-PERF-02 | 150,000 vertices ("Fine") at 1 second per frame or better on T1 |
| NFR-PERF-03 | Viewport at 60 fps or better while simulation is paused, for a 150,000-vertex garment plus avatar |
| NFR-PERF-04 | Remesh of a 20-piece garment at 10 mm in under 1 second |
| NFR-PERF-05 | Paint stroke to visible simulation response in under 50 ms |
| NFR-PERF-06 | Cold start to usable window in under 5 seconds on T1 |
| NFR-PERF-07 | Fabric-from-photo estimate in under 60 seconds on T1; fit report refresh in under 1 second after the garment settles |

### 5.2 Quality and correctness

| ID | Requirement |
|---|---|
| NFR-QUAL-01 | Virtual cantilever test reproduces the analytic bending length within 10% across the preset library, at every particle distance from 5 mm up to 20 mm that is no more than the fabric's bending length in the tested direction divided by 1.2 |
| NFR-QUAL-02 | Virtual hang-stretch test reproduces analytic extension within 5% |
| NFR-QUAL-03 | CPU solver is bit-reproducible run to run on the same machine with the same thread count |
| NFR-QUAL-04 | GPU and CPU solvers agree on regression scenes within a stated per-scene tolerance (mean vertex distance) |
| NFR-QUAL-05 | No crash on malformed import files; fuzz the SVG, DXF and BVH parsers |
| NFR-QUAL-06 | Imported geometry dimensional error of 0.5 mm or less (vector formats) and 2 mm or less over 1 m (photo, with calibration residual under 1 mm) |

### 5.3 Platform and deployment

| ID | Requirement |
|---|---|
| NFR-PLAT-01 | Windows 11 x64; macOS 14+ arm64 (D19) |
| NFR-PLAT-02 | Runs with no network (D16). No outbound connections at all unless the user clicks a documentation link |
| NFR-PLAT-03 | Installs and runs correctly from a cloned disk image: nothing machine-unique is written at install time |
| NFR-PLAT-04 | Runs as a standard (non-admin) user |
| NFR-PLAT-05 | Works when the shared library path is a read-only network share |

### 5.4 Usability, accessibility, localisation

| ID | Requirement |
|---|---|
| NFR-UX-01 | Garment-making vocabulary in the UI (grain, seam allowance, ease, interfacing, toile), not simulation jargon. "Particle distance" style terms live only in advanced panels, with explanation |
| NFR-UX-02 | Every destructive action is undoable |
| NFR-UX-03 | Full keyboard access to tools and menus; rebindable shortcuts; UI scale 100–200%; a high-contrast theme; no information conveyed by colour alone (overlays offer colour-blind-safe ramps) |
| NFR-UX-04 | Complete `en` and `ga` string tables; fonts cover Irish orthography (á é í ó ú and capitals) |
| NFR-UX-05 | Units switchable mm/cm/inch for display; storage always mm |

### 5.5 Engineering

| ID | Requirement |
|---|---|
| NFR-ENG-01 | CI on every push: build Windows + macOS, unit tests, headless regression scenes on the CPU solver, licence check (D14), string-table completeness check |
| NFR-ENG-02 | `fuail-core` has no dependency on windowing, ImGui or Dawn's presentation layer |
| NFR-ENG-03 | Public file formats (`project.json`, `.fufab`, avatar presets, bone mappings) documented in `docs/formats/` and versioned |
| NFR-ENG-04 | One-command build from a clean clone on each platform, documented in `README.md` |

---

## 6. Architecture

### 6.1 Modules

```
fuail-core/
  pattern/      pieces, curves, seams, internal lines, edit commands, undo
  io/           svg, dxf_aama, pdf, garmentcode, obj, gltf, usda, alembic, bvh, fbx, project
  digitise/     marker detection, rectification, contour tracing, curve fitting
  mesh/         triangulation, refinement, seam matching, pattern→mesh maps, state transfer
  fabric/       parameters, presets, measurement maths, property maps
  sim/          Solver interface, cpu_vbd/, gpu_vbd/, collision/, constraints/, cache
  avatar/       body model runtime, measurement fitting, skinning, arrangement points, sdf
  motion/       skeletons, retargeting, clips, timeline
  fit/          fit metrics, findings, fit report
  assist/       inverse fabric estimation, knowledge-base retrieval, model endpoint client
  i18n/         string tables
fuail-render/   WebGPU renderer, materials, overlays, offscreen capture
fuail-app/      GLFW + ImGui shell, tools, panels, layouts
fuail-cli/      headless runner
tools/
  oracle/       Newton-based reference scenes (Python, dev only)
  bake_avatar/  MakeHuman/Anny → runtime body data (Python, dev only)
  bake_motion/  trim, loop and tag walk clips (Python, dev only)
tests/
  unit/  scenes/  corpus/ (import test files)  golden/
```

### 6.2 Data flow

1. **Pattern** (authoritative, mm) →
2. **Mesher** produces triangles, each carrying its pattern-space coordinates and piece id →
3. **Property sampler** evaluates fabric base values × painted maps × interfacing regions per triangle and per hinge edge, in SI →
4. **Solver** state buffers (positions, velocities, per-element stiffness, constraints) on CPU or GPU →
5. **Renderer** reads positions; overlays read strain/pressure →
6. **Cache/export** read positions per frame.

Steps 3 to 5 re-run incrementally: a paint stroke re-samples only the touched texels' elements and patches the stiffness buffers.

### 6.3 Solver interface (sketch)

```cpp
struct SolverCaps { bool gpu; uint32_t maxVertices; };
class ISolver {
public:
  virtual void build(const SimMesh&, const ElementParams&, const ConstraintSet&) = 0;
  virtual void updateParams(std::span<const ElementParamPatch>) = 0;   // live paint
  virtual void updateConstraints(const ConstraintSet&) = 0;            // pins, seams
  virtual void setColliders(const ColliderSet&) = 0;                   // body SDF / skinned mesh
  virtual void step(float dt, const StepSettings&) = 0;
  virtual void readPositions(std::span<Vec3f> out) = 0;
  virtual void writePositions(std::span<const Vec3f>) = 0;             // drag, state transfer
  virtual SolverStats stats() const = 0;
  virtual ~ISolver() = default;
};
```

### 6.4 Project file

`project.json` top-level keys: `schema`, `units`, `pieces[]`, `seams[]`, `fabrics[]`, `assignments`, `interfacing[]`, `maps[]` (references to image files in the zip), `avatar`, `pins[]`, `motion`, `scene`, `export_presets`. Every object has a stable UUID. Seams, pins and regions reference piece UUIDs and parametric positions along edges or pattern-space coordinates, never mesh indices (D8).

---

## 7. Milestones

Each milestone ends with a tagged build that is usable for what it covers.

### M0. Foundations and risk spikes

**Deliver**

- Repository, CMake, CI for Windows and macOS, licence checker, DCO, formatting and lint config, `README` build instructions.
- App shell: window, docking layout, empty 2D and 3D viewports, string tables with `en`/`ga` and a language switch.
- **Spike A, GPU solver:** WGSL compute implementation of the cloth step (membrane + bending + body collision against a sphere and a capsule) on Dawn. Benchmark vertices vs. step time on Windows/D3D12 and macOS/Metal at 10k, 30k, 100k vertices. Implement VBD; also time a minimal XPBD for comparison.
- **Spike B, oracle:** `tools/oracle/` with Newton scenes (hanging sheet, sheet on sphere, cantilever strip) exporting reference positions.
- **Spike C, avatar data:** bake a body from MakeHuman/Anny data to a runtime file; evaluate shape and pose in C++; produce a written licence audit of every data file used.
- **Spike D, licences:** confirm the licence of every dependency named in `RESEARCH.md` section 12.2 from its repository, recorded in `THIRD_PARTY.md`.

**Accept**

- [ ] Clean clone builds and launches with one documented command on each OS.
- [ ] CI is green and fails when a GPL dependency or a missing `ga` string is introduced (demonstrated by a test PR).
- [ ] Benchmark report committed in `docs/spikes/`. **Gate:** VBD on GPU meets NFR-PERF-01 at 30k vertices without self-collision with at least 2× headroom on T1, or the report recommends XPBD and D5 is amended with the product owner's sign-off.
- [ ] Section 5.1 of this PRD updated with measured, agreed numbers.
- [ ] Avatar spike renders a posed body whose height changes with a parameter; licence audit shows no non-commercial or copyleft data.

### M1. Pattern workspace

**Deliver:** FR-PAT-01 to 08, 11, 12; FR-IMP-01, 02, 07; FR-SIM-01 (meshing only); FR-APP-01, 09; FR-EXP-05 (SVG only).

**Accept**

- [ ] Import corpus: at least 10 SVGs (Illustrator, Inkscape, Affinity, Seamly2D export) and at least 10 DXF-AAMA/ASTM files from at least 3 different exporters load with dimensional error of 0.5 mm or less against known measurements. The department's own pattern CAD is not yet known (Q3), so build the DXF corpus from exporters that can be run freely: Seamly2D and Valentina (including their "R10 AAMA" flavour, which their users report as the one other tools accept most reliably), and CLO trial exports. Add real departmental files when Q3 is answered.
- [ ] Draw a bodice front from scratch with a dart, notches, grainline and seam allowance using only the 2D tools; save, reload, identical.
- [ ] 200 mixed edit operations then 200 undos returns a byte-identical `project.json`.
- [ ] Meshing: 99% of triangles have minimum angle of 25° or more; sewn edge pairs get matching vertex counts; NFR-PERF-04 met.
- [ ] Fuzzed SVG and DXF inputs (10,000 cases each) cause no crash.

### M2. Drape core

**Deliver:** CPU and GPU solvers behind `ISolver`; D6 material model; FR-SEW-01 to 05, 09; FR-SIM-02, 03 (static body from an imported mesh via SDF), 06 (grab, pin, freeze), 08, 09, 11; FR-FAB-01, 02, 06; FR-FAB-03 (first 6: calico, poplin, denim, wool suiting, satin, cotton jersey); FR-EXP-01; basic lit viewport.

**Accept**

- [ ] NFR-QUAL-01 and 02 pass in CI for the 6 presets.
- [ ] Oracle scenes agree with Newton within the per-scene tolerance recorded in `tests/golden/`.
- [ ] NFR-QUAL-03 and 04 pass.
- [ ] Sample T-shirt and circle skirt: from arranged start to settled drape on a static body mesh in under 10 seconds on T1 at Normal quality, with no cloth vertex inside the body.
- [ ] Gathered seam test (300 mm sewn to 150 mm) forms gathers and remains stable for 30 seconds of simulation.
- [ ] OBJ export opens in Blender at correct scale with pattern-layout UVs.

### M3. Avatar and collisions

**Deliver:** FR-AVA-01 to 07; FR-SIM-04, 05, 07; FR-SEW-06, 07, 08, 10; FR-VIS-03 (strain and pressure overlays).

**Accept**

- [ ] Measurement fitting: for 20 test measurement sets spanning the supported range, lengths within ±5 mm and girths within ±10 mm, or the UI reports which measurements could not be met.
- [ ] Layer test (shirt under jacket): 10 seconds of simulation with avatar arm movement, zero persistent interpenetrations (as counted by the test harness) at end.
- [ ] Self-collision test (knife-pleated skirt, 24 pleats): pleats stay stacked and untangled for 10 seconds.
- [ ] Interpenetrated start (pieces arranged through the body) resolves without manual intervention in the 5 sample projects.
- [ ] Editing a dart's width during simulation updates the garment without a restart.
- [ ] NFR-PERF-01 met with self-collision on.

### M4. Fabric, painting and presentation

**Deliver:** FR-FAB-03 (all 12), 04, 05, 07; all of FR-PNT; FR-SIM-06 (Strengthen, Solidify); FR-VIS-01, 02, 04, 05, 06; FR-EXP-02; FR-AI-02 stage 1 (fit report).

**Accept**

- [ ] **Collar test:** a shirt collar in poplin collapses (tip drops more than 25 mm from its constructed position); the same collar with the "medium fusible" interfacing region stands (tip drop under 8 mm). Both are regression scenes.
- [ ] **Neck-to-hem test** (the motivating case): a dress painted from 6× stiffness at the neckline to 1× at the hem shows a monotonic change in fold wavelength down the garment; scene stored as golden.
- [ ] Paint a map, change particle distance from 10 mm to 5 mm, and the sampled per-triangle multipliers differ from before by under 5% RMS (FR-PNT-08).
- [ ] NFR-PERF-05 met.
- [ ] Measurement wizard: entering the readings of a documented reference fabric reproduces its stored parameters within 5%; the virtual swatch then matches (NFR-QUAL-01).
- [ ] Turntable video renders via an external FFmpeg; with FFmpeg absent the app offers image-sequence export and explains why.
- [ ] **Fit report:** a set of at least 8 test garments with one planted defect each (for example waist 40 mm too small, hip too tight, sleeve cap too short, back length too long, collar without interfacing, hem off level) is stored in `tests/golden/fit/`. Each defect is reported, at the right location, as the top-severity finding. A well-fitting control garment produces no finding above the reporting threshold.
- [ ] Fit report text is complete in `en` and `ga` and contains no simulation jargon (NFR-UX-01).

### M5. Paper to digital, and back

**Deliver:** FR-IMP-03, 04, 05, 06; FR-PAT-09, 10; FR-SEW-11; FR-EXP-05 (PDF), 06; FR-AI-01 (fabric from a photo).

**Accept**

- [ ] Photo test set: at least 30 photos of 10 reference pieces taken on at least 3 phones, hand-held, under lab lighting. NFR-QUAL-06 met on at least 90%; the remainder are flagged by the residual-error warning, not silently wrong.
- [ ] Auto-trace needs 10 or fewer manual point edits on at least 80% of the test photos.
- [ ] Printed tiled PDF: the 100 mm test square measures 100 ± 0.5 mm on A4 and A3 from two different printers; assembled pattern edge lengths within 1 mm per metre.
- [ ] DXF-AAMA round trip (export then import) preserves outlines, notches, grainlines and internal lines.
- [ ] **Fabric from a photo, synthetic:** for each of the 12 presets, a drape rendered from simulation through the photo pipeline's camera model is fed back in; recovered warp and weft bending stiffness are within 15% of the preset, and the virtual cantilever bending length within 10%.
- [ ] **Fabric from a photo, real:** for at least 5 physical swatches spanning limp to stiff, also measured with the manual wizard (FR-FAB-04), the photo estimate is within 25% of the wizard value in each direction, or the feature has asked for a retake (FR-AI-01b). No silent wrong answers.
- [ ] FR-AI-01 passes with networking disabled and meets NFR-PERF-07.

### M6. Motion, export and release

**Deliver:** all of FR-MOT (M-priority); FR-EXP-03, 04, 07; FR-APP-02 to 08; FR-AI-02 stage 2 (tutor) with the fitting knowledge base; complete `ga` localisation; installers; documentation; lab pilot.

**Accept**

- [ ] Each bundled walk style: a 10-second runway sequence at 30 fps with the sample dress simulates end to end with no solver failure and no persistent interpenetration.
- [ ] Bone-mapping presets retarget unmodified 100STYLE, CMU and Mixamo-named files with feet staying within 20 mm of the ground plane during stance.
- [ ] In-house catwalk clips (FR-MOT-08): at least one masculine-coded and one feminine-coded walk, each with walk-out, turn, pose and return, loop cleanly, pass the runway test above, and have a signed performer release on file.
- [ ] USD animation cache opens with correct scale, axis and playback in Blender, Maya and Unreal Engine (current versions at the time); documented per application.
- [ ] Silent install on a clean Windows 11 image, then run as a standard user with networking disabled, passes a smoke script. A machine cloned from that image runs identically.
- [ ] macOS build is signed, notarised, and launches on a clean machine.
- [ ] String-table check reports 100% `ga` coverage; a fluent reader has reviewed the Irish text.
- [ ] Credits screen lists every dataset and library with its attribution text.
- [ ] **Fit tutor:** on the M4 defect set, using the model named in the lab machine config, a fashion tutor judges the explanation and the first proposed alteration correct for at least 80% of garments. Results recorded per garment.
- [ ] Automated check: across 200 tutor responses, zero mention a piece, seam or measurement that does not exist in the project, and every statement carries a finding reference.
- [ ] Accepting a proposed edit changes the pattern exactly as previewed and is reversed by one undo. With no endpoint configured, the panel shows the stage 1 report and a note, and no error.
- [ ] The fitting knowledge base has been reviewed and signed off by a fashion tutor (Q10).
- [ ] Pilot: at least 5 students complete the section 1.6 task, including one fitting correction made with the fit report; findings logged as issues.

**M5 and M6 do not depend on each other and may be swapped.**

---

## 8. Test and validation plan

| Layer | What | Where |
|---|---|---|
| Unit | Geometry, curve fitting, parsers, measurement maths, map resampling | `tests/unit` |
| Analytic physics | Cantilever, hang-stretch, pendulum period, friction slide angle | `tests/scenes/analytic` |
| Oracle | Same scene in Newton vs. Fuáil CPU solver | `tests/scenes/oracle` |
| CPU vs GPU | Same scene on both solvers | nightly, on machines with GPUs |
| Golden garments | The sample projects; compare silhouette metrics and mean vertex distance to stored results | `tests/golden` |
| Import corpus | Real-world SVG, DXF, PDF, BVH files | `tests/corpus` |
| Fuzz | Parsers | CI, time-boxed |
| Manual | Photo digitising with real phones; printing; Irish text review; lab pilot | checklists in `docs/qa` |

---

## 9. Risks

| # | Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|---|
| R1 | Self and cloth–cloth collision is not robust enough | High | High | Own milestone (M3); port Newton's approach; layered scenes in CI from M3; Draft quality may disable self-collision |
| R2 | VBD on WebGPU misses performance targets | Medium | High | M0 gate; XPBD fallback (D5) |
| R3 | Physical-unit mapping wrong by a factor | Medium | Medium | Analytic tests are acceptance criteria in M2 |
| R4 | Scope overrun | High | High | Each milestone ships something usable; S and L items are cut first |
| R5 | Photo digitising too fiddly for students | Medium | Medium | Background-layer tracing always available; pilot in M5 |
| R6 | DXF-AAMA files in the wild break the parser | Medium | Low | Corpus-driven; tolerant parsing; warnings not failures |
| R7 | A dependency's licence turns out incompatible | Low | Medium | M0 audit; CI enforcement |
| R8 | Dawn build size/complexity slows CI | Medium | Low | Prebuilt Dawn binaries cached per platform |
| R9 | The tutor gives confident, wrong fitting advice | Medium | High for a teaching tool | Model sees only computed findings and the reviewed knowledge base; every claim cites a finding; entity check before display; nothing applied without acceptance; tutor sign-off is an M6 criterion |
| R10 | Photo-based fabric estimates are poor for very limp or very stiff cloth, where the silhouette barely changes with stiffness | Medium | Medium | Confidence band and refusal rule (FR-AI-01b, c); the manual wizard remains the reference method |

---

## 10. Open questions for the product owner

| # | Question | Status | Effect |
|---|---|---|---|
| Q1 | Lowest-specification GPU in the labs | **Answered:** RTX 3070 Ti. Reported as 12 GB; see the note in 5.1 | T1 defined. Numbers in 5.1 stay targets until M0 measures them |
| Q2 | Final product name | **Answered:** Fuáil. Still to do: confirm spelling and sense in an Irish dictionary, and check for clashes with existing products and app-store names | Nothing technical |
| Q3 | Which pattern CAD and vector tools do fashion staff and students use? Can 10–20 real student patterns (paper photos and files) be supplied? | **Not known yet.** | M1 is unblocked (corpus from free exporters). **Ask fashion staff before M5:** whether students mostly bring paper, Illustrator files or CAD exports decides how much the photo digitiser matters and whether M5 should run before M6 |
| Q4 | Is motion capture available to record catwalk walks? | **Answered: yes.** | FR-MOT-08 raised to must-have; brief in 4.8.1 |
| Q4a | Which capture system, and what skeleton and formats does it export? Who will perform? | Open | Detail of the FR-MOT-02 mapping preset only |
| Q5 | Which fabrics ship as presets? | **Answered:** the 12 in 4.5.1 | Still wanted: real swatches of each to measure, ideally from the department's own stock, to replace the provisional values |
| Q6 | Should the shared lab library (fabrics, avatars, walks) be populated and served from network storage in v1? | Open | FR-APP-04 defaults |
| Q7 | Should USD export follow the same conventions as the company's other tools, and if so which? | Open | FR-EXP-03 details |
| Q8 | Is Alembic needed for v1, or is USD enough for the Maya and Unreal workflows in use? | Open | FR-EXP-04 priority |
| Q9 | Which AI features to schedule | **Answered:** fabric from a photo and the fit tutor in v1; the rest in a follow-on release | 4.12 and milestones M4 to M6 updated |
| Q10 | Which fashion tutor will review the fitting knowledge base and judge the tutor's answers at M6? Can they also suggest the planted-defect garments for the M4 test set? | Open | FR-AI-02 stage 2 sign-off; quality of the M4 defect set |

---

## 11. Glossary

| Term | Meaning |
|---|---|
| Piece | One flat pattern shape |
| Grain / warp / weft | Warp runs along the fabric length and is the grainline direction; weft runs across |
| Bias | 45° to the grain; fabric is stretchiest and drapes most here |
| Seam allowance | Extra fabric outside the stitch line |
| Interfacing | A second layer fused or sewn to part of a piece to stiffen it (collars, cuffs, plackets) |
| Ease / gathering | Sewing a longer edge to a shorter one |
| Toile | A test garment in cheap cloth |
| Particle distance | Target triangle edge length of the simulation mesh |
| VBD / XPBD | Vertex Block Descent / Extended Position Based Dynamics, the two solver methods in D5 |
| SDF | Signed distance field, used for collision against a static body |
| BVH | Biovision Hierarchy motion-capture file format |
