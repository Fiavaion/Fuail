# RESEARCH.md: Fuáil

**Subject:** a free, open-source pattern-to-3D garment simulator for fashion students, in the mould of Marvelous Designer
**Date:** 1 December 2026 (r2: questions in section 14 answered; r3: section 14A added on development platform and AI features; r4: AI scheduling decision recorded in 14A.3; r5: product named Fuáil)
**Companion document:** `PRD.md` (the PRD is binding where the two differ)

> **Fuáil** (Irish: sewing, stitching) is the product name. Code identifiers use the unaccented `fuail`.

**Confidence markers used below**

- **[S]** sourced during this research; link in section 15.
- **[B]** background knowledge that was not re-verified. Treat as a lead and confirm before relying on it.

---

## 1. Summary

1. **There is a real gap.** No current option is at once free, pattern-based, permissively licensed, GPU-accelerated on non-NVIDIA hardware, and able to take a paper pattern as input. Commercial tools cost money per student per month; the open-source pieces exist but are either research code or Blender add-ons.
2. **Marvelous Designer's own GPU simulation is NVIDIA-only (CUDA) [S].** So is the closest Blender competitor (Garment Studio) and the best open-source offline solver (ZOZO). A cross-vendor GPU solver is a genuine differentiator, and matters on Macs.
3. **The requested "paint stiffness onto the fabric" feature is the Maya nCloth model, and it is not how Marvelous Designer or CLO work.** Maya stores painted values as per-vertex maps or texture maps that multiply the base attribute [S]. Marvelous Designer and CLO stiffen whole pattern pieces (Strengthen, Solidify, Bond/Skive) [S]; no freehand physical-property painting turned up in their documentation. This is the feature to lead with.
4. **Because the app is MIT, GPL code is study-only.** That rules out reusing Blender, Seamly2D/Valentina, MPFB and Garment Studio code. Apache-2.0, BSD, MIT, zlib and (unmodified) MPL-2.0 code is usable.
5. **The most valuable open-source find is Newton** (Linux Foundation; NVIDIA, Google DeepMind, Disney Research), Apache-2.0, which contains both a Vertex Block Descent cloth solver and a cloth solver contributed by Style3D, a commercial competitor of CLO [S]. It runs on NVIDIA Warp, whose GPU path is CUDA-only [S], so it is best used as a readable reference and a test oracle and not as the shipping engine.
6. **Recommended engine:** an energy-based anisotropic cloth model (warp, weft, shear, bending) solved with Vertex Block Descent on the GPU through WebGPU compute shaders, with a CPU implementation of the same solver for testing and fallback. XPBD is the fallback if an early spike shows VBD will not hit targets.
7. **Recommended stack:** C++20 core, WebGPU via Google's Dawn (D3D12 on Windows, Metal on macOS) for both rendering and compute, Dear ImGui shell. Windows first, macOS from the same codebase.
8. **Avatars:** SMPL is non-commercial and cannot ship in an MIT product [S]. Use MakeHuman's CC0 body data, with NAVER's Apache-2.0 "Anny" model as the calibrated parameterisation [S].
9. **Walk styles:** the 100STYLE dataset is CC BY 4.0 with 100 locomotion styles in BVH [S], and covers confident, pompous and introverted well. It has no explicitly masculine or feminine catwalk walks in the part of the style list retrieved. That was the one requested item with no clean open source, so it will be recorded in-house; see section 11.
10. **Fabric parameters should be in physical units** so that students can measure a real fabric with a ruler, a table edge and a kitchen scale and type the numbers in. CLO works in physical units; Marvelous Designer uses abstract sliders [S][B].

---

## 2. Baseline: what Marvelous Designer is

Marvelous Designer (MD) is made by CLO Virtual Fashion, which also makes CLO, the fashion-industry sibling. Garments are built the way real ones are: flat 2D pattern pieces are drawn or imported, edges are sewn, pieces are arranged around an avatar, and a cloth solver drapes the result [S].

**Recent releases [S]**

| Version | Date | Notable additions |
|---|---|---|
| 2025.2 | Nov 2025 | Convert pattern pieces to trims/accessories (rigid parts such as armour); wider keyframe animation; direct MetaHuman `.dna` import |
| 2026.0 | Apr 2026 | 3D Pencil (draw pattern outlines on or around the avatar), Lacing tool, toon shader, glTF support, garment rigging and animation updates |
| 2026.1 | Aug 2026 | Brush Pinching (paint folds and wrinkles onto the surface), Seamline Ripping, Pinching Simulation Override |

**Fabric physical properties exposed by MD [S]:** stretch (weft, warp), shear, bending (weft, warp), buckling ratio, buckling stiffness, internal damping, density/weight, plus presets. Friction is also a fabric property [B]. Values are abstract slider units, not SI [B].

**Local stiffening in MD and CLO [S]**

| Tool | What it does | Granularity |
|---|---|---|
| Strengthen | Temporarily hardens a piece during simulation so it holds shape (standing collars, lantern sleeves). Shown in orange. | Whole piece, or a selection |
| Solidify | Holds the current draped shape with an adjustable strength (bra cups, hat crowns, pushed-up sleeves) | Per piece |
| Bond/Skive | Fusing-style stiffening set in the piece's properties | Per piece |

A user who wants a stiff collar and a soft body in MD uses separate pieces, separate fabrics, or one of the tools above. There is no continuous painted map.

**Simulation hardware [S]:** MD's GPU simulation and rendering use NVIDIA CUDA. Machines with only Intel or AMD graphics get no GPU acceleration. MD runs on Apple Silicon Macs, where by implication the simulation is CPU-only. Forum guidance from MD staff and users describes GPU simulation as faster but less accurate than CPU simulation, used for draft draping.

**Pricing, late 2026 [S]**

