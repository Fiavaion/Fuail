"""Tests for check_licences.py (PRD D14, NFR-ENG-01)."""

import json
import os
import shutil
import unittest
from unittest import mock

from helpers import FIXTURES, CheckerTest

import check_licences


class LicenceCheckTest(CheckerTest):
    def setUp(self):
        super().setUp()
        (self.tmp / "third_party").mkdir()
        shutil.copy(FIXTURES / "licences" / "dependencies.json", self.tmp / "third_party")
        shutil.copy(FIXTURES / "licences" / "THIRD_PARTY.md", self.tmp)
        self.manifest = json.loads((FIXTURES / "licences" / "dependencies.json").read_text("utf-8"))
        self.write_cmake(["doctest", "dawn"])

    def write_cmake(self, names, path="CMakeLists.txt"):
        lines = ["cmake_minimum_required(VERSION 3.25)", "include(FetchContent)"]
        lines += [f"FetchContent_Declare(\n  {n}\n  GIT_REPOSITORY https://example.invalid/{n}\n)"
                  for n in names]
        target = self.tmp / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text("\n".join(lines) + "\n", encoding="utf-8")

    def add(self, name, license, kind="library", linkage="static", modified=False, **extra):
        entry = {
            "name": name, "version": "1.0", "source": f"https://example.invalid/{name}",
            "license": license, "kind": kind, "use": "runtime", "linkage": linkage,
            "modified": modified, **extra,
        }
        self.manifest["dependencies"].append(entry)
        with open(self.tmp / "THIRD_PARTY.md", "a", encoding="utf-8") as f:
            f.write(f"| {name} | {license} |\n")
        self.write_cmake([d["name"] for d in self.manifest["dependencies"]])

    def check(self):
        (self.tmp / "third_party" / "dependencies.json").write_text(
            json.dumps(self.manifest, indent=2), encoding="utf-8")
        return self.run_main(check_licences.main, ["--root", str(self.tmp)])

    def assert_fails(self, *fragments):
        code, out = self.check()
        self.assertEqual(code, 1, out)
        for fragment in fragments:
            self.assertIn(fragment, out)

    def assert_passes(self):
        code, out = self.check()
        self.assertEqual(code, 0, out)

    def test_valid_manifest_passes(self):
        self.assert_passes()

    def test_gpl_library_fails_with_copyleft_reason(self):
        self.add("readline", "GPL-3.0-only")
        self.assert_fails("'GPL-3.0-only'", "copyleft")

    def test_agpl_fails(self):
        self.add("server", "AGPL-3.0-or-later")
        self.assert_fails("copyleft")

    def test_or_passes_when_one_branch_allowed(self):
        self.add("dual", "MIT OR GPL-3.0-only")
        self.assert_passes()

    def test_and_fails_when_one_branch_denied(self):
        self.add("both", "MIT AND GPL-3.0-only")
        self.assert_fails("'GPL-3.0-only'")

    def test_parenthesised_expression(self):
        self.add("paren", "(MIT OR GPL-2.0-only) AND (BSD-3-Clause OR Zlib)")
        self.assert_passes()

    def test_with_allowed_exception_passes(self):
        self.add("llvm", "Apache-2.0 WITH LLVM-exception")
        self.assert_passes()

    def test_with_unknown_exception_fails(self):
        self.add("classpath", "GPL-2.0-only WITH Classpath-exception-2.0")
        self.assert_fails("Classpath-exception-2.0", "copyleft")

    def test_malformed_expression_fails(self):
        self.add("broken", "MIT OR (BSD-3-Clause")
        self.assert_fails("not a valid SPDX expression", "missing closing parenthesis")

    def test_mpl_unmodified_passes(self):
        self.add("eigen", "MPL-2.0", modified=False)
        self.assert_passes()

    def test_mpl_modified_fails(self):
        self.add("eigen", "MPL-2.0", modified=True)
        self.assert_fails("MPL-2.0 is allowed only for unmodified files")

    def test_lgpl_static_fails(self):
        self.add("lgpl", "LGPL-2.1-only", linkage="static", exception_approved="PO 2026-12-01")
        self.assert_fails("LGPL is allowed only when dynamically linked")

    def test_lgpl_dynamic_without_approval_fails(self):
        self.add("lgpl", "LGPL-3.0-or-later", linkage="dynamic")
        self.assert_fails("LGPL is allowed only")

    def test_lgpl_dynamic_and_approved_passes(self):
        self.add("lgpl", "LGPL-3.0-or-later", linkage="dynamic",
                 exception_approved="product owner, 2026-12-01")
        self.assert_passes()

    def test_cc_by_asset_passes(self):
        self.add("fabric-photos", "CC-BY-4.0", kind="asset", linkage="none")
        self.assert_passes()

    def test_cc_by_library_fails(self):
        self.add("cclib", "CC-BY-4.0")
        self.assert_fails("'CC-BY-4.0' is allowed only for", "not for kind 'library'")

    def test_cc_by_nc_asset_fails(self):
        self.add("nc-body", "CC-BY-NC-4.0", kind="dataset", linkage="none")
        self.assert_fails("non-commercial (NC) and no-derivatives (ND)")

    def test_cc_by_nd_model_fails(self):
        self.add("nd-model", "CC-BY-ND-4.0", kind="model", linkage="none")
        self.assert_fails("no-derivatives")

    def test_unknown_identifier_fails(self):
        self.add("odd", "WTFPL")
        self.assert_fails("'WTFPL' is an unknown or unlisted licence identifier")

    def test_declare_missing_from_manifest_fails(self):
        self.write_cmake(["doctest", "dawn", "glfw"], path="fuail-app/CMakeLists.txt")
        self.assert_fails("fuail-app/CMakeLists.txt:", "FetchContent_Declare(glfw) has no entry")

    def test_declare_in_cmake_module_is_found(self):
        self.write_cmake(["doctest"])
        self.write_cmake(["dawn"], path="cmake/deps.cmake")
        self.assert_passes()

    def test_declares_in_build_and_comments_are_ignored(self):
        self.write_cmake(["stray"], path="build/_deps/x/CMakeLists.txt")
        (self.tmp / "CMakeLists.txt").write_text(
            (self.tmp / "CMakeLists.txt").read_text("utf-8")
            + "# FetchContent_Declare(commented)\n", encoding="utf-8")
        self.assert_passes()

    def test_manifest_entry_without_declare_fails(self):
        self.write_cmake(["doctest"])
        self.assert_fails("dependency 'dawn' is listed but no FetchContent_Declare(dawn) exists")

    def test_name_missing_from_third_party_md_fails(self):
        (self.tmp / "THIRD_PARTY.md").write_text("| doctest | MIT |\n", encoding="utf-8")
        self.assert_fails("THIRD_PARTY.md", "dependency 'dawn' is in the manifest but not recorded")

    def test_name_inside_longer_word_does_not_count(self):
        (self.tmp / "THIRD_PARTY.md").write_text(
            "| doctest | MIT |\n| dawnlight | MIT |\n", encoding="utf-8")
        self.assert_fails("dependency 'dawn' is in the manifest but not recorded")

    def test_missing_required_field_fails(self):
        del self.manifest["dependencies"][0]["linkage"]
        self.assert_fails("dependency 'doctest' is missing required field 'linkage'")

    def test_invalid_enum_fails(self):
        self.manifest["dependencies"][0]["kind"] = "plugin"
        self.assert_fails("'kind' is 'plugin'; expected one of")

    def test_wrong_type_fails(self):
        self.manifest["dependencies"][0]["modified"] = "no"
        self.assert_fails("field 'modified' must be a bool")

    def test_unknown_field_fails(self):
        self.manifest["dependencies"][0]["licence"] = "MIT"
        self.assert_fails("unknown field 'licence'")

    def test_duplicate_name_fails(self):
        self.manifest["dependencies"].append(dict(self.manifest["dependencies"][0]))
        self.assert_fails("duplicate dependency name 'doctest'")

    def test_wrong_schema_fails(self):
        self.manifest["schema"] = 2
        self.assert_fails('"schema": 1')

    def test_missing_manifest_fails(self):
        (self.tmp / "third_party" / "dependencies.json").unlink()
        code, out = self.run_main(check_licences.main, ["--root", str(self.tmp)])
        self.assertEqual(code, 1, out)
        self.assertIn("dependency manifest not found", out)

    def test_missing_policy_is_usage_error(self):
        code, out = self.run_main(
            check_licences.main,
            ["--root", str(self.tmp), "--policy", str(self.tmp / "nope.json")])
        self.assertEqual(code, 2, out)

    def test_github_annotation_names_file_and_line(self):
        self.add("readline", "GPL-3.0-only")
        with mock.patch.dict(os.environ, {"GITHUB_ACTIONS": "true"}):
            code, out = self.check()
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"::error file=third_party/dependencies.json,line=\d+::"
                              r"dependency 'readline'")


if __name__ == "__main__":
    unittest.main()
