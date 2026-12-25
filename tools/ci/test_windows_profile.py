"""Fail-closed Windows-only selection and hosted workflow contracts; no compilers."""

import copy
import json
from pathlib import Path
import tempfile
import unittest

from tools.ci import checks


class WindowsProfileTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.paths = ["src/terminal/windows.cpp", "tests/terminal_windows.cpp"]
        for path in self.paths + ["ReleaseNotes.md", "src/input.cpp", "tests/sixel.cpp",
                                  "include/portals/terminal.hpp", "CMakeLists.txt"]:
            file = self.root / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text("// fixture\n")

    def changes(self, paths=None, status="M"):
        return [{"path": path, "status": status} for path in (self.paths if paths is None else paths)]

    def test_historical_pr231_scope_and_test_only_changes(self):
        for paths in (self.paths, self.paths + ["ReleaseNotes.md"], self.paths[:1], self.paths[1:]):
            with self.subTest(paths=paths):
                changes = self.changes(paths)
                self.assertEqual(checks.select_native_profile(changes, self.root), "windows-terminal")
                self.assertFalse(checks.wasm_required(changes, self.root, "base", "head", ""))
        plan = checks.profile_outputs("windows-terminal")
        self.assertEqual(plan["targets"], ["portals_core", "portals_terminal_windows"])
        self.assertEqual(plan["tests"], ["portals.terminal.windows", "portals.terminal.windows.raster-probe"])
        self.assertEqual([item["os"] for item in checks.native_matrix("windows-terminal")["include"]], ["windows-2022"])

    def test_common_mixed_unknown_statuses_and_missing_sources_fall_back(self):
        for extra in ("src/input.cpp", "tests/sixel.cpp", "include/portals/terminal.hpp", "CMakeLists.txt", "unknown.cpp"):
            changes = self.changes(self.paths + [extra])
            with self.subTest(extra=extra):
                self.assertEqual(checks.select_native_profile(changes, self.root), "full")
                self.assertTrue(checks.wasm_required(changes, self.root, "base", "head", ""))
        for status in ("A", "D", "R100", "T", "?"):
            self.assertEqual(checks.select_native_profile(self.changes(status=status), self.root), "full")
        (self.root / self.paths[0]).unlink()
        self.assertEqual(checks.select_native_profile(self.changes(), self.root), "full")
        self.assertEqual(len(checks.native_matrix("full")["include"]), 2)

    def test_windows_gate_requires_exact_scope_and_successful_smoke(self):
        profile = "windows-terminal"
        plan = checks.profile_outputs(profile)
        outputs = {"mode": "full", "native_profile": profile, "docs_required": "false",
                   "targets": json.dumps(plan["targets"]), "tests": json.dumps(plan["tests"]),
                   "ctest_regex": plan["ctest_regex"], "related_profiles": json.dumps([profile]),
                   "native_matrix": json.dumps(checks.native_matrix(profile))}
        needs = {"changes": {"result": "success", "outputs": outputs},
                 "docs": {"result": "skipped"}, "naming": {"result": "skipped"},
                 "smoke": {"result": "success"}}
        checks.validate_results(needs)
        for key in ("targets", "tests", "ctest_regex", "related_profiles", "native_matrix"):
            bad = copy.deepcopy(needs)
            del bad["changes"]["outputs"][key]
            with self.subTest(key=key), self.assertRaises(ValueError):
                checks.validate_results(bad)
        for state in ("skipped", "failure", "cancelled"):
            bad = copy.deepcopy(needs)
            bad["smoke"]["result"] = state
            with self.assertRaises(ValueError):
                checks.validate_results(bad)

    def test_windows_naming_is_mandatory_in_windows_smoke_and_retained(self):
        workflow = (Path(__file__).resolve().parents[2] / ".github/workflows/ci.yml").read_text()
        step = workflow.split("- name: Check Windows terminal names with the Windows toolchain\n", 1)[1].split("- name:", 1)[0]
        self.assertIn("runner.os == 'Windows'", step)
        self.assertIn("native_profile == 'full'", step)
        self.assertIn("native_profile == 'windows-terminal'", step)
        self.assertIn("tools/ci/windows_naming.py", step)
        self.assertNotIn("continue-on-error", step)
        self.assertIn("matrix: ${{ fromJSON(needs.changes.outputs.native_matrix) }}", workflow)
        self.assertIn("build/**/windows-naming/**", workflow)


if __name__ == "__main__":
    unittest.main()
