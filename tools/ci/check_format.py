"""Check that first-party C++ is formatted with the pinned clang-format.

Lists tracked *.cpp, *.cc, *.hpp and *.h files under fuail-*/ and tests/ and runs
clang-format --dry-run --Werror on them. Refuses to run with any clang-format version
other than the pinned one, so formatter drift cannot pass silently.

Exit codes: 0 pass, 1 check failed, 2 usage or I/O error.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

PINNED_VERSION = "23.1.2"
SUFFIXES = {".cpp", ".cc", ".hpp", ".h"}
BATCH = 50
VERSION_RE = re.compile(r"clang-format version (\d+\.\d+\.\d+)")
DIAGNOSTIC_RE = re.compile(
    r"^(?P<file>.+?):(?P<line>\d+):(?P<col>\d+): (?:error|warning): (?P<msg>.*)$"
)


def first_party(path):
    parts = Path(path).parts
    return (
        len(parts) > 1
        and (parts[0].startswith("fuail-") or parts[0] == "tests")
        and Path(path).suffix in SUFFIXES
    )


def run(args, cwd=None):
    return subprocess.run(args, cwd=cwd, capture_output=True, text=True, encoding="utf-8",
                          errors="replace")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--clang-format", default="clang-format", help="clang-format binary")
    parser.add_argument("--root", type=Path, help="repository root (default: git top level)")
    args = parser.parse_args(argv)

    binary = shutil.which(args.clang_format)
    if binary is None:
        print(f"{args.clang_format}: clang-format not found", file=sys.stderr)
        return 2
    version = VERSION_RE.search(run([binary, "--version"]).stdout)
    if version is None or version.group(1) != PINNED_VERSION:
        found = version.group(1) if version else "unknown"
        print(
            f"{binary}: clang-format {found} found, but {PINNED_VERSION} is pinned; "
            f"install it with: pip install clang-format=={PINNED_VERSION}",
            file=sys.stderr,
        )
        return 2

    root = args.root
    if root is None:
        top = run(["git", "rev-parse", "--show-toplevel"])
        if top.returncode != 0:
            print("not inside a git repository; pass --root", file=sys.stderr)
            return 2
        root = Path(top.stdout.strip())
    listed = run(["git", "ls-files", "-z"], cwd=root)
    if listed.returncode != 0:
        print(f"{root}: git ls-files failed: {listed.stderr.strip()}", file=sys.stderr)
        return 2
    files = sorted(p for p in listed.stdout.split("\0") if p and first_party(p))
    if not files:
        print("Format check passed: no first-party C++ files yet.")
        return 0

    failed = False
    for start in range(0, len(files), BATCH):
        result = run([binary, "--dry-run", "--Werror", *files[start:start + BATCH]], cwd=root)
        output = result.stdout + result.stderr
        if output.strip():
            print(output, end="" if output.endswith("\n") else "\n")
        if result.returncode != 0:
            failed = True
            if os.environ.get("GITHUB_ACTIONS"):
                for line in output.splitlines():
                    match = DIAGNOSTIC_RE.match(line)
                    if match:
                        print(f"::error file={match['file']},line={match['line']}::"
                              f"not formatted with clang-format {PINNED_VERSION}: {match['msg']}")
    if failed:
        print(f"Format check failed. Fix with: clang-format -i <file> (version {PINNED_VERSION}).")
        return 1
    print(f"Format check passed: {len(files)} file(s) match clang-format {PINNED_VERSION}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
