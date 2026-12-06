"""Run clang-tidy on first-party translation units from a compile database.

Reads <build-dir>/compile_commands.json, keeps sources under fuail-*/ (not generated
files in the build directory, not fetched dependencies), and runs clang-tidy with the
repository's .clang-tidy on each. Any warning or error fails the check.

Exit codes: 0 pass, 1 check failed, 2 usage or I/O error.
"""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
DIAGNOSTIC_RE = re.compile(
    r"^(?P<file>.+?):(?P<line>\d+):(?P<col>\d+): (?P<level>warning|error): (?P<msg>.*)$"
)


def select_sources(database, root, build_dir):
    """Return sorted absolute paths of first-party translation units in the database."""
    selected = set()
    for entry in database:
        path = Path(entry["directory"], entry["file"]).resolve()
        if path.is_relative_to(build_dir) or not path.is_relative_to(root):
            continue
        relative = path.relative_to(root)
        if "_deps" in relative.parts or not relative.parts[0].startswith("fuail-"):
            continue
        selected.add(path)
    return sorted(selected)


def tidy(binary, build_dir, source):
    result = subprocess.run(
        [binary, "-p", str(build_dir), "--quiet", str(source)],
        capture_output=True, text=True, encoding="utf-8", errors="replace",
    )
    return source, result.returncode, result.stdout + result.stderr


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--build-dir", type=Path, default=Path("build/lint"),
                        help="directory holding compile_commands.json")
    parser.add_argument("--clang-tidy", default="clang-tidy", help="clang-tidy binary")
    parser.add_argument("--root", type=Path, default=REPO_ROOT, help="repository root")
    args = parser.parse_args(argv)

    binary = shutil.which(args.clang_tidy)
    if binary is None:
        print(f"{args.clang_tidy}: clang-tidy not found", file=sys.stderr)
        return 2
    root = args.root.resolve()
    build_dir = args.build_dir.resolve()
    database_path = build_dir / "compile_commands.json"
    try:
        database = json.loads(database_path.read_text(encoding="utf-8"))
        sources = select_sources(database, root, build_dir)
    except OSError as err:
        print(f"{database_path}: cannot read compile database: {err.strerror}", file=sys.stderr)
        return 2
    except (ValueError, KeyError, TypeError) as err:
        print(f"{database_path}: malformed compile database: {err}", file=sys.stderr)
        return 2
    if not sources:
        print(f"{database_path}: no first-party translation units under fuail-*/ to check")
        return 1

    print(f"clang-tidy: {binary}; checking {len(sources)} translation unit(s)")
    failed = 0
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 2) as pool:
        for source, code, output in pool.map(lambda s: tidy(binary, build_dir, s), sources):
            diagnostics = [m for m in map(DIAGNOSTIC_RE.match, output.splitlines()) if m]
            if code == 0 and not diagnostics:
                continue
            failed += 1
            label = source.relative_to(root).as_posix()
            print(f"--- {label}: clang-tidy exit code {code}")
            print(output.rstrip())
            if os.environ.get("GITHUB_ACTIONS"):
                for match in diagnostics:
                    path = Path(match["file"])
                    if path.is_absolute() and path.resolve().is_relative_to(root):
                        path = path.resolve().relative_to(root)
                    print(f"::error file={path.as_posix()},line={match['line']}::"
                          f"clang-tidy: {match['msg']}")
    if failed:
        print(f"clang-tidy failed on {failed} of {len(sources)} translation unit(s).")
        return 1
    print(f"clang-tidy passed on {len(sources)} translation unit(s).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
