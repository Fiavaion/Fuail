# Lessons ledger

Record lessons when they happen, not afterwards. Tag the code where the insight lands with
`LESSON-{ARCH|BUG|PERF|API|UI|TEST|BUILD}-NNN: one-line summary`, then add the full entry
here. A recorded root cause is a bug that can't silently come back.

Entry format:

```markdown
#### LESSON-BUG-001: <title>
**Problem:** observable symptom
**Root cause:** the real reason
**Fix:** what resolved it
**Prevention:** how to avoid it next time
**Location:** file:line · **Impact:** high/med/low
```

## Entries

#### LESSON-TEST-001: A gate that fails on one bad input can still be bypassed
**Problem:** The D14 licence check failed on a GPL dependency in the demonstration PR, but a review showed the same GPL code entered through `ExternalProject_Add`, CPM, `find_package`, a vendored folder or an unpinned URL still passed.
**Root cause:** The checker recognised only literal `FetchContent_Declare` calls; the demonstration exercised only that route.
**Fix:** The checker now rejects every other route, requires pinning, and maps vendored folders to manifest entries.
**Prevention:** When writing a policy gate, list the ways around it and test each one, not just the way through it.
**Location:** `tools/ci/check_licences.py` · **Impact:** high

#### LESSON-BUILD-001: A CI job that fails in about a second is a runner problem
**Problem:** The macOS job failed in 1 s with no log.
**Root cause:** The `macos-14` runner image was retired ("configuration 'macos-14-arm64-us-default' is not supported").
**Fix:** Moved to `macos-15`.
**Prevention:** On a seconds-long failure, read the job's annotations (`gh api .../check-runs/<id>/annotations`) before the code.
**Location:** `.github/workflows/ci.yml` · **Impact:** med

#### LESSON-BUILD-002: doctest under Clang trips `-Werror` on newer standard libraries
**Problem:** The unit-test target failed to compile on Linux clang.
**Root cause:** doctest 2.4.12 always includes `<ciso646>` under Clang; libstdc++ 15 (and recent libc++) flags it with `#warning` in C++20.
**Fix:** `-Wno-#warnings` on the unit-test target only, for Clang and AppleClang.
**Prevention:** Keep `-Werror` first-party only, and expect third-party headers to need narrow, commented exceptions.
**Location:** `tests/unit/CMakeLists.txt` · **Impact:** low

#### LESSON-BUILD-003: clang-tidy results differ between Windows and Linux
**Problem:** `performance-enum-size` flagged `enum class Language : std::size_t` in CI but not in the local Windows run.
**Root cause:** Different standard library and target headers produce different findings.
**Fix:** One-byte base type.
**Prevention:** Treat the Linux CI lint as authoritative; a clean local run is a pre-check, not proof.
**Location:** `fuail-core/include/fuail/core/i18n.hpp` · **Impact:** low

#### LESSON-BUILD-004: A prebuilt MSVC static library sets the minimum toolset
**Problem:** Every target linking Dawn failed with `LNK2019` on `__std_rotate`, `__std_min_element_4u` and others.
**Root cause:** Dawn's Windows archive is built on the `windows-2025-vs2026` image; the VS 2022 STL lacks those helpers. MSVC objects link with the same or a newer toolset, never an older one.
**Fix:** Windows builds use VS 2026 (ADR 0001), and configuring with an older MSVC stops with a message.
**Prevention:** Before pinning any prebuilt MSVC binary, read its release job log for the image and toolset, and recheck on every upgrade.
**Location:** `cmake/dependencies.cmake` · **Impact:** high

#### LESSON-API-001: Dawn's DLL loader needs full paths; D3D12 needs a compiler we may ship
**Problem:** On Windows CI, device creation failed with `DynamicLib.Open: d3dcompiler_47.dll Windows Error: 87` and the same for `dxcompiler.dll`.
**Root cause:** Dawn loads with `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR`, which rejects bare names (error 87), so its default "" search path can never succeed; and the prebuilt defaults D3D12 to DXC, whose NCSA-licensed DLLs D14 keeps out.
**Fix:** Disable the `use_dxc` adapter toggle and add System32 (with a trailing backslash) as a Dawn runtime search path, so the system FXC loads.
**Prevention:** A GPU test that only runs on macOS proves nothing about D3D12; read the Windows test log, not just the job status.
**Location:** `fuail-render/src/gpu.cpp` · **Impact:** high

