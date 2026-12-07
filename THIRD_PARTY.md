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
| `doctest` | see manifest | unit tests only, not shipped | MIT | https://github.com/doctest/doctest |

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
| stb | Image I/O | MIT OR Unlicense | `LICENSE`, github.com/nothings/stb | Allowed; we elect MIT |
| nanosvg | SVG parsing (optional) | Zlib | `LICENSE.txt`, github.com/memononen/nanosvg | Allowed |
| PDFium | PDF import (M5) | BSD-3-Clause | `LICENSE`, github.com/chromium/pdfium | Allowed; ship notices for its `third_party` code; elect FreeType's FTL licence, not GPLv2 |
| OpenCV | Photo digitising (M5) | Apache-2.0 | `LICENSE`, github.com/opencv/opencv | Allowed; build with `WITH_IPP=OFF`, `WITH_FFMPEG=OFF` and a minimal `BUILD_LIST` |
| ufbx | FBX import | MIT OR Unlicense | `LICENSE`, github.com/ufbx/ufbx | Allowed; we elect MIT |
| TinyUSDZ | USD import | Apache-2.0 | `LICENSE`, github.com/lighttransport/LightUSD (repo renamed from syoyo/tinyusdz) | Allowed; elect BSD for bundled zstd; disable unused modules (OpenSubdiv uses a modified Apache licence) |
| Alembic | Alembic export (optional, PRD Q8) | BSD-3-Clause | `LICENSE.txt`, github.com/alembic/alembic | Allowed; keep HDF5 off (Ogawa backend only) |
| Imath | Alembic dependency | BSD-3-Clause | `LICENSE.md`, github.com/AcademySoftwareFoundation/Imath | Allowed |
| Filament | Cloth shading reference | Apache-2.0 | `LICENSE`, github.com/google/filament | Not a dependency; Apache-2.0 notice only if code or shader text is copied |
| FFmpeg | Video encoding, external executable (D18) | LGPL-2.1-or-later by default; GPL with `--enable-gpl` | `LICENSE.md`, github.com/FFmpeg/FFmpeg | Not shipped: run as a separate process found via settings or `PATH`; never bundled or auto-downloaded |
| Newton | Development-time oracle (D21) | Apache-2.0 (docs CC-BY-4.0) | `LICENSE.md`, github.com/newton-physics/newton | Dev-only, never linked or shipped |
| NVIDIA Warp | Newton's runtime | Apache-2.0 (CUDA components under NVIDIA terms) | `LICENSE.md`, github.com/NVIDIA/warp | Dev-only, never linked or shipped |
| doctest | Unit-test framework | MIT | `LICENSE.txt`, github.com/doctest/doctest | Allowed (in use, tests only) |

### Open items before adopting a component

These were outside the spike's scope or could not be confirmed. Each must be closed before the
component enters the build:

- **Dawn `third_party`**: abseil-cpp and SPIRV-Tools are Apache-2.0, and VulkanMemoryAllocator
  is MIT. glslang and DirectXShaderCompiler were not verified, so keep `DAWN_USE_BUILT_DXC` and
  the GLSL path off until they are. The rest (vulkan-*, directx-headers, dragonbox, fp16,
  highway, icu and others) should be confirmed with a licence scan of the actual Dawn build tree
  when Dawn is added.
- **PDFium `third_party`**: agg23, lcms, openjpeg, libtiff, libjpeg-turbo, libpng, zlib and ICU
  are permissive. NotoSansCJK fonts (OFL) were not read and only matter if bundled.
- **OpenCV `3rdparty`**: ippicv (Intel binary) and the bundled FFmpeg are excluded by the build
  flags above; fastcv, orbbecsdk and tim-vx were not read and must stay off.
- **TinyUSDZ**: quickjs, wamr, mimalloc and civetweb were not checked; disable them.
- **Newton and Warp** Python dependency trees are dev-only and outside D14; see section 3.

### Attribution obligations when shipping

- BSD-3-Clause (Dawn, PDFium, Alembic, Imath), MIT (Dear ImGui, nlohmann/json, stb, ufbx), Zlib
  (GLFW, nanosvg): reproduce the copyright and licence notice in the credits and installer.
- Apache-2.0 (OpenCV, TinyUSDZ, abseil, SPIRV-Tools and other Apache code inside Dawn): ship the
  licence text and any `NOTICE` file contents.
- MPL-2.0 (Eigen, CDT): ship the licence text; the source of any modified MPL file must be
  published.
- CC BY (assets, if any are reused): show the attribution text in the app (D12).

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
environment, never linked by a CMake target and never shipped (PRD D21), so they are not in
`third_party/dependencies.json`. Licences were read from each wheel's own metadata and licence
files (2026-12-06).

| Package | Version | Used by | Licence (SPDX) | Upstream | Notes |
|---|---|---|---|---|---|
| newton | 1.8.0 | `tools/oracle/` | Apache-2.0 (docs CC-BY-4.0) | https://github.com/newton-physics/newton | Bundles notice files for unittest-parallel (MIT) and the viser viewer and Inter font, unused here |
| warp-lang | 1.20.0 | `tools/oracle/` (Newton runtime) | Apache-2.0 | https://github.com/NVIDIA/warp | The Windows/Linux wheel also carries NVIDIA-proprietary binaries (CUDA runtime pieces, NVRTC, libmathdx) under the NVIDIA Software License Agreement; acceptable only because nothing is redistributed |
| numpy | 2.4.6 | `tools/oracle/` (Warp dependency) | BSD-3-Clause AND 0BSD AND MIT AND Zlib AND CC0-1.0 | https://github.com/numpy/numpy | The Windows wheel bundles OpenBLAS (BSD-3-Clause), LAPACK (BSD-3-Clause-Open-MPI) and the GCC runtime (GPL-3.0-or-later WITH GCC-exception-3.1); see below |

The NVIDIA binaries and the GCC runtime in these wheels fall outside the D14 code list. That is
acceptable for a tool that runs on a developer's machine and is never redistributed; it would
not be for anything that ships. Anything that would put these packages, or code derived from
them, into the product needs a fresh decision.
