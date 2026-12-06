"""Tests for run_clang_tidy.py, using a fake compile database and clang-tidy stubs."""

import json
import os
import unittest
from unittest import mock

from helpers import CheckerTest, make_stub

import run_clang_tidy


class ClangTidyRunTest(CheckerTest):
    def setUp(self):
        super().setUp()
        self.root = self.tmp / "repo"
        self.build = self.root / "build" / "lint"
        self.build.mkdir(parents=True)
        self.bin = self.tmp / "bin"
        self.bin.mkdir()
        self.calls = self.tmp / "calls"
        self.calls.mkdir()
        self.sources = [
            self.root / "fuail-core" / "src" / "units.cpp",
            self.root / "fuail-cli" / "main.cpp",
        ]
        others = [
            self.build / "_deps" / "doctest-src" / "doctest.cpp",
            self.build / "generated" / "version.cpp",
            self.root / "tests" / "unit" / "test_units.cpp",
            self.root / "third_party" / "x" / "_deps" / "y.cpp",
            self.root / "fuail-core" / "_deps" / "z.cpp",
        ]
        database = [{"directory": str(self.build), "file": str(p), "command": "c++ -c x"}
                    for p in self.sources + others]
        database.append({"directory": str(self.root / "fuail-core"), "file": "src/units.cpp",
                         "command": "c++ -c src/units.cpp"})
        (self.build / "compile_commands.json").write_text(json.dumps(database), encoding="utf-8")

    def stub(self, flag_file=None):
        """A clang-tidy stub that warns when its source path contains flag_file."""
        warn = ""
        if flag_file:
            warn = (
                f"if {flag_file!r} in source:\n"
                f"    print(source + ':3:5: warning: variable is not initialized "
                f"[cppcoreguidelines-init-variables]')\n"
                f"    sys.exit(1)\n"
            )
        body = (
            "import os\n"
            "source = sys.argv[-1].replace('\\\\', '/')\n"
            f"open(os.path.join({str(self.calls)!r}, str(os.getpid())), 'w').write(source)\n"
            + warn
        )
        return make_stub(self.bin, "clang-tidy", body)

    def check(self, binary):
        return self.run_main(run_clang_tidy.main, [
            "--build-dir", str(self.build), "--clang-tidy", binary, "--root", str(self.root)])

    def test_selects_first_party_sources_only(self):
        database = json.loads((self.build / "compile_commands.json").read_text("utf-8"))
        selected = run_clang_tidy.select_sources(database, self.root.resolve(),
                                                 self.build.resolve())
        self.assertEqual(selected, sorted(p.resolve() for p in self.sources))

    def test_clean_sources_pass(self):
        code, out = self.check(self.stub())
        self.assertEqual(code, 0, out)
        checked = sorted(p.read_text("utf-8") for p in self.calls.iterdir())
        self.assertEqual(checked, sorted(p.resolve().as_posix() for p in self.sources))

    def test_warning_fails_and_is_annotated(self):
        with mock.patch.dict(os.environ, {"GITHUB_ACTIONS": "true"}):
            code, out = self.check(self.stub(flag_file="units.cpp"))
        self.assertEqual(code, 1, out)
        self.assertIn("clang-tidy failed on 1 of 2", out)
        self.assertIn("::error file=fuail-core/src/units.cpp,line=3::", out)

    def test_missing_compile_database_is_usage_error(self):
        (self.build / "compile_commands.json").unlink()
        code, out = self.check(self.stub())
        self.assertEqual(code, 2, out)
        self.assertIn("cannot read compile database", out)

    def test_no_first_party_sources_fails(self):
        (self.build / "compile_commands.json").write_text("[]", encoding="utf-8")
        code, out = self.check(self.stub())
        self.assertEqual(code, 1, out)
        self.assertIn("no first-party translation units", out)


if __name__ == "__main__":
    unittest.main()
