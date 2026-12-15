#!/usr/bin/env python3
# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0
"""Internal generator contract tests: python tests/generate_syntax_catalog.py.
Uses synthetic invalid input trees in the process temporary directory. Runs no
compiler and downloads nothing. Exits0 on pass/help, nonzero on unittest failure.
"""
from pathlib import Path
import importlib.util
import subprocess
import sys
import tempfile
import unittest

GENERATOR = Path(__file__).resolve().parents[1] / 'tools/generate_syntax_catalog.py'


class GeneratorContract(unittest.TestCase):
    def test_help_requires_no_inputs_and_has_no_side_effects(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            result = subprocess.run([sys.executable, '-E', str(GENERATOR), '--help'], cwd=folder,
                                    capture_output=True, text=True, timeout=15)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('--scite-dir', result.stdout)
            self.assertIn('--output', result.stdout)
            self.assertEqual(list(folder.iterdir()), [])

    def test_missing_empty_or_unrelated_scite_does_not_replace_output(self):
        for variant in ('missing', 'empty', 'unrelated', 'empty-required'):
            with self.subTest(variant=variant), tempfile.TemporaryDirectory() as temporary:
                folder = Path(temporary)
                lexilla = folder / 'lexilla'
                (lexilla / 'src').mkdir(parents=True)
                (lexilla / 'src/Lexilla.cxx').write_text('')
                scite = folder / 'scite'
                if variant != 'missing':
                    (scite / 'src').mkdir(parents=True)
                if variant == 'unrelated':
                    (scite / 'src/unrelated.properties').write_text('nothing=true\n')
                if variant == 'empty-required':
                    for name in ('SciTEGlobal.properties', 'cpp.properties', 'python.properties'):
                        (scite / 'src' / name).write_text('')
                output = folder / 'catalogue.inc'
                original = b'previous verified catalogue\n'
                output.write_bytes(original)
                result = subprocess.run([sys.executable, '-E', str(GENERATOR), '--lexilla-dir', str(lexilla),
                                         '--scite-dir', str(scite), '--output', str(output)], cwd=folder,
                                        capture_output=True, text=True, timeout=15)
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertIn('SciTE', result.stderr)
                self.assertEqual(output.read_bytes(), original)

    def test_pinned_numeric_styles_keep_backend_identity_and_reject_ambiguity(self):
        specification = importlib.util.spec_from_file_location('syntax_generator', GENERATOR)
        module = importlib.util.module_from_spec(specification)
        specification.loader.exec_module(module)
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            (folder / 'lexers').mkdir()
            (folder / 'include').mkdir()
            (folder / 'lexers/LexD.cxx').write_text('LexerModule lmD(SCLEX_D, factory, "d");')
            styles = folder / 'include/LexicalStyles.iface'
            styles.write_text('lex D=SCLEX_D SCE_D_\nval SCE_D_WORD=6\nval SCE_D_STRING=10\n')
            self.assertEqual(module.legacy_styles(folder, ['lmD']),
                             [('d', 6, 'word'), ('d', 10, 'string')])
            with styles.open('a') as output:
                output.write('val SCE_D_OTHER=6\n')
            with self.assertRaisesRegex(ValueError, 'Ambiguous'):
                module.legacy_styles(folder, ['lmD'])


if __name__ == '__main__':
    unittest.main()
