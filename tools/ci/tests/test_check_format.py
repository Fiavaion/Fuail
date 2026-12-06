"""Tests for check_format.py, using clang-format stubs in a throwaway git repository."""

import os
import subprocess
import unittest
from unittest import mock

from helpers import CheckerTest, make_stub

import check_format

VERSION = (
    'if "--version" in sys.argv:\n'
    '    print("clang-format version {v} (stub)")\n'
    "    sys.exit(0)\n"
)


class FormatCheckTest(CheckerTest):
    def setUp(self):
        super().setUp()
        self.repo = self.tmp / "repo"
        self.bin = self.tmp / "bin"
        self.repo.mkdir()
        self.bin.mkdir()
        subprocess.run(["git", "init", "-q"], cwd=self.repo, check=True)
        self.calls = self.tmp / "calls.txt"

    def track(self, *paths):
        for path in paths:
            target = self.repo / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text("int main() { return 0; }\n", encoding="utf-8")
        subprocess.run(["git", "add", *paths], cwd=self.repo, check=True)

    def stub(self, version="23.1.2", exit_code=0, message=""):
        body = VERSION.format(v=version) + (
            f"open({str(self.calls)!r}, 'a').write(' '.join(sys.argv[1:]) + '\\n')\n"
            f"sys.stderr.write({message!r})\n"
            f"sys.exit({exit_code})\n"
        )
        return make_stub(self.bin, "clang-format", body)

    def check(self, binary):
        return self.run_main(check_format.main,
                             ["--clang-format", binary, "--root", str(self.repo)])

    def test_wrong_version_is_refused(self):
        self.track("fuail-core/src/a.cpp")
        code, out = self.check(self.stub(version="17.0.6"))
        self.assertEqual(code, 2, out)
        self.assertIn("clang-format 17.0.6 found, but 23.1.2 is pinned", out)
        self.assertFalse(self.calls.exists(), "files must not be checked with the wrong version")

    def test_missing_binary_is_usage_error(self):
        code, out = self.check(str(self.bin / "no-such-clang-format"))
        self.assertEqual(code, 2, out)

    def test_no_files_passes(self):
        code, out = self.check(self.stub())
        self.assertEqual(code, 0, out)
        self.assertIn("no first-party C++ files", out)

    def test_formatted_files_pass_and_only_first_party_is_checked(self):
        self.track("fuail-core/src/a.cpp", "fuail-core/include/fuail/a.hpp", "tests/unit/t.cc",
                   "fuail-app/b.h", "third_party/x.cpp", "tools/y.cpp", "fuail-core/notes.md",
                   "main.cpp")
        code, out = self.check(self.stub())
        self.assertEqual(code, 0, out)
        args = self.calls.read_text("utf-8").split()
        self.assertEqual(args[:2], ["--dry-run", "--Werror"])
        self.assertEqual(sorted(args[2:]), ["fuail-app/b.h", "fuail-core/include/fuail/a.hpp",
                                            "fuail-core/src/a.cpp", "tests/unit/t.cc"])

    def test_unformatted_file_fails(self):
        self.track("fuail-core/src/a.cpp")
        diagnostic = "fuail-core/src/a.cpp:1:11: error: code should be clang-formatted\n"
        binary = self.stub(exit_code=1, message=diagnostic)
        with mock.patch.dict(os.environ, {"GITHUB_ACTIONS": "true"}):
            code, out = self.check(binary)
        self.assertEqual(code, 1, out)
        self.assertIn("::error file=fuail-core/src/a.cpp,line=1::", out)


if __name__ == "__main__":
    unittest.main()
