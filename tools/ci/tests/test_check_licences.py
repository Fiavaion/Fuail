"""Tests for check_licences.py (PRD D14, NFR-ENG-01)."""

import json
import os
import shutil
import unittest
from unittest import mock

from helpers import FIXTURES, CheckerTest

import check_licences


HASH = "SHA256=" + "ab" * 32


class LicenceTestBase(CheckerTest):
    def setUp(self):
        super().setUp()
        (self.tmp / "third_party").mkdir()
        shutil.copy(FIXTURES / "licences" / "dependencies.json", self.tmp / "third_party")
        shutil.copy(FIXTURES / "licences" / "THIRD_PARTY.md", self.tmp)
        self.manifest = json.loads((FIXTURES / "licences" / "dependencies.json").read_text("utf-8"))
        self.write_cmake(["doctest", "dawn"])

    def source(self, name):
        sources = {d["name"]: d["source"] for d in self.manifest["dependencies"]}
        return sources.get(name, f"https://example.invalid/{name}")

    def declare(self, name):
        return (f"FetchContent_Declare(\n  {name}\n  URL {self.source(name)}/archive/v1.tar.gz\n"
                f"  URL_HASH {HASH}\n)")

    def write_cmake(self, names, path="CMakeLists.txt", extra=""):
        lines = ["cmake_minimum_required(VERSION 3.25)", "include(FetchContent)"]
        lines += [self.declare(n) for n in names]
        self.write(path, "\n".join(lines) + "\n" + extra)

    def write(self, path, text):
        target = self.tmp / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8")

    def add(self, name, license, kind="library", linkage="static", modified=False, declare=True,
            **extra):
        entry = {
            "name": name, "version": "1.0", "source": f"https://example.invalid/{name}",
            "license": license, "kind": kind, "use": "runtime", "linkage": linkage,
            "modified": modified, **extra,
        }
        self.manifest["dependencies"].append(entry)
        with open(self.tmp / "THIRD_PARTY.md", "a", encoding="utf-8") as f:
            f.write(f"| {name} | {license} |\n")
        if declare:
            self.write_cmake([d["name"] for d in self.manifest["dependencies"]
                              if "path" not in d])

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


class LicencePolicyTest(LicenceTestBase):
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
        self.assert_fails("'CC-BY-4.0' is not on the D14 code allowlist",
                          "allowed only for kind asset, dataset, font, model, not 'library'")

    def test_mit_asset_fails(self):
        self.add("icons", "MIT", kind="asset", linkage="none")
        self.assert_fails("'MIT' is not on the D14 asset list (CC0 or CC BY)")

    def test_ofl_asset_fails_with_asset_reason(self):
        self.add("font", "OFL-1.1", kind="asset", linkage="none")
        self.assert_fails("'OFL-1.1' is not on the D14 asset list (CC0 or CC BY)")

    def test_ofl_font_passes(self):
        self.add("noto-sans", "OFL-1.1", kind="font", linkage="none")
        self.assert_passes()

    def test_apache_font_passes(self):
        self.add("roboto", "Apache-2.0", kind="font", linkage="none")
        self.assert_passes()

    def test_gpl_font_fails(self):
        self.add("gpl-font", "GPL-2.0-or-later", kind="font", linkage="none")
        self.assert_fails("GPL and AGPL are copyleft licences denied by D14")

    def test_mpl_asset_fails(self):
        self.add("mpl-asset", "MPL-2.0", kind="asset", linkage="none")
        self.assert_fails("'MPL-2.0' is not on the D14 asset list")

    def test_cc0_asset_passes(self):
        self.add("hdri", "CC0-1.0", kind="asset", linkage="none")
        self.assert_passes()

    def test_mit_dataset_and_apache_model_pass(self):
        self.add("measurements", "MIT", kind="dataset", linkage="none")
        self.add("segmenter", "Apache-2.0", kind="model", linkage="none")
        self.assert_passes()

    def test_mpl_model_fails(self):
        self.add("mpl-model", "MPL-2.0", kind="model", linkage="none")
        self.assert_fails("not on the D23 model-weights list")

    def test_cc_by_nc_asset_fails(self):
        self.add("nc-texture", "CC-BY-NC-4.0", kind="asset", linkage="none")
        self.assert_fails("non-commercial (NC) and no-derivatives (ND)")

    def test_cc_by_nc_dataset_fails(self):
        self.add("nc-body", "CC-BY-NC-4.0", kind="dataset", linkage="none")
        self.assert_fails("non-commercial (NC) and no-derivatives (ND)")

    def test_cc_by_nd_model_fails(self):
        self.add("nd-model", "CC-BY-ND-4.0", kind="model", linkage="none")
        self.assert_fails("no-derivatives")

    def test_unknown_identifier_fails(self):
        self.add("odd", "WTFPL")
        self.assert_fails("'WTFPL' is not on the D14 code allowlist")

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


