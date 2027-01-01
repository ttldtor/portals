"""Regression tests for PR check selection and the required result gate."""

import contextlib
import copy
import io
import json
import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile
import textwrap
import unittest
from unittest.mock import patch

import checks

from checks import (hosted_profiles, parse_changes, profile_outputs,
                    select_mode, select_native_profile, validate_results)


class SelectionTests(unittest.TestCase):
    def test_help_requires_no_git_or_working_inputs(self):
        with patch.object(sys, "argv", ["checks.py", "select", "--help"]), \
                patch.object(checks.subprocess, "check_output") as git, \
                contextlib.redirect_stdout(io.StringIO()) as output:
            with self.assertRaises(SystemExit) as result:
                checks.main()
        self.assertEqual(result.exception.code, 0)
        git.assert_not_called()
        self.assertIn("native_profile", output.getvalue())

    def test_documentation_paths(self):
        for path in ("README.md", "ReleaseNotes.md", "docs/index.md",
                     "docs/ru/styles.md", "docs/images/example.png",
                     "libs/drawing/docs/README.md", "libs/drawing/docs/README.ru.md",
                     "docs/diagrams.css", "docs/DoxygenLayout.xml", "docs/mermaid.json"):
            with self.subTest(path=path):
                self.assertEqual(select_mode([path]), "docs")

    def test_full_for_code_infrastructure_and_unknown_paths(self):
        for path in ("include/portals/ui.hpp", "src/input.cpp", "tests/input.cpp",
                     "examples/hello.cpp", "CMakeLists.txt", "cmake/docs.cmake",
                     ".github/workflows/ci.yml", "tools/docs/check_links.py",
                     "docs/example.cpp", "docs/run.py", "docs/images/run.sh",
                     "docs/measurements/data.json", "new-file", "vendor/README.md",
                     "libs/drawing/docs/example.cpp", "libs/drawing/docs/run.py",
                     "libs/drawing/CMakeLists.txt", "libs/other/docs/README.md"):
            with self.subTest(path=path):
                self.assertEqual(select_mode([path]), "full")

    def test_empty_and_mixed_changes_use_full(self):
        self.assertEqual(select_mode([]), "full")
        self.assertEqual(select_mode(["docs/index.md", "src/input.cpp"]), "full")

    def test_drawing_documentation_does_not_hide_runtime_changes(self):
        self.assertEqual(select_mode(["libs/drawing/docs/README.md", "libs/drawing/src/drawing.cpp"]), "full")
        changes = [{"path": path, "status": "M"} for path in
                   ("tools/ci/checks.py", "tools/ci/test_checks.py", "libs/drawing/docs/README.md")]
        with patch.object(checks, "present_regular", return_value=True):
            self.assertEqual(checks.select_hosted_mode(changes, Path("."), "base", "head", "task/guide"), "tooling")
            self.assertFalse(checks.wasm_required(changes, Path("."), "base", "head", "task/guide"))

    def test_git_diff_handles_deletions_and_both_rename_paths(self):
        script = Path(__file__).with_name("checks.py").resolve()
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment = dict(os.environ, GITHUB_HEAD_REF="")

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, text=True).strip()

            git("init", "-q")
            git("config", "user.name", "CI tests")
            git("config", "user.email", "ci@example.invalid")
            (root / "source.cpp").write_text("example\n")
            (root / "old.md").write_text("old\n")
            git("add", ".")
            git("commit", "-qm", "base")
            base = git("rev-parse", "HEAD")
            (root / "docs").mkdir()
            git("mv", "source.cpp", "docs/example.md")
            git("rm", "old.md")
            git("commit", "-qm", "move and delete")
            output = subprocess.check_output(
                [sys.executable, str(script), "select", "--base", base,
                 "--head", "HEAD"], cwd=root, text=True, env=environment)
            result = json.loads(output)
            self.assertEqual(result["mode"], "full")
            self.assertEqual(set(result["paths"]),
                             {"source.cpp", "old.md", "docs/example.md"})
            base = git("rev-parse", "HEAD")
            git("rm", "docs/example.md")
            (root / "docs").mkdir(exist_ok=True)
            # Exercise Git paths without shell word splitting or API file limits.
            for index in range(350):
                (root / "docs" / f"guide {index}.md").write_text("guide\n")
            git("add", ".")
            git("commit", "-qm", "documentation only")
            environment = dict(os.environ, GITHUB_HEAD_REF="", GITHUB_OUTPUT=str(root / "outputs"),
                               GITHUB_STEP_SUMMARY=str(root / "summary"))
            output = subprocess.check_output(
                [sys.executable, str(script), "select", "--base", base,
                 "--head", "HEAD"], cwd=root, env=environment, text=True)
            result = json.loads(output)
            self.assertEqual(result["mode"], "docs")
            self.assertEqual(len(result["paths"]), 351)
            self.assertEqual((root / "outputs").read_text(),
                             "mode=docs\nnative_profile=full\ntargets=[]\ntests=[]\nctest_regex=\nwasm_required=true\nrelated_profiles=[]\ndocs_required=true\n"
                             + "native_matrix=" + json.dumps(checks.native_matrix("full"), separators=(",", ":")) + "\n")
            self.assertIn("Selected checks: docs", (root / "summary").read_text())
            result = subprocess.run(
                [sys.executable, str(script), "select", "--base", "missing-ref",
                 "--head", "HEAD"], cwd=root, capture_output=True, env=environment)
            self.assertNotEqual(result.returncode, 0)


class NativeProfileTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.profile = hosted_profiles()["file-dialog"]
        for path in [*self.profile["paths"], "tests/sixel.cpp", "docs/index.md", "docs/ru/file-dialog.md"]:
            file = self.root / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text("fixture\n", encoding="utf-8")

    def select(self, *paths, status="M"):
        return select_native_profile([{"path": path, "status": status} for path in paths], self.root)

    def test_gallery_profiles_select_only_the_changed_gallery(self):
        profiles = hosted_profiles()
        loading = profiles["loading-gallery"]["paths"][0]
        effects = profiles["progress-effect-gallery"]["paths"][0]
        for path in (loading, effects, "examples/choices/main.cpp", "tests/combo_box_example.cpp"):
            file = self.root / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text("// fixture\n", encoding="utf-8")
        (self.root / "tests/combo_box_example.cpp").write_text(
            '#include "../examples/choices/main.cpp"\n', encoding="utf-8")
        self.assertEqual(self.select(loading), "loading-gallery")
        self.assertEqual(self.select(effects, "docs/index.md"), "progress-effect-gallery")
        self.assertEqual(self.select(loading, effects), "related")
        self.assertEqual(self.select(loading, effects, "docs/index.md"), "related")
        self.assertTrue(checks.docs_required("full", "related", [loading, effects, "docs/index.md"]))
        for profile, target, count in (("loading-gallery", "portals_loading_gallery", 8),
                                       ("progress-effect-gallery", "portals_progress_effect_gallery", 4)):
            plan = profile_outputs(profile)
            self.assertEqual(plan["targets"], [target])
            self.assertEqual(len(plan["tests"]), count)
            self.assertNotIn("portals_consumer", plan["targets"])
            self.assertEqual(len(checks.native_matrix(profile)["include"]), 2)
            self.assertTrue(all(re.fullmatch(plan["ctest_regex"], name) for name in plan["tests"]))
            self.assertIsNone(re.fullmatch(plan["ctest_regex"], plan["tests"][0] + "-extra"))
        for path in ("examples/gallery/common.hpp", "CMakeLists.txt", "src/input.cpp"):
            file = self.root / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text("// fixture\n", encoding="utf-8")
            self.assertEqual(self.select(loading, path), "full")
        for status in ("A", "D", "R100", "T"):
            self.assertEqual(self.select(loading, status=status), "full")
        # A wrapper for this exact source or an ambiguous bare include remains full.
        wrapper = self.root / "tests/combo_box_example.cpp"
        for directive in ('#include "../examples/loading_gallery/main.cpp"\n',
                          '#include "main.cpp"\n', '#include UNKNOWN\n'):
            wrapper.write_text(directive, encoding="utf-8")
            self.assertEqual(self.select(loading), "full")

    def test_exact_modified_files_and_mixed_documentation(self):
        for path in self.profile["paths"]:
            with self.subTest(path=path):
                self.assertEqual(self.select(path), "related" if path.startswith(("tests/", "docs/")) else "file-dialog")
        self.assertEqual(self.select("src/widgets/ui_file_dialog.cpp", "docs/index.md",
                                     "docs/ru/file-dialog.md"), "file-dialog")
        self.assertEqual(self.select("docs/index.md"), "full")
        self.assertEqual(self.select(), "full")

    def test_existing_sixel_test_has_one_exact_native_suite(self):
        self.assertEqual(self.select("tests/sixel.cpp"), "sixel-tests")
        self.assertEqual(self.select("tests/sixel.cpp", "docs/index.md"), "sixel-tests")
        output = profile_outputs("sixel-tests")
        self.assertEqual(output["tests"], ["portals.sixel"])
        self.assertEqual(set(output["targets"]),
                         {"portals_core", "portals_sixel", "portals_sixel_test"})
        pattern = re.compile(output["ctest_regex"])
        self.assertTrue(pattern.fullmatch("portals.sixel"))
        for name in ("prefix-portals.sixel", "portals.sixel-extra", "portalsxsixel"):
            self.assertIsNone(pattern.fullmatch(name))

    def test_focused_profiles_run_the_in_tree_consumer(self):
        workflow = (Path(__file__).resolve().parents[2] / ".github/workflows/ci.yml").read_text()
        step = workflow.split("- name: Run focused in-tree consumer\n", 1)[1].split("- name:", 1)[0]
        self.assertIn("contains(fromJSON(needs.changes.outputs.targets), 'portals_consumer')", step)
        self.assertIn("run: ./build/${{ matrix.preset }}/examples/consumer/portals_consumer", step)
        self.assertIn("portals_consumer", profile_outputs("file-dialog")["targets"])
        self.assertNotIn("portals_consumer", profile_outputs("sixel-tests")["targets"])

    def test_sixel_shared_added_missing_and_mixed_changes_stay_full(self):
        for status in ("A", "D", "R100", "C100", "T", "U", "", "typo"):
            with self.subTest(status=status):
                self.assertEqual(self.select("tests/sixel.cpp", status=status), "full")
        for path in ("src/render/sixel.cpp", "include/portals/sixel.hpp", "CMakeLists.txt", "tests/unknown.cpp"):
            file = self.root / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text("fixture\n")
            self.assertEqual(self.select("tests/sixel.cpp", path), "full")
        self.assertEqual(self.select("tests/sixel.cpp", "tests/file_dialog.cpp"), "related")
        (self.root / "tests/sixel.cpp").unlink()
        self.assertEqual(self.select("tests/sixel.cpp"), "full")

    def test_shared_and_unknown_paths_require_full_even_when_present(self):
        for path in ("include/portals/file_dialog.hpp", "include/portals/ui_file_dialog.hpp",
                     "src/styles/style.cpp", "CMakeLists.txt", ".github/workflows/ci.yml",
                     "vendor/README.md", "new-file", "src/widgets/ui_file_dialog.cpp.extra",
                     "src/widgets/../widgets/ui_file_dialog.cpp", "docs/run.py"):
            with self.subTest(path=path):
                file = self.root / path
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_text("fixture\n")
                self.assertEqual(self.select("src/widgets/ui_file_dialog.cpp", path), "full")

    def test_added_deleted_renamed_and_missing_files_require_full(self):
        for status in ("A", "D", "R100", "C100", "T", "U", "", "typo"):
            with self.subTest(status=status):
                self.assertEqual(self.select("src/models/file_dialog.cpp", status=status), "full")
        (self.root / "src/models/file_dialog.cpp").unlink()
        self.assertEqual(self.select("src/models/file_dialog.cpp"), "full")
        self.assertEqual(self.select("src/widgets/ui_file_dialog.cpp", "docs/missing.md"), "full")
        self.assertEqual(self.select("src/widgets/ui_file_dialog.cpp", "docs/index.md", status="A"), "full")

    def test_name_status_paths_preserve_bytes_and_malformed_input_fails(self):
        self.assertEqual(parse_changes(b"M\0src/models/file_dialog.cpp\0D\0docs/old name.md\0"),
                         [{"status": "M", "path": "src/models/file_dialog.cpp"},
                          {"status": "D", "path": "docs/old name.md"}])
        self.assertEqual(parse_changes(b""), [])
        for malformed in (b"M\0file", b"M\0", b"M\0file\0D\0"):
            with self.subTest(diff=malformed), self.assertRaises(ValueError):
                parse_changes(malformed)

    def test_regex_matches_only_expected_complete_ctest_names(self):
        output = profile_outputs("file-dialog")
        # CTest uses CMake's regex dialect, which has no noncapturing groups.
        self.assertTrue(output["ctest_regex"].startswith("^("))
        self.assertNotIn("(?", output["ctest_regex"])
        pattern = re.compile(output["ctest_regex"])
        self.assertEqual(set(output["tests"]), set(self.profile["test_targets"]))
        self.assertEqual(set(output["targets"]),
                         set(self.profile["required_targets"]) | set(self.profile["test_targets"].values()))
        for name in output["tests"]:
            self.assertIsNotNone(pattern.fullmatch(name))
            for other in ("prefix-" + name, name + "-oom", name.replace(".", "x")):
                self.assertIsNone(pattern.fullmatch(other))
        with self.assertRaises(ValueError):
            profile_outputs("unqualified")
        self.assertEqual(profile_outputs("full"),
                         {"native_profile": "full", "targets": [], "tests": [], "ctest_regex": ""})

    def test_profile_targets_and_tests_are_registered_in_cmake(self):
        root = Path(__file__).resolve().parents[2]
        cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
        for directory in ("loading_gallery", "progress_effects"):
            cmake += (root / "examples" / directory / "CMakeLists.txt").read_text(encoding="utf-8")
        # Expand the existing literal foreach registrations, not arbitrary CMake.
        expanded = cmake
        for match in re.finditer(r"foreach\((\w+) IN ITEMS ([^)]+)\)(.*?)endforeach\(\)",
                                 cmake, re.DOTALL):
            for value in match[2].split():
                expanded += match[3].replace("${" + match[1] + "}", value)
        for match in re.finditer(r"foreach\((\w+) RANGE (\d+) (\d+)\)(.*?)endforeach\(\)",
                                 cmake, re.DOTALL):
            for value in range(int(match[2]), int(match[3]) + 1):
                expanded += match[4].replace("${" + match[1] + "}", str(value))
        expanded += (root / "examples/consumer/CMakeLists.txt").read_text(encoding="utf-8")
        expanded += (root / "cmake/PortalsSixel.cmake").read_text(encoding="utf-8")
        targets = set(re.findall(r"add_(?:executable|library)\(\s*([A-Za-z0-9_]+)", expanded))
        registrations = dict(re.findall(r"add_test\(NAME\s+([^\s)]+)\s+COMMAND\s+([^\s)]+)", expanded))
        for name, profile in hosted_profiles().items():
            output = profile_outputs(name)
            self.assertTrue(set(output["targets"]) <= targets,
                            f"Missing target registrations: {set(output['targets']) - targets}")
            for test, target in profile["test_targets"].items():
                with self.subTest(profile=name, test=test):
                    self.assertEqual(registrations.get(test), target)

    def test_invalid_profile_registry_fails_closed(self):
        matrix = json.loads(Path(__file__).with_name("check_contracts.json").read_text())
        invalid = [dict(matrix, hosted_profiles={}), dict(matrix, schema=99)]
        for field, value in (("paths", ["../escape.cpp"]), ("paths", ["absolute\\file"]),
                             ("paths", []), ("required_targets", []),
                             ("required_targets", ["bad\nmode=docs"]),
                             ("test_targets", {}), ("test_targets", {"test": "--target"})):
            for name in matrix["hosted_profiles"]:
                item = copy.deepcopy(matrix)
                item["hosted_profiles"][name][field] = value
                invalid.append(item)
        for item in invalid:
            with self.subTest(registry=item), patch.object(Path, "read_text", return_value=json.dumps(item)):
                with self.assertRaises(ValueError):
                    profile_outputs("file-dialog")
                with self.assertRaises(ValueError):
                    validate_results(results("full", naming="success", smoke="success"))

    def test_git_path_cannot_inject_github_output_lines(self):
        # Git permits control characters on POSIX; this fixture also runs on Windows.
        diff = "M\0docs/guide\nnative_profile=file-dialog=spoof.md\0".encode()
        output = self.root / "outputs"
        environment = {"GITHUB_OUTPUT": str(output), "GITHUB_STEP_SUMMARY": "", "GITHUB_HEAD_REF": ""}
        with patch.object(sys, "argv", ["checks.py", "select", "--base", "base", "--head", "head"]), \
                patch.object(checks.subprocess, "check_output", return_value=diff) as git, \
                patch.object(checks.os, "environ", dict(os.environ, **environment)), contextlib.redirect_stdout(io.StringIO()) as stdout:
            checks.main()
        self.assertIn("--name-status", git.call_args.args[0])
        self.assertIn("--no-renames", git.call_args.args[0])
        self.assertIn("-z", git.call_args.args[0])
        self.assertEqual(json.loads(stdout.getvalue())["paths"],
                         ["docs/guide\nnative_profile=file-dialog=spoof.md"])
        self.assertEqual(output.read_text(),
                         "mode=docs\nnative_profile=full\ntargets=[]\ntests=[]\nctest_regex=\nwasm_required=true\nrelated_profiles=[]\ndocs_required=true\n"
                             + "native_matrix=" + json.dumps(checks.native_matrix("full"), separators=(",", ":")) + "\n")

    def test_cli_focus_and_output_escaping_use_complete_git_diff(self):
        script = Path(__file__).with_name("checks.py").resolve()

        def git(*args):
            return subprocess.check_output(["git", *args], cwd=self.root, text=True).strip()

        git("init", "-q")
        git("config", "user.name", "CI tests")
        git("config", "user.email", "ci@example.invalid")
        git("add", ".")
        git("commit", "-qm", "base")
        base = git("rev-parse", "HEAD")
        (self.root / "src/widgets/ui_file_dialog.cpp").write_text("modified\n")
        # More paths than a hosted API page, including workflow-looking content.
        for index in range(351):
            (self.root / "docs" / f"guide {index}.md").write_text("guide\n")
        git("add", ".")
        git("commit", "-qm", "modified UI and added docs")
        environment = dict(os.environ, GITHUB_HEAD_REF="", GITHUB_OUTPUT=str(self.root / "outputs"))

        def select():
            return json.loads(subprocess.check_output(
                [sys.executable, str(script), "select", "--base", base, "--head", "HEAD"],
                cwd=self.root, env=environment, text=True))

        # Additions are deliberately not qualified for a focused profile.
        self.assertEqual(select()["native_profile"], "full")
        base = git("rev-parse", "HEAD")
        for index in range(351):
            (self.root / "docs" / f"guide {index}.md").write_text("modified docs\n")
        (self.root / "src/widgets/ui_file_dialog.cpp").write_text("modified again\n")
        git("add", "-u")
        git("commit", "-qm", "modify UI and 351 docs")
        (self.root / "outputs").write_text("previous=value\n")
        output = select()
        self.assertEqual(output["mode"], "full")
        self.assertEqual(output["native_profile"], "file-dialog")
        self.assertEqual(len(output["paths"]), 352)
        lines = (self.root / "outputs").read_text().splitlines()
        self.assertEqual(lines[0], "previous=value")
        emitted = dict(line.split("=", 1) for line in lines[1:])
        self.assertEqual(json.loads(emitted["tests"]), output["tests"])
        self.assertEqual(json.loads(emitted["targets"]), output["targets"])
        self.assertEqual(emitted["ctest_regex"], output["ctest_regex"])
        self.assertEqual(set(emitted), {"mode", "native_profile", "targets", "tests", "ctest_regex", "wasm_required", "related_profiles", "docs_required", "native_matrix"})
        self.assertEqual(emitted["wasm_required"], "true")
        # A rename into a documentation-looking path must expose its old code path.
        base = git("rev-parse", "HEAD")
        git("mv", "src/widgets/ui_file_dialog.cpp", "docs/output=spoof.md")
        git("commit", "-qm", "rename source")
        output = select()
        self.assertEqual(output["native_profile"], "full")
        self.assertEqual(output["mode"], "full")
        self.assertEqual(set(output["paths"]),
                         {"src/widgets/ui_file_dialog.cpp", "docs/output=spoof.md"})



class FileDialogQualificationPolicyTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.sequence = 0
        root = Path(__file__).resolve().parents[2]
        self.workflow = (root / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        step = self.workflow.split("- name: Set the Windows Debug file-dialog qualification budget\n", 1)[1].split("- name:", 1)[0]
        script = re.search(r"@'\n(.*?)\n[ ]*'@ \| Set-Content", step, re.DOTALL)
        self.assertIsNotNone(script)
        self.policy = self.root / "policy.cmake"
        self.policy.write_text(textwrap.dedent(script.group(1)), encoding="utf-8")

    def configure(self, system="Windows", configuration="Debug", budget="120", source_timeout="30", with_ui=True):
        self.sequence += 1
        source = self.root / f"source-{self.sequence}"
        build = self.root / f"build-{self.sequence}"
        source.mkdir()
        registration = (f'add_test(NAME portals.ui-file-dialog COMMAND "${{CMAKE_COMMAND}}" -E true)\n'
                        f'set_tests_properties(portals.ui-file-dialog PROPERTIES TIMEOUT {source_timeout})\n') if with_ui else ""
        (source / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.24)\nproject(Portals LANGUAGES NONE)\nenable_testing()\n'
            + registration + 'add_test(NAME unrelated COMMAND "${CMAKE_COMMAND}" -E true)\n'
            + 'set_tests_properties(unrelated PROPERTIES TIMEOUT 17)\n', encoding="utf-8")
        args = ["cmake", "-S", str(source), "-B", str(build), "-G", "Ninja",
                f"-DCMAKE_SYSTEM_NAME={system}", f"-DCMAKE_BUILD_TYPE={configuration}"]
        environment = dict(os.environ, FILE_DIALOG_QUALIFICATION_TIMEOUT=budget)
        baseline = subprocess.run(args + ["-DCMAKE_PROJECT_Portals_INCLUDE="], env=environment,
                                  text=True, capture_output=True)
        self.assertEqual(baseline.returncode, 0, baseline.stdout + baseline.stderr)
        before = self.inventory(build)
        result = subprocess.run(args + [f"-DCMAKE_PROJECT_Portals_INCLUDE={self.policy}"], env=environment,
                                text=True, capture_output=True)
        return result, build, before

    def inventory(self, build):
        inventory = json.loads(subprocess.check_output(
            ["ctest", "--test-dir", str(build), "--show-only=json-v1"], text=True))
        return {test["name"]: {value["name"]: value["value"] for value in test["properties"]}
                for test in inventory["tests"]}

    def test_only_complete_ui_test_budget_changes(self):
        result, build, before = self.configure()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        before["portals.ui-file-dialog"]["TIMEOUT"] = 120
        self.assertEqual(self.inventory(build), before)

    def test_wrong_platform_and_configuration_fail_closed(self):
        for system, configuration in (("Linux", "Debug"), ("Windows", "Release")):
            with self.subTest(system=system, configuration=configuration):
                result, _, _ = self.configure(system=system, configuration=configuration)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("requires Windows Debug", result.stdout + result.stderr)

    def test_invalid_budget_and_unexpected_registration_fail_closed(self):
        for budget in ("", "0", "-1", "inf", "120;other"):
            with self.subTest(budget=budget):
                result, _, _ = self.configure(budget=budget)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("must be positive seconds", result.stdout + result.stderr)
        for options in ({"source_timeout": "31"}, {"with_ui": False}):
            with self.subTest(options=options):
                result, _, _ = self.configure(**options)
                self.assertNotEqual(result.returncode, 0)

    def test_workflow_scope_and_release_budget_agree(self):
        root = Path(__file__).resolve().parents[2]
        release = (root / ".github/workflows/release.yml").read_text(encoding="utf-8")
        pattern = r"FILE_DIALOG_QUALIFICATION_TIMEOUT: '([1-9][0-9]*)'"
        self.assertEqual(re.search(pattern, self.workflow).group(1), re.search(pattern, release).group(1))
        for name in ("Set the Windows Debug file-dialog qualification budget", "Verify the effective Windows Debug file-dialog timeout"):
            step = self.workflow.split(f"- name: {name}\n", 1)[1].split("- name:", 1)[0]
            self.assertIn("if: runner.os == 'Windows' && matrix.preset == 'windows-msvc-debug'", step)
        self.assertIn("'-DPORTALS_PACKAGE_TEST_TIMEOUT=1200'", self.workflow)
        self.assertIn("'-DCMAKE_PROJECT_Portals_INCLUDE=' + os.environ['CI_TEST_POLICY']", self.workflow)


