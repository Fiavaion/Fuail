# Third-party components

Fuáil is MIT-licensed and uses only permissively licensed dependencies (PRD D14). This file has
two parts:

1. **In the build**: what the code uses today. Each entry matches one in
   `third_party/dependencies.json`, and CI fails if the two disagree or a licence falls outside
   the allowlist.
2. **Licence audit (Spike D)**: every component the PRD and RESEARCH.md plan to use, checked
   from its own repository before any of it is adopted.

## 1. In the build

| Name (manifest) | Version | Use | Licence | Upstream |
|---|---|---|---|---|
| `nlohmann_json` | see manifest | runtime: string tables now, `project.json` later | MIT | https://github.com/nlohmann/json |
| `miniz` | see manifest | runtime: reading and writing the `.fuail` zip container (D13); amalgamated `miniz.c` built unmodified with `MINIZ_NO_STDIO` and `MINIZ_NO_TIME` | MIT (`LICENSE` read 2026-12-07) | https://github.com/richgel999/miniz |
| `pugixml` | see manifest | runtime: XML reader for SVG pattern import (FR-IMP-01), built without XPath | MIT | https://github.com/zeux/pugixml |
| `fast_float` | see manifest | runtime, header-only: locale-independent number parsing for SVG and DXF import (Apple's libc++ has no floating-point `std::from_chars`) | MIT (also offered under Apache-2.0 and BSL-1.0) | https://github.com/fastfloat/fast_float |
| `doctest` | see manifest | unit tests only, not shipped | MIT | https://github.com/doctest/doctest |
| `Dawn` | see manifest | runtime: WebGPU (D3), Google's prebuilt static Release archives; only `dawn::webgpu_dawn` is linked, DXC is not enabled | BSD-3-Clause | https://github.com/google/dawn |
| `glfw` | see manifest | runtime: window and input (D4) | Zlib | https://github.com/glfw/glfw |
| `imgui` | see manifest | runtime: UI shell with docking (D4), plus its GLFW and WebGPU backends | MIT | https://github.com/ocornut/imgui |
| `CDT` | see manifest | runtime: constrained Delaunay triangulation in the mesher (FR-SIM-01), header-only, files unmodified. CDT's own code is MPL-2.0 (`LICENSE`); it bundles `predicates.h` (BSD-3-Clause, `LICENSE-predicates.txt`) and `portable_nth_element.hpp` from LLVM (Apache-2.0 WITH LLVM-exception, `LICENSE-LLVM.txt`). Checked from the 2.1.0 archive, 2026-12-07 | MPL-2.0 AND BSD-3-Clause AND Apache-2.0 WITH LLVM-exception | https://github.com/artem-ogre/CDT |
| `cgltf` | see manifest | runtime: glTF 2.0 reader (`.gltf`, `.glb`) for imported avatars (FR-AVA-07); the single header `cgltf.h` built unmodified as C | MIT (`LICENSE` read at release v1.15, 2026-12-10) | https://github.com/jkuhlmann/cgltf |
| `ufbx` | see manifest | runtime: FBX reader for imported avatars (FR-AVA-07); `ufbx.c` and `ufbx.h` built unmodified as C | MIT OR Unlicense (we elect MIT; `LICENSE` read at tag v0.24.0, 2026-12-10) | https://github.com/ufbx/ufbx |
| `OpenCV` | see manifest | runtime: finding the printed markers and tracing paper in photos (FR-IMP-03, ADR 0012); only the modules `core`, `imgproc`, `flann`, `features2d`, `calib3d` and `objdetect`, built from unmodified source with every optional and binary third-party part off (`cmake/opencv.cmake`). Those modules carry SoftFloat, KAZE, AKAZE and the MSCR table (BSD-3-Clause), DLPack headers (Apache-2.0) and zlib (Zlib); each licence text was read from the build's `etc/licenses`, 2026-12-24 | Apache-2.0 AND BSD-3-Clause AND Zlib | https://github.com/opencv/opencv |
| `noto_sans` | see manifest | runtime: UI font NotoSans-Regular.ttf, embedded; covers Irish orthography (NFR-UX-04) | OFL-1.1 | https://github.com/notofonts/notofonts.github.io (release site of https://github.com/notofonts/latin-greek-cyrillic) |
| `makehuman-body` | see manifest | runtime: parametric body `assets/avatar/body.fuavatar`, baked by `tools/bake_avatar` from MakeHuman base mesh, rig, weights, macro targets, `measure-*` modifier targets and T pose (D11, ADR 0006; files and SHA256s in `tools/bake_avatar/sources.json`) | CC0-1.0 | https://github.com/makehumancommunity/mpfb2 |
| `100style` | see manifest | runtime: the walk library `assets/motion`, made by `tools/bake_motion` from 14 recordings of The 100STYLE Dataset by Ian Mason: trimmed, straightened, made to repeat, sampled at 30 frames a second (FR-MOT-03, D12; files and SHA256s in `tools/bake_motion/sources.json`) | CC-BY-4.0 (Zenodo record read 2026-12-25). Attribution: "The 100STYLE Dataset", Ian Mason, changes made | https://doi.org/10.5281/zenodo.8127870 |

Binary releases reproduce each runtime dependency's copyright and permission notice on the
in-app credits screen (FR-APP-07) and in the installer.

## 2. Licence audit (Spike D, M0)

Checked 2026-12-06 from each project's own LICENSE/COPYING files (via the GitHub API and file
contents; Dawn and PDFium through their official GitHub mirrors of googlesource). GitHub's
licence detector reports NOASSERTION for several of these, so the text was read in every case.