| Plan | Price |
|---|---|
| Personal | $39/month or $280 one-year prepaid |
| Student | $8.25/month, eligibility now four years from first verification (changed July 2026) |
| Enterprise network | about $199/seat/month or $2,000/seat/year |
| Indie studio | on application (studios of 2+ people under $500k revenue) |

MD is subscription-only. A class of 30 fashion students on the student plan is roughly $250 a month, paid individually by students.

---

## 3. Commercial competitors

| Product | Vendor | Position | Education terms found |
|---|---|---|---|
| **CLO** | CLO Virtual Fashion | The fashion-industry standard: MD's engine plus production features (grading, tech packs, fabric measurement kit) [B]. Fabric parameters in physical units: mass g/m², thickness, bending, stretch, shear, each weft/warp [S]. | Students: 50% off individual plan, $25/month or $225/year. Institutions: quote only [S]. |
| **Style3D Studio / Atelier** | Style3D | Fastest-growing rival; heavy AI marketing. Has Strengthen like CLO [S]. Open-sourced a cloth solver into Newton [S]. | Its own blog posts give contradictory figures (a free tier, "under $20/month", "$15/month", a 75% discount). Confirm directly; do not rely on them. |
| **Browzwear VStitcher** | Browzwear | Enterprise apparel development, fit accuracy, strong university programme. | Institution licences via a moderator; a Learner licence for enrolled students and recent graduates, by application. Pricing not public [S]. |
| **Optitex, TUKA3D, AccuMark 3D, Modaris 3D, Vidya** | Optitex, Tukatech, Gerber/Lectra, Assyst | Pattern-CAD-led suites with 3D modules, aimed at manufacturers [B]. | Not researched in depth. |

**What students lose with all of these:** per-seat cost, licence administration, proprietary project files (`.zprj`, `.zpac`), and no control when features or terms change.

---

## 4. Cloth systems inside general 3D software

### 4.1 Maya nCloth (the model for property painting)

nCloth runs on the Nucleus solver. Its dynamic properties are a good checklist [S]:

- **Stretch resistance** and **compression resistance** (separate, so cloth can crumple without stretching)
- **Bend resistance** and **bend angle dropoff** (resist bending more at larger angles)
- **Shear resistance**, **restitution angle** (plastic deformation, for metal-like creasing), **rigidity**, **deform resistance**, **input mesh attract**
- **Mass**, **lift**, **drag**, **tangential drag**, **damp**, **friction**, **stickiness**, **thickness**, **collide strength**

**Painting [S]:**

- *Vertex maps* store a value per vertex. No UVs needed, but the map depends on mesh resolution.
- *Texture maps* store values in a file texture. Resolution-independent, but need clean UVs.
- A painted value is a **multiplier** on the base attribute.
- Maps can be converted between the two forms.
- Paintable properties include thickness, bounce, friction, mass, stretch, bend, bend angle dropoff, wrinkle, rigidity, deformability and input attract.
- Classic Maya Cloth also let users paint U and V directions separately and stiffen seams specifically.

**Lesson:** a garment already has perfect, distortion-free UVs: the flat pattern. Storing maps as textures in pattern space gives Maya's resolution independence with none of the UV problems.

### 4.2 Houdini Vellum

XPBD-based [S]. Supports a panel workflow: planar patches from curves, stitched and welded by Vellum Drape, with bend constraints computed across the weld so a seam behaves as one piece of fabric [S]. Stiffness is driven by point attributes that can be painted; there is a stiffness dropoff, and stretch/bend stress can be visualised in false colour [S]. SideFX's own notes say XPBD can look stretchy when iterations are too low, and that softer fabrics need higher mesh resolution [S].

### 4.3 Blender

- **Legacy cloth modifier:** CPU, with vertex-group control of pinning and stiffness, sewing springs, pressure [B].
- **Blender 5.2 LTS (14 July 2026):** new experimental cloth and hair in Geometry Nodes on a built-in XPBD Solver node. Self-collision for cloth is not there yet [S].
- **Add-ons:** see section 5.

### 4.4 Unreal Engine Chaos Cloth

The Chaos Cloth Asset ("panel cloth") editor imports USD exported from MD with garment simulation data, keeping the 2D panel information [S]. Forum threads show the import is fragile across versions [S]. This is an export target for Fuáil, not a competitor.

### 4.5 What to take from each

| Source | Take |
|---|---|
| Marvelous Designer | The whole 2D-pattern + 3D-drape workflow, arrangement points, sewing types, pins, strain maps |
| Maya nCloth | Painted property maps as multipliers; separate stretch and compression; bend angle dropoff |
| Houdini Vellum | Welded seams that bend like continuous cloth; stress visualisation |
| CLO | Physical units for fabric parameters |
| Unreal | USD as the animated-garment interchange |

---

## 5. Low-cost and free competitors (mostly Blender add-ons)

| Tool | Price / licence | Notes [S] |
|---|---|---|
| **Garment Studio** (beta) | about $60 regular, GPL | The nearest thing to an MD clone in Blender: 2D pattern window, darts, notches, pleats, segment/free/M:N sewing, live drape, pins and tacks, fabric presets, SVG import. **NVIDIA + Windows only** (CUDA physics); needs Blender 5.2+; no animated cache export yet; slower than real time above about 40,000 cloth points. |
| **Simply Cloth Studio 2.0** | $36 / $66 / $170 | Draw clothing parts around the character in the viewport and sew. No separate 2D pattern window. |
| **Easy Cloth** | paid | Garment templates and guided steps over Blender's own cloth. |
| **Garment Tool** | paid | Pattern modelling, stitching, even triangulation, per-piece materials. Blender 3.6/4.x. |
| **Seams to Sewing Pattern** | free | Turns a 3D model's UV islands into flat pieces. The reverse direction. |
| **ZOZO Contact Solver add-on**, **Cloth NeXt** | Apache-2.0 / paid | Blender front-ends to ZOZO's offline solver. NVIDIA only. |
| **Costumy** | open-source prototype | Python: FreeSewing pattern to draped 3D. Research scale. |