def results(mode="docs", changes="success", docs="success",
            naming="skipped", smoke="skipped"):
    return {"changes": {"result": changes, "outputs": {"mode": mode, "native_profile": "none" if mode in {"tooling", "release-metadata"} else "full"}},
            "docs": {"result": docs}, "naming": {"result": naming},
            "smoke": {"result": smoke}}


class RelatedProfileTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.leaves = checks.leaf_profiles()
        self.names = sorted(self.leaves)[:2]
        for name in self.names:
            path = self.root / self.leaves[name]["paths"][0]
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("fixture")
        (self.root / "docs").mkdir(exist_ok=True)
        (self.root / "docs/index.md").write_text("docs")

    def test_union_is_exact_and_excludes_consumer(self):
        changes = [{"status": "M", "path": self.leaves[name]["paths"][0]} for name in self.names]
        self.assertEqual(checks.selected_profiles(changes, self.root), self.names)
        self.assertEqual(select_native_profile(changes, self.root), "related")
        output = profile_outputs("related", self.names)
        self.assertEqual(set(output["tests"]), set().union(*(self.leaves[name]["test_targets"] for name in self.names)))
        self.assertEqual(set(output["targets"]), set().union(*(self.leaves[name]["test_targets"].values() for name in self.names)))
        self.assertNotIn("portals_consumer", output["targets"])
        changes.append({"status": "M", "path": "docs/index.md"})
        self.assertEqual(checks.selected_profiles(changes, self.root), self.names)
        for status in ("A", "D", "R100", "T", ""):
            changes[0]["status"] = status
            self.assertEqual(checks.selected_profiles(changes, self.root), [])

    def test_unknown_include_qualification_falls_back_to_full(self):
        leaf = self.leaves[self.names[0]]["paths"][0]
        header = self.root / "include/shared.hpp"
        header.parent.mkdir(parents=True, exist_ok=True)
        for contents in ('#include SHARED_IMPLEMENTATION\n', '#include "' + Path(leaf).name + '"\n'):
            header.write_text(contents)
            self.assertEqual(select_native_profile([{"status": "M", "path": leaf}], self.root), "full")
            self.assertEqual(select_native_profile([{"status": "M", "path": "include/shared.hpp"}], self.root), "full")
        header.unlink()
        self.assertEqual(select_native_profile([{"status": "M", "path": leaf}], self.root), "related")

    def test_documentation_requirement(self):
        self.assertFalse(checks.docs_required("full", "related", ["tests/input.cpp"]))
        self.assertFalse(checks.docs_required("full", "file-dialog", ["src/models/file_dialog.cpp"]))
        for mode, profile, paths in (("full", "related", ["docs/examples/guide_raster.cpp"]),
                                     ("full", "file-dialog", ["README.md"]),
                                     ("full", "full", ["tests/unknown.cpp"]),
                                     ("docs", "full", ["docs/index.md"]),
                                     ("tooling", "none", ["tools/ci/checks.py"])):
            self.assertTrue(checks.docs_required(mode, profile, paths))

    def test_missing_unsafe_and_shared_paths_fall_back(self):
        path = self.leaves[self.names[0]]["paths"][0]
        for extra in ("tests/support/test_terminal.cpp", "tests/doctest_runner.cpp", "tests/unknown.cpp",
                      "tests/../tests/input.cpp", "CMakeLists.txt", "vendor/other.cpp"):
            self.assertEqual(select_native_profile([{"status": "M", "path": path},
                                                   {"status": "M", "path": extra}], self.root), "full")
        (self.root / path).unlink()
        self.assertEqual(select_native_profile([{"status": "M", "path": path}], self.root), "full")

    def test_shared_guide_sources_require_full(self):
        for path in ("docs/examples/guide_image_viewport.cpp", "docs/examples/guide_raster.cpp"):
            file = self.root / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text("fixture")
            with self.subTest(path=path):
                self.assertEqual(select_native_profile([{"status": "M", "path": path}], self.root), "full")

    def test_symlink_and_multiple_ctest_registrations(self):
        path = self.leaves[self.names[0]]["paths"][0]
        with patch.object(Path, "is_symlink", return_value=True):
            self.assertEqual(select_native_profile([{"status": "M", "path": path}], self.root), "full")
        name = "leaf-portals_diagnostics"
        output = profile_outputs("related", [name])
        self.assertEqual(set(output["tests"]), {"portals.diagnostics", "portals.diagnostics-inflight",
                                                 "portals.diagnostics-snapshot-allocation"})
        self.assertEqual(output["targets"], ["portals_diagnostics"])

    def test_related_gate_rejects_missing_and_forged_outputs(self):
        data = results("full", docs="skipped", naming="success", smoke="success")
        output = profile_outputs("related", self.names)
        data["changes"]["outputs"].update(native_profile="related", docs_required="false",
            related_profiles=json.dumps(self.names), targets=json.dumps(output["targets"]),
            tests=json.dumps(output["tests"]), ctest_regex=output["ctest_regex"])
        validate_results(data)
        for key in ("related_profiles", "targets", "tests", "ctest_regex"):
            item = copy.deepcopy(data)
            del item["changes"]["outputs"][key]
            with self.subTest(key=key), self.assertRaises(ValueError):
                validate_results(item)
        item = copy.deepcopy(data)
        item["changes"]["outputs"]["targets"] = "[]"
        with self.assertRaises(ValueError):
            validate_results(item)
        for job in ("docs", "naming", "smoke"):
            item = copy.deepcopy(data)
            item[job]["result"] = "failure"
            with self.subTest(job=job), self.assertRaises(ValueError):
                validate_results(item)