#### LESSON-TEST-002: Measure how sensitive a scene is before setting an agreement tolerance
**Problem:** Spike A's pre-registered GPU/CPU parity check (30 frames of a drape within 0.1 mm) failed at 8 mm, and so did the cantilever. It looked like a GPU bug.
**Root cause:** Both scenes amplify rounding: a CPU run nudged by 1 µm diverged from itself by 9.4 mm in 20 frames. The GPU matched the CPU to 0.0000 mm after one frame.
**Fix:** Parity is checked over the first 10 frames of the cantilever (0.0004 mm), and the scene's own amplification is measured with `spike-a parity --against cpu-perturbed`.
**Prevention:** Before fixing a tolerance for comparing two solvers (CPU vs GPU, NFR-QUAL-04), run the reference against a perturbed copy of itself; the tolerance must sit above that floor, or the scene must be one that does not amplify.
**Location:** `tools/spike_a/main.cpp` (`command_parity`) · **Impact:** med

#### LESSON-TEST-003: Check an analytic scene against the model's own exact answer before blaming the solver
**Problem:** Spike A blamed VBD's convergence for a cantilever error that was partly the scene's. The grid's one-way diagonals coupled bending to twist, the clamp hinge stood for a whole cell, and one "settled" number was measured mid-creep.
**Root cause:** The only reference was the continuum elastica. Solver error, discretisation error and scene error were never separated. The plate-bending unit test bent the grid onto a cylinder, which forbids twist and so could not see the coupling.
**Fix:** A static L-BFGS solve in double (`spike-a static`) gives the discrete model's own equilibrium. A 1D hinge-chain solve checks the clamp. A unit test checks the bending-twist cross term. A creep check runs 5 s past the rest test.
**Prevention:** For any analytic physics scene (NFR-QUAL-01, 02), report three numbers: continuum reference, the discrete model's exact equilibrium, and the solver's result. Unit-test energies with every deformation mode free, not only the one the scene expects.
**Location:** `tools/spike_a/main.cpp` (`command_static`), `tools/spike_a/spike_a_test.cpp` · **Impact:** high

#### LESSON-PERF-001: A GPU Gauss–Seidel solver is bound by dispatch count, not arithmetic
**Problem:** VBD's gate setting took 62–71 ms per frame at 30k vertices against a 16.7 ms budget, and workgroup tuning gained only about 12%.
**Root cause:** Each colour of each iteration of each substep is one dispatch plus a barrier: 1,630 per frame at roughly 17–20 µs each through Dawn on D3D12. At 10k vertices, with almost no arithmetic, the setting still took 36 ms.
**Fix:** None in Spike A2. It is reported as the lever for the next solver decision.
**Prevention:** When timing a GPU solver, run a tiny mesh as well as the target size. If the tiny mesh is already near the budget, count dispatches before tuning kernels.
**Location:** `docs/spikes/spike-a2-acceleration.md` · **Impact:** high

#### LESSON-PERF-002: Cutting dispatches can trade one bottleneck for convergence
**Problem:** Jacobi VBD cut a frame from 1,630 dispatches to 420, but the gate setting still took 44–51 ms at 30k against 16.7 ms.
**Root cause:** Jacobi needs twice Gauss–Seidel's iterations for the same accuracy (400 per frame, against 200), and once dispatches stop dominating, each iteration costs about 0.11 ms of arithmetic at 30k. The saving went into more iterations.
**Fix:** None in Spike A3; reported with the options for D5.
**Prevention:** Before building a faster-per-iteration method, estimate iterations needed × measured cost per iteration against the budget, and time a build that skips the expensive terms to find the floor.
**Location:** `docs/spikes/spike-a3-dispatch.md` · **Impact:** high