| Component | Role | Licence (SPDX) | Evidence | D14 verdict |
|---|---|---|---|---|
| Dawn | WebGPU, render and compute (D3) | BSD-3-Clause (Apache-2.0 only on non-shipped generator/tool files) | `LICENSE` and `README.chromium`, github.com/google/dawn | Allowed; ship notices for its `third_party` code |
| GLFW | Window and input | Zlib | `LICENSE.md`, github.com/glfw/glfw | Allowed |
| Dear ImGui (incl. WebGPU backend) | UI shell (D4) | MIT | `LICENSE.txt`, github.com/ocornut/imgui | Allowed |
| Eigen | Maths, CPU reference solver | MPL-2.0 (some files BSD, Apache-2.0, MINPACK; older releases also LGPL) | `COPYING.README`, github.com/eigen-mirror/eigen (master) | Allowed only built with `EIGEN_MPL2_ONLY` defined (compile error on any non-MPL-2.0 file, which excludes MINPACK and LGPL code), Eigen files unmodified, and the optional FFTW/MPFR C++ (GPL) backends never enabled; re-check at the pinned release |
| CDT | Constrained Delaunay triangulation | MPL-2.0 | `LICENSE`, github.com/artem-ogre/CDT | Allowed if unmodified |
| nlohmann/json | JSON | MIT | `LICENSE.MIT`, github.com/nlohmann/json | Allowed (in use) |
| stb | Image I/O (not used: PNG is read and written in-house) | MIT OR Unlicense | `LICENSE`, github.com/nothings/stb | Allowed; we elect MIT |
| nanosvg | SVG parsing (optional) | Zlib | `LICENSE.txt`, github.com/memononen/nanosvg | Allowed |
| PDFium | PDF import (not used: the lines are read in-house, `docs/formats/pdf-import.md`) | BSD-3-Clause | `LICENSE`, github.com/chromium/pdfium | Allowed; ship notices for its `third_party` code; elect FreeType's FTL licence, not GPLv2 |
| OpenCV | Photo digitising (M5) | Apache-2.0 | `LICENSE`, github.com/opencv/opencv | Allowed (in use) |
| ufbx | FBX import | MIT OR Unlicense | `LICENSE`, github.com/ufbx/ufbx | Allowed; we elect MIT |
| TinyUSDZ | USD import | Apache-2.0 | `LICENSE`, github.com/lighttransport/LightUSD (repo renamed from syoyo/tinyusdz) | Allowed; elect BSD for bundled zstd; disable unused modules (OpenSubdiv uses a modified Apache licence) |
| Alembic | Alembic export (optional, PRD Q8) | BSD-3-Clause | `LICENSE.txt`, github.com/alembic/alembic | Allowed; keep HDF5 off (Ogawa backend only) |
| Imath | Alembic dependency | BSD-3-Clause | `LICENSE.md`, github.com/AcademySoftwareFoundation/Imath | Allowed |
| Filament | Cloth shading reference | Apache-2.0 | `LICENSE`, github.com/google/filament | Not a dependency; Apache-2.0 notice only if code or shader text is copied |
| FFmpeg | Video encoding, external executable (D18) | LGPL-2.1-or-later by default; GPL with `--enable-gpl` | `LICENSE.md`, github.com/FFmpeg/FFmpeg | Not shipped: run as a separate process found via settings or `PATH`; never bundled or auto-downloaded |
| Newton | Development-time oracle (D21) | Apache-2.0 (docs CC-BY-4.0) | `LICENSE.md`, github.com/newton-physics/newton | Dev-only, never linked or shipped |
| NVIDIA Warp | Newton's runtime | Apache-2.0 (CUDA components under NVIDIA terms) | `LICENSE.md`, github.com/NVIDIA/warp | Dev-only, never linked or shipped |
| pugixml | XML for SVG import (M1) | MIT | `LICENSE.md`, github.com/zeux/pugixml (read at release v1.16, 2026-12-07) | Allowed (in use) |
| fast_float | Number parsing for SVG and DXF import (M1) | MIT, Apache-2.0 or BSL-1.0, used under MIT | `LICENSE-MIT`, github.com/fastfloat/fast_float (read at release v8.4.0, 2026-12-07) | Allowed (in use) |
| doctest | Unit-test framework | MIT | `LICENSE.txt`, github.com/doctest/doctest | Allowed (in use, tests only) |

