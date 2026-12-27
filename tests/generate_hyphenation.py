"""Regression checks for the maintained static hyphenation-data generator.

Run: python tests/generate_hyphenation.py. Temporary outputs are removed by unittest
fixtures. No network, TeX, compiler or build tree is used; failure returns nonzero.
"""

import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
GENERATOR = ROOT / "tools/generate_hyphenation.py"
spec = importlib.util.spec_from_file_location("portals_generate_hyphenation", GENERATOR)
generator = importlib.util.module_from_spec(spec)
spec.loader.exec_module(generator)


def run_tool(folder, *arguments):
    return subprocess.run([sys.executable, "-B", str(GENERATOR), *map(str, arguments)], cwd=folder,
                          capture_output=True, text=True, encoding="utf-8", timeout=15)


class HyphenationGeneratorTests(unittest.TestCase):
    def test_help_has_no_inputs_or_side_effects_in_both_languages(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            for flag in ("--help", "-h", "--help-ru"):
                result = run_tool(folder, "--source-dir", folder / "absent", flag)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("--source-dir", result.stdout)
                self.assertIn("--output-dir", result.stdout)
                self.assertIn("--check", result.stdout)
                self.assertFalse(list(folder.iterdir()))

    def test_checked_in_representation_is_reproducible_without_network(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            output = folder / "generated"
            result = run_tool(folder, "--output-dir", output)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual({path.name for path in output.iterdir()}, {"en_us.inc", "ru.inc", "manifest.json"})
            for path in output.iterdir():
                self.assertEqual(path.read_bytes(), (ROOT / "vendor/hyphenation/generated" / path.name).read_bytes())
            first = {path.name: path.read_bytes() for path in output.iterdir()}
            checked = run_tool(folder, "--output-dir", output, "--check")
            self.assertEqual(checked.returncode, 0, checked.stderr)
            self.assertEqual(first, {path.name: path.read_bytes() for path in output.iterdir()})
            (output / "ru.inc").write_text("corrupt\n", encoding="utf-8")
            rejected = run_tool(folder, "--output-dir", output, "--check")
            self.assertEqual(rejected.returncode, 1)
            self.assertIn("differs", rejected.stderr)
            self.assertEqual((output / "ru.inc").read_text(encoding="utf-8"), "corrupt\n")

    def test_nonpinned_inputs_fail_before_creating_outputs(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            source = folder / "source"
            source.mkdir()
            (source / "hyph-en-us.tex").write_text(r"\patterns{a1b}", encoding="utf-8")
            output = folder / "generated"
            rejected = run_tool(folder, "--source-dir", source, "--output-dir", output)
            self.assertEqual(rejected.returncode, 1)
            self.assertIn("pinned upstream", rejected.stderr)
            self.assertFalse(output.exists())

    def test_exception_representation_overrides_ordinary_and_forbidden_breaks(self):
        parsed = generator.parse_patterns(r"\patterns{a1b ab2c 8-7} \hyphenation{ab-c cab}", "abc")
        self.assertIn((1, 2), parsed)
        self.assertEqual(parsed[(0, 1, 2, 3, 0)], [10, 10, 10, 11, 10, 10])
        self.assertEqual(parsed[(0, 3, 1, 2, 0)], [10] * 6)
        self.assertEqual(len(parsed), 4)
        with self.assertRaises(ValueError):
            generator.parse_patterns(r"\input{other}", "abc")


if __name__ == "__main__":
    unittest.main()