**None of these** offers paper-pattern digitising, physical-unit fabric measurement, painted property maps in pattern space, a measurement-driven avatar, or runs GPU cloth on a Mac.

---

## 6. Open-source building blocks and what the MIT licence allows

| Project | Licence | What it is | Use in Fuáil |
|---|---|---|---|
| **Newton** | Apache-2.0 [S] | GPU physics engine on Warp. `SolverVBD` (cloth, optional self-contact) and `SolverStyle3D` (projective-dynamics cloth with anisotropic triangle and edge stiffness, plus helpers for cloth meshes and sewing) [S] | **Reference implementation and test oracle.** Port algorithms, with attribution. |
| **NVIDIA Warp** | Apache-2.0 [S] | Python kernels JIT-compiled to CUDA or CPU. GPU needs NVIDIA; Apple Silicon is CPU-only [S] | Dev-time tooling only |
| **ZOZO ppf-contact-solver** | Apache-2.0 [S] | FEM shells with a cubic-barrier contact model; penetration-free; strict strain limiting; built for offline use, not real time; needs an NVIDIA GPU [S] | Reference for contact; possible future "final quality" backend |
| **GarmentCode / pygarment** | MIT [S] | Parametric sewing patterns as code, JSON pattern spec, automatic draping on a Warp XPBD fork with added self-collision, attachment constraints and a "drag panels to body parts" initialiser [S] | JSON spec as an import format; initial-placement ideas |
| **FreeSewing** | MIT [B] | JavaScript made-to-measure pattern library; outputs SVG/PDF | File interop |
| **Seamly2D / Valentina** | GPLv3 [S] | Mature 2D pattern drafting | **File interop only** (import their SVG/DXF exports). No code reuse. |
| **Blender, MPFB2** | GPL [S] | | Study only |
| **MakeHuman assets** | CC0 for base mesh, targets, rigs; application code AGPL [S] | Parametric human | Data yes, code no |
| **Anny** | Apache-2.0 [S] | NAVER LABS parametric body built on MakeHuman data, calibrated to WHO statistics, infants to elders, PyTorch | Offline bake of body data; fitting reference |

---

## 7. Solver research

### 7.1 Families

| Family | How it works | Strengths | Weaknesses | Used by |
|---|---|---|---|---|
| Implicit mass-spring / Baraff–Witkin | Global linear solve per step | Classic, stable at large steps | Global solve parallelises poorly on GPU | Older MD-style engines [B] |
| **XPBD** | Iteratively project compliant constraints | Simple, robust, trivially GPU-parallel, huge body of examples | Convergence stalls on stiff or near-inextensible cloth, so fabric looks stretchy unless iterations/substeps are raised; only handles forces expressible as compliant constraints [S] | Vellum, Blender 5.2, GarmentCode, most real-time engines |
| Projective Dynamics | Local projection + pre-factorised global solve | Fast for fixed topology; good with anisotropic stiffness | Changing stiffness (painting!) or topology means refactorising | Newton's Style3D solver [S] |
| **Vertex Block Descent (VBD)** | Per-vertex 3×3 Newton steps on the implicit-Euler energy, parallel by graph colouring | Unconditionally stable even with one iteration; works directly on energies, so any material model fits; authors report faster and more accurate results than XPBD; "Augmented VBD" (2025) fixes hard constraints and high stiffness ratios; "Offset Geometric Contact" pairs with VBD to give penetration-free contact without continuous collision detection [S] | Newer, fewer tutorials; needs per-energy Hessians and a colouring pass | Newton [S] |
| IPC / cubic barrier | Global Newton with barrier contact | The robustness gold standard: no penetrations ever | Offline speeds | ZOZO solver [S] |

### 7.2 Why property painting favours an energy-based solver

Painting changes stiffness per triangle and per edge, live. In VBD that is a buffer update. In projective dynamics it invalidates the pre-factorised matrix. In XPBD it works, but the visible stiffness still depends on iteration count, so a painted "2× stiffer" does not reliably look 2× stiffer.

### 7.3 Recommended material model