class GateTests(unittest.TestCase):
    def test_gallery_gate_rejects_tampered_scope_or_matrix(self):
        for profile in ("loading-gallery", "progress-effect-gallery"):
            data = results("full", naming="success", smoke="success")
            plan = profile_outputs(profile)
            data["changes"]["outputs"].update(
                native_profile=profile, targets=json.dumps(plan["targets"]),
                tests=json.dumps(plan["tests"]), ctest_regex=plan["ctest_regex"],
                related_profiles=json.dumps([profile]),
                native_matrix=json.dumps(checks.native_matrix(profile)))
            validate_results(data)
            for key, value in (("targets", "[]"), ("tests", "[]"),
                               ("ctest_regex", ".*"), ("related_profiles", "[]"),
                               ("native_matrix", "{}")):
                changed = copy.deepcopy(data)
                changed["changes"]["outputs"][key] = value
                with self.subTest(profile=profile, key=key), self.assertRaises(ValueError):
                    validate_results(changed)

    def test_successful_modes(self):
        validate_results(results())
        validate_results(results("full", naming="success", smoke="success"))
        validate_results(results("tooling"))
        validate_results(results("release-metadata"))

    def test_profile_required_and_qualified_for_full_mode_only(self):
        for profile in ("full", *hosted_profiles()):
            data = results("full", naming="success", smoke="success")
            data["changes"]["outputs"]["native_profile"] = profile
            if profile in {"windows-terminal", "loading-gallery", "progress-effect-gallery"}:
                plan = profile_outputs(profile)
                data["changes"]["outputs"].update(
                    targets=json.dumps(plan["targets"]), tests=json.dumps(plan["tests"]),
                    ctest_regex=plan["ctest_regex"], related_profiles=json.dumps([profile]),
                    native_matrix=json.dumps(checks.native_matrix(profile)))
            validate_results(data)
        for profile in (None, "", "typo", [], "file-dialog\nmode=docs"):
            data = results("full", naming="success", smoke="success")
            data["changes"]["outputs"]["native_profile"] = profile
            with self.subTest(profile=profile), self.assertRaises(ValueError):
                validate_results(data)
        data = results("full", naming="success", smoke="success")
        del data["changes"]["outputs"]["native_profile"]
        with self.assertRaises(ValueError):
            validate_results(data)
        data = results()
        del data["changes"]["outputs"]["native_profile"]
        validate_results(data)

    def test_focused_profile_still_requires_all_full_mode_jobs(self):
        for job in ("docs", "naming", "smoke"):
            data = results("full", naming="success", smoke="success")
            data["changes"]["outputs"]["native_profile"] = "file-dialog"
            data[job]["result"] = "skipped"
            with self.subTest(job=job), self.assertRaises(ValueError):
                validate_results(data)

    def test_selected_job_must_succeed(self):
        for state in ("failure", "cancelled", "skipped", ""):
            for job in ("docs", "naming", "smoke"):
                with self.subTest(state=state, job=job):
                    data = results("full", naming="success", smoke="success")
                    data[job]["result"] = state
                    with self.assertRaises(ValueError):
                        validate_results(data)

    def test_selection_cannot_fail_or_be_missing(self):
        for data in (results(changes="failure"), results(mode=""), {},
                     results(mode="typo"), results(changes="skipped")):
            with self.subTest(data=data), self.assertRaises(ValueError):
                validate_results(data)

    def test_documentation_failure_blocks_docs_mode(self):
        with self.assertRaises(ValueError):
            validate_results(results(docs="failure"))

    def test_gate_command_exits_nonzero_on_failure(self):
        script = Path(__file__).with_name("checks.py")
        environment = dict(os.environ, CI_NEEDS=json.dumps(results(docs="skipped")))
        result = subprocess.run([sys.executable, str(script), "gate"],
                                env=environment, capture_output=True)
        self.assertNotEqual(result.returncode, 0)

    def test_lightweight_gate_runs_release_fixtures_only_after_validation(self):
        for mode in ("tooling", "release-metadata", "docs", "full"):
            data = results(mode, naming="success", smoke="success")
            with self.subTest(mode=mode), patch.dict(os.environ, {"CI_NEEDS": json.dumps(data)}), \
                    patch.object(sys, "argv", ["checks.py", "gate"]), \
                    patch.object(checks.subprocess, "run") as invoke, contextlib.redirect_stdout(io.StringIO()):
                checks.main()
            expected = ["release_metadata.py", "release_publish.py", "release_start.py"] if mode in {"tooling", "release-metadata"} else []
            python_calls = [call for call in invoke.call_args_list if call.args[0][0] == sys.executable]
            self.assertEqual([Path(call.args[0][1]).name for call in python_calls], expected)
            self.assertTrue(all(call.kwargs["check"] for call in invoke.call_args_list))
            bundle_calls = [call for call in invoke.call_args_list if call.args[0][0] == "cmake"]
            self.assertEqual(len(bundle_calls), int(mode == "tooling"))
            if bundle_calls:
                self.assertTrue(bundle_calls[0].args[0][-1].endswith("bundle_script_test.cmake"))
                self.assertEqual(bundle_calls[0].kwargs["env"]["CMAKE_GENERATOR"], "Ninja")
                self.assertNotIn("\\", bundle_calls[0].args[0][1])
                self.assertNotIn("\\", bundle_calls[0].args[0][2])
                self.assertFalse(Path(bundle_calls[0].kwargs["env"]["TMPDIR"]).exists())
        for mode in ("tooling", "release-metadata"):
            for job in ("docs", "naming", "smoke"):
                data = results(mode)
                data[job]["result"] = "failure"
                with self.subTest(mode=mode, job=job), self.assertRaises(ValueError):
                    validate_results(data)
            data = results(mode)
            data["changes"]["outputs"]["native_profile"] = "full"
            with self.assertRaises(ValueError):
                validate_results(data)
            with patch.dict(os.environ, {"CI_NEEDS": json.dumps(results(mode))}), \
                    patch.object(sys, "argv", ["checks.py", "gate"]), \
                    patch.object(checks.subprocess, "run", side_effect=subprocess.CalledProcessError(1, "fixture")), \
                    self.assertRaises(subprocess.CalledProcessError):
                checks.main()


