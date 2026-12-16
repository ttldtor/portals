#!/usr/bin/env python3
# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0

"""Generate Portals' shared Lexilla/SciTE language catalogue.

Command: python tools/generate_syntax_catalog.py --lexilla-dir DIR --scite-dir DIR --output FILE
Inputs: pinned upstream Lexilla source and permissively licensed SciTE property files.
Output: deterministic C++ language/keyword tables; no downloads or subprocesses.
Exit codes: 0 success/help; 1 invalid upstream data or I/O; 2 invalid arguments.
"""
import argparse
import json
import re
from pathlib import Path

DEFAULT_KEYWORD_FACTS = Path(__file__).resolve().parents[1] / 'vendor/code-language-data/keyword-facts.json'

NORMAL_NAMES = {'cs': 'csharp', 'js': 'javascript', 'py': 'python', 'rb': 'ruby',
                'pl': 'perl', 'ps1': 'powershell', 'caml': 'ocaml', 'vb': 'visualbasic'}
EXTRA_PROFILES = {
    'c': ('cpp', 'cpp'), 'csharp': ('cpp', 'cs'), 'java': ('cpp', 'java'),
    'javascript': ('cpp', 'js'), 'typescript': ('cpp', 'js'),
    'objective-c': ('cpp', 'cpp'), 'go': ('cpp', 'go'),
    'scheme': ('lisp', 'scheme'), 'ocaml': ('caml', 'caml'),
    'console': ('bash', 'sh'), 'html': ('hypertext', 'html'),
    'plain': ('null', ''), 'c-like': ('cpp', 'cpp'), 'ml-like': ('caml', 'caml'),
    'lisp-like': ('lisp', 'scheme'), 'shell-like': ('bash', 'sh'),
    'markup': ('hypertext', 'html'), 'ini': ('props', 'ini'), 'mbox': ('null', ''),
    'kotlin': ('cpp', 'kotlin'), 'swift': ('cpp', 'swift'),
    'scala': ('cpp', 'scala'), 'groovy': ('cpp', 'groovy'),
    'solidity': ('cpp', 'solidity'), 'elixir': ('ruby', 'elixir'),
    'clojure': ('lisp', 'clojure'), 'php': ('phpscript', 'php'),
    'dockerfile': ('bash', 'dockerfile'), 'vue': ('hypertext', 'html'),
    'svelte': ('hypertext', 'html'), 'visualbasic': ('vb', 'vb'),
}
EMBEDDED_PROPERTIES = 'Embedded.properties'
# Canonical profiles whose pinned SciTE lists are defined under another profile.
# Mapping values are destination word-list index -> source word-list index.
KEYWORD_PROFILE_BINDINGS = {
    # LexHTML phpscript expects PHP keywords in word list 4; SciTE stores them in
    # hypertext/html keywords5 (0-based index 4).
    'php': (('hypertext', 'html'), {4: 4}),
    # LexSML module consumes word lists 0..2; SciTE routes .sml to caml profile.
    'sml': (('caml', 'sml'), {0: 0, 1: 1, 2: 2}),
    # LexTeX switches these interface dictionaries from a first-line directive.
    # Retain TeX slot0 while explicitly binding the other seven ConTeXt lists.
    'tex': (('tex', 'context'), {index: index for index in range(1, 8)}),
}
# Pinned SciTE keyword-class variables that extend a canonical profile list.
KEYWORD_VARIABLE_EXTENSIONS = {
    'cil': (0, ('keywordclass.cil.main.extras',)),
}
# Lexers whose token comparison is lowercased before keyword lookup.
LOWERCASE_KEYWORD_PROFILES = {'forth'}


