#!/usr/bin/env python3
# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0
"""Internal generator contract tests: python tests/generate_syntax_catalog.py.
Uses synthetic invalid input trees in the process temporary directory. Runs no
compiler and downloads nothing. Exits0 on pass/help, nonzero on unittest failure.
"""
from pathlib import Path
import importlib.util
import json
import re
import subprocess
import sys
import tempfile
import unittest

GENERATOR = Path(__file__).resolve().parents[1] / 'tools/generate_syntax_catalog.py'
REQUIRED_LEXER_NAMES = ('cpp', 'lisp', 'bash', 'hypertext', 'null', 'caml', 'props', 'phpscript',
                        'ruby', 'vb', 'python', 'pascal', 'makefile', 'SML', 'cil', 'forth', 'd', 'tex', 'dart', 'julia', 'zig', 'nix', 'gdscript', 'tcmd', 'gui4cli', 'abl', 'raku', 'tads3', 'stata', 'fcST', 'PL/M', 'clarion', 'powerbasic')
BASE_CPP_PROPERTIES = 'file.patterns.cpp=*.cpp\nlexer.$(file.patterns.cpp)=cpp\nkeywords.$(file.patterns.cpp)=int return\n'
BASE_PYTHON_PROPERTIES = 'file.patterns.py=*.py\nlexer.$(file.patterns.py)=python\nkeywords.$(file.patterns.py)=def return\n'


def write_fixture(folder, extra_properties, embedded=''):
    lexilla = folder / 'lexilla'
    scite = folder / 'scite'
    (lexilla / 'lexers').mkdir(parents=True)
    (lexilla / 'include').mkdir()
    (lexilla / 'src').mkdir()
    declarations = []
    registrations = []
    for index, name in enumerate(REQUIRED_LEXER_NAMES):
        symbol = f'lmSynthetic{index}'
        declarations.append(f'LexerModule {symbol}(SCLEX_NULL, factory, "{name}");')
        registrations.append(f'extern const LexerModule {symbol};')
    (lexilla / 'lexers/LexSynthetic.cxx').write_text('\n'.join(declarations) + '\n', encoding='utf-8')
    (lexilla / 'src/Lexilla.cxx').write_text('\n'.join(registrations) + '\n', encoding='utf-8')
    (lexilla / 'include/LexicalStyles.iface').write_text('', encoding='utf-8')
    (scite / 'src').mkdir(parents=True)
    (scite / 'src/SciTEGlobal.properties').write_text('base=1\n', encoding='utf-8')
    (scite / 'src/cpp.properties').write_text(BASE_CPP_PROPERTIES, encoding='utf-8')
    (scite / 'src/python.properties').write_text(BASE_PYTHON_PROPERTIES, encoding='utf-8')
    tex = ['file.patterns.tex=*.tex;*.sty', 'file.patterns.context=*.tex;*.ctx',
           'lexer.$(file.patterns.tex)=tex', 'lexer.$(file.patterns.context)=tex',
           'keywords.$(file.patterns.tex)=TeXOwn', 'keywords.$(file.patterns.context)=ContextOwn']
    tex += [f'keywords{index + 1}.$(file.patterns.context)=Interface{index}Known'
            for index in range(1, 8)]
    (scite / 'src/tex.properties').write_text('\n'.join(tex) + '\n', encoding='utf-8')
    for name, text in extra_properties.items():
        (scite / 'src' / name).write_text(text, encoding='utf-8')
    if embedded:
        (scite / 'src/Embedded.properties').write_text(embedded, encoding='utf-8')
    return lexilla, scite


def run_fixture(folder, lexilla, scite, output):
    return subprocess.run([sys.executable, '-E', str(GENERATOR), '--lexilla-dir', str(lexilla),
                           '--scite-dir', str(scite), '--output', str(output)], cwd=folder,
                          capture_output=True, text=True, timeout=15)


