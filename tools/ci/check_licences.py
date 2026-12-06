"""Check third-party dependencies against the D14 licence allowlist.

Reads third_party/dependencies.json, evaluates each SPDX licence expression against
tools/ci/licence_policy.json, and cross-checks the manifest against every
FetchContent_Declare in the CMake files and against THIRD_PARTY.md.

Exit codes: 0 pass, 1 check failed, 2 usage or I/O error.
"""

import argparse
import json
import os
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_POLICY = Path(__file__).resolve().parent / "licence_policy.json"

KINDS = {"library", "asset", "dataset", "model", "tool"}
USES = {"runtime", "test", "build", "dev-tool"}
LINKAGES = {"static", "dynamic", "header-only", "none"}
REQUIRED_FIELDS = {
    "name": str,
    "version": str,
    "source": str,
    "license": str,
    "kind": str,
    "use": str,
    "linkage": str,
    "modified": bool,
}
OPTIONAL_FIELDS = {"exception_approved": str}
SKIP_DIRS = {"build", ".git", ".scratch", "_deps"}
DECLARE_RE = re.compile(r"FetchContent_Declare\s*\(\s*([A-Za-z0-9_.+-]+)", re.IGNORECASE)
TOKEN_RE = re.compile(r"\s*(\(|\)|[A-Za-z0-9.+:-]+)")


class UsageError(Exception):
    pass


class ExpressionError(ValueError):
    pass


def report(path, line, message):
    print(f"{path}:{line}: {message}" if line else f"{path}: {message}")
    if os.environ.get("GITHUB_ACTIONS"):
        location = f"file={path},line={line}" if line else f"file={path}"
        print(f"::error {location}::{message}")


def parse_expression(text):
    """Parse an SPDX expression into a tree of ("OR"|"AND", left, right) and ("ID", id, exc)."""
    tokens = []
    pos = 0
    text = text.strip()
    while pos < len(text):
        match = TOKEN_RE.match(text, pos)
        if not match:
            raise ExpressionError(f"unexpected character {text[pos]!r}")
        tokens.append(match.group(1))
        pos = match.end()
    if not tokens:
        raise ExpressionError("empty licence expression")

    def peek():
        return tokens[0] if tokens else None

    def take():
        return tokens.pop(0)

    def parse_or():
        node = parse_and()
        while peek() == "OR":
            take()
            node = ("OR", node, parse_and())
        return node

    def parse_and():
        node = parse_with()
        while peek() == "AND":
            take()
            node = ("AND", node, parse_with())
        return node

    def parse_with():
        token = peek()
        if token is None:
            raise ExpressionError("expression ends where a licence was expected")
        if token == "(":
            take()
            node = parse_or()
            if peek() != ")":
                raise ExpressionError("missing closing parenthesis")
            take()
            return node
        if token in ("OR", "AND", "WITH", ")"):
            raise ExpressionError(f"{token!r} where a licence was expected")
        licence = take()
        exception = None
        if peek() == "WITH":
            take()
            exception = peek()
            if exception is None or exception in ("OR", "AND", "WITH", "(", ")"):
                raise ExpressionError("WITH must be followed by an exception identifier")
            take()
        return ("ID", licence, exception)

    tree = parse_or()
    if tokens:
        raise ExpressionError(f"unexpected {tokens[0]!r}")
    return tree


def evaluate(tree, dep, policy):
    """Return a list of reasons the expression fails for dep; empty means it passes."""
    op = tree[0]
    if op == "OR":
        left = evaluate(tree[1], dep, policy)
        if not left:
            return []
        right = evaluate(tree[2], dep, policy)
        return [] if not right else left + right
    if op == "AND":
        return evaluate(tree[1], dep, policy) + evaluate(tree[2], dep, policy)
    return check_identifier(tree[1], tree[2], dep, policy)


def requirement_met(requirement, dep):
    value = dep.get(requirement["field"])
    if "equals" in requirement:
        return value == requirement["equals"]
    if requirement.get("non_empty"):
        return isinstance(value, str) and value.strip() != ""
    raise UsageError(f"policy requirement has no test: {requirement}")