### Dawn prebuilt archives (closed 2026-12-06)

The pinned release `v20261204.172925` (Dawn commit `46a766f6195ba35f28cf7aa1baa7e344cdfa1375`)
was scanned: archive contents, CMake link lists and library symbols, cross-checked against
Dawn's `DEPS` and `third_party/CMakeLists.txt` at that commit, with each licence read from the
component's repository at the pinned revision. The archives are static libraries only and ship
no licence files, so the notices below come from upstream.

| Component inside `webgpu_dawn` | Platforms | Licence (SPDX) |
|---|---|---|
| Dawn and Tint | Windows, macOS, Linux | BSD-3-Clause |
| abseil-cpp (Chromium fork `0ae72b8d`) | Windows, macOS, Linux | Apache-2.0, no NOTICE |
| SPIRV-Tools `ce1291d6` | Windows, Linux | Apache-2.0, no NOTICE |
| SPIRV-Headers `127dc5fe` | Windows, Linux | MIT (Khronos) |
| Vulkan-Headers `d277a0a3`, Vulkan-Utility-Libraries `92ff93e9` | Windows, Linux | Apache-2.0 OR MIT; Apache-2.0 |
| webgpu-headers `a1dc7740` | Windows, macOS, Linux | BSD-3-Clause |
| Khronos `khrplatform.h` (EGL-Registry `aa39a347`) | Linux | MIT-style Khronos notice |

Conditions: link only `dawn::webgpu_dawn`, never the package's `tint_*` component libraries
(two of them pull in protobuf and glslang); never enable `DAWN_USE_BUILT_DXC` or bundle
`dxcompiler.dll`/`dxil.dll`, because DirectXShaderCompiler is under the NCSA licence, which is
not on the D14 list. The Vulkan loader and DXC are only loaded from the system at run time, and
are not part of the archives. The macOS archive is arm64 only.

### Avatar data audit (Spike C, M0)

Checked 2026-12-06 from the files at pinned commits. Full table and evidence:
`docs/spikes/spike-c-avatar.md`.

| Component | Role | Licence (SPDX) | Evidence | D14 verdict |
|---|---|---|---|---|
| MakeHuman assets via MPFB2 at `3dd4b202`: `3dobjs/base.obj`, `rigs/standard/rig.default.json` (bone heads, tails and rolls), `rigs/standard/weights.default.json`, 192 `targets/macrodetails/` files (young and old, all muscle, weight, height and proportions variants), the 40 `targets/{arms,feet,hands,legs,neck,torso}/measure-*-{decr,incr}` files and `poses/default_fk/t-pose.json` (236 files, listed with SHA256 in `tools/bake_avatar/sources.json`) | Body mesh, skeleton, skinning, shape targets, measurement modifiers, T pose (D11, ADR 0006) | CC0-1.0 | MPFB2 `LICENSE.md` section C ("the base mesh", "targets and modifiers", "rigs, poses and expressions", "JSON data with mesh information" are CC0), read at the pinned commit on 2026-12-10, and `LICENSE.ASSETS.md`; CC0 header in `base.obj`; `"license": "CC0"` in the weights file | Allowed; in the build as `makehuman-body` |
| MPFB2 and MakeHuman code | Not used | GPL-3.0 (MPFB2), AGPL-3.0 (MakeHuman) | MPFB2 `LICENSE.md` section B, `LICENSE.CODE.md` | Denied; nothing copied or ported |
| Anny (NAVER LABS) | Parameterisation scheme only (phenotype anchors and products) | Apache-2.0 | `LICENSE`, github.com/naver/anny | Allowed; no Anny code or file is vendored or fetched. Its `smplx`/`smpl` topologies, `smpl.py`, `cached/*.pth`, `keypoints/coco.pth` and `shape_calibration/*.pth` are not used |
| NumPy 2.3.5 | `tools/bake_avatar`, its preview and `tools/bake_motion` (dev only) | BSD-3-Clause (wheel bundles a GCC runtime under GPL-3.0 WITH GCC-exception-3.1) | `pip show numpy` licence text | Dev-only, never shipped |

### Open items before adopting a component

These were outside the spike's scope or could not be confirmed. Each must be closed before the
component enters the build:

- **OpenCV `3rdparty`** (closed 2026-12-24 for the modules in use): ippicv, FFmpeg, fastcv,
  orbbecsdk and tim-vx are off in `cmake/opencv.cmake` and must stay off.
