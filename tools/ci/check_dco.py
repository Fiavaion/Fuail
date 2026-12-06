"""Check that every non-merge commit in base..head carries a DCO sign-off (PRD D15).

A commit passes when it has a "Signed-off-by: Name <email>" trailer whose email matches
the commit's author email, compared case-insensitively.

Exit codes: 0 pass, 1 check failed, 2 usage or I/O error.
"""

import argparse
import os
import re
import subprocess
import sys

SIGNOFF_RE = re.compile(r"^(?P<name>\S.*?)\s*<(?P<email>[^<>\s]+@[^<>\s]+)>$")
FIELD = "\x1f"
RECORD = "\x1e"
LOG_FORMAT = (
    "%h" + FIELD + "%ae" + FIELD + "%s" + FIELD
    + "%(trailers:key=Signed-off-by,valueonly,unfold)" + RECORD
)


class GitError(Exception):
    pass


def git(args, cwd):
    try:
        result = subprocess.run(
            ["git", *args], cwd=cwd, capture_output=True, text=True, encoding="utf-8"
        )
    except OSError as err:
        raise GitError(f"cannot run git: {err.strerror}") from err
    if result.returncode != 0:
        raise GitError(f"git {' '.join(args)} failed: {result.stderr.strip()}")
    return result.stdout


def unsigned_commits(base, head, cwd=None):
    """Return [(short sha, subject, problem)] for commits in base..head without a valid sign-off."""
    for ref in (base, head):
        try:
            git(["rev-parse", "--verify", "--quiet", f"{ref}^{{commit}}"], cwd)
        except GitError as err:
            raise GitError(f"commit '{ref}' not found in this repository") from err
    output = git(["log", "--no-merges", f"--format={LOG_FORMAT}", f"{base}..{head}"], cwd)
    offenders = []
    for record in output.split(RECORD):
        record = record.strip("\n")
        if not record:
            continue
        short, author_email, subject, trailers = record.split(FIELD)
        signoffs = [SIGNOFF_RE.match(v.strip()) for v in trailers.splitlines() if v.strip()]
        emails = [m.group("email").lower() for m in signoffs if m]
        if not signoffs:
            problem = "no Signed-off-by trailer"
        elif not emails:
            problem = "Signed-off-by is not in the form 'Name <email>'"
        elif author_email.lower() not in emails:
            problem = f"no Signed-off-by matches the author email <{author_email}>"
        else:
            continue
        offenders.append((short, subject, problem))
    return offenders


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--base", required=True, help="base commit (excluded)")
    parser.add_argument("--head", required=True, help="head commit (included)")
    args = parser.parse_args(argv)
    try:
        offenders = unsigned_commits(args.base, args.head)
    except GitError as err:
        print(err, file=sys.stderr)
        return 2
    for short, subject, problem in offenders:
        message = f"commit {short} \"{subject}\": {problem}"
        print(message)
        if os.environ.get("GITHUB_ACTIONS"):
            print(f"::error title=DCO sign-off missing::{message}")
    if offenders:
        print(
            f"DCO check failed: {len(offenders)} commit(s) need a sign-off. "
            "Fix with: git rebase --signoff <base>, then force-push."
        )
        return 1
    print("DCO check passed (D15).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