# These concise language keyword facts supplement modes absent from the pinned SciTE corpus.
SUPPLEMENTAL_KEYWORDS = {
    # D2 keyword facts: https://dlang.org/spec/lex.html#keywords (including deprecated spellings).
    'd': 'abstract alias align asm assert auto body bool break byte case cast catch cdouble cent cfloat char class const continue creal dchar debug default delegate delete deprecated do double else enum export extern false final finally float for foreach foreach_reverse function goto idouble if ifloat immutable import in inout int interface invariant ireal is lazy long macro mixin module new nothrow null out override package pragma private protected public pure real ref return scope shared short static struct super switch synchronized template this throw true try typeid typeof ubyte ucent uint ulong union unittest ushort version void wchar while with __FILE__ __FILE_FULL_PATH__ __FUNCTION__ __LINE__ __MODULE__ __PRETTY_FUNCTION__ __gshared __parameters __rvalue __traits __vector',
    'kotlin': 'as break class continue do else false for fun if in interface is null object package return super this throw true try typealias typeof val var when while by catch constructor delegate dynamic field file finally get import init param property receiver set setparam where actual abstract annotation companion const crossinline data enum expect external final infix inline inner internal lateinit noinline open operator out override private protected public reified sealed suspend tailrec vararg',
    'scala': 'abstract case catch class def do else extends false final finally for forSome if implicit import lazy match new null object override package private protected return sealed super this throw trait try true type val var while with yield given using enum export then end opaque inline transparent extension derives',
    'groovy': 'as assert break case catch class const continue def default do else enum extends false final finally for goto if implements import in instanceof interface native new null package private protected public return static strictfp super switch synchronized this throw throws trait transient true try void volatile while',
    'solidity': 'abstract address anonymous as assembly bool break bytes calldata catch constant constructor continue contract delete do else emit enum event external fallback false for function if immutable import indexed interface internal is library mapping memory modifier new override payable pragma private public pure receive require return returns revert storage string struct super this throw true try type uint using var view virtual while',
    'elixir': 'after alias and case catch cond def defdelegate defexception defguard defimpl defmacro defmodule defp defprotocol defstruct do else end false fn for if import in nil not or quote raise receive require rescue super throw true try unless unquote use when with',
    'clojure': 'and apply as-> assoc atom binding case catch comment cond conj cons count dec declare def defmacro defmethod defmulti defn defn- defonce defrecord deftype do doseq dotimes doto drop else empty? false filter finally fn for get if if-let if-not inc into keyword lazy-seq let letfn loop map mapcat namespace new nil not ns or partial quote recur reduce remove require rest seq set set! some sort str struct super swap! take throw true try use var vector when when-let while',
    'dockerfile': 'ADD ARG CMD COPY ENTRYPOINT ENV EXPOSE FROM HEALTHCHECK LABEL MAINTAINER ONBUILD RUN SHELL STOPSIGNAL USER VOLUME WORKDIR',
    'typescript': 'abstract any as asserts async await bigint boolean break case catch class const constructor continue debugger declare default delete do else enum export extends false finally for from function get global if implements import in infer instanceof interface is keyof let module namespace never new null number object of override package private protected public readonly require return set static string super switch symbol this throw true try type typeof undefined unique unknown var void while with yield',
}


def properties(path):
    result = {}
    pending = ''
    for physical in path.read_text(encoding='utf-8-sig', errors='replace').splitlines():
        line = pending + physical.strip()
        if line.endswith('\\'):
            pending = line[:-1] + ' '
            continue
        pending = ''
        if not line or line.startswith('#') or '=' not in line:
            continue
        key, value = line.split('=', 1)
        result[key.strip()] = value.strip()
    return result


def expand(value, values, depth=0):
    if depth > 32:
        return ''
    return re.sub(r'\$\(([^)]+)\)', lambda m: expand(values.get(m[1], ''), values, depth + 1), value)


def macro_name(pattern):
    match = re.fullmatch(r'\$\(file\.patterns\.([^)]+)\)', pattern)
    return 'file.patterns.' + match.group(1) if match else None


def variable_references(variable, values):
    return set(re.findall(r'\$\(([^)]+)\)', values.get(variable, '')))