- **TinyUSDZ**: quickjs, wamr, mimalloc and civetweb were not checked; disable them.
- **Newton and Warp** Python dependency trees are dev-only and outside D14; see section 3.

### Attribution obligations when shipping

- BSD-3-Clause (Dawn, Alembic, Imath), MIT (Dear ImGui, nlohmann/json, pugixml, ufbx), Zlib
  (GLFW, nanosvg): reproduce the copyright and licence notice in the credits and installer.
- Apache-2.0 (OpenCV, TinyUSDZ, abseil, SPIRV-Tools and other Apache code inside Dawn): ship the
  licence text and any `NOTICE` file contents.
- Khronos MIT notices inside Dawn (SPIRV-Headers, Vulkan-Headers, `khrplatform.h`) and the
  webgpu-headers BSD-3-Clause notice: reproduce them alongside Dawn's own.
- SIL OFL-1.1 (Noto Sans): ship the font's copyright notice and the OFL text with the binary.
- MPL-2.0 (Eigen, CDT): ship the licence text; the source of any modified MPL file must be
  published.
- CC BY (the walk library): show the attribution text in the app (D12).

### Corrections to RESEARCH.md §12.2

- **Dawn** is BSD-3-Clause, not "Apache-2.0 or BSD-3-Clause depending on version"; Apache code
  enters only through its `third_party`.
- **stb and ufbx** are MIT OR Unlicense.
- **PDFium**'s own licence is BSD-3-Clause only; Apache enters via `third_party`.
- **TinyUSDZ** has moved to lighttransport/LightUSD; still Apache-2.0.
- **Alembic and Imath** are both BSD-3-Clause.
- **OpenCV**: ArUco and ChArUco are in the main repository (`objdetect`), not opencv_contrib.
- **FFmpeg** is LGPL-2.1-or-later by default (GPL with optional components), which is why D18
  keeps it external.

## 3. Development-only tools (not shipped)

Python packages used by dev tools under `tools/`. They are installed into a local virtual
environment, never linked by a CMake target and never shipped (PRD D21). They are not in
`third_party/dependencies.json`. Licences were read from each wheel's own metadata and licence files
(2026-12-06); SciPy's and NumPy's project licences were also read from `LICENSE.txt` in their
repositories at the pinned tags (2026-12-09).

| Package | Version | Used by | Licence (SPDX) | Upstream | Notes |
|---|---|---|---|---|---|
| newton | 1.8.0 | `tools/oracle/` | Apache-2.0 (docs CC-BY-4.0) | https://github.com/newton-physics/newton | Bundles notice files for unittest-parallel (MIT) and the viser viewer and Inter font, unused here |
| warp-lang | 1.20.0 | `tools/oracle/` (Newton runtime) | Apache-2.0 | https://github.com/NVIDIA/warp | The Windows/Linux wheel also carries NVIDIA-proprietary binaries (CUDA runtime pieces, NVRTC, libmathdx) under the NVIDIA Software License Agreement; acceptable only because nothing is redistributed |
| numpy | 2.4.6 | `tools/oracle/` (Warp dependency, and the static energy minimiser); also `tools/bake_avatar` (2.3.5, see the avatar data audit above) | BSD-3-Clause AND 0BSD AND MIT AND Zlib AND CC0-1.0 | https://github.com/numpy/numpy | The Windows wheel bundles OpenBLAS (BSD-3-Clause), LAPACK (BSD-3-Clause-Open-MPI) and the GCC runtime (GPL-3.0-or-later WITH GCC-exception-3.1); see below |
| scipy | 1.17.1 | `tools/oracle/minimise.py` (static energy minimiser: sparse LU) | BSD-3-Clause | https://github.com/scipy/scipy | `LICENSE.txt` at v1.17.1: BSD-3-Clause. The Windows wheel bundles OpenBLAS (BSD-3-Clause), LAPACK (BSD-3-Clause-Open-MPI) and the GCC runtime (GPL-3.0-or-later WITH GCC-exception-3.1), as listed in its `LICENSE.txt`, as NumPy's does; see below |

The Windows installer is built with the WiX Toolset 5.0.2 command-line tool (MS-RL,
https://github.com/wixtoolset/wix), run from the developer's machine. The package uses none of its
extensions or custom actions, so nothing of WiX is in it. `tools/package/draw_icon.py` uses Pillow
(HPND). Neither is shipped.

The Windows programs are linked against the Microsoft Visual C++ runtime, whose licence is not on
the D14 list. It is not in the installer or the zip: the machine must have Microsoft's own
redistributable package.

The NVIDIA binaries and the GCC runtime in these wheels fall outside the D14 code list. That is
acceptable for a tool that runs on a developer's machine and is never redistributed; it would
not be for anything that ships. Anything that would put these packages, or code derived from
them, into the product needs a fresh decision.
