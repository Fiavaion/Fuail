"""Check third-party dependencies against the D14 licence allowlist.

Reads third_party/dependencies.json, evaluates each SPDX licence expression against
tools/ci/licence_policy.json, and checks that every route by which code or data can
enter the build is declared in the manifest: FetchContent_Declare (pinned to the
manifest source), find_package, add_subdirectory, include(), vendored folders under
third_party/ and assets/, and the forbidden routes (ExternalProject, CPM, file(DOWNLOAD),
FetchContent_Populate with download arguments, git submodules). Every manifest name must
also be recorded in THIRD_PARTY.md.

Exit codes: 0 pass, 1 check failed, 2 usage or I/O error.
"""

import argparse
import bisect
import json
import os
import re
import sys
from pathlib import Path, PurePosixPath
from urllib.parse import urlsplit

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_POLICY = Path(__file__).resolve().parent / "licence_policy.json"

KINDS = {"library", "asset", "font", "dataset", "model", "tool"}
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
OPTIONAL_FIELDS = {"exception_approved": str, "path": str}
SKIP_DIRS = {"build", ".git", ".scratch", "_deps"}
VENDOR_DIRS = ("third_party", "assets")
TOKEN_RE = re.compile(r"\s*(\(|\)|[A-Za-z0-9.+:-]+)")
COMMAND_RE = re.compile(r"([A-Za-z_][A-Za-z0-9_]*)[ \t]*\(")
BRACKET_RE = re.compile(r"\[(=*)\[")
PLAIN_NAME_RE = re.compile(r"^[A-Za-z0-9_.+-]+$")
MODULE_RE = re.compile(r"^[A-Za-z0-9_]+$")
SOURCE_DIR_RE = re.compile(r"^\$\{([A-Za-z0-9_.+-]+)_SOURCE_DIR\}(/|$)")
KEYWORD_RE = re.compile(r"^[A-Z][A-Z0-9_]+$")
SHA256_RE = re.compile(r"^SHA256=[0-9a-fA-F]{64}$")
COMMIT_RE = re.compile(r"^[0-9a-fA-F]{40}$")
FORBIDDEN_DOWNLOAD_KEYS = ("DOWNLOAD_COMMAND", "SVN_REPOSITORY", "HG_REPOSITORY", "CVS_REPOSITORY")
PIN_HELP = ("use URL <archive under the manifest source> with URL_HASH SHA256=<64 hex>, "
            "or GIT_REPOSITORY <manifest source> with GIT_TAG <40-hex commit>")
DECLARE_HELP = ("declare it with FetchContent_Declare(<name> ...) pinned to its source and "
                "list it in third_party/dependencies.json")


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
    kind = dep["kind"]
    if licence in policy["kinds"][kind]["allowed"]:
        return reasons
    for rule in policy["conditional"]:
        if kind in rule["kinds"] and re.search(rule["match"], licence):
            if not all(requirement_met(r, dep) for r in rule["requires"]):
                reasons.append(f"'{licence}': {rule['reason']}")
            return reasons
    for rule in policy["denied"]:
        if re.search(rule["match"], licence):
            reasons.append(f"'{licence}': {rule['reason']}")
            return reasons
    reason = f"'{licence}' is {policy['kinds'][kind]['unlisted']}"
    elsewhere = sorted(k for k, v in policy["kinds"].items() if licence in v["allowed"])
    if elsewhere:
        reason += f"; it is allowed only for kind {', '.join(elsewhere)}, not '{kind}'"
    reasons.append(reason)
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
    for key in ("kinds", "allowed_exceptions", "conditional", "denied", "system_packages"):
        if key not in policy:
            raise UsageError(f"{path}: licence policy is missing '{key}'")
    if set(policy["kinds"]) != KINDS:
        raise UsageError(f"{path}: policy kinds must cover exactly {sorted(KINDS)}")
    for kind, rules in policy["kinds"].items():
        if not isinstance(rules.get("allowed"), list) or not rules.get("unlisted"):
            raise UsageError(f"{path}: policy kind '{kind}' needs 'allowed' and 'unlisted'")
    return policy


