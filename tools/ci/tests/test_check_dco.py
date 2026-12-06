"""Tests for check_dco.py (PRD D15) against a throwaway git repository."""

import os
import subprocess
import unittest

from helpers import CheckerTest

import check_dco


class DcoCheckTest(CheckerTest):
    def setUp(self):
        super().setUp()
        for key in [k for k in os.environ if k.startswith("GIT_")]:
            del os.environ[key]
        os.environ.update({
            "GIT_CONFIG_GLOBAL": os.devnull,
            "GIT_CONFIG_NOSYSTEM": "1",
            "GIT_AUTHOR_NAME": "Aoife Byrne",
            "GIT_AUTHOR_EMAIL": "aoife@example.org",
            "GIT_COMMITTER_NAME": "Aoife Byrne",
            "GIT_COMMITTER_EMAIL": "aoife@example.org",
        })
        self.git("init", "-q", "-b", "main")
        self.base = self.commit("Initial commit", "Signed-off-by: Aoife Byrne <aoife@example.org>")

    def git(self, *args, author_email=None):
        env = dict(os.environ)
        if author_email:
            env["GIT_AUTHOR_EMAIL"] = author_email
        result = subprocess.run(["git", *args], cwd=self.tmp, env=env, capture_output=True,
                                text=True, check=True)
        return result.stdout.strip()

    def commit(self, subject, trailer=None, email=None):
        message = subject if trailer is None else f"{subject}\n\nBody text.\n\n{trailer}"
        self.git("commit", "-q", "--allow-empty", "-m", message, author_email=email)
        return self.git("rev-parse", "HEAD")

    def check(self):
        cwd = os.getcwd()
        os.chdir(self.tmp)
        try:
            return self.run_main(check_dco.main,
                                 ["--base", self.base, "--head", self.git("rev-parse", "HEAD")])
        finally:
            os.chdir(cwd)

    def test_signed_commits_pass(self):
        self.commit("FR-APP-01 add window", "Signed-off-by: Aoife Byrne <aoife@example.org>")
        self.commit("Add docs", "Signed-off-by: Aoife Byrne <AOIFE@Example.org>")
        code, out = self.check()
        self.assertEqual(code, 0, out)

    def test_empty_range_passes(self):
        code, out = self.check()
        self.assertEqual(code, 0, out)

    def test_unsigned_commit_fails_with_sha_and_subject(self):
        sha = self.commit("Add unsigned change")
        code, out = self.check()
        self.assertEqual(code, 1, out)
        self.assertIn(f'commit {sha[:7]}', out)
        self.assertIn('"Add unsigned change": no Signed-off-by trailer', out)

    def test_mismatched_email_fails(self):
        self.commit("Signed by someone else", "Signed-off-by: Aoife Byrne <other@example.org>")
        code, out = self.check()
        self.assertEqual(code, 1, out)
        self.assertIn("no Signed-off-by matches the author email <aoife@example.org>", out)

    def test_author_differs_from_signer_fails(self):
        self.commit("Other author", "Signed-off-by: Aoife Byrne <aoife@example.org>",
                    email="ciaran@example.org")
        code, out = self.check()
        self.assertEqual(code, 1, out)
        self.assertIn("<ciaran@example.org>", out)

    def test_malformed_signoff_fails(self):
        self.commit("Malformed", "Signed-off-by: aoife@example.org")
        code, out = self.check()
        self.assertEqual(code, 1, out)
        self.assertIn("not in the form 'Name <email>'", out)

    def test_signoff_outside_trailer_block_does_not_count(self):
        self.commit("Mention only",
                    "Signed-off-by: Aoife Byrne <aoife@example.org>\n\nTrailing paragraph.")
        code, out = self.check()
        self.assertEqual(code, 1, out)

    def test_unsigned_merge_commit_is_ignored(self):
        self.git("checkout", "-q", "-b", "feature")
        self.commit("Feature work", "Signed-off-by: Aoife Byrne <aoife@example.org>")
        self.git("checkout", "-q", "main")
        self.commit("Main work", "Signed-off-by: Aoife Byrne <aoife@example.org>")
        self.git("merge", "-q", "--no-ff", "--no-edit", "feature")
        code, out = self.check()
        self.assertEqual(code, 0, out)

    def test_unknown_commit_is_usage_error(self):
        cwd = os.getcwd()
        os.chdir(self.tmp)
        try:
            code, out = self.run_main(check_dco.main, ["--base", "deadbeef", "--head", "HEAD"])
        finally:
            os.chdir(cwd)
        self.assertEqual(code, 2, out)
        self.assertIn("commit 'deadbeef' not found", out)


if __name__ == "__main__":
    unittest.main()