class BuildRouteTest(LicenceTestBase):
    """Every way code or data can enter the build must go through the manifest."""

    def test_external_project_fails(self):
        self.write_cmake(["doctest", "dawn"],
                         extra="ExternalProject_Add(gplproj URL https://example.org/g.tgz)\n")
        self.assert_fails("CMakeLists.txt:", "ExternalProject_Add(gplproj) is not allowed")

    def test_fetchcontent_populate_download_form_fails(self):
        self.write_cmake(["doctest", "dawn"],
                         extra="FetchContent_Populate(direct URL https://example.org/d.tgz)\n")
        self.assert_fails("FetchContent_Populate(direct ...) with download arguments")

    def test_fetchcontent_populate_declared_form_passes(self):
        self.write_cmake(["doctest", "dawn"], extra="FetchContent_Populate(dawn)\n")
        self.assert_passes()

    def test_cpm_fails(self):
        self.write_cmake(["doctest", "dawn"], extra=(
            'CPMAddPackage("gh:someone/gplthing@1.0")\nCPMFindPackage(NAME other)\n'))
        self.assert_fails("CPMAddPackage(gh:someone/gplthing@1.0) is not allowed",
                          "CPMFindPackage(NAME) is not allowed")

    def test_file_download_fails(self):
        self.write_cmake(["doctest", "dawn"], extra=(
            "file(READ version.txt v)\nfile(DOWNLOAD https://example.org/x.zip x.zip)\n"))
        self.assert_fails("file(DOWNLOAD ...) is not allowed")

    def test_variable_declare_name_fails(self):
        self.write_cmake(["doctest", "dawn"], extra=(
            "set(dep sneaky)\nFetchContent_Declare(${dep} URL https://example.org/s.tgz)\n"))
        self.assert_fails("FetchContent_Declare(${dep}) needs a plain unquoted name")

    def test_quoted_declare_name_fails(self):
        self.write_cmake(["doctest", "dawn"],
                         extra='FetchContent_Declare("quoted" URL https://example.org/q.tgz)\n')
        self.assert_fails('FetchContent_Declare("quoted") needs a plain unquoted name')

    def test_declare_in_included_file_of_any_extension_is_found(self):
        self.write_cmake(["doctest", "dawn"], extra="include(ext/more.txt)\n")
        self.write("ext/more.txt", self.declare("hidden"))
        self.assert_fails("ext/more.txt:1: FetchContent_Declare(hidden) has no entry")

    def test_pinned_declare_in_included_file_passes(self):
        self.write_cmake(["doctest"], extra="include(ext/dawn.txt)\n")
        self.write("ext/dawn.txt", self.declare("dawn"))
        self.assert_passes()

    def test_cmake_in_template_is_scanned(self):
        self.write("cmake/config.cmake.in", self.declare("templated"))
        self.assert_fails("cmake/config.cmake.in:1: FetchContent_Declare(templated) has no entry")

    def test_include_with_variable_path_fails(self):
        self.write_cmake(["doctest", "dawn"],
                         extra="include(${CMAKE_CURRENT_LIST_DIR}/ext/more.cmake)\n")
        self.assert_fails("include(${CMAKE_CURRENT_LIST_DIR}/ext/more.cmake) uses a variable path")

    def test_include_from_manifest_source_dir_passes(self):
        self.write_cmake(["doctest", "dawn"], extra=(
            "include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)\ninclude(CTest)\n"))
        self.assert_passes()

    def test_include_from_unlisted_source_dir_fails(self):
        self.write_cmake(["doctest", "dawn"], extra="include(${other_SOURCE_DIR}/x.cmake)\n")
        self.assert_fails("include(${other_SOURCE_DIR}/x.cmake) uses a variable path")

    def test_include_of_missing_file_fails(self):
        self.write_cmake(["doctest", "dawn"], extra="include(cmake/absent.cmake)\n")
        self.assert_fails("include(cmake/absent.cmake) names a file that is not in the repository")

    def test_gitmodules_fails(self):
        self.write(".gitmodules", '[submodule "x"]\n\tpath = x\n')
        self.assert_fails(".gitmodules: git submodules are not allowed")

    def test_find_package_system_or_manifest_passes(self):
        self.write_cmake(["doctest", "dawn"],
                         extra="find_package(Threads REQUIRED)\nfind_package(doctest CONFIG)\n")
        self.assert_passes()

    def test_find_package_unlisted_fails(self):
        self.write_cmake(["doctest", "dawn"], extra="find_package(Qt6 REQUIRED COMPONENTS Core)\n")
        self.assert_fails("find_package(Qt6) is a system or package-manager dependency not in "
                          "the manifest")

    def test_first_party_subdirectories_pass(self):
        self.write_cmake(["doctest", "dawn"], extra=(
            "add_subdirectory(fuail-core)\nadd_subdirectory(tests)\nadd_subdirectory(tools/gen)\n"))
        self.write("tests/CMakeLists.txt", "add_subdirectory(unit)\n")
        self.assert_passes()

    def test_vendor_subdirectory_fails(self):
        self.write_cmake(["doctest", "dawn"], extra="add_subdirectory(vendor/gplthing)\n")
        self.assert_fails("add_subdirectory(vendor/gplthing) is not a first-party directory")

    def test_tools_root_subdirectory_fails(self):
        self.write_cmake(["doctest", "dawn"], extra="add_subdirectory(tools)\n")
        self.assert_fails("add_subdirectory(tools) is not a first-party directory")

    def test_comments_and_quoted_hash_do_not_confuse_the_parser(self):
        self.write_cmake(["doctest", "dawn"], extra=(
            '#[[ ExternalProject_Add(hidden URL x) ]]\n'
            'target_compile_options(t PRIVATE "-Wno-#warnings") # FetchContent_Declare(x)\n'
            "message([=[ ExternalProject_Add(inbracket) ]=])\n"))
        self.assert_passes()