#### LESSON-PERF-003: Rank GPU variants only from interleaved runs in one session
**Problem:** The first Spike A4 report called patch Gauss–Seidel "the slowest VBD variant so far" (70–72 ms against Gauss–Seidel's 62–71 ms). Interleaved re-runs showed it level with Gauss–Seidel; the same setting drifted 13–36% within one 15-minute run.
**Root cause:** The variants' timings came from different sessions on a laptop whose speed changes as it heats, and the spread between variants was smaller than the drift.
**Fix:** Every gate setting and nearest miss timed again, interleaved, three rounds in one session; the report compares only within a round.
**Prevention:** When a decision compares timings, run the compared settings interleaved in one session, repeat in rounds, and keep the raw output. Treat a difference smaller than the round-to-round drift as no difference.
**Location:** `docs/spikes/spike-a4-patch.md` · **Impact:** medium

#### LESSON-BUILD-005: Apple's libc++ lacks floating-point `from_chars`; clang warns on partial designated initializers
**Problem:** PR #12 was green on Windows and failed on macOS twice: `std::from_chars` for `double` is deleted in Apple's libc++, and `Node{{}, first}` tripped `-Wmissing-field-initializers` under `-Werror`.
**Root cause:** MSVC accepts both. The Mac build was first exercised only after eight slices had been merged together.
**Fix:** Parse with fast_float (MIT, header-only); build such structs field by field.
**Prevention:** Push a slice branch early so CI builds it on macOS. Before pushing, run the lint preset and a clang warning scan locally (`clang-tidy -p build/lint "--checks=-*,boost-use-to-string" --extra-arg=-Wextra --extra-arg=-Wmissing-field-initializers <file>`). Never use `std::from_chars` for floating point.
**Location:** `fuail-core/src/io/svg_import.cpp`, `dxf_import.cpp` · **Impact:** medium

#### LESSON-BUILD-006: An incremental build after a header-changing merge can crash at run time
**Problem:** After merging slices that changed shared headers, the unit tests crashed with SIGSEGV. A clean build passed.
**Root cause:** Object files built against the old struct layouts were linked with new ones.
**Fix:** Rebuilt with `--clean-first`.
**Prevention:** After a merge that changes a public header in `fuail-core/include/`, build with `--clean-first` before trusting a test failure. A crash that appears only after a merge is a stale build until proven otherwise.
**Location:** build tree · **Impact:** low

#### LESSON-TEST-004: Gate a mesher on real exported files, not only on drawn shapes
**Problem:** The M1 A4 gate (99% of triangles at 25° or more) passed on the drawn test garment but failed on the real import corpus at 30 mm (90.2%).
**Root cause:** DXF and traced outlines are dense polylines, and the mesher made every outline node a boundary vertex. At a large target edge length that forced slivers.
**Fix:** Sample the boundary between feature nodes only (corners turning 30° or more, dart, fold, forced-edge and seam-allowance-change nodes).
**Prevention:** Run each geometric gate on the real corpus as well as on synthetic input, at both ends of the parameter range, from the slice's first test.
**Location:** `fuail-core/src/mesh/mesher.cpp` · **Impact:** medium

#### LESSON-BUILD-007: A new field in a shared aggregate breaks macOS far from the change
**Problem:** Adding `seams`, `fabrics` and `assignments` to `pattern::Project` passed every local check but failed macOS CI and Linux lint in the importers and tests.
**Root cause:** Brace initialisers such as `Project{pieces, {}}` elsewhere in the tree now omit fields, which Apple and Linux clang reject with `-Werror,-Wmissing-field-initializers`. The local warning scan covered only the files edited.
**Fix:** Listed every field in those initialisers.
**Prevention:** When a public struct in `fuail-core/include/` gains a field, run the extra-warning scan over every first-party translation unit (`git ls-files 'fuail-*/*.cpp' 'tests/*.cpp'`), not only the changed files.
**Location:** `fuail-core/src/io/`, `tests/unit/` · **Impact:** low

#### LESSON-BUILD-008: Local clang-tidy on Windows never checks our headers
**Problem:** Lint passed locally on 31 translation units, then failed in CI on 22 of them with `cppcoreguidelines-pro-type-member-init` in `fabric.hpp` (`Preset::id` had no default).
**Root cause:** `.clang-tidy` has `HeaderFilterRegex: '.*/fuail-[a-z]+/.*'`. Windows paths use backslashes, so no first-party header matches and headers are never diagnosed locally. Matching both separators locally surfaces `bugprone-exception-escape` errors that come from the MSVC standard library and that CI on Linux does not report, so the filter stays as it is.
**Fix:** Gave `Preset::id` a default member initialiser.
**Prevention:** Local Windows lint covers `.cpp` files only. Give every member of a new or changed struct in `fuail-*/include/` a default initialiser, and treat the CI lint job as the header check.
**Location:** `.clang-tidy`, `fuail-core/include/` · **Impact:** low

#### LESSON-BUILD-009: Platform branches written on Windows broke clang twice
**Problem:** `path_text` (UTF-16 decoding on Windows only) failed macOS and Linux lint two commits in a row, while every local check passed.
**Root cause:** First `if constexpr` in a function that is not a template, so clang still checked the wide branch on POSIX; then a helper used only in a discarded branch, which clang reports as an unneeded internal declaration (`-Werror`). Local builds compile only the Windows branch, so neither error can show locally.
**Fix:** Split the two implementations with `#ifdef _WIN32`, the helper inside the Windows block.
**Prevention:** Platform-specific code goes in `#ifdef _WIN32` / `#else` blocks, with nothing shared that only one side uses. Treat macOS CI as the only check of the non-Windows side and wait for it before calling a slice done.
**Location:** `fuail-core/src/io/paths.cpp` · **Impact:** low

#### LESSON-BUILD-010: A new struct field broke positional initialisers that MSVC accepts
**Problem:** Schema 3 added `pins`, `tacks` and `scene` to `pattern::Project`. Windows built and tested green; macOS and Linux lint failed on `Project{{piece}, {}, {}, {}, {}}` in the DXF and SVG importers.
**Root cause:** Clang with `-Werror,-Wmissing-field-initializers` rejects a positional aggregate initialiser that leaves fields out; MSVC does not warn. The slice's lint run checked only the files it changed.
**Fix:** Gave the new `Project` members default initialisers (`{}`); clang does not warn about an omitted field that has one (as `Seam::welded = false` already showed). The importers now build their one-piece project by name.
**Prevention:** Every field added to an existing struct gets a default member initialiser, even `{}` on a vector, so older positional initialisers stay valid on clang.
**Location:** `fuail-core/src/io/dxf_import.cpp`, `svg_import.cpp` · **Impact:** low

#### LESSON-BUILD-011: std::jthread does not build on macOS
**Problem:** The solver scene tests used `std::jthread`. Windows built and passed; the macOS CI build failed with "no member named 'jthread' in namespace 'std'".
**Root cause:** Apple's libc++ on the CI runner does not ship `std::jthread`, although it is C++20. MSVC's library does.
**Fix:** `std::thread` with an explicit `join()` in `scene_support.hpp` and the determinism scene.
**Prevention:** Use `std::thread` and join explicitly. Treat C++20 library features with patchy libc++ support (`std::jthread`, `std::stop_token`) as Windows-only until macOS CI has built them.
**Location:** `tests/scenes/scene_support.hpp`, `tests/scenes/analytic/determinism_test.cpp` · **Impact:** low

#### LESSON-BUG-001: Cloth passing into a moving body was cloth that could not move
**Problem:** In the shirt under the jacket, up to 235 vertices ended inside the body when the arms rose. It looked like weak body contact, or a bad starting arrangement.
**Root cause:** The cloth contact force stopped growing at 5 N, so cloth squeezed harder closed to zero gap. The motion bound is proportional to the gap, so those vertices froze in space and the arm moved through them. The same mechanism had already frozen 31 shirt vertices, and was then treated by capping the sewing force.
**Fix:** The force grows as 1/d inside half the contact distance (ADR 0008).
**Prevention:** When cloth ends up inside something, first plot how far the bad vertices moved between frames, and their gap to other cloth. Vertices that stand still while everything round them moves are frozen, not pushed.
**Location:** `fuail-core/src/sim/collision.hpp`, `pair_law` · **Impact:** high

#### LESSON-BUG-002: A pair that bounds the motion but carries no force freezes the cloth
**Problem:** The sample T-shirt settled with one shoulder seam 150 mm open; the other, its mirror image, closed.
**Root cause:** A contact on a shared edge counted only for the edge's lowest-numbered triangle. When that was the vertex's own triangle, which it never pairs with, the pair still limited the vertex's motion but pushed on nothing. A triangle pressed flat took its corner to zero gap and froze there. The force had always been missing; whether a garment met it was chance.
**Fix:** The contact counts for the lowest-numbered triangle the vertex can pair with, on both solvers (ADR 0008).
**Prevention:** Every pair that enters a motion bound must have a force, or a counted twin that has one. When cloth stands still at zero gap, check that the pair exists before blaming the force law.
**Location:** `fuail-core/src/sim/collision.cpp`, `Detector::detect`; `vbd.wgsl`, `counts` · **Impact:** high

#### LESSON-BUG-003: Flat cloth crossed itself in float32 only
**Problem:** The GPU's search for cloth passing through itself found crossings in cloth lying flat.
**Root cause:** In flat cloth every neighbouring edge lies in the triangle's plane, and float32 rounding alone puts some ends on either side of it. The CPU's doubles hid it.
**Fix:** An edge within 1e-4 of its length of the plane does not count as crossing (ADR 0008).
**Prevention:** Give every sign test that the GPU also runs a dead zone, and test it on exactly flat cloth.
**Location:** `fuail-core/src/sim/gpu_vbd/vbd.wgsl`, `docs/adr/0008-collisions.md` · **Impact:** medium

#### LESSON-PERF-004: One shader took four minutes to compile
**Problem:** The app and the GPU scenes stood still for about four minutes at the first drape.
**Root cause:** The D3D12 shader compiler inlines every function call, so a large function called from several places is compiled again at each, and compile time grows much faster than the code.
**Fix:** Call the large function from one place, choosing its inputs first; compile side by side; keep compiled shaders between runs.
**Prevention:** Time pipeline creation with an empty cache after every shader change.
**Location:** `vbd.wgsl`, `fuail-render/src/shader_cache.cpp` · **Impact:** high

#### LESSON-TEST-005: A limit guessed before measuring the fault tests nothing
**Problem:** A new test for a parted seam allowed 3 m/s, but the fault it was written for moves at 1.5 m/s. An older test dragged a seam by exactly the new reopening limit, so both of its runs took the same path.
**Root cause:** Limits were set without running the test against the broken code.
**Fix:** Limit 1 m/s (0.6 to 0.7 with the fix); the older drag is half the limit.
**Prevention:** Run a regression test once with its fix removed, and put the limit between the two readings.
**Location:** `tests/scenes/analytic/weld_test.cpp` · **Impact:** low

#### LESSON-BUG-004: The GPU refused a step and the cloth silently stood still
**Problem:** In fast walks the body went straight through a garment that had stopped moving. No error was shown.
**Root cause:** The moving body was staged for all substeps in one buffer. Past 104 substeps that is over the device's largest buffer; the device refused that step and every later one, and nobody read the refusal.
**Fix:** The body is staged 16 substeps at a time, and a refused step is an error.
**Prevention:** Check device errors after submitted work, and size buffers for the worst case, not the usual one. When GPU cloth stands still, look for refused work before blaming contact.
**Location:** `fuail-core/src/sim/gpu_vbd/gpu_solver.cpp` · **Impact:** high

#### LESSON-TEST-006: A sanity limit refused real recordings
**Problem:** A new limit on joint speed refused CMU walks. Its tests on made-up movement passed.
**Root cause:** CMU files begin with a single T-pose frame, so the first step is a jump. No made-up file had one.
**Fix:** A lone T-pose frame at the start is skipped before the limit is applied.
**Prevention:** Run every new input check over unmodified real files of each supported kind before keeping it.
**Location:** `fuail-core/src/motion/retarget.cpp` · **Impact:** medium

#### LESSON-BUILD-012: An expected red job hid a real failure
**Problem:** Lint had been failing on the M4 and M5 pull requests unnoticed.
**Root cause:** The macOS job is red on purpose (TD-002), so a red pull request was taken as normal.
**Fix:** The findings were fixed on the M5 and M6 branches.
**Prevention:** While a job is parked, read the result of every other job by name after each push; never judge by the overall colour.
**Location:** `.github/workflows/`, TECHNICAL_DEBT TD-002 · **Impact:** medium

#### LESSON-API-002: Windows calls its software renderer an ordinary graphics card
**Problem:** The GPU scenes crashed on the Windows CI runner from M3 on, and a PC without a graphics driver would have done the same in the app.
**Root cause:** With no driver installed, Windows lists "Microsoft Basic Render Driver" without its software flag, so the check for a software adapter let it through and the GPU solver ran on it.
**Fix:** The adapter is known by its ids as well (`render::is_software`), and the solver gets no device there (`Gpu::solver_device`).
**Prevention:** The CI log had said "Basic Render Driver, a hardware adapter" all along. Read the adapter line whenever a GPU job fails.
**Location:** `fuail-render/src/gpu.cpp` · **Impact:** high

#### LESSON-TEST-007: The tests used another quality than the app starts with
**Problem:** A starter bodice slid off the shoulders in the app while all its scenes passed.
**Root cause:** The scenes drape at Draft to be quick; the app starts at Normal, where the finer mesh slid before its seams had closed.
**Fix:** A start that rests on the shoulders, and one scene at Normal.
**Prevention:** Anything a student can start from gets at least one scene at the app's own defaults, and is looked at in the app.
**Location:** `fuail-core/src/avatar/blocks.cpp`, `tests/scenes/blocks_test.cpp` · **Impact:** high

#### LESSON-UI-001: Pause seemed missing because the window stood still
**Problem:** The owner asked for a pause button and to move the view; both were there.
**Root cause:** The GPU solver stepped on the window's thread and drew on the window's device, so the window froze for a third of a second a frame. The CPU solver had always run on a worker.
**Fix:** Every solver runs on a worker thread, and the GPU one on a device of its own, submitting an iteration at a time. The window still stalled once a frame until its loop called `Device::Tick()` on its own device: `Instance::ProcessEvents()` waits for every device. The first benchmark drew off screen and missed it; the app itself showed it. A drape started before the shaders were ready also stayed on the CPU until it was reset; it now moves over by itself.
**Prevention:** Time the frames of the real window (its main loop) while the heaviest work runs, not only the work or an off-screen stand-in.
**Location:** `fuail-app/src/editor/drape.cpp`, `fuail-render/src/gpu.cpp` · **Impact:** high

#### LESSON-PERF-005: Five guesses about a slow shader, two of them right
**Problem:** Contact detection took 13 ms for 2,214 vertices. Aligned searches, patches of body triangles and a nearest-first search made it slower or no faster, as did Vulkan and the shader compiler's optimiser.
**Root cause:** The benchmark gave averages. Printed per frame, it searched 27 times a frame while the cloth moved and 3 times at rest, with one fast vertex widening every search.
**Fix:** Turn items down on one read and test distance first (370 to 195 ms). A search structure that one fast vertex cannot spoil is still to do.
**Prevention:** Print the counts behind a slow pass, frame by frame, before changing it.
**Location:** `fuail-core/src/sim/gpu_vbd/vbd.wgsl` · **Impact:** high

#### LESSON-TEST-008: Twenty-two tests that never ran were counted as passes
**Problem:** CTest reported passes for tests with a semicolon or an accented letter in their names, in 0.03 s each.
**Root cause:** The name CTest hands to doctest was split or re-encoded on the way, matched no test, and doctest calls an empty run a success.
**Fix:** Renamed them (all pass), and every discovered test fails on "test cases: 0".
**Prevention:** The guard in the tests' CMake files. Be suspicious of a heavy test that takes no time.
**Location:** `tests/app/CMakeLists.txt`, `tests/unit/CMakeLists.txt`, `tests/scenes/CMakeLists.txt` · **Impact:** medium
