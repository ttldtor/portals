# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0
"""Run with python tools/ci/test_build_phases.py; uses no native builds."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True
import build_phases


class BuildPhasesTests(unittest.TestCase):
    def test_categories_and_mixed_harnesses(self):
        def category(kind, *paths):
            return build_phases.classify({"name": "fixture", "type": kind, "sources": [{"path": path} for path in paths]})
        self.assertEqual(category("STATIC_LIBRARY", "src/lib.cpp"), "library")
        self.assertEqual(category("OBJECT_LIBRARY", "tests/header.cpp"), "tests")
        self.assertEqual(category("EXECUTABLE", "examples/a.cpp"), "examples")
        self.assertEqual(category("EXECUTABLE", "docs/examples/a.cpp"), "examples")
        self.assertEqual(category("EXECUTABLE", "tests/browser.cpp", "examples/wasm_gallery/browser.cpp"), "tests")
        self.assertEqual(category("EXECUTABLE", "tests/probe.cpp", "tools/probe/query.cpp"), "tests")
        self.assertEqual(category("EXECUTABLE", "docs/examples/guide_file_dialog.cpp", "tests/support/no_dialogs.cpp"), "examples")
        self.assertEqual(category("EXECUTABLE", "tools/terminal_probe/main.cpp", "tests/support/no_dialogs.cpp"), "tools")
        self.assertEqual(category("EXECUTABLE", "tests/support/no_dialogs.cpp"), "tests")
        self.assertEqual(category("STATIC_LIBRARY", "src/lib.cpp", "tests/support/no_dialogs.cpp"), "library")
        self.assertEqual(category("EXECUTABLE", "tests/no_dialogs.cpp", "tests/support/no_dialogs.cpp"), "tests")
        self.assertEqual(category("EXECUTABLE", "libs/drawing/tests/contracts.cpp"), "tests")
        self.assertEqual(category("EXECUTABLE", "libs/drawing/tests/allocation_failure.cpp"), "tests")
        with self.assertRaises(ValueError):
            category("EXECUTABLE", "libs/drawing/src/unknown.cpp")
        self.assertEqual(category("EXECUTABLE", "tests/package_consumer/a.cpp", "docs/examples/a.cpp"), "tests")
        self.assertEqual(category("EXECUTABLE", "tools/probe.cpp"), "tools")
        with self.assertRaises(ValueError):
            category("EXECUTABLE", "src/unknown.cpp")
        with self.assertRaises(ValueError):
            category("EXECUTABLE", "src/main.cpp", "tests/support/no_dialogs.cpp")
        with self.assertRaises(ValueError):
            category("EXECUTABLE", "examples/main.cpp", "tools/helper.cpp")

    def fixture(self, root):
        reply = root / ".cmake/api/v1/reply"
        reply.mkdir(parents=True)
        (root / "CMakeCache.txt").write_text("CMAKE_CXX_COMPILER:FILEPATH=c++\n", encoding="utf-8")
        index = {"cmake": {"generator": {"name": "Ninja"}, "version": {"string": "3.25"}}, "objects": [{"kind": "codemodel", "version": {"major": 2}, "jsonFile": "model.json"}]}
        model = {"paths": {"build": str(root), "source": str(root)}, "configurations": [{"name": "Debug", "targets": [{"jsonFile": "lib.json"}, {"jsonFile": "test.json"}]}]}
        lib = {"name": "core", "type": "STATIC_LIBRARY", "sources": [{"path": "src/core.cpp"}], "artifacts": [{"path": "libcore.a"}]}
        test = {"name": "test", "type": "EXECUTABLE", "sources": [{"path": str(root / "tests/test.cpp")}], "artifacts": [{"path": "test"}]}
        for name, value in (("index-1.json", index), ("model.json", model), ("lib.json", lib), ("test.json", test)):
            (reply / name).write_text(json.dumps(value), encoding="utf-8")
        return reply

    def test_model_and_unknown_target(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.fixture(root)
            _, _, config, targets = build_phases.load_model(root, None)
            self.assertEqual(config, "Debug")
            self.assertEqual(targets["test"]["category"], "tests")
            args = build_phases.parser().parse_args(["--build-dir", str(root), "--output-dir", str(root / "out"), "--target", "missing"])
            with self.assertRaisesRegex(ValueError, "unknown"):
                build_phases.run(args)
            self.assertFalse((root / "out").exists())

    def test_missing_model_and_wrong_generator(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            with self.assertRaisesRegex(ValueError, "index missing"):
                build_phases.load_model(root, None)
            reply = self.fixture(root)
            index = json.loads((reply / "index-1.json").read_text())
            index["cmake"]["generator"]["name"] = "Unix Makefiles"
            (reply / "index-1.json").write_text(json.dumps(index))
            with self.assertRaisesRegex(ValueError, "unsupported generator"):
                build_phases.load_model(root, None)

    def test_failure_stops_and_persists_receipt(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.fixture(root)
            out = root / "out"
            args = build_phases.parser().parse_args(["--build-dir", str(root), "--output-dir", str(out)])
            with mock.patch.object(build_phases, "all_targets", return_value=({"core", "test"}, [])), mock.patch.object(build_phases.subprocess, "run", return_value=subprocess.CompletedProcess([], 7)) as invoke:
                self.assertEqual(build_phases.run(args), 7)
            self.assertEqual(invoke.call_count, 1)
            receipt = json.loads((out / "receipt.json").read_text())
            self.assertEqual(receipt["phases"][0]["exit_code"], 7)
            self.assertEqual(receipt["phases"][0]["phase"], "library")

    def test_target_filter_and_object_log(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.fixture(root)
            log = root / ".ninja_log"
            log.write_text("# ninja log v5\n", encoding="utf-8")
            def fake_run(command, check):
                with log.open("a", encoding="utf-8") as stream:
                    stream.write("0\t10\t0\tCMakeFiles/test.dir/tests/test.cpp.o\thash\n")
                return subprocess.CompletedProcess(command, 0)
            args = build_phases.parser().parse_args(["--build-dir", str(root), "--output-dir", str(root / "out"), "--target", "test"])
            with mock.patch.object(build_phases.subprocess, "run", side_effect=fake_run) as invoke:
                self.assertEqual(build_phases.run(args), 0)
            self.assertEqual(invoke.call_count, 1)
            receipt = json.loads((root / "out/receipt.json").read_text())
            self.assertEqual(receipt["phases"][2]["compiled_objects"], {"tests": 1})
            self.assertEqual(receipt["all_verification"]["reason"], "explicit target or phase subset")
            self.assertTrue((root / "out/ninja-tests.log").exists())

    def test_help_requires_no_inputs(self):
        result = subprocess.run([sys.executable, str(Path(build_phases.__file__)), "--help"], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0)
        self.assertIn("--build-dir", result.stdout)

    def test_log_versions_and_field_validation(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / ".ninja_log"
            for version in (5, 7):
                path.write_text(f"# ninja log v{version}\n1\t2\t3\toutput.obj\thash\n")
                self.assertEqual(len(build_phases.ninja_entries(path)), 1)
            for contents in ("# ninja log v8\n", "# ninja log v7\n1\tbad\t3\toutput\thash\n", "# ninja log v7\n1\t2\t3\toutput\n"):
                path.write_text(contents)
                with self.assertRaises(ValueError):
                    build_phases.ninja_entries(path)

    def test_preexisting_output_rejected_before_build(self):
        for name in ("receipt.json", "ninja-library.log"):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                self.fixture(root)
                out = root / "out"
                out.mkdir()
                (out / name).write_text("preserve")
                args = build_phases.parser().parse_args(["--build-dir", str(root), "--output-dir", str(out)])
                with mock.patch.object(build_phases, "all_targets", return_value=({"core", "test"}, [])), mock.patch.object(build_phases.subprocess, "run") as invoke:
                    with self.assertRaisesRegex(ValueError, "output already exists"):
                        build_phases.run(args)
                    invoke.assert_not_called()
                self.assertEqual((out / name).read_text(), "preserve")

    def test_phase_filter_and_explicit_outside_target(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.fixture(root)
            arguments = ["--build-dir", str(root), "--output-dir", str(root / "out"), "--phases", "library"]
            args = build_phases.parser().parse_args(arguments)
            with mock.patch.object(build_phases, "all_targets", return_value=({"core", "test"}, [])), mock.patch.object(build_phases.subprocess, "run", return_value=subprocess.CompletedProcess([], 0)) as invoke:
                self.assertEqual(build_phases.run(args), 0)
            self.assertIn("core", invoke.call_args.args[0])
            self.assertNotIn("test", invoke.call_args.args[0])
            args = build_phases.parser().parse_args(arguments + ["--target", "test"])
            with self.assertRaisesRegex(ValueError, "outside requested phases"):
                build_phases.run(args)

    def test_failed_build_preserved_when_log_is_malformed(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.fixture(root)
            log = root / ".ninja_log"
            log.write_text("# ninja log v7\n")
            def fake_run(command, check):
                log.write_text("# ninja log v7\ninvalid\n")
                return subprocess.CompletedProcess(command, 7)
            args = build_phases.parser().parse_args(["--build-dir", str(root), "--output-dir", str(root / "out")])
            with mock.patch.object(build_phases, "all_targets", return_value=({"core", "test"}, [])), mock.patch.object(build_phases.subprocess, "run", side_effect=fake_run):
                self.assertEqual(build_phases.run(args), 7)
            phase = json.loads((root / "out/receipt.json").read_text())["phases"][0]
            self.assertEqual(phase["exit_code"], 7)
            self.assertIn("malformed", phase["diagnostic_error"])
            self.assertTrue((root / "out/ninja-library.log").exists())

    @unittest.skipUnless(shutil.which("ninja"), "Ninja is required for the graph fixture")
    def test_real_ninja_graph_excludes_negative_targets(self):
        with tempfile.TemporaryDirectory(prefix="ninja graph каталог café ") as tmp:
            root = Path(tmp)
            (root / "build.ninja").write_text("rule noop\n  command = echo ignored\nbuild lib$ space.a: noop src.cpp\nbuild CMakeFiles/header_probe.dir/tests/a.cpp.obj: noop tests/a.cpp\nbuild excluded.obj: noop negative.cpp\nbuild all: phony lib$ space.a CMakeFiles/header_probe.dir/tests/a.cpp.obj\n", encoding="utf-8")
            targets = {"core": {"type": "STATIC_LIBRARY", "artifacts": [{"path": "lib space.a"}]}, "header_probe": {"type": "OBJECT_LIBRARY", "artifacts": []}, "negative": {"type": "EXECUTABLE", "artifacts": [{"path": "excluded.obj"}]}}
            eligible, command = build_phases.all_targets(root, "Debug", "Ninja", shutil.which("ninja"), targets)
            self.assertEqual(eligible, {"core", "header_probe"})
            self.assertEqual(command[-3:], ["-t", "graph", "all"])

    def test_graph_node_ids_are_opaque(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            targets = {"included": {"type": "STATIC_LIBRARY", "artifacts": [{"path": "lib space.a"}]}, "excluded": {"type": "EXECUTABLE", "artifacts": [{"path": "excluded.exe"}]}}
            for prefix in ("", "0x"):
                graph = f'digraph ninja {{\n"{prefix}AB123" [label="all"]\n"{prefix}CD456" [label="lib space.a"]\n}}\n'
                result = subprocess.CompletedProcess([], 0, stdout=graph, stderr="")
                with self.subTest(prefix=prefix), mock.patch.object(build_phases.subprocess, "run", return_value=result):
                    selected, _ = build_phases.all_targets(root, "Debug", "Ninja", "ninja", targets)
                    self.assertEqual(selected, {"included"})

    @unittest.skipUnless(shutil.which("ninja") and shutil.which("cmake"), "CMake and Ninja are required for the fixture")
    def test_real_glob_and_custom_all_finalization(self):
        with tempfile.TemporaryDirectory(prefix="cmake glob ") as tmp:
            root = Path(tmp)
            source = root / "source"
            source.mkdir()
            (source / "CMakeLists.txt").write_text('cmake_minimum_required(VERSION 3.20)\nproject(Fixture NONE)\nfile(GLOB entries CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.txt")\nadd_custom_target(core COMMAND "${CMAKE_COMMAND}" -E true)\nadd_custom_target(extra ALL COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_BINARY_DIR}/marker")\n', encoding="utf-8")
            build = root / "build"
            subprocess.run(["cmake", "-S", str(source), "-B", str(build), "-G", "Ninja"], check=True, capture_output=True)
            index = {"cmake": {"generator": {"name": "Ninja"}, "version": {}}}
            model = {"paths": {"source": str(source)}}
            targets = {"core": {"category": "library", "artifacts": []}}
            args = build_phases.parser().parse_args(["--build-dir", str(build), "--output-dir", str(root / "out")])
            with mock.patch.object(build_phases, "load_model", return_value=(index, model, "", targets)), mock.patch.object(build_phases, "all_targets", return_value=({"core"}, [])):
                self.assertEqual(build_phases.run(args), 0)
            receipt = json.loads((root / "out/receipt.json").read_text())
            self.assertTrue((build / "marker").exists())
            self.assertEqual(receipt["phases"][-1]["phase"], "finalize-all")
            self.assertEqual(receipt["all_verification"]["status"], "passed")

    def test_finalization_rejects_remaining_object(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.fixture(root)
            log = root / ".ninja_log"
            log.write_text("# ninja log v7\n")
            def fake_run(command, check):
                if "all" in command:
                    with log.open("a") as stream:
                        stream.write("0\t1\t2\tCMakeFiles/unknown.dir/file.obj\thash\n")
                return subprocess.CompletedProcess(command, 0)
            args = build_phases.parser().parse_args(["--build-dir", str(root), "--output-dir", str(root / "out")])
            with mock.patch.object(build_phases, "all_targets", return_value=({"core", "test"}, [])), mock.patch.object(build_phases.subprocess, "run", side_effect=fake_run):
                self.assertEqual(build_phases.run(args), 1)
            receipt = json.loads((root / "out/receipt.json").read_text())
            self.assertIn("uncategorized compile work", receipt["all_verification"]["reason"])
            self.assertEqual(receipt["phases"][-1]["compiled_objects"], {"unattributed": 1})


if __name__ == "__main__":
    unittest.main()