def keyword_match_score(lexer_pattern, keyword_pattern, all_values, expanded_values):
    """Rank explicit SciTE pattern relationships; never intersect extension sets."""
    if lexer_pattern == keyword_pattern:
        return 5
    lexer_macro = macro_name(lexer_pattern)
    keyword_macro = macro_name(keyword_pattern)
    if lexer_macro and keyword_macro:
        lexer_name = lexer_macro[len('file.patterns.'):]
        keyword_name = keyword_macro[len('file.patterns.'):]
        if lexer_name.startswith(keyword_name + '.'):
            return 4
        if (lexer_macro in variable_references(keyword_macro, all_values) or
                keyword_macro in variable_references(lexer_macro, all_values)):
            return 3
    lexer_files = set(expand(lexer_pattern, expanded_values).split(';')) - {''}
    keyword_files = set(expand(keyword_pattern, expanded_values).split(';')) - {''}
    if lexer_files and lexer_files == keyword_files:
        return 2
    return 0


def legacy_styles(lexilla, registered):
    """Retain pinned numeric style names for modules without runtime metadata."""
    text = (lexilla / 'include/LexicalStyles.iface').read_text(encoding='utf-8')
    groups = {identity: prefixes.split() for _, identity, prefixes in
              re.findall(r'^lex (\w+)=(\w+)\s+([^\n]+)', text, re.MULTILINE)}
    shared = {'SCLEX_CLWNOCASE': 'SCLEX_CLW', 'SCLEX_CPPNOCASE': 'SCLEX_CPP',
              'SCLEX_LITERATEHASKELL': 'SCLEX_HASKELL', 'SCLEX_PHPSCRIPT': 'SCLEX_HTML'}
    values = re.findall(r'^val (SCE_\w+)=(\d+)\s*$', text, re.MULTILINE)
    modules = {}
    for path in sorted((lexilla / 'lexers').glob('Lex*.cxx')):
        for symbol, identity, name in re.findall(
                r'\bLexerModule\s+(\w+)\s*\(\s*(\w+)\s*,\s*[^,]+,\s*"([^"]+)"',
                path.read_text(encoding='utf-8', errors='replace')):
            modules[symbol] = identity, name
    result = {}
    for symbol in registered:
        identity, name = modules[symbol]
        identity = shared.get(identity, identity)
        prefixes = groups.get(identity)
        if prefixes is None:
            if identity in {'SCLEX_NULL', 'SCLEX_INDENT'}:
                continue
            raise ValueError('Missing lexical style group: ' + identity)
        for constant, number in values:
            for prefix in prefixes:
                if constant.startswith(prefix):
                    key = name, int(number)
                    suffix = constant[len(prefix):].lower()
                    previous = result.get(key)
                    if previous is not None and previous != suffix:
                        raise ValueError('Ambiguous lexical style: ' + repr(key))
                    result[key] = suffix
                    break
    return sorted((name, style, suffix) for (name, style), suffix in result.items())