def check_identifier(licence, exception, dep, policy):
    reasons = []
    if exception is not None and exception not in policy["allowed_exceptions"]:
        reasons.append(f"licence exception '{exception}' is not on the D14 allowlist")
    category = policy["categories"][dep["kind"]]
    if licence in policy["allowed"][category]:
        return reasons
    for rule in policy["conditional"]:
        if re.search(rule["match"], licence):
            if not all(requirement_met(r, dep) for r in rule["requires"]):
                reasons.append(f"'{licence}': {rule['reason']}")
            return reasons
    for rule in policy["denied"]:
        if re.search(rule["match"], licence):
            reasons.append(f"'{licence}': {rule['reason']}")
            return reasons
    other = [c for c, ids in policy["allowed"].items() if c != category and licence in ids]
    if other:
        kinds = sorted(k for k, c in policy["categories"].items() if c in other)
        reasons.append(
            f"'{licence}' is allowed only for {', '.join(kinds)}, not for kind '{dep['kind']}'"
        )
    else:
        reasons.append(f"'{licence}' is an unknown or unlisted licence identifier (not in D14)")
    return reasons


def load_json(path, what):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except OSError as err:
        raise UsageError(f"{path}: cannot read {what}: {err.strerror}") from err
    except (UnicodeDecodeError, json.JSONDecodeError) as err:
        raise UsageError(f"{path}: {what} is not valid UTF-8 JSON: {err}") from err


def load_policy(path):
    policy = load_json(path, "licence policy")
    for key in ("categories", "allowed", "allowed_exceptions", "conditional", "denied"):
        if key not in policy:
            raise UsageError(f"{path}: licence policy is missing '{key}'")
    if set(policy["categories"]) != KINDS:
        raise UsageError(f"{path}: policy categories must cover exactly {sorted(KINDS)}")
    return policy


def line_of(text, needle):
    for number, line in enumerate(text.splitlines(), start=1):
        if needle in line:
            return number
    return 0


def validate_entry(index, entry):
    if not isinstance(entry, dict):
        return [f"dependency #{index + 1} is not a JSON object"]
    label = f"dependency '{entry['name']}'" if isinstance(entry.get("name"), str) else (
        f"dependency #{index + 1}"
    )
    problems = []
    for field, kind in REQUIRED_FIELDS.items():
        if field not in entry:
            problems.append(f"{label} is missing required field '{field}'")
        elif not isinstance(entry[field], kind):
            problems.append(f"{label}: field '{field}' must be a {kind.__name__}")
        elif kind is str and not entry[field].strip():
            problems.append(f"{label}: field '{field}' is empty")
    for field, kind in OPTIONAL_FIELDS.items():
        if field in entry and not isinstance(entry[field], kind):
            problems.append(f"{label}: field '{field}' must be a {kind.__name__}")
    for field in sorted(set(entry) - set(REQUIRED_FIELDS) - set(OPTIONAL_FIELDS)):
        problems.append(f"{label}: unknown field '{field}'")
    for field, allowed in (("kind", KINDS), ("use", USES), ("linkage", LINKAGES)):
        value = entry.get(field)
        if isinstance(value, str) and value not in allowed:
            problems.append(f"{label}: '{field}' is '{value}'; expected one of {sorted(allowed)}")
    return problems


def find_declares(root):
    """Return {name: [(relative path, line)]} for every FetchContent_Declare under root."""
    found = {}
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
        for filename in filenames:
            if filename != "CMakeLists.txt" and not filename.endswith(".cmake"):
                continue
            path = Path(dirpath) / filename
            try:
                text = path.read_text(encoding="utf-8")
            except (OSError, UnicodeDecodeError) as err:
                raise UsageError(f"{path}: cannot read CMake file: {err}") from err
            relative = path.relative_to(root).as_posix()
            code = "\n".join(line.split("#", 1)[0] for line in text.splitlines())
            for match in DECLARE_RE.finditer(code):
                line = code.count("\n", 0, match.start()) + 1
                found.setdefault(match.group(1), []).append((relative, line))
    return found


def label(path, root):
    """Path as shown in messages: relative to the repository root when inside it."""
    return path.relative_to(root).as_posix() if path.is_relative_to(root) else str(path)


