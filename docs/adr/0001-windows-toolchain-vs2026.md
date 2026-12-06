# ADR 0001: Windows builds use Visual Studio 2026

- **Status:** accepted (2026-12-06)
- **Relates to:** D3 (WebGPU through Dawn), D19 (Windows and macOS from one commit), NFR-ENG-04

## Context

Dawn enters the build as Google's prebuilt Release archives (see `THIRD_PARTY.md`). The Windows
archive of the pinned release is built on GitHub's `windows-2025-vs2026` image, so its static
`webgpu_dawn.lib` references helper functions of the Visual Studio 2026 C++ standard library
(`__std_rotate`, `__std_min_element_4u` and others). MSVC 14.44 (Visual Studio 2022 17.14) does
not provide them, and every target that links Dawn fails with `LNK2019`. An earlier Dawn release
(`v20260828.215121`) needs the same symbols.

The MSVC runtime is backward compatible in one direction only: code built with an older toolset
links with a newer one, never the reverse. So the toolset that builds Fuáil must be at least as
new as the one that built the Dawn archive.

## Options

1. **Build with Visual Studio 2026** (MSVC 14.50 or later). Keeps the prebuilt archive and its
   pinned hash. Needs CMake 4.2+ for the `Visual Studio 18 2026` generator.
2. **Build Dawn from source.** Its dependency fetch goes outside the pinned `FetchContent` route
   that the licence check enforces, and it adds a very long build to every clean configure.
3. **Find an older Dawn built with Visual Studio 2022.** Release logs before September 2026 have
   expired, the result would be stale, and every later upgrade meets the same problem.

## Decision

Option 1. The `windows` preset uses the `Visual Studio 18 2026` generator, CI runs on
`windows-2025-vs2026`, and configuring Dawn with an older MSVC stops with a message naming the
required toolset instead of failing at link time.

## Consequences

- Contributors on Windows need Visual Studio 2026 (or its Build Tools) and CMake 4.2+.
- When the pinned Dawn release is upgraded, check which image built it; if Dawn moves to a newer
  Visual Studio, the toolset requirement moves with it. GitHub has announced deprecation of the
  `windows-2025-vs2026` label in favour of Visual Studio 2027 images, so the CI label will need
  revisiting.
- The archive holds a Release build only (`/MD`, no iterator debugging), which cannot link into
  an MSVC Debug build (`/MDd`). The `windows` preset therefore offers Release and RelWithDebInfo;
  debug in RelWithDebInfo, which has full symbols.
- Dawn's D3D12 backend uses FXC, the `d3dcompiler_47.dll` that ships with Windows, because DXC's
  DLLs are not on the D14 list and are not shipped (`fuail-render/src/gpu.cpp`).
- macOS and the Linux lint build are unaffected.