def supplemental_word_lists(path):
    """Load reviewed names from a local data file; never fetch the cited sources."""
    def unique_object(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError(f'Duplicate keyword facts key: {key}')
            result[key] = value
        return result

    try:
        data = json.loads(path.read_text(encoding='utf-8'), object_pairs_hook=unique_object)
    except (OSError, ValueError) as error:
        raise ValueError(f'Cannot read keyword facts: {error}') from error
    if (not isinstance(data, dict) or type(data.get('schemaVersion')) is not int or
            data['schemaVersion'] != 1 or not isinstance(data.get('profiles'), dict)):
        raise ValueError('Invalid keyword facts schema')
    result = {}
    for profile, record in sorted(data['profiles'].items()):
        if not isinstance(profile, str) or not profile or not isinstance(record, dict):
            raise ValueError('Invalid keyword facts profile')
        sources, word_lists = record.get('sources'), record.get('wordLists')
        if (not isinstance(sources, list) or not sources or
                any(not isinstance(url, str) or not url.startswith('https://') for url in sources) or
                not isinstance(word_lists, dict)):
            raise ValueError(f'Invalid keyword facts sources/lists for {profile}')
        checked = {}
        for index, words in sorted(word_lists.items()):
            if index not in tuple(str(value) for value in range(9)) or not isinstance(words, str):
                raise ValueError(f'Invalid keyword facts list for {profile}')
            tokens = words.split()
            if not tokens or any(not re.fullmatch(r'-?[A-Za-z_][A-Za-z_0-9!?-]*', token) for token in tokens):
                raise ValueError(f'Invalid keyword facts tokens for {profile}')
            checked[int(index)] = ' '.join(dict.fromkeys(tokens))
        result[profile] = checked
    return result


def generate(lexilla, scite, keyword_facts=DEFAULT_KEYWORD_FACTS):
    reviewed_word_lists = supplemental_word_lists(keyword_facts)
    property_directory = scite / 'src'
    required_properties = ('SciTEGlobal.properties', 'cpp.properties', 'python.properties')
    if not property_directory.is_dir() or any(not (property_directory / name).is_file() or
                                                not (property_directory / name).stat().st_size
                                                for name in required_properties):
        raise ValueError('SciTE source must contain src/SciTEGlobal.properties, cpp.properties and python.properties')
    property_files = sorted(property_directory.glob('*.properties'), key=lambda path: path.name)
    if not property_files:
        raise ValueError('SciTE source contains no property files')
    explicit_property_files = [path for path in property_files if path.name != EMBEDDED_PROPERTIES]

    modules = {}
    for path in sorted((lexilla / 'lexers').glob('Lex*.cxx')):
        for symbol, name in re.findall(r'\bLexerModule\s+(\w+)\s*\(\s*[^,]+,\s*[^,]+,\s*"([^"]+)"', path.read_text(encoding='utf-8', errors='replace')):
            modules[symbol] = name
    registration = (lexilla / 'src/Lexilla.cxx').read_text(encoding='utf-8')
    registered = re.findall(r'extern const LexerModule (\w+);', registration)
    missing = [name for name in registered if name not in modules]
    if missing:
        raise ValueError('Unrecognized lexer registrations: ' + ', '.join(missing))
    lexer_names = sorted({modules[name] for name in registered})
    # Embedded.properties is a generated composite of the explicit language files.
    # Use it only as a value-expansion fallback; keyword/binding selection must prefer
    # explicit per-language properties and never let Embedded defaults win.
    all_values = {}
    embedded_path = property_directory / EMBEDDED_PROPERTIES
    if embedded_path.is_file():
        all_values.update(properties(embedded_path))
    files = []
    for path in explicit_property_files:
        values = properties(path)
        files.append((path, values))
        all_values.update(values)
    profiles = {}
    defaults = {}
    for path, values in files:
        expanded_values = dict(all_values)
        expanded_values.update(values)
        for key, lexer_raw in values.items():
            if not key.startswith('lexer.'):
                continue
            lexer = expand(lexer_raw, expanded_values)
            if lexer not in lexer_names:
                continue
            pattern = key[len('lexer.'):]
            macro = re.fullmatch(r'\$\(file\.patterns\.([^)]+)\)', pattern)
            profile = macro[1] if macro else path.stem
            candidates = [[] for _ in range(9)]
            for keyword_key, raw_words in values.items():
                match = re.fullmatch(r'keywords([2-9]?)\.(.+)', keyword_key)
                if not match:
                    continue
                score = keyword_match_score(pattern, match[2], all_values, expanded_values)
                if not score:
                    continue
                index = int(match[1] or '1') - 1
                candidates[index].append((score, keyword_key, ' '.join(expand(raw_words, expanded_values).split())))
            words = [''] * 9
            for index, ranked_candidates in enumerate(candidates):
                if not ranked_candidates:
                    continue
                ranked_candidates.sort(key=lambda item: (-item[0], item[1]))
                best_score = ranked_candidates[0][0]
                best = [item for item in ranked_candidates if item[0] == best_score]
                if len({item[2] for item in best}) > 1:
                    keys = ', '.join(item[1] for item in best)
                    raise ValueError(
                        f'Ambiguous keyword binding for {lexer} profile {profile!r} pattern {pattern!r} '
                        f'word list {index + 1}: {keys} in {path.name}')
                words[index] = ranked_candidates[0][2]
            profiles[(lexer, profile)] = words
            if lexer not in defaults or profile == lexer or (profile == 'py' and lexer == 'python'):
                defaults[lexer] = words
    if not {'cpp', 'python'} <= defaults.keys():
        raise ValueError('SciTE properties must contain C++ and Python lexer bindings')
    records = {name.lower(): (name, list(defaults.get(name, [''] * 9))) for name in lexer_names if name != 'null'}
    for canonical, (lexer, profile) in EXTRA_PROFILES.items():
        if lexer not in lexer_names:
            raise ValueError('Missing required lexer: ' + lexer)
        records[canonical] = (lexer, list(profiles.get((lexer, profile), defaults.get(lexer, [''] * 9))))
    for canonical, (source, index_map) in KEYWORD_PROFILE_BINDINGS.items():
        if canonical not in records:
            raise ValueError('Missing canonical profile for keyword binding: ' + canonical)
        source_words = profiles.get(source)
        if source_words is None:
            raise ValueError(f'Missing SciTE keyword source profile {source!r} for {canonical}')
        bound = list(records[canonical][1])
        for destination_index, source_index in index_map.items():
            bound[destination_index] = source_words[source_index]
        if not any(bound):
            raise ValueError(f'Empty SciTE keyword source lists for {canonical} from {source!r}')
        records[canonical] = (records[canonical][0], bound)
    for canonical, (index, variables) in KEYWORD_VARIABLE_EXTENSIONS.items():
        if canonical not in records:
            raise ValueError('Missing canonical profile for keyword extension: ' + canonical)
        lexer, words = records[canonical]
        words = list(words)
        for variable in variables:
            if variable not in all_values:
                raise ValueError(f'Missing SciTE keyword variable {variable!r} for {canonical}')
            extension = ' '.join(expand(all_values[variable], all_values).split())
            if not extension:
                raise ValueError(f'Empty SciTE keyword variable {variable!r} for {canonical}')
            words[index] = ' '.join((words[index] + ' ' + extension).split())
        records[canonical] = (lexer, words)
    for canonical in LOWERCASE_KEYWORD_PROFILES:
        if canonical not in records:
            raise ValueError('Missing canonical profile for lowercasing: ' + canonical)
        lexer, words = records[canonical]
        records[canonical] = (lexer, [' '.join(token.lower() for token in word.split()) for word in words])
    for name, keywords in SUPPLEMENTAL_KEYWORDS.items():
        lexer, words = records[name]
        words = list(words)
        # Kotlin has no pinned SciTE profile; cpp fallback lists belong to other languages.
        if name == 'kotlin':
            words = [''] * 9
        words[0] = keywords
        records[name] = (lexer, words)
    for name, additions in reviewed_word_lists.items():
        if name not in records:
            raise ValueError('Missing canonical profile for keyword facts: ' + name)
        lexer, words = records[name]
        words = list(words)
        if name == 'raku':
            # Raku declarators are keywords, not built-in functions.
            # https://docs.raku.org/language/variables
            declarators = {'my', 'our', 'state'}
            words[1] = ' '.join(word for word in words[1].split() if word not in declarators)
        for index, keywords in additions.items():
            words[index] = ' '.join(dict.fromkeys(words[index].split() + keywords.split()))
        records[name] = (lexer, words)
    # Explicit language aliases select their own canonical entry, not a broad lexer family.
    aliases = dict(NORMAL_NAMES)
    aliases.update({'c++': 'cpp', 'cplusplus': 'cpp', 'cc': 'cpp', 'cxx': 'cpp',
                    'c#': 'csharp', 'c-sharp': 'csharp', 'c sharp': 'csharp',
                    'f#': 'fsharp', 'f-sharp': 'fsharp', 'jscript': 'javascript',
                    'ecmascript': 'javascript', 'node': 'javascript', 'nodejs': 'javascript',
                    'ts': 'typescript', 'py3': 'python', 'python3': 'python',
                    'pycon': 'python', 'python-console': 'python', 'python-repl': 'python',
                    'doscon': 'batch',
                    'shell': 'bash', 'sh': 'bash', 'shell-session': 'console',
                    'shellsession': 'console', 'shell session': 'console',
                    'shellscript': 'bash', 'ps': 'powershell', 'ps1': 'powershell',
                    'caml': 'ocaml', 'common-lisp': 'lisp', 'clisp': 'lisp',
                    'racket': 'scheme', 'scm': 'scheme', 'ss': 'scheme',
                    'html5': 'html', 'xhtml': 'html', 'xml': 'xml',
                    'text': 'plain', 'plaintext': 'plain', 'txt': 'plain', 'none': 'plain',
                    'null': 'plain', 'vb': 'visualbasic', 'vbnet': 'visualbasic',
                    'vb.net': 'visualbasic', 'visual basic': 'visualbasic',
                    'objectivec': 'objective-c', 'objc': 'objective-c',
                    'md': 'markdown', 'fs': 'fsharp', 'standardml': 'sml', 'standard ml': 'sml', 'ml': 'ml-like', 'golang': 'go', 'kt': 'kotlin', 'kts': 'kotlin', 'ex': 'elixir', 'exs': 'elixir', 'clj': 'clojure', 'cljs': 'clojure', 'asm': 'asm', 'assembly': 'asm', 'vuejs': 'vue', 'yml': 'yaml', 'dos': 'batch', 'cmd': 'batch',
                    'elisp': 'lisp', 'emacs-lisp': 'lisp', 'make': 'makefile',
                    'c-like': 'c-like', 'ml-like': 'ml-like', 'lisp-like': 'lisp-like',
                    'shell-like': 'shell-like', 'markdown': 'markdown'})
    # Keep historical short aliases unambiguous without listing them as extra profiles.
    # Keep Reader's historical ps spelling for PostScript; PowerShell uses powershell/ps1.
    if 'ps' in records:
        records['postscript'] = records.pop('ps')
    aliases['ps'] = 'postscript'
    for alias, canonical in aliases.items():
        if alias in records and alias != canonical and canonical in records:
            del records[alias]
    aliases = {key: value for key, value in aliases.items() if value in records}
    q = lambda value: json.dumps(value, ensure_ascii=True)
    output = ['// Generated by tools/generate_syntax_catalog.py; do not edit.',
              '// Keyword data: SciTE, Copyright Neil Hodgson and contributors.',
              '// See vendor/code-language-data/README.md and the upstream permissive License.txt.',
              'inline constexpr LanguageRecord LANGUAGE_RECORDS[] = {']
    for name, (lexer, words) in sorted(records.items()):
        output.append('  {' + q(name) + ', ' + q(lexer) + ', {' + ', '.join(q(word) for word in words) + '}},')
    output.append('};\ninline constexpr CodeLanguageProfile LANGUAGE_CATALOGUE[] = {')
    for name, (lexer, _) in sorted(records.items()):
        output.append('  {' + q(name) + ', ' + q(lexer) + '},')
    output.append('};\ninline constexpr Alias LANGUAGE_ALIASES[] = {')
    for alias, canonical in sorted(aliases.items()):
        output.append('  {' + q(alias) + ', ' + q(canonical) + '},')
    output.append('};\ninline constexpr LegacyStyle LEGACY_STYLES[] = {')
    for lexer, style, name in legacy_styles(lexilla, registered):
        output.append('  {' + q(lexer) + ', ' + str(style) + ', ' + q(name) + '},')
    output.append('};\n')
    return '\n'.join(output), len(records), sum(any(words) for _, words in records.values())


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--lexilla-dir', type=Path, required=True, help='Pinned Lexilla source directory')
    parser.add_argument('--scite-dir', type=Path, required=True, help='Pinned permissive SciTE source directory')
    parser.add_argument('--keyword-facts', type=Path, default=DEFAULT_KEYWORD_FACTS,
                        help='Local reviewed keyword fact JSON; defaults to vendor/code-language-data/keyword-facts.json; no network access')
    parser.add_argument('--output', type=Path, required=True, help='C++ include file to overwrite')
    args = parser.parse_args()
    try:
        text, count, keywords = generate(args.lexilla_dir, args.scite_dir, args.keyword_facts)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(text, encoding='utf-8', newline='\n')
        print(f'Generated {count} canonical modes; {keywords} have SciTE or first-party keyword lists.')
        return 0
    except (OSError, ValueError) as error:
        parser.exit(1, str(error) + '\n')


if __name__ == '__main__':
    raise SystemExit(main())
