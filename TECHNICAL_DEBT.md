# Technical Debt Tracker

> This project has zero tolerance for debt, so this file should normally be near-empty. It
> exists to make any accepted deferral **visible and costed**, not to make debt routine.
> Core and foundation work is never deferred: it costs 4–7× more to fix later. New feature
> work halts while any critical item is open.

## Active debt

| ID | Item | Deferred | Est. cost to fix | Impact | Critical path? |
|----|------|----------|------------------|--------|----------------|
| TD-002 | macOS: two scene tests fail on the arm64 runner at b2fd2ad, 270 of 272 pass. (1) The oracle check (M2 C3) finds the hanging-sheet mesh differs from the Windows-made reference: likely Apple clang's default floating-point contraction or a Delaunay tie on the regular grid. (2) GPU friction slope on Metal slides too far (μ 0.5: GPU 531.6 mm, CPU 293.0 mm), likely because the shader compiler reassociates or contracts the exact float steps of the two-part positions; integer fixed-point for the grid part is the candidate fix. At 94fffe1 (2026-12-10) 275 of 280 pass: also (3, 4) the T-shirt and circle skirt goldens, drawn on Windows, and (5) the poncho's GPU/CPU parity on Metal; the new body-contact parity scene passes there. Also still to do there: pictures for a fabric are read as PNG only (`image_import_none.cpp`; Windows reads JPEG and others through WIC), and `program_posix.cpp`, which runs FFmpeg, has never been compiled | 2026-12-09, by the owner: Windows 11 first, macOS after | 1–2 days, mostly macOS CI cycles | M2 cannot close on D19 until fixed; every later GPU and mesher change adds to the Metal check | Yes for the milestone gate (D19), not for Windows work |
| TD-003 | The knife-pleated sample skirt is 72 pieces (an under, back and face panel per pleat, sewn edge to edge) instead of one cut piece folded on its fold lines. Arrangement cannot yet start a piece pre-folded along internal lines, and the pleat tool that would generate the folds and sewing is FR-SEW-11 (S, M5). It tests self-collision of stacked layers (M3 C11) as intended, but it is not how a student would cut the skirt | 2026-12-11, M3 | 1–2 days: start-folding along fold lines in arrangement, then rebuild the sample as one piece per panel | The sample teaches the wrong construction; 72 seams cost solver time | No |
| TD-004 | The sample shirt has short sleeves. In the built-in A pose the elbows bend about 45° forward, so a straight sleeve tube arranged round the arm cannot pass the elbow. FR-APP-06 asks for a shirt with collar and cuffs, which normally means long sleeves, and for interfacing in both, which the sample does not have yet | 2026-12-11, M3 | About 1 day: arrange sleeves along the posed arm (bent tube start) or drape in a straight-arm pose and blend to A pose (FR-MOT-05 does the same for motion) | The cuff/interfacing teaching case (M4 collar and cuff tests) uses short-sleeve cuffs | No M4 criterion needs it. Due in M6, with FR-APP-06 and the pose blend (FR-MOT-05) it can use |
| TD-005 | The layer test starts the jacket's sleeves 60 mm further up the arms and its body 30 mm further out than the sample file does. In the app, putting the sample jacket on over the sample shirt from the sample's own arrangement can catch the sleeve rims on the shirt's cuffs | 2026-12-24, M3 | About 1 day, with TD-004's sleeve arrangement | Layering two garments by hand needs the student to move the sleeves first | No |
| TD-006 | The garment scenes (`garment` label) take from minutes to 20 minutes each on the CPU, about two hours together, so they are too slow for every push | 2026-12-24, M3 | Owner decision on when CI runs them; solver speed otherwise | A drape regression can be found a day late | No |
| TD-007 | On D3D12 with the NVIDIA test card (driver 610.62), a few triangle edges of the body show the inside of the far wall through one of the four samples: faint one-pixel lines, seen in 4K stills. The body mesh is closed (no open edges, no doubled vertices), and drawing it twice or marking the position `@invariant` changes nothing. The same view on Vulkan does not show them, so the cause is in the D3D12 path (shader compiler, Dawn or driver) | 2026-12-24, M4 | Half a day: a minimal case, then a Dawn toggle or a report upstream; or Vulkan first on Windows | Faint specks on the skin in large stills | No |
| TD-008 | Fabric from a photo reads the wefts of satin (15%), organza (17%) and viscose lining (27%) too stiff on the kept synthetic drapes; PRD M5 asks for 15% on every preset. The other 21 values meet it. Over four sets of drapes 86 of 96 values are within 15% and all 96 within the band shown. For limp cloth one drape holds too little to do better: the weft's error changes from drape to drape | 2026-12-24, M5 | 1–2 days to let the student photograph the same swatch laid down two or three times and combine the answers; or an owner decision on the figure for limp cloth | A student sees a wide band for satin, chiffon and lining. Never a wrong value without one | Yes for M5's criterion; nothing is built on it |
| TD-009 | The trouser starter block drapes on the tall and the short body with one slight fault in the fit report (severity up to 1.5, where 1 is mentioned at all): a crease from the hip, or little ease at the high hip. M5 C13 asks for none; the bodice, sleeved bodice and skirt meet it on all three bodies, trousers on the average one. Which fault appears changes with small changes to the draft, because calico legs catch on the wearer's and creep down for 15 s or more | 2026-12-25, M5 | 2–3 days with a tutor's advice on the draft, best after the solver settles faster | A student who starts from the block sees one mild fault that is not theirs | Yes for C13; nothing is built on it |

## Deferral decision (fill in before accepting any deferral)

- **Item:** <what>
- **Is it core, user-facing, or a foundation others build on?** If yes, **do not defer.**
- **Features that will be built on top:** <0–1 low risk · 2–5 document · 5+ high risk>
- **Cost now vs later:** <Nh now> vs <~Nh × (1 + 0.5 × milestones on top) later>
- **Justification and mitigation:** <why, and how the risk is contained>

## Resolved debt (evidence required, never "tests pass" alone)

| ID | Resolved | Evidence (fix + verified-working check + no TODO left) |
|----|----------|--------------------------------------------------------|
| TD-001 | 2026-12-09, M2 round 3 | `tools/spike_a/` and its `add_subdirectory` line deleted. `fuail-sim-gpu` replaces it, and its parity scenes (`tests/scenes/gpu_parity_test.cpp`, labels `scene` and `gpu`) take the spike's place as the D3D12 and Metal compute in CI, with the same software-adapter fallback. Seen running on D3D12 (RTX 3080 Laptop): 4 cases pass, `docs/formats/simulation.md` records the numbers. No TODO left |

A debt item is resolved only with the fix, a verified-working check (seen running or
confirmed by the user), and no TODO or FIXME left in the area. Green tests are not enough.