class DeclarePinTest(LicenceTestBase):
    """A FetchContent_Declare must pin a download from the manifest source."""

    def pin(self, body):
        self.write_cmake(["dawn"], extra=f"FetchContent_Declare(doctest\n{body}\n)\n")

    def test_git_repository_with_commit_passes(self):
        self.pin(f"GIT_REPOSITORY https://GitHub.com/doctest/doctest.git/\nGIT_TAG {'a1' * 20}")
        self.assert_passes()

    def test_url_under_source_with_trailing_slash_and_host_case_passes(self):
        self.manifest["dependencies"][0]["source"] = "https://github.com/doctest/doctest/"
        self.pin(f"URL https://GITHUB.com/doctest/doctest/archive/v2.tgz\nURL_HASH {HASH}")
        self.assert_passes()

    def test_url_outside_source_fails(self):
        self.pin(f"URL https://example.org/doctest.tgz\nURL_HASH {HASH}")
        self.assert_fails("URL https://example.org/doctest.tgz is not under the manifest source")

    def test_url_on_sibling_path_fails(self):
        self.pin(f"URL https://github.com/doctest/doctest-evil/v2.tgz\nURL_HASH {HASH}")
        self.assert_fails("is not under the manifest source https://github.com/doctest/doctest")

    def test_url_with_other_scheme_fails(self):
        self.pin(f"URL http://github.com/doctest/doctest/archive/v2.tgz\nURL_HASH {HASH}")
        self.assert_fails("is not under the manifest source")

    def test_url_without_hash_fails(self):
        self.pin("URL https://github.com/doctest/doctest/archive/v2.tgz")
        self.assert_fails("URL needs URL_HASH SHA256=<64 hex>")

    def test_url_with_md5_hash_fails(self):
        self.pin("URL https://github.com/doctest/doctest/archive/v2.tgz\n"
                 "URL_HASH MD5=0123456789abcdef0123456789abcdef")
        self.assert_fails("URL needs URL_HASH SHA256=<64 hex>")

    def test_git_tag_name_fails(self):
        self.pin("GIT_REPOSITORY https://github.com/doctest/doctest\nGIT_TAG v2.4.12")
        self.assert_fails("GIT_TAG set to a 40-hex commit")

    def test_git_repository_elsewhere_fails(self):
        self.pin(f"GIT_REPOSITORY https://github.com/evil/doctest\nGIT_TAG {'a1' * 20}")
        self.assert_fails("GIT_REPOSITORY https://github.com/evil/doctest is not the manifest "
                          "source")

    def test_no_download_fails(self):
        self.pin("SOURCE_DIR somewhere")
        self.assert_fails("declares no URL or GIT_REPOSITORY")

    def test_url_and_git_together_fails(self):
        self.pin(f"URL https://github.com/doctest/doctest/a.tgz\nURL_HASH {HASH}\n"
                 f"GIT_REPOSITORY https://github.com/doctest/doctest\nGIT_TAG {'a1' * 20}")
        self.assert_fails("sets both URL and GIT_REPOSITORY")

    def test_download_command_fails(self):
        self.pin(f"URL https://github.com/doctest/doctest/a.tgz\nURL_HASH {HASH}\n"
                 "DOWNLOAD_COMMAND curl -o a.tgz https://example.org/a.tgz")
        self.assert_fails("uses DOWNLOAD_COMMAND")


