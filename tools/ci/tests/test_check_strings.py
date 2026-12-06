"""Tests for check_strings.py (PRD D17, NFR-ENG-01)."""

import json
import os
import shutil
import unittest
from unittest import mock

from helpers import FIXTURES, CheckerTest

import check_strings


class StringTableCheckTest(CheckerTest):
    def setUp(self):
        super().setUp()
        self.dir = self.tmp / "i18n"
        shutil.copytree(FIXTURES / "strings", self.dir)

    def table(self, language):
        return json.loads((self.dir / f"{language}.json").read_text("utf-8"))

    def write(self, language, table):
        (self.dir / f"{language}.json").write_text(
            json.dumps(table, ensure_ascii=False, indent=2), encoding="utf-8")

    def check(self):
        return self.run_main(check_strings.main, ["--dir", str(self.dir)])

    def assert_fails(self, *fragments):
        code, out = self.check()
        self.assertEqual(code, 1, out)
        for fragment in fragments:
            self.assertIn(fragment, out)

    def test_complete_tables_pass(self):
        code, out = self.check()
        self.assertEqual(code, 0, out)

    def test_ga_missing_key_fails(self):
        ga = self.table("ga")
        del ga["menu.file"]
        self.write("ga", ga)
        self.assert_fails("ga.json", "missing 1 key(s) present in en.json: menu.file")

    def test_extra_key_fails(self):
        ga = self.table("ga")
        ga["menu.edit"] = "Eagar"
        self.write("ga", ga)
        self.assert_fails("extra key 'menu.edit' not in en.json")

    def test_missing_and_extra_reported_separately(self):
        ga = self.table("ga")
        del ga["menu.file"]
        ga["menu.edit"] = "Eagar"
        self.write("ga", ga)
        self.assert_fails("missing 1 key(s)", "extra key 'menu.edit'")

    def test_placeholder_mismatch_fails(self):
        ga = self.table("ga")
        ga["status.vertices"] = "{count} rinn in {piece}"
        self.write("ga", ga)
        self.assert_fails("placeholders of 'status.vertices' differ",
                          "['count', 'piece_name']", "['count', 'piece']")

    def test_placeholder_outside_name_pattern_is_compared_and_rejected(self):
        en = self.table("en")
        en["menu.file"] = "Open {file2}"
        self.write("en", en)
        self.assert_fails(
            "placeholder {file2} in 'menu.file': placeholder names are lower-case letters and "
            "underscores",
            "placeholders of 'menu.file' differ from en.json: expected ['file2'], found none")

    def test_any_braced_text_counts_as_placeholder(self):
        ga = self.table("ga")
        ga["status.vertices"] = "{count} rinn in {piece_name} {Extra}"
        self.write("ga", ga)
        self.assert_fails("placeholders of 'status.vertices' differ",
                          "placeholder {Extra} in 'status.vertices'")

    def test_duplicate_key_fails(self):
        (self.dir / "ga.json").write_text(
            '{\n  "app.title": "Fuáil",\n  "menu.file": "Comhad",\n  "menu.file": "Comhad 2",\n'
            '  "status.vertices": "{count} rinn in {piece_name}"\n}\n', encoding="utf-8")
        self.assert_fails("ga.json:3: duplicate key 'menu.file'")

    def test_empty_value_fails(self):
        ga = self.table("ga")
        ga["menu.file"] = "   "
        self.write("ga", ga)
        self.assert_fails("value of 'menu.file' is empty")

    def test_empty_value_in_en_fails(self):
        en = self.table("en")
        en["menu.file"] = ""
        self.write("en", en)
        self.assert_fails("en.json", "value of 'menu.file' is empty")

    def test_bad_key_pattern_fails(self):
        for language in ("en", "ga"):
            table = self.table(language)
            table["Menu.Open"] = "Open"
            self.write(language, table)
        self.assert_fails("key 'Menu.Open' does not match the key pattern")

    def test_nested_value_fails(self):
        en = self.table("en")
        en["menu.file"] = {"label": "File"}
        self.write("en", en)
        self.assert_fails("value of 'menu.file' must be a string")

    def test_invalid_json_fails(self):
        (self.dir / "ga.json").write_text('{"app.title": "Fuáil",}', encoding="utf-8")
        self.assert_fails("ga.json:1: is not valid JSON")

    def test_invalid_utf8_fails(self):
        (self.dir / "ga.json").write_bytes(b'{"app.title": "Fu\xe1il"}')
        self.assert_fails("is not valid UTF-8")

    def test_bom_fails(self):
        (self.dir / "ga.json").write_bytes(
            b"\xef\xbb\xbf" + (self.dir / "ga.json").read_bytes())
        self.assert_fails("byte-order mark")

    def test_missing_en_fails(self):
        (self.dir / "en.json").unlink()
        self.assert_fails("reference table en.json is missing")

    def test_missing_ga_fails(self):
        (self.dir / "ga.json").unlink()
        self.assert_fails("required table ga.json is missing")

    def test_third_table_is_checked_too(self):
        fr = self.table("en")
        del fr["app.title"]
        self.write("fr", fr)
        self.assert_fails("fr.json", "missing 1 key(s)")

    def test_missing_directory_is_usage_error(self):
        code, out = self.run_main(check_strings.main, ["--dir", str(self.tmp / "nope")])
        self.assertEqual(code, 2, out)

    def test_github_annotation_names_file_and_line(self):
        ga = self.table("ga")
        ga["menu.file"] = ""
        self.write("ga", ga)
        with mock.patch.dict(os.environ, {"GITHUB_ACTIONS": "true"}):
            code, out = self.check()
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"::error file=.*ga\.json,line=3::value of 'menu.file' is empty")


if __name__ == "__main__":
    unittest.main()