def line_of(text, needle):
    for number, line in enumerate(text.splitlines(), start=1):
        if needle in line:
            return number
    return 0


def normalise_path(value):
    """Repo-relative POSIX directory for a manifest "path", or None if it is not one."""
    path = PurePosixPath(value.replace("\\", "/").strip("/"))
    if not value.strip() or value.startswith(("/", "\\")) or re.match(r"^[A-Za-z]:", value):
        return None
    if ".." in path.parts or str(path) == ".":
        return None
    return str(path)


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
    if isinstance(entry.get("path"), str) and normalise_path(entry["path"]) is None:
        problems.append(f"{label}: 'path' must be a repository-relative directory without '..'")
    for field in sorted(set(entry) - set(REQUIRED_FIELDS) - set(OPTIONAL_FIELDS)):
        problems.append(f"{label}: unknown field '{field}'")
    for field, allowed in (("kind", KINDS), ("use", USES), ("linkage", LINKAGES)):
        value = entry.get(field)
        if isinstance(value, str) and value not in allowed:
            problems.append(f"{label}: '{field}' is '{value}'; expected one of {sorted(allowed)}")
    return problems


def skip_comment(text, i):
    """Return the index just past the comment starting at text[i] == '#'."""
    bracket = BRACKET_RE.match(text, i + 1)
    if bracket:
        end = text.find("]" + bracket.group(1) + "]", bracket.end())
        return len(text) if end < 0 else end + len(bracket.group(1)) + 2
    end = text.find("\n", i)
    return len(text) if end < 0 else end


def parse_arguments(text, i):
    """Parse CMake arguments after '('; return ([(value, quoted)], index after ')')."""
    args = []
    depth = 1
    while i < len(text):
        c = text[i]
        if c in " \t\r\n":
            i += 1
        elif c == "#":
            i = skip_comment(text, i)
        elif c == "(":
            depth += 1
            i += 1
        elif c == ")":
            depth -= 1
            i += 1
            if depth == 0:
                break
        elif c == '"':
            j = i + 1
            value = []
            while j < len(text) and text[j] != '"':
                step = 2 if text[j] == "\\" else 1
                value.append(text[j:j + step])
                j += step
            args.append(("".join(value), True))
            i = j + 1
        elif BRACKET_RE.match(text, i):
            bracket = BRACKET_RE.match(text, i)
            close = "]" + bracket.group(1) + "]"
            end = text.find(close, bracket.end())
            end = len(text) if end < 0 else end
            args.append((text[bracket.end():end], True))
            i = end + len(close)
        else:
            j = i
            while j < len(text) and text[j] not in ' \t\r\n()#"':
                j += 2 if text[j] == "\\" else 1
            args.append((text[i:j], False))
            i = max(j, i + 1)
    return args, i


def parse_commands(text):
    """Return [(command name as written, [(value, quoted)], line)] for a CMake file."""
    newlines = [m.start() for m in re.finditer("\n", text)]
    commands = []
    i = 0
    while i < len(text):
        if text[i] == "#":
            i = skip_comment(text, i)
            continue
        match = COMMAND_RE.match(text, i)
        if match and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_")):
            args, i = parse_arguments(text, match.end())
            line = bisect.bisect_right(newlines, match.start()) + 1
            commands.append((match.group(1), args, line))
            continue
        i += 1
    return commands


def normalise_url(url):
    """(scheme, host, path) with host lower-cased and trailing '/' and '.git' dropped."""
    parts = urlsplit(url.strip())
    if not parts.scheme or not parts.netloc:
        return None
    path = parts.path.rstrip("/")
    if path.endswith(".git"):
        path = path[:-4].rstrip("/")
    return parts.scheme.lower(), parts.netloc.lower(), path


