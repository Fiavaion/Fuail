"""Shared helpers for the CI checker tests."""

import contextlib
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

CI_DIR = Path(__file__).resolve().parents[1]
FIXTURES = Path(__file__).resolve().parent / "fixtures"
if str(CI_DIR) not in sys.path:
    sys.path.insert(0, str(CI_DIR))


class CheckerTest(unittest.TestCase):
    """Runs checkers in a temp directory with GitHub annotations switched off."""

    def setUp(self):
        env = mock.patch.dict(os.environ)
        env.start()
        self.addCleanup(env.stop)
        os.environ.pop("GITHUB_ACTIONS", None)
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.tmp = Path(temp.name)

    def run_main(self, main, argv):
        """Return (exit code, combined stdout and stderr)."""
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = main(argv)
        return code, out.getvalue()


def make_stub(directory, name, body):
    """Write an executable named `name` that runs the Python `body` with sys.argv set."""
    script = Path(directory) / f"{name}.py"
    script.write_text("import sys\n" + body, encoding="utf-8")
    if os.name == "nt":
        launcher = Path(directory) / f"{name}.cmd"
        launcher.write_text(f'@"{sys.executable}" "{script}" %*\r\n', encoding="utf-8")
    else:
        launcher = Path(directory) / name
        launcher.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{script}" "$@"\n',
                            encoding="utf-8")
        launcher.chmod(0o755)
    return str(launcher)
