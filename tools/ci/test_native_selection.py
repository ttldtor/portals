"""Configured-plan policy regressions; no native compilation or execution."""
import copy
import json
from pathlib import Path
import tempfile
import subprocess
import sys
import textwrap
import unittest
from unittest.mock import patch
from tools.ci.native_selection import verify_selection, verify_registry


class ConfiguredSelectionTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.source = Path(temporary.name).resolve()
        self.build = self.source / "build"
        self.reply = self.build / ".cmake/api/v1/reply"
        self.reply.mkdir(parents=True)
        self.registry = {"leaf": {"paths": ["tests/leaf.cpp"], "required_targets": [],
                                  "test_targets": {"portals.leaf": "leaf"}}}
        self.selection = {"related_profiles": ["leaf"], "targets": ["leaf"], "tests": ["portals.leaf"]}
        self.inventory = {"tests": [{"name": "portals.leaf", "command": [str(self.build / "leaf")]}]}
        self.target = {"name": "leaf", "id": "leaf-id", "type": "EXECUTABLE",
                       "sources": [{"path": "tests/leaf.cpp"}], "artifacts": [{"path": "leaf"}]}
        self.write("index-test.json", {"objects": [{"kind": "codemodel", "version": {"major": 2}, "jsonFile": "model.json"}]})
        self.model = {"paths": {"source": str(self.source), "build": str(self.build)},
                      "configurations": [{"targets": [{"jsonFile": "leaf.json"}]}]}
        self.write("model.json", self.model)
        self.write("leaf.json", self.target)

    def write(self, name, value):
        (self.reply / name).write_text(json.dumps(value), encoding="utf-8")

    def verify(self, **options):
        return verify_selection(self.build, self.selection, self.inventory, self.source,
                                registry=self.registry, **options)

    def test_exact_plan_and_missing_executable_before_build(self):
        self.assertEqual(self.verify()["targets"], ["leaf"])
        self.inventory["tests"][0].pop("command")
        self.assertFalse(self.verify(require_executables=False)["executable_commands_verified"])
        with self.assertRaisesRegex(ValueError, "executable does not match"):
            self.verify()

    def test_incomplete_plan_or_missing_registration_fails_closed(self):
        for field in ("targets", "tests", "related_profiles"):
            original = self.selection[field]
            self.selection[field] = []
            with self.subTest(field=field), self.assertRaises(ValueError):
                self.verify()
            self.selection[field] = original
        self.inventory["tests"] = []
        with self.assertRaisesRegex(ValueError, "registration missing"):
            self.verify()

    def test_explicit_relative_include_resolves_its_owner(self):
        leaf = self.source / "tests/leaf.cpp"
        leaf.parent.mkdir(exist_ok=True)
        leaf.write_text("// fixture\n", encoding="utf-8")
        other = self.source / "examples/other/leaf.cpp"
        other.parent.mkdir(parents=True)
        other.write_text("// fixture\n", encoding="utf-8")
        wrapper = self.source / "tests/wrapper.cpp"
        wrapper.write_text('#include "../examples/other/leaf.cpp"\n', encoding="utf-8")
        self.assertEqual(self.verify()["targets"], ["leaf"])
        wrapper.write_text('#include "./leaf.cpp"\n', encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "included by another translation unit"):
            self.verify()

    def test_command_and_fixture_cannot_broaden_execution(self):
        self.inventory["tests"][0]["command"] = [str(self.build / "other")]
        with self.assertRaisesRegex(ValueError, "executable does not match"):
            self.verify()
        self.inventory["tests"][0]["command"] = [str(self.build / "leaf")]
        for prop in [{"name": "FIXTURES_REQUIRED", "value": ["sdk"]}, {"name": "DEPENDS", "value": ["unrelated"]}]:
            self.inventory["tests"][0]["properties"] = [prop]
            with self.subTest(prop=prop), self.assertRaisesRegex(ValueError, "dependency/fixture"):
                self.verify()

    def test_union_cannot_hide_a_missing_source_owner(self):
        other = copy.deepcopy(self.target)
        other.update(name="other", id="other-id", artifacts=[{"path": "other"}])
        self.model["configurations"][0]["targets"].append({"jsonFile": "other.json"})
        self.write("model.json", self.model)
        self.write("other.json", other)
        self.registry["other"] = {"paths": ["tests/other.cpp"], "required_targets": [], "test_targets": {"portals.other": "other"}}
        self.selection = {"related_profiles": ["leaf", "other"], "targets": ["leaf", "other"], "tests": ["portals.leaf", "portals.other"]}
        self.inventory["tests"].append({"name": "portals.other", "command": [str(self.build / "other")]})
        with self.assertRaisesRegex(ValueError, "unselected target owners"):
            self.verify()

    def test_configuration_identity_is_required(self):
        self.model["paths"]["source"] = str(self.source / "wrong")
        self.write("model.json", self.model)
        with self.assertRaisesRegex(ValueError, "identity mismatch"):
            self.verify()
        (self.reply / "index-test.json").unlink()
        with self.assertRaisesRegex(ValueError, "reply missing"):
            self.verify()

    def test_included_cpp_and_unknown_macro_include_reject_leaf_qualification(self):
        path = self.source / "tests/wrapper.cpp"
        path.parent.mkdir()
        path.write_text('#include "leaf.cpp"\n', encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "included by another"):
            self.verify()
        path.write_text('#include SHARED_IMPLEMENTATION\n', encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "Macro include"):
            self.verify()

    def test_workflow_imports_from_runner_temporary_script(self):
        repository = Path(__file__).resolve().parents[2]
        workflow = (repository / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        for name in ("Verify the configured native plan", "Test selected contracts or complete suite"):
            step = workflow.split(f"- name: {name}\n", 1)[1].split("- name:", 1)[0]
            script = textwrap.dedent(step.split("        run: |\n", 1)[1])
            prefix = script.split("preset = ", 1)[0]
            temporary_script = self.source / "runner-temporary.py"
            temporary_script.write_text(prefix, encoding="utf-8")
            result = subprocess.run([sys.executable, "-I", str(temporary_script)], cwd=repository,
                                    capture_output=True, text=True)
            with self.subTest(step=name):
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_windows_registry_is_required_only_on_windows(self):
        registry = dict(self.registry, **{"windows-terminal": {
            "paths": ["tests/windows.cpp"], "required_targets": ["windows-only"],
            "test_targets": {"portals.windows": "windows-only"}}})
        with patch('tools.ci.native_selection.hosted_profiles', return_value=registry), \
                patch('tools.ci.native_selection.leaf_profiles', return_value={}):
            with patch('tools.ci.native_selection.sys.platform', 'linux'):
                self.assertEqual(verify_registry(self.build, self.inventory, self.source)['profiles_verified'], 1)
            with patch('tools.ci.native_selection.sys.platform', 'win32'):
                with self.assertRaisesRegex(ValueError, 'windows-terminal'):
                    verify_registry(self.build, self.inventory, self.source)

    def test_full_registry_continues_when_standalone_qualification_is_unproven(self):
        path = self.source / "tests/wrapper.cpp"
        path.parent.mkdir()
        for contents in ('#include SHARED_IMPLEMENTATION\n', '#include "leaf.cpp"\n'):
            path.write_text(contents, encoding="utf-8")
            with patch('tools.ci.native_selection.hosted_profiles', return_value=self.registry), \
                    patch('tools.ci.native_selection.leaf_profiles', return_value={}):
                result = verify_registry(self.build, self.inventory, self.source)
            self.assertEqual(result['profiles_verified'], 1)
            self.assertTrue(result['standalone_qualification_notes'])