def declare_pin_problems(args, entry):
    """Problems with how a FetchContent_Declare pins a manifest entry's download."""
    values = [value for value, _ in args]
    source = normalise_url(entry["source"])
    problems = [f"uses {key}, which bypasses the pinned download; {PIN_HELP}"
                for key in FORBIDDEN_DOWNLOAD_KEYS if key in values]

    def value_after(key):
        index = values.index(key)
        return values[index + 1] if index + 1 < len(values) else ""

    if "URL" in values and "GIT_REPOSITORY" in values:
        problems.append(f"sets both URL and GIT_REPOSITORY; {PIN_HELP}")
    elif "URL" in values:
        index = values.index("URL") + 1
        urls = []
        while index < len(values) and not KEYWORD_RE.match(values[index]):
            urls.append(values[index])
            index += 1
        if not urls:
            problems.append(f"has an empty URL; {PIN_HELP}")
        for url in urls:
            got = normalise_url(url)
            if source is None or got is None or got[:2] != source[:2] or not (
                got[2] == source[2] or got[2].startswith(source[2] + "/")
            ):
                problems.append(
                    f"URL {url} is not under the manifest source {entry['source']}")
        if "URL_HASH" not in values or not SHA256_RE.match(value_after("URL_HASH")):
            problems.append(f"URL needs URL_HASH SHA256=<64 hex>; {PIN_HELP}")
    elif "GIT_REPOSITORY" in values:
        repository = value_after("GIT_REPOSITORY")
        if source is None or normalise_url(repository) != source:
            problems.append(
                f"GIT_REPOSITORY {repository} is not the manifest source {entry['source']}")
        if "GIT_TAG" not in values or not COMMIT_RE.match(value_after("GIT_TAG")):
            problems.append(f"GIT_REPOSITORY needs GIT_TAG set to a 40-hex commit; {PIN_HELP}")
    else:
        problems.append(f"declares no URL or GIT_REPOSITORY; {PIN_HELP}")
    return problems


def first_party_dir(relative):
    parts = PurePosixPath(relative).parts
    return bool(parts) and (
        parts[0].startswith("fuail-") or parts[0] == "tests"
        or (parts[0] == "tools" and len(parts) > 1)
    )


def under_any(relative, paths):
    return any(relative == p or relative.startswith(p + "/") for p in paths)


def cmake_files(root):
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(d for d in dirnames if d not in SKIP_DIRS)
        for filename in sorted(filenames):
            if filename == "CMakeLists.txt" or filename.endswith((".cmake", ".cmake.in")):
                yield Path(dirpath) / filename


