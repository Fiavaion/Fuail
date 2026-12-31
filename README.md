# Fuáil

**Fuáil** (Irish: sewing, stitching; said roughly "FOO-awl") is a free, open-source desktop
application that turns flat garment patterns into simulated 3D garments, for fashion students.
Photograph or import the pieces you cut, sew them on screen, drape them on a body, choose and
measure a fabric, paint stiffness where interfacing would go, and export the result.

> **Status:** in development. [Version 0.1.0](https://github.com/Fiavaion/Fuail/releases) is an
> early test build for Windows 11. The app imports, draws and sews patterns, drapes them on a body
> made to measure, reports on the fit, walks them down a runway and exports them. The macOS build
> is behind. The product requirements are in [`PRD.md`](PRD.md), and the research behind them is
> in [`RESEARCH.md`](RESEARCH.md).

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

## Install on lab machines (Windows)

After a build, this makes an installer and a portable zip in `build/package/`:

```
dotnet tool install --global wix --version 5.0.2
python tools/package/package_windows.py
```

Both need the Microsoft Visual C++ Redistributable (x64), version 14.52 or later, on the machine,
which is not included. The installer says so when it is missing or older. Microsoft's own installer
for it is at <https://aka.ms/vc14/vc_redist.x64.exe> (silently:
`vc_redist.x64.exe /install /quiet /norestart`); run it first. Fuáil installs for all users,
silently with:

```
msiexec /i Fuail-<version>-x64.msi /qn
```

It writes nothing that is unique to the machine, so an image made afterwards can be cloned. To
remove it, use `msiexec /x` with the same file. A shared library folder, the FFmpeg path and the
default language are set for everyone in `%ProgramData%\Fuail\machine.json`; see
[`docs/formats/settings.md`](docs/formats/settings.md).

To check an installed copy, run this as an ordinary user:

```
powershell -ExecutionPolicy Bypass -File tools\package\smoke_windows.ps1
```

## Contributing

See [`CONTRIBUTING.md`](CONTRIBUTING.md). Every commit needs a DCO sign-off (`git commit -s`).

## Licence

MIT; see [`LICENSE`](LICENSE). Third-party components and their licences are listed in
[`THIRD_PARTY.md`](THIRD_PARTY.md).