class HostedLightweightTests(unittest.TestCase):
    def test_only_named_bootstrap_additions_are_lightweight(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            for path in ("tools/release/qualification.py", "tools/ci/test_release_qualification.py",
                         "tools/release/msvc_debug_consumer.cmake",
                         "tools/ci/new_policy.py", "tools/package/bundle.cmake", "docs/guide.md"):
                file = root / path
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_text("fixture")
            def choose(path, status):
                return checks.select_hosted_mode([{"path": path, "status": status}], root, "base", "head", "")
            for path in checks.tooling_additions():
                self.assertEqual(choose(path, "A"), "tooling")
                self.assertEqual(choose(path, "M"), "tooling")
                for status in ("D", "T", "R100"):
                    self.assertEqual(choose(path, status), "full")
            self.assertEqual(choose("tools/ci/new_policy.py", "A"), "full")
            self.assertEqual(choose("tools/package/bundle.cmake", "A"), "full")
            self.assertEqual(choose("tools/package/bundle.cmake", "M"), "tooling")
            changes = [{"path": "tools/release/qualification.py", "status": "A"},
                       {"path": "docs/guide.md", "status": "A"}]
            self.assertEqual(checks.select_hosted_mode(changes, root, "base", "head", ""), "full")
            with patch.object(Path, "is_symlink", return_value=True):
                self.assertEqual(choose("tools/release/qualification.py", "A"), "full")

    def test_exact_repair_profile_and_prepared_verifier_paths_preserve_full_fallback(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            paths = ["tools/release/msvc_debug_consumer.cmake", "tools/package/verify_prepared.cmake",
                     "tools/release/unreviewed.cmake", "src/runtime.cpp", "CMakeLists.txt", "docs/releasing.md"]
            for path in paths:
                file = root / path; file.parent.mkdir(parents=True, exist_ok=True); file.write_text("fixture")
            def choose(changes):
                return checks.select_hosted_mode(changes, root, "base", "head", "")
            profile = {"path": paths[0], "status": "A"}
            verifier = {"path": paths[1], "status": "M"}
            self.assertEqual(choose([profile, verifier]), "tooling")
            self.assertEqual(choose([profile, {"path": paths[5], "status": "M"}]), "tooling")
            for path in paths[2:5]:
                self.assertEqual(choose([profile, {"path": path, "status": "M"}]), "full")
            for status in ("A", "D", "T", "R100"):
                self.assertEqual(choose([{"path": paths[1], "status": status}]), "full")
            for status in ("D", "T", "R100"):
                self.assertEqual(choose([{"path": paths[0], "status": status}]), "full")
            (root / paths[0]).unlink()
            self.assertEqual(choose([profile]), "full")

    def test_wasm_skip_is_exact_release_tooling_and_self_change_stays_required(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            paths = ["tools/release/msvc_debug_consumer.cmake", "tools/package/verify_prepared.cmake",
                     "tools/ci/checks.py", "tools/ci/check_contracts.json", ".github/workflows/release.yml",
                     ".github/workflows/wasm.yml", "src/runtime.cpp", "CMakeLists.txt", "examples/wasm_gallery/main.cpp",
                     "tools/release/unknown.py", "docs/releasing.md"]
            for path in paths:
                file = root / path; file.parent.mkdir(parents=True, exist_ok=True); file.write_text("fixture")
            release = [{"path": path, "status": "A" if path == paths[0] else "M"} for path in paths[:5]]
            def required(changes):
                return checks.wasm_required(changes, root, "base", "head", "")
            self.assertFalse(required(release))
            self.assertFalse(required(release + [{"path": paths[-1], "status": "M"}]))
            for path in paths[5:-1]:
                self.assertTrue(required(release + [{"path": path, "status": "M"}]), path)
            for status in ("D", "T", "R100"):
                self.assertTrue(required([{"path": paths[0], "status": status}]))
            self.assertTrue(required([]))
            (root / paths[0]).unlink()
            self.assertTrue(required(release))

    def test_wasm_workflow_only_explicit_false_can_skip_pr_and_full_matrix_stays(self):
        workflow = (Path(__file__).resolve().parents[2] / ".github/workflows/wasm.yml").read_text()
        self.assertIn("needs.selection.result != 'success'", workflow)
        self.assertIn("needs.selection.outputs.wasm_required != 'false'", workflow)
        self.assertIn("github.event_name != 'pull_request'", workflow)
        self.assertIn("inputs.full_matrix && '[\"debug\",\"release\"]'", workflow)
        # Truth table for the exact documented fail-closed guard.
        for event in ("pull_request", "workflow_call", "workflow_dispatch"):
            for result in ("success", "failure", "skipped", ""):
                for predicate in ("false", "true", "", None):
                    run = event != "pull_request" or result != "success" or predicate != "false"
                    skip = event == "pull_request" and result == "success" and predicate == "false"
                    self.assertEqual(run, not skip)

    def test_select_uses_github_head_ref_default(self):
        branch = "task/PRTLS-416-BUILD-prepare-release-v0.8.0"
        environment = {"GITHUB_HEAD_REF": branch, "GITHUB_OUTPUT": "", "GITHUB_STEP_SUMMARY": ""}
        with patch.dict(os.environ, environment), patch.object(sys, "argv", ["checks.py", "select", "--base", "base", "--head", "head"]), \
                patch.object(checks.subprocess, "check_output", return_value=b"M\0CMakeLists.txt\0"), \
                patch.object(checks, "select_hosted_mode", return_value="full") as select, \
                contextlib.redirect_stdout(io.StringIO()):
            checks.main()
        self.assertEqual(select.call_args.args[-1], branch)

    def test_tooling_allowlist_and_fail_closed_status(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path = "tools/ci/checks.py"
            (root / "tools/ci").mkdir(parents=True)
            (root / path).write_text("fixture")
            (root / "docs").mkdir()
            (root / "docs/index.md").write_text("fixture")
            def choose(changes):
                return checks.select_hosted_mode(changes, root, "base", "head", "")
            self.assertEqual(choose([{"path": path, "status": "M"}]), "tooling")
            self.assertEqual(choose([{"path": path, "status": "M"}, {"path": "docs/index.md", "status": "M"}]), "tooling")
            self.assertEqual(choose([{"path": path, "status": "M"}, {"path": "docs/index.md", "status": "A"}]), "full")
            self.assertEqual(choose([{"path": "docs/index.md", "status": "M"}]), "docs")
            with patch.object(Path, "is_symlink", return_value=True):
                self.assertEqual(choose([{"path": path, "status": "M"}]), "full")
            for status in ("A", "D", "T", "R100"):
                self.assertEqual(choose([{"path": path, "status": status}]), "full")
            self.assertEqual(choose([{"path": path, "status": "M"}, {"path": ".github/workflows/ci.yml", "status": "M"}]), "full")
            (root / path).unlink()
            self.assertEqual(choose([{"path": path, "status": "M"}]), "full")
            self.assertEqual(profile_outputs("none"), {"native_profile": "none", "targets": [], "tests": [], "ctest_regex": ""})
            self.assertEqual(select_mode([path]), "full")

    def test_release_preparation_requires_exact_official_commit(self):
        release_dir = Path(__file__).resolve().parents[1] / "release"
        sys.path.insert(0, str(release_dir))
        try:
            import start
        finally:
            sys.path.pop(0)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, text=True).strip()
            git("init", "-q")
            git("config", "user.name", "CI tests")
            git("config", "user.email", "ci@example.invalid")
            cmake = "project(Portals VERSION 0.2.0 LANGUAGES CXX)\n"
            notes = "# Release notes\n\n## v0.2.0 (Unreleased)\n\n- Release content.\n\n## v0.1.0 (2026-01-01)\n\nOld body.\n"
            (root / "CMakeLists.txt").write_text(cmake)
            (root / "ReleaseNotes.md").write_text(notes)
            git("add", ".")
            git("commit", "-qm", "base")
            base = git("rev-parse", "HEAD")
            for name, content in start.prepare_files(cmake, notes, "v0.3.0", "2026-10-10").items():
                (root / name).write_text(content)
            git("add", ".")
            git("commit", "-qm", "[PRTLS-419][BUILD] Prepare release v0.3.0")
            head = git("rev-parse", "HEAD")
            branch = "task/PRTLS-419-BUILD-prepare-release-v0.3.0"
            changes = [{"status": "M", "path": name} for name in ("CMakeLists.txt", "ReleaseNotes.md")]
            self.assertEqual(checks.select_hosted_mode(changes, root, base, head, branch), "release-metadata")
            self.assertEqual(checks.select_hosted_mode(changes, root, base, head, ""), "full")
            self.assertEqual(checks.select_hosted_mode(changes, root, base, head, branch + "wrong"), "full")
            self.assertEqual(checks.select_hosted_mode(changes + [{"status": "M", "path": "docs/index.md"}], root, base, head, branch), "full")
            self.assertEqual(checks.select_hosted_mode(changes, root, head, head, branch), "full")
            for status in ("A", "D", "T"):
                self.assertEqual(checks.select_hosted_mode([{"status": status, "path": "CMakeLists.txt"}], root, base, head, branch), "full")
            git("commit", "--amend", "-qm", "wrong title")
            self.assertEqual(checks.select_hosted_mode(changes, root, base, "HEAD", branch), "full")
            (root / "ReleaseNotes.md").write_text((root / "ReleaseNotes.md").read_text() + "changed body\n")
            git("add", "ReleaseNotes.md")
            git("commit", "--amend", "-qm", "[PRTLS-419][BUILD] Prepare release v0.3.0")
            self.assertEqual(checks.select_hosted_mode(changes, root, base, "HEAD", branch), "full")


if __name__ == "__main__":
    unittest.main()