def scan_cmake(root, manifest, policy):
    """Return ({declared name: (file, line)}, [(file, line, message)]) for the CMake files."""
    names = {entry["name"]: entry for entry in manifest}
    paths = [normalise_path(e["path"]) for e in manifest if isinstance(e.get("path"), str)]
    declares = {}
    failures = []
    queue = list(cmake_files(root))
    seen = set(queue)

    def manifest_dir_variable(argument):
        match = SOURCE_DIR_RE.match(argument)
        return bool(match) and match.group(1) in names

    while queue:
        path = queue.pop(0)
        try:
            text = path.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError) as err:
            raise UsageError(f"{path}: cannot read CMake file: {err}") from err
        file_label = path.relative_to(root).as_posix()

        def fail(line, message, file_label=file_label):
            failures.append((file_label, line, message))

        for written, args, line in parse_commands(text):
            command = written.lower()
            first, quoted = args[0] if args else ("", False)
            if command == "fetchcontent_declare":
                if quoted or not PLAIN_NAME_RE.match(first):
                    shown = f'"{first}"' if quoted else first
                    fail(line, f"FetchContent_Declare({shown}) needs a plain unquoted name that "
                               "matches a manifest entry, so the dependency can be checked")
                    continue
                declares.setdefault(first, (file_label, line))
                if first in names:
                    for problem in declare_pin_problems(args[1:], names[first]):
                        fail(line, f"FetchContent_Declare({first}) {problem}")
            elif command == "fetchcontent_populate" and len(args) > 1:
                fail(line, f"FetchContent_Populate({first} ...) with download arguments is not "
                           f"allowed; {DECLARE_HELP}, then FetchContent_MakeAvailable")
            elif command == "externalproject_add":
                fail(line, f"ExternalProject_Add({first}) is not allowed; {DECLARE_HELP}")
            elif command in ("cpmaddpackage", "cpmfindpackage", "cpmdeclarepackage"):
                fail(line, f"{written}({first}) is not allowed; {DECLARE_HELP}")
            elif command == "file" and first.upper() == "DOWNLOAD":
                fail(line, f"file(DOWNLOAD ...) is not allowed; {DECLARE_HELP}")
            elif command == "find_package":
                if first not in policy["system_packages"] and first not in names:
                    fail(line, f"find_package({first}) is a system or package-manager dependency "
                               "not in the manifest; add it to the manifest (or, for a platform "
                               "library, to system_packages in tools/ci/licence_policy.json)")
            elif command == "include":
                if "${" in first:
                    if not manifest_dir_variable(first):
                        fail(line, f"include({first}) uses a variable path; include files by "
                                   "literal path, or from ${<manifest name>_SOURCE_DIR}")
                elif not MODULE_RE.match(first):
                    target = Path(first) if Path(first).is_absolute() else path.parent / first
                    if not target.is_file():
                        target = root / first
                    target = target.resolve()
                    if not target.is_file() or not target.is_relative_to(root):
                        fail(line, f"include({first}) names a file that is not in the repository")
                    elif target not in seen:
                        seen.add(target)
                        queue.append(target)
            elif command == "add_subdirectory":
                if "${" in first:
                    if not manifest_dir_variable(first):
                        fail(line, f"add_subdirectory({first}) uses a variable path; only "
                                   "first-party directories or a manifest entry's path may be "
                                   "added")
                    continue
                target = (path.parent / first).resolve()
                relative = (target.relative_to(root).as_posix()
                            if target.is_relative_to(root) else None)
                allowed = relative is not None and (
                    first_party_dir(relative) or under_any(relative, paths))
                if not allowed:
                    fail(line, f"add_subdirectory({first}) is not a first-party directory "
                               "(fuail-*, tests, tools/*); vendored code needs a manifest entry "
                               "with \"path\" set to its directory")
    return declares, failures


def vendored_problems(root, manifest, manifest_label):
    failures = []
    paths = {}
    for entry, line in manifest:
        if isinstance(entry.get("path"), str):
            relative = normalise_path(entry["path"])
            paths.setdefault(relative, []).append(entry["name"])
            if not (root / relative).is_dir():
                failures.append((manifest_label, line,
                                 f"dependency '{entry['name']}': path '{relative}' does not exist"))
    for top in VENDOR_DIRS:
        if not (root / top).is_dir():
            continue
        for child in sorted(p for p in (root / top).iterdir() if p.is_dir()):
            relative = f"{top}/{child.name}"
            owners = paths.get(relative, [])
            if not owners:
                failures.append((relative, 0,
                                 f"directory is not the \"path\" of any entry in {manifest_label}; "
                                 "add an entry for what it contains"))
            elif len(owners) > 1:
                failures.append((relative, 0,
                                 f"directory is the \"path\" of {len(owners)} manifest entries "
                                 f"({', '.join(owners)}); it must belong to exactly one"))
    return failures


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

    if (root / ".gitmodules").exists():
        failures.append((".gitmodules", 0,
                         "git submodules are not allowed; vendor the code under third_party/ "
                         "with a manifest \"path\", or use FetchContent_Declare"))

    declares, cmake_failures = scan_cmake(root, [e for e, _ in valid], policy)
    failures.extend(cmake_failures)
    for name, (path, line) in sorted(declares.items()):
        if name not in names:
            failures.append((path, line, f"FetchContent_Declare({name}) has no entry in "
                                         f"{manifest_label}"))
    vendored = {e["name"] for e, _ in valid if "path" in e}
    for name, line in sorted(names.items()):
        if name not in declares and name not in vendored:
            failures.append((
                manifest_label, line,
                f"dependency '{name}' is listed but no FetchContent_Declare({name}) exists "
                "and it has no vendored \"path\"",
            ))
    failures.extend(vendored_problems(root, valid, manifest_label))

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
