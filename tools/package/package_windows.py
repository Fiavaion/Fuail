"""Makes the Windows installer and the portable zip from a finished build (FR-APP-05).

    python tools/package/package_windows.py [--build build/windows] [--out build/package]

Needs the WiX 5 command-line tool (`dotnet tool install --global wix --version 5.0.2`), which only
builds the package: nothing of it is shipped. The result is `Fuail-<version>-x64.msi` and
`Fuail-<version>-x64-portable.zip`.
"""

import argparse
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
PROGRAMS = {"fuail-app.exe": "fuail-app", "fuail-cli.exe": "fuail-cli"}


def found(pattern: str, path: pathlib.Path) -> str:
    match = re.search(pattern, path.read_text(encoding="utf-8"))
    if not match:
        sys.exit(f"{path} has no match for {pattern}")
    return match.group(1)


def bilingual(key: str, **values: str) -> str:
    """One message in both languages: Windows Installer shows it before either can be chosen."""
    parts = []
    for language in ("en", "ga"):
        table = json.loads((ROOT / f"fuail-core/i18n/{language}.json").read_text(encoding="utf-8"))
        text = table[key]
        for name, value in values.items():
            text = text.replace("{" + name + "}", value)
        parts.append(text)
    return " / ".join(parts)


def runtime_minor(build: pathlib.Path) -> str:
    """The Visual C++ runtime must be at least as new as the compiler: 14.<minor>."""
    files = list((build / "CMakeFiles").glob("*/CMakeCXXCompiler.cmake"))
    if not files:
        sys.exit(f"{build} is not a configured build")
    version = found(r'CMAKE_CXX_COMPILER_VERSION "19\.(\d+)', files[0])
    return version


def without_local_paths(data: bytes, folders: list[pathlib.Path]) -> bytes:
    """Blanks this machine's folders where libraries left them in messages. Lengths stay the same."""
    for folder in folders:
        for encoding in ("utf-8", "utf-16-le"):
            slash = "[/\\\\]".encode("ascii")
            if encoding == "utf-16-le":
                slash += b"\\x00"
            parts = [re.escape(part.strip("\\/").encode(encoding)) for part in folder.parts]
            blank = "_".encode(encoding)
            data = re.sub(slash.join(parts), lambda m: blank * (len(m[0]) // len(blank)), data,
                          flags=re.IGNORECASE)
    return data


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--build", type=pathlib.Path, default=ROOT / "build/windows")
    parser.add_argument("--out", type=pathlib.Path, default=ROOT / "build/package")
    options = parser.parse_args()

    version = found(r"project\(fuail VERSION ([\d.]+)", ROOT / "CMakeLists.txt")
    name = found(r'display_name = "(.+?)"', ROOT / "fuail-core/include/fuail/core/product.hpp")
    options.out.mkdir(parents=True, exist_ok=True)
    base = options.out / f"Fuail-{version}-x64"
    with tempfile.TemporaryDirectory(prefix="fuail-package-") as folder:
        stage = pathlib.Path(folder)
        for program, target in PROGRAMS.items():
            built = (options.build / target / "Release" / program).read_bytes()
            (stage / program).write_bytes(without_local_paths(built, [ROOT, pathlib.Path.home()]))
        # Every licence text the credits screen shows, for a reader without the app.
        notices = [ROOT / "LICENSE", *sorted((ROOT / "fuail-core/licences").glob("*.txt"))]
        (stage / "LICENSE.txt").write_text(
            "\n\n".join(f"==== {'Fuail' if n.name == 'LICENSE' else n.stem} ====\n\n"
                        + n.read_text(encoding="utf-8").strip() for n in notices) + "\n",
            encoding="utf-8")

        archive = pathlib.Path(f"{base}-portable.zip")
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as out:
            for file in sorted(stage.iterdir()):
                out.write(file, f"Fuail-{version}/{file.name}")

        minor = runtime_minor(options.build)
        values = {
            "DisplayName": name,
            "Version": version,
            "Stage": stage,
            "IconFile": ROOT / "fuail-app/windows/fuail.ico",
            "RuntimeMinor": minor,
            "NewerThere": bilingual("installer.newer", product=name),
            "NeedsRuntime": bilingual("installer.runtime", product=name, version=f"14.{minor}"),
        }
        installer = pathlib.Path(f"{base}.msi")
        command = ["wix", "build", ROOT / "packaging/windows/fuail.wxs", "-arch", "x64",
                   "-pdbtype", "none", "-out", installer]
        for key, value in values.items():
            command += ["-d", f"{key}={value}"]
        subprocess.run([str(part) for part in command], check=True)
    for file in (installer, archive):
        print(f"{file} ({file.stat().st_size / 1e6:.1f} MB)")


if __name__ == "__main__":
    main()