def check(root, manifest_path, policy_path, third_party_path):
    policy = load_policy(policy_path)
    failures = []
    manifest_label = label(manifest_path, root)

    if not manifest_path.is_file():
        failures.append((manifest_label, 0, "dependency manifest not found; D14 requires one"))
        return failures
    try:
        manifest_text = manifest_path.read_text(encoding="utf-8")
        manifest = json.loads(manifest_text)
    except OSError as err:
        raise UsageError(f"{manifest_path}: cannot read manifest: {err.strerror}") from err
    except (UnicodeDecodeError, json.JSONDecodeError) as err:
        failures.append((manifest_label, 0, f"manifest is not valid UTF-8 JSON: {err}"))
        return failures

    if not isinstance(manifest, dict) or manifest.get("schema") != 1:
        failures.append((manifest_label, 1, "manifest must be an object with \"schema\": 1"))
        return failures
    entries = manifest.get("dependencies")
    if not isinstance(entries, list):
        failures.append((manifest_label, 1, "manifest must have a \"dependencies\" list"))
        return failures

    names = {}
    valid = []
    for index, entry in enumerate(entries):
        problems = validate_entry(index, entry)
        name = entry.get("name") if isinstance(entry, dict) else None
        line = line_of(manifest_text, f'"{name}"') if isinstance(name, str) else 0
        failures.extend((manifest_label, line, p) for p in problems)
        if isinstance(name, str):
            if name in names:
                failures.append((manifest_label, line, f"duplicate dependency name '{name}'"))
            names[name] = line
        if not problems:
            valid.append((entry, line))

    for entry, line in valid:
        try:
            tree = parse_expression(entry["license"])
        except ExpressionError as err:
            failures.append((
                manifest_label, line,
                f"dependency '{entry['name']}': licence '{entry['license']}' is not a valid "
                f"SPDX expression: {err}",
            ))
            continue
        for reason in evaluate(tree, entry, policy):
            failures.append((manifest_label, line, f"dependency '{entry['name']}': {reason}"))

    declares = find_declares(root)
    for name, places in sorted(declares.items()):
        if name not in names:
            path, line = places[0]
            failures.append((
                path, line,
                f"FetchContent_Declare({name}) has no entry in {manifest_label}",
            ))
    for name, line in sorted(names.items()):
        if name not in declares:
            failures.append((
                manifest_label, line,
                f"dependency '{name}' is listed but no FetchContent_Declare({name}) exists",
            ))

    third_party_label = label(third_party_path, root)
    if names:
        if not third_party_path.is_file():
            failures.append((third_party_label, 0, "THIRD_PARTY.md not found; D14 requires it"))
        else:
            try:
                third_party = third_party_path.read_text(encoding="utf-8")
            except (OSError, UnicodeDecodeError) as err:
                raise UsageError(f"{third_party_path}: cannot read: {err}") from err
            for name, line in sorted(names.items()):
                pattern = rf"(?<![A-Za-z0-9_.+-]){re.escape(name)}(?![A-Za-z0-9_+-])"
                if not re.search(pattern, third_party):
                    failures.append((
                        third_party_label, 0,
                        f"dependency '{name}' is in the manifest but not recorded here",
                    ))
    return failures


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=REPO_ROOT, help="repository root")
    parser.add_argument("--manifest", type=Path,
                        help="default: <root>/third_party/dependencies.json")
    parser.add_argument("--policy", type=Path, default=DEFAULT_POLICY, help="licence policy JSON")
    parser.add_argument("--third-party", type=Path, help="default: <root>/THIRD_PARTY.md")
    args = parser.parse_args(argv)

    root = args.root.resolve()
    if not root.is_dir():
        print(f"{root}: root directory not found", file=sys.stderr)
        return 2
    manifest = (args.manifest or root / "third_party" / "dependencies.json").resolve()
    third_party = (args.third_party or root / "THIRD_PARTY.md").resolve()
    try:
        failures = check(root, manifest, args.policy.resolve(), third_party)
    except UsageError as err:
        print(err, file=sys.stderr)
        return 2
    for path, line, message in failures:
        report(path, line, message)
    if failures:
        print(f"Licence check failed: {len(failures)} problem(s).")
        return 1
    print("Licence check passed (D14).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