class VendoredPathTest(LicenceTestBase):
    """Directories under third_party/ and assets/ must each belong to one manifest entry."""

    def test_vendored_directory_with_path_entry_passes_without_declare(self):
        (self.tmp / "third_party" / "stb").mkdir()
        self.add("stb", "MIT", path="third_party/stb/", declare=False)
        self.write_cmake(["doctest", "dawn"], extra="add_subdirectory(third_party/stb)\n")
        self.assert_passes()

    def test_unlisted_third_party_directory_fails(self):
        (self.tmp / "third_party" / "gplthing").mkdir()
        self.assert_fails('third_party/gplthing: directory is not the "path" of any entry')

    def test_unlisted_asset_directory_fails(self):
        (self.tmp / "assets" / "fonts").mkdir(parents=True)
        self.assert_fails('assets/fonts: directory is not the "path" of any entry')

    def test_asset_directory_with_path_entry_passes(self):
        (self.tmp / "assets" / "hdri").mkdir(parents=True)
        self.add("hdri", "CC0-1.0", kind="asset", linkage="none", path="assets/hdri",
                 declare=False)
        self.assert_passes()

    def test_directory_shared_by_two_entries_fails(self):
        (self.tmp / "third_party" / "stb").mkdir()
        self.add("stb", "MIT", path="third_party/stb", declare=False)
        self.add("stb-image", "MIT", path="third_party/stb", declare=False)
        self.assert_fails('is the "path" of 2 manifest entries (stb, stb-image)')

    def test_missing_path_fails(self):
        self.add("ghost", "MIT", path="third_party/ghost", declare=False)
        self.assert_fails("dependency 'ghost': path 'third_party/ghost' does not exist")

    def test_path_escaping_repository_fails(self):
        self.add("outside", "MIT", path="../outside", declare=False)
        self.assert_fails("'path' must be a repository-relative directory")


if __name__ == "__main__":
    unittest.main()
