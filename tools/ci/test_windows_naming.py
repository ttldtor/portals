"""Unit tests for Windows naming qualification; no compiler is invoked."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

from tools.ci import windows_naming as naming


class WindowsNamingTests(unittest.TestCase):
    def test_help_has_no_work(self):
        result = subprocess.run([sys.executable, naming.__file__, "--help"], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0)
        self.assertIn("--build-dir", result.stdout)

    def test_non_windows_rejected(self):
        with mock.patch.object(naming.os, "name", "posix"), mock.patch.object(sys, "argv", ["tool", "--build-dir", "unused", "--clang-tidy", "unused"]):
            with self.assertRaises(SystemExit) as result:
                naming.main()
            self.assertEqual(result.exception.code, 2)

    def test_bad_control_requires_specific_diagnostic(self):
        for code, message in ((0, "Bad_windows_name readability-identifier-naming"), (1, "tool failure"), (1, "Bad_windows_name compiler error")):
            with self.subTest(code=code, message=message), self.assertRaises(ValueError):
                naming.validate_control(subprocess.CompletedProcess([], code, message, ""), True)
        naming.validate_control(subprocess.CompletedProcess([], 1, "Bad_windows_name [readability-identifier-naming]", ""), True)
        with self.assertRaises(ValueError):
            naming.validate_control(subprocess.CompletedProcess([], 1, "", "error"), False)

    def test_receipt_requires_both_successful_sources(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "receipt.json"
            report = {"selection": {"selected_count": 2}, "translation_units": [{"source": source, "returncode": 0} for source in naming.SOURCES]}
            path.write_text(json.dumps(report))
            naming.validate_receipt(path)
            report["translation_units"].pop()
            path.write_text(json.dumps(report))
            with self.assertRaises(ValueError):
                naming.validate_receipt(path)


if __name__ == "__main__":
    unittest.main()