def generated_records(output):
    text = output.read_text(encoding='utf-8')
    records = {}
    for match in re.finditer(
            r'^  \{"([^"]+)", "([^"]+)", \{("(?:[^"\\]|\\.)*"(?:, "(?:[^"\\]|\\.)*")*)\}\},$', text, re.M):
        records[match.group(1)] = (match.group(2), json.loads('[' + match.group(3) + ']'))
    return records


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

    def test_invalid_keyword_facts_leave_existing_output_untouched(self):
        variants = [
            b'not JSON',
            b'[]',
            b'null',
            b'{"schemaVersion":true,"profiles":{}}',
            b'{"schemaVersion":1,"profiles":{},"profiles":{}}',
            b'{"schemaVersion":1,"profiles":{"dart":{"sources":["https://dart.dev/"],"wordLists":{"0":"class","0":"for"}}}}',
            json.dumps({'schemaVersion': 2, 'profiles': {}}).encode(),
            json.dumps({'schemaVersion': 1, 'profiles': {'dart': {'sources': ['https://dart.dev/'],
                       'wordLists': {'9': 'class'}}}}).encode(),
            json.dumps({'schemaVersion': 1, 'profiles': {'dart': {'sources': ['https://dart.dev/'],
                       'wordLists': {'0': 'class\\bad'}}}}).encode(),
        ]
        for variant in variants:
            with self.subTest(variant=variant), tempfile.TemporaryDirectory() as temporary:
                folder = Path(temporary)
                facts = folder / 'facts.json'
                facts.write_bytes(variant)
                output = folder / 'catalogue.inc'
                original = b'previous verified catalogue\n'
                output.write_bytes(original)
                result = subprocess.run([sys.executable, '-E', str(GENERATOR),
                                         '--lexilla-dir', str(folder / 'lexilla'),
                                         '--scite-dir', str(folder / 'scite'),
                                         '--keyword-facts', str(facts), '--output', str(output)],
                                        cwd=folder, capture_output=True, text=True, timeout=15)
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertIn('keyword facts', result.stderr.lower())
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

    def test_explicit_language_properties_bind_php_sml_cil_and_lowercase_forth(self):
        extra = {
            'raku.properties': 'file.patterns.raku=*.raku\nlexer.$(file.patterns.raku)=raku\nkeywords.$(file.patterns.raku)=if else\nkeywords2.$(file.patterns.raku)=my our state say print\n',
            'pascal.properties': '\n'.join([
                'file.patterns.pascal=*.pas;*.inc',
                'file.patterns.pascal.package=*.dpk',
                'file.patterns.pascal.all=$(file.patterns.pascal);$(file.patterns.pascal.package)',
                'lexer.$(file.patterns.pascal.all)=pascal',
                'keywordclass.pascal=begin end program',
                'keywordclass.pascal.package=package contains requires',
                'keywords.$(file.patterns.pascal)=$(keywordclass.pascal)',
                'keywords.$(file.patterns.pascal.package)=$(keywordclass.pascal) $(keywordclass.pascal.package)',
            ]) + '\n',
            'others.properties': '\n'.join([
                'file.patterns.make=makefile;Makefile;*.mak;configure',
                'lexer.$(file.patterns.make)=makefile',
                'file.patterns.bash=*.sh;configure',
                'keywords.$(file.patterns.bash)=alias echo',
            ]) + '\n',
            'html.properties': '\n'.join([
                'file.patterns.web=*.html',
                'file.patterns.php=*.php',
                'file.patterns.html=$(file.patterns.web);$(file.patterns.php)',
                'lexer.$(file.patterns.html)=hypertext',
                'keywords.$(file.patterns.html)=htmltag',
                'keywords2.$(file.patterns.html)=js',
                'keywords3.$(file.patterns.html)=vb',
                'keywords4.$(file.patterns.html)=py',
                'keywords5.$(file.patterns.html)=echo function',
                'keywords6.$(file.patterns.html)=sgml',
            ]) + '\n',
            'caml.properties': '\n'.join([
                'file.patterns.caml=*.ml',
                'file.patterns.sml=*.sml',
                'lexer.$(file.patterns.caml)=caml',
                'lexer.$(file.patterns.sml)=caml',
                'keywords.$(file.patterns.caml)=let',
                'keywords.$(file.patterns.sml)=fun val',
                'keywords2.$(file.patterns.sml)=option',
                'keywords3.$(file.patterns.sml)=int',
            ]) + '\n',
            'cil.properties': '\n'.join([
                'file.patterns.cil=*.il',
                'lexer.$(file.patterns.cil)=cil',
                'keywordclass.cil.main=void class',
                'keywordclass.cil.main.extras=int32 string',
                'keywords.$(file.patterns.cil)=$(keywordclass.cil.main)',
            ]) + '\n',
            'forth.properties': '\n'.join([
                'file.patterns.forth=*.forth',
                'lexer.$(file.patterns.forth)=forth',
                'keywords.$(file.patterns.forth)=IF THEN',
                'keywords2.$(file.patterns.forth)=DUP 2DUP',
            ]) + '\n',
        }
        embedded = '\n'.join([
            'file.patterns.pascal=*.pas;*.inc',
            'file.patterns.pascal.package=*.dpk',
            'file.patterns.pascal.all=$(file.patterns.pascal);$(file.patterns.pascal.package)',
            'lexer.$(file.patterns.pascal.all)=pascal',
            'file.patterns.dataflex=*.pas;*.inc;*.df',
            'keywords.$(file.patterns.dataflex)=DATAFLEX_WRONG',
            'file.patterns.make=makefile;Makefile;*.mak;configure',
            'lexer.$(file.patterns.make)=makefile',
            'file.patterns.bash=*.sh;configure',
            'keywords.$(file.patterns.bash)=BASH_FROM_EMBEDDED',
        ]) + '\n'
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            lexilla, scite = write_fixture(folder, extra, embedded)
            output = folder / 'catalogue.inc'
            result = run_fixture(folder, lexilla, scite, output)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            records = generated_records(output)

            lexer, pascal_words = records['pascal']
            self.assertEqual(lexer, 'pascal')
            self.assertEqual(pascal_words[0], 'begin end program')
            self.assertNotIn('DATAFLEX_WRONG', pascal_words[0])
            self.assertTrue(all(not word for word in pascal_words[1:]))

            lexer, make_words = records['makefile']
            self.assertEqual(lexer, 'makefile')
            self.assertIn('include', make_words[0].split())
            self.assertNotIn('alias', make_words[0].split())
            self.assertTrue(all(not word for word in make_words[1:]))

            lexer, php_words = records['php']
            self.assertEqual(lexer, 'phpscript')
            self.assertEqual(php_words[:4], [''] * 4)
            self.assertEqual(php_words[4], 'echo function')
            self.assertEqual(php_words[5:], [''] * 4)

            lexer, sml_words = records['sml']
            self.assertEqual(lexer, 'SML')
            self.assertEqual(sml_words[0], 'fun val')
            self.assertEqual(sml_words[1], 'option')
            self.assertEqual(sml_words[2], 'int')

            lexer, cil_words = records['cil']
            self.assertEqual(lexer, 'cil')
            self.assertEqual(cil_words[0], 'void class int32 string')
            self.assertTrue(all(not word for word in cil_words[1:]))

            lexer, tex_words = records['tex']
            self.assertEqual(lexer, 'tex')
            self.assertEqual(tex_words[0], 'TeXOwn')
            self.assertEqual(tex_words[1:8], [f'Interface{index}Known' for index in range(1, 8)])

            lexer, forth_words = records['forth']
            self.assertEqual(lexer, 'forth')
            self.assertEqual(forth_words[0], 'if then')
            self.assertEqual(forth_words[1], 'dup 2dup')
            self.assertTrue(all(not word for word in forth_words[2:]))
            _, raku_words = records['raku']
            self.assertTrue({'my', 'our', 'state', 'anon', 'if', 'else'} <= set(raku_words[0].split()))
            self.assertEqual(raku_words[1], 'say print')

    def test_ambiguous_equal_rank_keyword_binding_reports_deterministic_diagnostic(self):
        collision = '\n'.join([
            'file.patterns.base=*.pas',
            'file.patterns.alpha=$(file.patterns.base)',
            'file.patterns.beta=$(file.patterns.base)',
            'lexer.$(file.patterns.base)=pascal',
            'keywords.$(file.patterns.alpha)=alpha beta',
            'keywords.$(file.patterns.beta)=gamma delta',
        ]) + '\n'
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            lexilla, scite = write_fixture(folder, {'collision.properties': collision})
            output = folder / 'catalogue.inc'
            original = b'previous verified catalogue\n'
            output.write_bytes(original)
            first = run_fixture(folder, lexilla, scite, output)
            second = run_fixture(folder, lexilla, scite, output)
            self.assertEqual(first.returncode, 1, first.stdout + first.stderr)
            self.assertEqual(first.stderr, second.stderr)
            self.assertIn('Ambiguous keyword binding', first.stderr)
            self.assertIn('collision.properties', first.stderr)
            self.assertIn('keywords.$(file.patterns.alpha)', first.stderr)
            self.assertIn('keywords.$(file.patterns.beta)', first.stderr)
            self.assertEqual(output.read_bytes(), original)


if __name__ == '__main__':
    unittest.main()
