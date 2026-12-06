"""Check that the en/ga string tables are complete and consistent (PRD D17).

Every *.json in the string-table directory is a flat UTF-8 JSON object of key -> string.
en.json is the reference; ga.json must exist; every other table must have exactly en's
keys, with no empty values and the same {placeholders} per key.

Exit codes: 0 pass, 1 check failed, 2 usage or I/O error.
"""

import argparse
import json
import os
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
REFERENCE = "en"
REQUIRED_TRANSLATIONS = ("ga",)
KEY_RE = re.compile(r"^[a-z][a-z0-9_]*(\.[a-z0-9_]+)*$")
PLACEHOLDER_RE = re.compile(r"\{([^{}]+)\}")
PLACEHOLDER_NAME_RE = re.compile(r"^[a-z_]+$")


def report(path, line, message):
    print(f"{path}:{line}: {message}" if line else f"{path}: {message}")
    if os.environ.get("GITHUB_ACTIONS"):
        location = f"file={path},line={line}" if line else f"file={path}"
        print(f"::error {location}::{message}")


def line_of_key(text, key):
    needle = json.dumps(key, ensure_ascii=False)
    for number, line in enumerate(text.splitlines(), start=1):
        if needle in line:
            return number
    return 0


def load_table(path, label, failures):
    """Return (table dict, raw text), or (None, text) after recording why it is unusable."""
    data = path.read_bytes()
    if data.startswith(b"\xef\xbb\xbf"):
        failures.append((label, 1, "starts with a byte-order mark; save as UTF-8 without BOM"))
        return None, ""
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError as err:
        failures.append((label, 0, f"is not valid UTF-8 (byte {err.start})"))
        return None, ""
    duplicates = []

    def no_duplicates(pairs):
        seen = {}
        for key, value in pairs:
            if key in seen:
                duplicates.append(key)
            seen[key] = value
        return seen

    try:
        table = json.loads(text, object_pairs_hook=no_duplicates)
    except json.JSONDecodeError as err:
        failures.append((label, err.lineno, f"is not valid JSON: {err.msg}"))
        return None, text
    if not isinstance(table, dict):
        failures.append((label, 1, "must be a JSON object of key -> string"))
        return None, text
    for key in duplicates:
        failures.append((label, line_of_key(text, key), f"duplicate key '{key}'"))
    usable = True
    for key, value in table.items():
        line = line_of_key(text, key)
        if not isinstance(value, str):
            failures.append((label, line, f"value of '{key}' must be a string, not nested data"))
            usable = False
        elif not value.strip():
            failures.append((label, line, f"value of '{key}' is empty"))
        else:
            for name in PLACEHOLDER_RE.findall(value):
                if not PLACEHOLDER_NAME_RE.match(name):
                    failures.append((
                        label, line,
                        f"placeholder {{{name}}} in '{key}': placeholder names are lower-case "
                        "letters and underscores",
                    ))
        if not KEY_RE.match(key):
            failures.append((
                label, line,
                f"key '{key}' does not match the key pattern (lowercase dotted segments)",
            ))
    return (table if usable else None), text


def check(directory, label_dir):
    failures = []
    tables = {}
    texts = {}
    for path in sorted(directory.glob("*.json")):
        label = f"{label_dir}/{path.name}"
        table, text = load_table(path, label, failures)
        texts[path.stem] = (label, text)
        if table is not None:
            tables[path.stem] = table

    if REFERENCE not in texts:
        failures.append((label_dir, 0, f"reference table {REFERENCE}.json is missing"))
        return failures
    for language in REQUIRED_TRANSLATIONS:
        if language not in texts:
            failures.append((label_dir, 0, f"required table {language}.json is missing (D17)"))
    if REFERENCE not in tables:
        return failures

    reference = tables[REFERENCE]
    for language, table in sorted(tables.items()):
        if language == REFERENCE:
            continue
        label, text = texts[language]
        missing = sorted(set(reference) - set(table))
        extra = sorted(set(table) - set(reference))
        if missing:
            failures.append((
                label, 0,
                f"missing {len(missing)} key(s) present in {REFERENCE}.json: {', '.join(missing)}",
            ))
        for key in extra:
            failures.append((
                label, line_of_key(text, key), f"extra key '{key}' not in {REFERENCE}.json",
            ))
        for key in sorted(set(reference) & set(table)):
            want = set(PLACEHOLDER_RE.findall(reference[key]))
            have = set(PLACEHOLDER_RE.findall(table[key]))
            if want != have:
                failures.append((
                    label, line_of_key(text, key),
                    f"placeholders of '{key}' differ from {REFERENCE}.json: expected "
                    f"{sorted(want) or 'none'}, found {sorted(have) or 'none'}",
                ))
    return failures


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--dir", type=Path, default=REPO_ROOT / "fuail-core" / "i18n",
        help="string-table directory",
    )
    args = parser.parse_args(argv)
    directory = args.dir
    if not directory.is_dir():
        print(f"{directory}: string-table directory not found", file=sys.stderr)
        return 2
    try:
        label_dir = Path(os.path.relpath(directory)).as_posix()
    except ValueError:
        label_dir = directory.resolve().as_posix()
    try:
        failures = check(directory, label_dir)
    except OSError as err:
        print(f"{err.filename}: cannot read: {err.strerror}", file=sys.stderr)
        return 2
    for path, line, message in failures:
        report(path, line, message)
    if failures:
        print(f"String-table check failed: {len(failures)} problem(s).")
        return 1
    print("String-table check passed (D17).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
