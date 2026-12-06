# Fuáil

**Fuáil** (Irish: sewing, stitching; said roughly "FOO-awl") is a free, open-source desktop
application that turns flat garment patterns into simulated 3D garments, for fashion students.
Photograph or import the pieces you cut, sew them on screen, drape them on a body, choose and
measure a fabric, paint stiffness where interfacing would go, and export the result.

> **Status:** early development, milestone M0 (foundations). There is no usable application
> yet. The product requirements are in [`PRD.md`](PRD.md), and the research behind them is in
> [`RESEARCH.md`](RESEARCH.md).

## Build

One command from a clean clone configures, builds and runs the tests.

**Windows 11 x64**: needs Visual Studio 2026 (Desktop development with C++, or the Build Tools
with the C++ workload), CMake 4.2+, Git. Running the app needs a GPU with Direct3D 12.

```
cmake --workflow --preset windows
```

**macOS 14+ on Apple Silicon**: needs the Xcode command line tools, CMake 3.25+, Git.

```
cmake --workflow --preset macos
```

The first configure downloads the pinned third-party libraries listed in
[`third_party/dependencies.json`](third_party/dependencies.json).

Output goes to `build/<preset>/`. To try the command-line tool after a build:

```
build\windows\fuail-cli\Release\fuail-cli.exe --version
```

```
build/macos/fuail-cli/fuail-cli --lang ga --help
```

## Contributing

See [`CONTRIBUTING.md`](CONTRIBUTING.md). Every commit needs a DCO sign-off (`git commit -s`).

## Licence

MIT; see [`LICENSE`](LICENSE). Third-party components and their licences are listed in
[`THIRD_PARTY.md`](THIRD_PARTY.md).