- **Membrane:** orthotropic St. Venant–Kirchhoff-style energy per triangle in the pattern's warp/weft frame, with independent warp stretch, weft stretch and shear stiffness, and a softer compression branch so cloth buckles instead of resisting compression. Grain direction comes from each piece's grainline.
- **Bending:** hinge (dihedral-angle) energy per interior edge with warp/weft-dependent stiffness interpolated by edge direction, optional rest angle (creases, pressed pleats), optional angle-dependent stiffening (Maya's bend angle dropoff).
- **Damping, friction, air drag** as separate terms.
- **Strain limiting** so woven fabrics do not stretch visibly.

Newton's Style3D solver exposes exactly this shape of parameterisation (`tri_aniso_ke` as a 3-vector, `edge_aniso_ke` as a 3-vector) [S], which is useful confirmation from a commercial garment vendor.

### 7.4 Contact

Garment simulation lives or dies on collisions: cloth against body, cloth against cloth in layers, and self-contact in pleats and gathers. Plan for:

- Body: signed distance field for static poses; skinned-mesh bounding hierarchy for animation.
- Cloth–cloth: vertex–triangle and edge–edge proximity with a thickness offset; spatial hash or linear BVH on the GPU.
- An untangling path for when layers start interpenetrated, which is inevitable at initial arrangement. GarmentCode's body-part drag and MD's layer ordering are the precedents [S][B].

**This is the highest technical risk in the project.** See section 14.

---

## 8. Fabric parameters and how students can get them

### 8.1 What each system asks for [S]

| System | Parameters |
|---|---|
| CLO | mass (g/m²), friction, thickness (mm), bending weft/warp, stretch weft/warp, stretch linearity, shear, shear linearity, shrink |
| Browzwear | stretch stiffness (N/m), stretch %, max stretch, compression, bending resistance (µN·m), bending stiffness, crease shape |
| Assyst Vidya | friction, thickness, bending weft/warp, stretch weft/warp, shear, shrinkage |

A testing institute's own slide on this says the difficulty is that every 3D system wants its own parameters. Physical SI units are the neutral choice.

### 8.2 Industrial measurement

Kawabata (KES) and FAST instruments measure low-stress tensile, shear, bending and compression [B]. The **Cusick drape test** (a circular sample draped over a smaller disc, silhouette photographed) is the standard drape measure; several papers, including one from CLO Virtual Fashion, estimate simulation parameters from Cusick silhouettes [S].

### 8.3 A measurement method a student can do at a desk [B]

| Parameter | Method | Calculation |
|---|---|---|
| Areal density | Cut 10 cm × 10 cm, weigh | grams × 100 = g/m² |
| Bending stiffness (per direction) | **Cantilever test:** slide a 2.5 cm-wide strip off a table edge until the tip droops to a 41.5° line; note overhang length *L* | bending length *c* = *L*/2; flexural rigidity *B* = ρ·g·c³ (ρ in kg/m², result in N·m). Example: 150 g/m², *L* = 4 cm gives about 12 µN·m |
| Stretch stiffness (per direction) | Hang a strip, add a known mass, measure extension | *k* = (m·g / width) / strain, in N/m |
| Shear | Same hang test on a strip cut on the bias | derive from bias extension |
| Friction | Tilt a fabric-covered board until a fabric-wrapped block slides | µ = tan(angle) |

The cantilever method is the basis of ASTM D1388 and BS 3356. **Verify the formulae against those standards when implementing.**

The app can then validate itself: simulate the same cantilever test and check that the simulated overhang matches the analytic one. That is both a unit test and a teaching tool.

### 8.4 Painted maps: design conclusions

- Store per piece, in pattern space, as multipliers (Maya's convention).
- Channels worth having: stretch warp, stretch weft, shear, bending warp, bending weft, density, thickness, friction, damping, shrink (rest-length scale, for elastic and gathers), pin weight.
- Offer two ways in: a freehand brush (2D or 3D view), and **interfacing regions**, which are closed shapes drawn on the pattern that apply a named preset (for example "medium fusible": bending ×6, density +80 g/m²). Fashion students think in interfacing, not in multipliers.
- Seams stiffen garments in reality (seam allowance, topstitching). A per-seam stiffness multiplier is cheap and realistic; Maya had it [S].

### 8.5 Choice of preset fabrics

The twelve core presets (listed with provisional values in PRD section 4.5.1) were picked on three criteria:

1. **Span the behaviour space, not the shop.** Limp to stiff (chiffon to melton), light to heavy, firm woven to stretch knit. Organza is included precisely because it is light and stiff, which breaks the intuition that heavy means stiff.
2. **Start from what students already know by hand.** Calico is the toile cloth, so it is the natural reference for judging whether the simulator is believable.
3. **Cover the sample projects.** Poplin for the shirt and its interfaced collar, viscose lining for the lined jacket, jersey for anything with negative ease.

The numeric starting values are background ranges [B], not measurements. A search for a consolidated public table of measured bending rigidity by fabric type did not find one; published Kawabata figures exist per study and convert at about 98 µN·m per gf·cm²/cm. The presets should be re-measured from real swatches with the in-app wizard before release.

---

## 9. Getting patterns in

| Route | Carries | Problems | Approach |
|---|---|---|---|
| **DXF-AAMA / ASTM D6673** | Piece outlines as DXF blocks, grainline, notches, internal lines, drill holes, annotation, on numbered layers | The standard explicitly does not represent relationships between pieces, so **no sewing information**; ASTM withdrew it in 2019 but it remains the de facto exchange format; real exports vary by vendor and unit [S] | Own tolerant parser. Layer convention commonly cited: 1 boundary, 2 turn points, 3 curve points, 4 notches, 7 grainline, 8 internal lines, 13 drill holes, 14 sew lines, 15 text [B]. **Confirm against real files from several CAD systems.** |
| **SVG** | Paths, layers | No reliable physical scale: Illustrator and Inkscape differ in user-unit conventions | Parse paths; always show a "confirm scale" step (measure a known edge) |
| **PDF** | Vector paths at 72 pt/inch, often tiled across pages, mixed with text and size lines | Multi-size nested patterns; tiling | PDFium for vector extraction; page-assembly UI; pick one size line |
| **Photograph of a paper pattern** | Pixels | Perspective, lens distortion, scale, shadows | Printed calibration markers around the piece; homography rectification; contour extraction; curve fitting; the rectified photo stays as a 1:1 background layer for manual clean-up |
| **GarmentCode JSON** | Panels, edges, stitches | Niche | Cheap to add; gives access to a large open dataset |

**A free source of DXF test files [S]:** Seamly2D and Valentina both export DXF in AAMA/ASTM form. Reports on their forums and issue trackers say the "R10 AAMA" flavour is the one that CLO, VStitcher and Lectra accept most reliably, and that the newer ASTM flavour is less consistently defined. That gives a way to build an import test corpus without owning commercial CAD, and points to R10 AAMA as the flavour to write on export.

**Demand evidence for photo digitising [S]:** PhotoModeler sells camera-based pattern digitising at $998 or $68/month; PatternScan Pro and Scan2CAD sell the same idea. All paid. None is integrated with a 3D simulator.

**Drafting in-app** needs: points, lines, Bézier curves, internal lines, darts, notches, grainline, mirror/symmetry, seam allowance, measure, slash-and-spread, and 1:1 export back to paper (tiled PDF for A4/A3) so a design drafted digitally can be cut in cloth.

---

## 10. Avatars

| Option | Licence | Verdict |
|---|---|---|
| **SMPL / SMPL-X** | Model licence is non-commercial research only; commercial use via Meshcapade (listed from €1,500/year for the smallest tier). The CC BY "SMPL-Body" licence excludes the shape blendshapes, which are the part needed to change body measurements [S] | **Cannot ship.** |
| **MakeHuman data** | Base mesh, morph targets, rigs: CC0. Application: AGPL [S] | **Use the data.** |
| **Anny** (NAVER LABS, 2025) | Apache-2.0. Built on MakeHuman assets, phenotype parameters (age, gender, height, weight, proportions), calibrated on WHO population data, covers infants to elders, PyTorch [S] | **Use as the parameterisation and to bake runtime data.** Confirm the licence of each data file in the repo. |
| **MetaHuman** | Epic licence, Unreal-centred [B] | Import only, if at all |
| **User-supplied mesh** | n/a | Must support: dress-form scans, characters from other tools |

**Measurement-driven bodies:** fashion students work from measurement charts (bust, waist, hip, back length, and so on). The app should take measurements as input and solve for body parameters by least squares, then report the achieved measurements using tape-measure loops on the mesh. Size-chart import (CSV) follows naturally. ISO 8559 defines the measurement vocabulary [B].

---

## 11. Motion capture and walk styles

| Source | Licence | Content | Verdict |
|---|---|---|---|
| **100STYLE** | CC BY 4.0; commercial and creative use allowed with credit ("The 100STYLE Dataset - Ian Mason") [S] | 100 locomotion styles, over 4 million frames, BVH at 60 fps from an Xsens suit, 28-bone skeleton; walks, runs, sidesteps, idles per style [S] | **Bundle a curated subset.** |
| **CMU Graphics Lab database** | Free for all uses including commercial [S] | 2,605 sequences, mixed quality, older capture | Bundle selectively |
| **Bandai Namco Research dataset** | Non-commercial (README currently states CC BY-NC 4.0; 2022 coverage reported CC BY-NC-ND) [S] | Style-labelled locomotion from professional actors | **Do not bundle.** Users may import it themselves for coursework. |
| **Mixamo** | Adobe terms; redistribution of raw files is doubtful [B] | Large library, includes catwalk-type walks | User import only |
| **Rokoko free pack** | Terms not checked | 16 walk/run cycles [S] | Check before use |

**Mapping the requested walks to 100STYLE styles** (style names confirmed present in the dataset list [S]):

| Requested | Candidate 100STYLE styles |
|---|---|
| Confident | Proud, Strutting, BigSteps |
| Pompous | Strutting, Proud, LeanBack, Akimbo |
| Introverted | Depressed, HandsInPockets, ArmsFolded, BentForward |
| Neutral / baseline | Neutral |
| Other useful characters | Angry, Elated, Old, Stiff, Rushed, Heavyset, GracefulArms, March, CrossOver, Skip |
| **Masculine / feminine** | **No explicitly labelled style found** in the portion of the list retrieved (it was cut off after "Sweep"). Check the remainder. |

**Options for masculine/feminine and true catwalk walks:**

1. Record them. Any mocap system that exports BVH or FBX will do, and NCAD-recorded walks could be released CC BY with the app.
2. Let users import their own (Mixamo, Bandai Namco for non-commercial coursework).
3. Later: procedural gait modifiers layered on a neutral walk (hip sway, stride width, foot crossover, arm swing, shoulder counter-rotation, speed).

**Decision (1 Dec 2026): option 1.** Motion capture is available in-house, so masculine-coded and feminine-coded catwalk walks, with confident, pompous and reserved variants, will be recorded for the project and released CC BY 4.0. The capture brief is PRD section 4.8.1. Two points matter most: a signed performer release before recording, and flat and heeled footwear as separate takes.

**Retargeting** is required regardless: BVH skeletons differ in bone names, proportions and rest pose. Plan for mapping presets (Xsens/100STYLE, CMU, Mixamo), a manual mapping UI, and foot-contact preservation.

---

## 12. Technology stack

### 12.1 Options considered

| | A. Python + PySide6 + Newton/Warp | B. C++ + CUDA | C. C++ + WebGPU (Dawn) |
|---|---|---|---|
| Solver effort | Lowest: solvers already exist | High | High, but with Newton as a reference to port from |
| GPU vendors | NVIDIA only [S] | NVIDIA only | NVIDIA, AMD, Intel, Apple |
| macOS | CPU only [S] | No GPU path | Metal |
| Later iPad | No | No | Possible |
| Dependencies shipped | Python runtime, Warp, CUDA runtime | CUDA runtime | Self-contained |
| Raw performance | High | Highest | Lower than CUDA, sufficient for target sizes (to be confirmed by spike) |
| Risk | API churn in a young engine; NVIDIA lock-in | Lock-in | Solver must be written; WebGPU compute limits |

**Recommendation: C.** The app is for a public free release as well as a lab, the company ships for Mac and PC, and NVIDIA-only GPU acceleration is exactly the limitation competitors have. Option A remains valuable as a **development-time oracle**: run the same test scene in Newton and compare.

### 12.2 Recommended components

| Role | Choice | Licence | Status |
|---|---|---|---|
| Language/build | C++20, CMake | n/a | |
| GPU API (render + compute) | Dawn (WebGPU, `webgpu.h`), WGSL shaders; D3D12/Vulkan on Windows, Metal on macOS [S] | Permissive (Apache-2.0 or BSD-3-Clause depending on version) | Confirm at licence audit |
| Window/input | GLFW | zlib [B] | |
| UI | Dear ImGui (docking branch, WebGPU backend) | MIT [B] | |
| Maths | Eigen (CPU reference solver) | MPL-2.0 [B] | |
| Triangulation | CDT (constrained Delaunay) + own refinement | MPL-2.0 [S] | Avoid Shewchuk's Triangle (non-free for commercial use) and CGAL (GPL parts) [B] |
| JSON | nlohmann/json | MIT [B] | |
| Images | stb | public domain/MIT [B] | |
| SVG | own path parser or nanosvg | zlib [B] | |
| PDF | PDFium | BSD-3/Apache [B] | Heavy; M5 only |
| Computer vision | OpenCV (ArUco/ChArUco, homography, contours) | Apache-2.0 [B] | M5 only |
| FBX import | ufbx | MIT or public domain [S] | |
| USD | Own minimal USDA writer; TinyUSDZ for import | Apache-2.0 per its README; confirm at licence audit | OpenUSD itself is under the "TOST" licence (Apache-2.0 with a changed trademark clause) and is a heavy dependency [S] |
| Alembic | Alembic + Imath | BSD-style; third-party notices disagree on the exact label, confirm at licence audit | Optional |
| Cloth shading reference | Filament's documented cloth model (sheen colour, subsurface colour) and glTF `KHR_materials_sheen` [S] | Apache-2.0 | Reference for the shader, not a dependency |
| Video | External FFmpeg binary, located at runtime | n/a | Not bundled |

### 12.3 UI toolkit note

Dear ImGui keeps one GPU context, is MIT, and the two big surfaces (2D pattern canvas, 3D viewport) are custom-drawn in any toolkit. Its weakness is accessibility: no screen-reader support. Qt 6 would give native accessibility and richer text handling at the cost of LGPL deployment rules and a second rendering stack. Keeping the core headless and the shell thin leaves the door open to a different shell later.

---

## 13. Interop targets

| Target | Format | Notes |
|---|---|---|
| Blender, Maya, Houdini (static) | OBJ, glTF, USD | UVs = pattern layout, so textures and prints transfer |
| Animated garment to any DCC | USD with time-sampled points; Alembic | Topology constant across frames |
| Unreal Chaos Cloth panel workflow | USD with panel data | Epic's importer expects MD's USD schema [S]; compatibility is an investigation, not a promise |
| Back to paper | Tiled 1:1 PDF, SVG | With test square |
| Back to pattern CAD | DXF-AAMA | |
| FBX | Import only | No permissive FBX writer of note [B] |

---

## 14. Risks and open questions

| Risk | Why | Mitigation |
|---|---|---|
| Cloth–cloth and self-collision robustness | The hardest part of garment simulation; the main reason MD is hard to clone | Dedicated milestone; port from Newton's VBD contact; layered test scenes from day one |
| VBD on WebGPU underperforms | WebGPU compute has binding and precision limits; no published garment-scale VBD-on-WebGPU benchmark found | Spike in M0 with a go/no-go gate and XPBD as fallback |
| Parameter mapping from physical units to discrete energies | Easy to get wrong by constant factors | Analytic cantilever and stretch tests as automated checks |
| Photo digitising accuracy | Phone photos, shadows, curled paper | Calibration sheet, residual error display, background-layer workflow so a bad auto-trace is still usable |
| DXF-AAMA variance | Vendors interpret it differently | Build a corpus of real exports early |
| Masculine/feminine walks | No clean open dataset found | Record, or user import |
| Scope | This is a multi-year commercial product's feature set | Strict milestone gates; each milestone leaves a usable tool |

**Questions the research could not answer, and the answers given on 1 December 2026**

| Question | Answer | Consequence |
|---|---|---|
| Weakest GPU in the labs | RTX 3070 Ti (reported as 12 GB; the desktop 3070 Ti is an 8 GB card, so plan for 8 GB) | Sets the lab performance tier. All-NVIDIA labs mean the Newton oracle runs on the same machines. It does not change the WebGPU decision, which is for the public Mac and PC release |
| Pattern CAD used by fashion staff and students | Not known | Test corpus built from free exporters for now; ask the department before the paper-digitising milestone |
| Mocap available to record catwalk walks | Yes | Recorded in-house; see section 11 |
| Which fabrics to ship | Left to this research | Twelve chosen; see section 8.5 |

## 14A. Addendum: development platform and AI-assisted features

### 14A.1 Build on Mac and port to PC, or the reverse?

Neither is a port if both are built from the first commit, which is what the WebGPU choice allows. The real question is where to sit while developing. **Recommendation: the PC.**

| Consideration | Favours |
|---|---|
| The primary users and the reference GPU (RTX 3070 Ti) are on Windows | PC |
| The Newton/Warp oracle has GPU acceleration only through CUDA; on Apple Silicon it is CPU-only [S] | PC |
| GPU capture and debugging tools for D3D12 and Vulkan (PIX, RenderDoc) are stronger than what is available for Metal [B] | PC |
| Metal is the stricter, less forgiving backend, so problems surface there first | Building the Mac continuously, not developing on it |
| Mac packaging (signing, notarisation) is fiddly but independent of the code | Either |

**What "PC is NVIDIA only" changes, and what it does not**

- It does **not** change the WebGPU solver decision. A CUDA solver would be faster on the lab machines, but it would mean either no GPU cloth on the Mac or two solvers to keep in agreement. WebGPU on D3D12 uses the same NVIDIA hardware.
- It **does** make three things easier: the oracle runs on the very machines the product is tested on; AI features can assume CUDA on the PC side (ONNX Runtime's CUDA provider, a lab Ollama server); and an optional NVIDIA-only "final quality" backend built on ZOZO's Apache-2.0 solver becomes a reasonable extra later.

### 14A.2 What competitors already do with AI [S]

| Vendor | AI features found |
|---|---|
| Style3D | Studio V10.0 adds AI Automatic Arrangement and AI Auto Sewing, plus automatic reference-line recognition on DXF import. Its separate Style3D AI platform advertises sketch-to-garment, text-to-pattern, image-to-pattern and AI photoshoots. Its GarmageNet research (SIGGRAPH Asia 2025) reconstructs sewing relationships from several kinds of input |
| CLO | zFab Kit (2025): a hardware kit with AI-assisted fabric digitisation. CLO 2026.0 added Sketch on Avatar, which converts sketches on the body into patterns |
| Research | ChatGarment (CVPR 2025) fine-tunes a vision-language model to emit GarmentCode patterns from images or text and to edit them by instruction. It comes from a Max Planck group; check its licence before any use [B] |

**Reading of this:** automatic sewing and arrangement, and sketch/text-to-pattern, are where competitors already are. They would be catch-up, not differentiation. Their AI is also aimed at production speed and marketing imagery, and much of it is delivered as a hosted service.

### 14A.3 Where AI could set Fuáil apart

1. **Fabric from a phone photo.** CLO's answer to fabric digitisation is a hardware kit. Estimating parameters from a photographed drape test is established in the literature, including by CLO's own researchers (section 8.2), and it fits a simulator that already works in physical units and already runs virtual swatch tests. Students get a real fabric into the app with a phone and a printed marker.
2. **AI that teaches.** No competitor feature found is aimed at explaining a fitting. A fit tutor that reads strain, pressure and drag lines and says what a tutor would try next is specific to an education tool.
3. **Local and private.** With lab NVIDIA GPUs and an existing local-model setup, every AI feature can run on-premise, with no credits, accounts or uploads of student work or body images.
4. **Paper-first intelligence.** Competitors assume the pattern is already digital. Segmenting a paper piece on a cluttered desk and reading its handwritten labels is a gap. SAM 2's code and weights are Apache-2.0 [S].
5. **An open agent interface.** Exposing the app's commands through MCP lets any assistant drive it. Closed tools cannot offer this on the user's terms.

**Cautions**

- Most garment-AI research models come with non-commercial licences or SMPL dependencies. Each model's weights need a licence check of their own, separate from the code.
- GarmentCodeData (115,000 patterns with sewing information) would be the obvious training set for a sewing matcher; its licence was not visible on the pages retrieved and must be confirmed.
- Text-to-pattern generation is the feature most at odds with teaching pattern cutting. If built at all, it should be opt-in per lab.

**Decision (1 Dec 2026):** items 1 and 2, fabric from a phone photo and the fit tutor, go into v1. The fit tutor is split so that its first stage, a rule-based fit report, needs no model at all. Suggested sewing, smarter digitising and the agent interface follow in a later release. Specifications and acceptance criteria are in PRD section 4.12.

One limit to keep in view for the photo method: a drape silhouette says most about bending. Weight has to be typed in, and stretch still needs a loaded test, so v1 estimates bending only.

---

## 15. Sources

**Marvelous Designer, CLO, Style3D, Browzwear**

- CG Channel, MD 2026.0, 2026.1 and 2025.2 release coverage: https://www.cgchannel.com/2026/08/clo-virtual-fashion-releases-marvelous-designer-2026-1/ , https://www.cgchannel.com/?p=175258 , https://www.cgchannel.com/2025/11/clo-virtual-fashion-releases-marvelous-designer-2025-2/
- 80 Level, MD 2026.1: https://80.lv/articles/new-marvelous-designer-update-lets-artists-rip-pinch-shape-fabric-like-never-before/
- Digital Production, MD 2026.0 and licence prices: https://digitalproduction.com/2026/04/15/marvelous-designer-2026-0-adds-3d-pencil-and-lacing/
- MD licence types: https://support.marvelousdesigner.com/hc/en-us/articles/47358269350041
- MD student plan change (press release): https://www.aap.com.au/aapreleases/cision20260709ae01014/
- MD indie tier: https://cgpress.org/archives/marvelous-designer-introduces-indie-pricing.html
- MD system requirements (CUDA): https://support.marvelousdesigner.com/hc/en-us/articles/47358219834649-System-Requirements-April-2026
- MD fabric help index: https://support.marvelousdesigner.com/hc/en-us/sections/51986752872217-Fabric
- MD community thread on GPU vs CPU simulation accuracy: https://support.marvelousdesigner.com/hc/ja/community/posts/48272009296025/comments/48272009486873
- MD Strengthen, Solidify: https://support.marvelousdesigner.com/hc/en-us/articles/47358253657497-Strengthen-Unstrengthen , https://support.marvelousdesigner.com/hc/en-us/articles/47358310357529-Solidify
- CLO Strengthen, Solidify: https://support.clo3d.com/hc/en-us/articles/900006386543 , https://support.clo3d.com/hc/en-us/articles/115000306568-Solidify
- CLO student discount and academic plan: https://support.clo3d.com/hc/en-us/articles/115013366988 , https://support.clo3d.com/hc/en-us/articles/115012642547
- Style3D Strengthen: https://help.style3d.com/studio/en/c2c8/5869/0792/ebff/daa2/f164
- Browzwear Learner licence and education: https://browzwear.com/learner-application , https://colum.teamdynamix.com/TDClient/2029/Portal/KB/ArticleDet?ID=159953
- Hohenstein, fabric parameters per 3D system: https://www.functionalfabricfair.com/content/dam/sitebuilder/rna/functional-fabric-fair/portland/docs/education-on-demand/Digital%20Materials%20for%20Realistic%203D%20Simulation%20Hohenstein.pdf.coredownload.382189857.pdf

**DCC cloth systems**

- Maya nCloth dynamic properties: https://help.autodesk.com/cloudhelp/2017/ENU/Maya/files/GUID-D0B22CD1-6DC1-4883-B2E2-4198C1B0B291.htm
- Maya painting nCloth properties and maps: https://help.autodesk.com/cloudhelp/2017/ENU/Maya/files/GUID-663F1653-4BEC-4F65-A46E-DF0E24231F32.htm , https://download.autodesk.com/us/maya/2011help/files/Creating_nCloth_Paint_nCloth_property_maps.htm
- Maya 8 cloth painting (U/V, seams): https://download.autodesk.com/us/maya/docs/Maya80/WhatsNew/Cloth.html
- Houdini Vellum cloth, panelling, tips: https://www.sidefx.com/docs/houdini/vellum/clothsimulation.html , https://www.sidefx.com/docs/houdini/vellum/paneling_draping.html , https://www.sidefx.com/docs/houdini/vellum/vellumtips.html
- Blender 5.2 LTS physics: https://www.cgchannel.com/2026/07/blender-5-2-lts-is-here-discover-its-5-key-features/ , https://digitalproduction.com/2026/07/21/blender-5-2-lts-lands-with-node-physics/
- Unreal cloth asset from MD USD: https://dev.epicgames.com/documentation/fortnite/create-your-clothing-asset-in-unreal-engine-in-unreal-editor-for-fortnite

**Blender add-ons**

- Garment Studio: https://superhivemarket.com/products/garment-studio
- Simply Cloth Studio 2.0: https://digitalproduction.com/2026/01/27/simply-cloth-studio-2-0-rebuilds-cloth-in-blender/
- Easy Cloth: https://superhivemarket.com/products/easy-cloth
- Garment Tool: https://joseconseco.github.io/GarmentToolDocs
- Seams to Sewing Pattern: https://thomaskole.nl/s2s/
- Cloth NeXt: https://superhivemarket.com/products/cloth-next/faq

**Open-source solvers and pattern tools**

- Newton: https://github.com/newton-physics , https://pypi.org/project/newton/ , https://newton-physics.github.io/newton/api/_generated/newton.solvers.SolverVBD.html , https://newton-physics.github.io/newton/api/_generated/newton.solvers.SolverStyle3D.html
- NVIDIA on Newton: https://developer.nvidia.com/blog/train-a-quadruped-locomotion-policy-and-simulate-cloth-manipulation-with-nvidia-isaac-lab-and-newton/
- Warp licence and platform support: https://github.com/Nvidia/warp , https://nvidia.github.io/warp/latest/user_guide/compatibility.html
- ZOZO contact solver: https://github.com/st-tech/ppf-contact-solver
- Vertex Block Descent: https://arxiv.org/html/2403.06321v3 ; Augmented VBD: https://cemyuksel.com/research/papers/Augmented_VBD-SIGGRAPH25.pdf ; survey mentioning OGC: https://arxiv.org/pdf/2610.09822
- Generalised PBD (limits of XPBD): https://arxiv.org/html/2511.23131v1
- GarmentCode: https://github.com/maria-korosteleva/GarmentCode ; GarmentCodeData: https://arxiv.org/pdf/2405.17609 ; Warp fork: https://github.com/maria-korosteleva/NvidiaWarp-GarmentCode
- Seamly2D: https://github.com/kjaft/Seamly2D
- Costumy: https://zalo.github.io/Costumy

**Fabric measurement**

- CLO Virtual Fashion et al., parameters from tag information and Cusick drape: https://diglib.eg.org/items/811fa93c-2b48-4a6b-bc86-acc21c99bbd5/full
- Learning bending stiffness from Cusick drape: https://wanghmin.github.io/publication/feng-2022-lbb/Feng-2022-LBB.pdf

**Formats and digitising**

- Seamly2D and Valentina DXF-AAMA export and interoperability reports: https://forum.seamly.io/t/export-problems-seamly2d-clo3d/11740?page=2 , https://forum.seamly.io/t/exporting-dxf-pattern-to-be-imported-into-lectra/17010?tl=it , https://gitlab.com/smart-pattern/valentina/-/issues/148
- ASTM D6673 scope and withdrawal: https://store.astm.org/d6673-04.html , https://store.astm.org/d6673-10.html
- PhotoModeler pattern digitising: https://www.photomodeler.com/?p=9798
- PatternScan Pro: https://www.emborado.de/en/blog/posts/patternscan-pro

**Avatars and motion**

- SMPL licences: https://smpl-x.is.tue.mpg.de/modellicense.html , https://smpl.is.tue.mpg.de/license.html , https://meshcapade.com/assets/body-models
- Anny: https://arxiv.org/abs/2511.03589v2 , https://europe.naverlabs.com/blog/anny-a-free-to-use-3d-human-parametric-model-for-all-ages/ , https://pypi.org/project/anny/
- MakeHuman licence: https://static.makehumancommunity.org/about/license.html
- 100STYLE: https://www.ianxmason.com/100style/ , https://zenodo.org/record/8127870
- CMU mocap terms as quoted, and sequence count: https://rancidmilk.itch.io/free-character-animations , https://www.roboticscenter.ai/datasets/cmu-mocap/
- Bandai Namco dataset: https://github.com/BandaiNamcoResearchInc/Bandai-Namco-Research-Motiondataset/blob/master/README.md , https://www.cgchannel.com/2022/05/download-3000-free-mocap-moves-from-bandai-namco-research/

**AI features (addendum 14A)**

- Style3D Studio V10.0 AI arrangement and sewing: https://www.style3d.com/blog/?p=18073
- Style3D AI platform summary: https://www.g2.com/products/style3d-ai/discuss ; GarmageNet coverage: https://www.scotsman.com/must-read/ai-is-about-to-change-the-way-we-make-clothes-and-this-is-how-8956047
- CLO zFab Kit: https://textile-network.com/en/Fashion/CAD-CAM/AI-powered-fabric-digitization-system ; CLO 2026.0 highlights: https://clo3d.com/en/resources/notices/1374
- ChatGarment: https://cvpr.thecvf.com/virtual/2025/poster/33886 , https://github.com/biansy000/chatgarment
- GarmentCodeData record: https://www.research-collection.ethz.ch/entities/researchdata/d9df8fe3-2add-49a2-bb58-21750ca7970c
- SAM 2 licence: https://github.com/facebookresearch/sam2 , https://ai.meta.com/blog/segment-anything-2-video/

**Stack**

- Dawn: https://github.com/google/dawn ; building apps with WebGPU: https://developer.chrome.com/docs/web-platform/webgpu/build-app
- Filament materials (cloth model): https://google.github.io/filament/Materials.html
- CDT: https://github.com/artem-ogre/CDT
- ufbx: https://github.com/ufbx/ufbx
- TinyUSDZ: https://github.com/lighttransport/tinyusdz ; OpenUSD licence note: https://forum.aousd.org/t/upcoming-openusd-license-update/1561
