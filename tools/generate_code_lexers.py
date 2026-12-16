#!/usr/bin/env python3
"""Generate transformed private-namespace Lexilla sources for Portals.

Command: python tools/generate_code_lexers.py --lexilla-root DIR --trusted-inputs FILE --dmis-patch FILE --output NEW_DIR [--dry-run]

Purpose:
  Deterministic offline full-pass transformation of the pinned Lexilla source
  tree into a private namespace with bounded allocation wrappers and an
  explicit 139-module table. Public Scintilla headers are not generated here.
Required inputs:
  --lexilla-root: pinned read-only Lexilla source tree at commit
                  4f0cf899f01497e7f45ab4c5ffee1cdbf27f86b8.
  --trusted-inputs: immutable trusted baseline JSON validated by known SHA256
                    909132ecaaff84a18f11b9e76fd0c8b47b66b32bc2146592c24df4f94cb58489.
  --dmis-patch:   reviewed in-place DMIS patch (read only).
  --output:       NEW output directory; its parent must exist and it must not exist.
Defaults:
  No operational input/output path defaults are implicit; all four required
  flags above must be passed. --dry-run is optional and creates nothing.
Results:
  Transformed copies of used lexlib headers/sources and Lex* lexer sources in
  the private portals_code_lexilla namespace, generated/vendor_lexers.cxx with
  the fixed 139-entry module table and createVendorLexer boundary, generated
  manifest.json with baseline/archive/input/output SHA256 and replacement
  counts, and generated License.txt. The input tree is never modified.
Limitations:
  Deterministic offline text transformation only; no compiler execution, no
  network, no arbitrary code evaluation and no input mutation. Output keeps
  source-sized generated files and per-input hash metadata, and performs a
  generic full pass rather than per-language semantic verification. Runtime
  language coverage, full native build and heap/RSS qualification remain
  downstream responsibilities. A bounded requested allocation budget is not
  an RSS bound.
Errors:
  Exit status 0 on success, --help or --dry-run; 1 on validation, hash, audit,
  allocation-form, module, patch or I/O failure; 2 on invalid arguments. On
  validation failure no output directory is created. A materialization I/O
  failure can leave a partial newly created directory. Existing output paths are refused
  rather than deleted or overwritten.
Effects:
  Deterministic offline transformation only; --dry-run performs all validation
  and prints counts without creating the output directory.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

PINNED_COMMIT = "4f0cf899f01497e7f45ab4c5ffee1cdbf27f86b8"
EXPECTED_MODULE_COUNT = 139
EXPECTED_TRUSTED_INPUT_COUNT = 160
EXPECTED_USED_INPUT_COUNT = 154
EXPECTED_LEXER_FILE_COUNT = 125
EXPECTED_LEXLIB_SELECTED_COUNT = 29
TRUSTED_BASELINE_SHA256 = "909132ecaaff84a18f11b9e76fd0c8b47b66b32bc2146592c24df4f94cb58489"
TRUSTED_ARCHIVE_SHA256 = "00f322c3240b709e8c123866acc9d9c421fb56744f8eba821b290116cd686a4c"
TRUSTED_ARCHIVE_URL = "https://codeload.github.com/ScintillaOrg/lexilla/tar.gz/4f0cf899f01497e7f45ab4c5ffee1cdbf27f86b8"
EXCLUDED_LEXLIB = {"CatalogueModules.h"}
EXCLUDED_SRC = {"Lexilla.cxx"}
PRIVATE_NAMESPACE = "portals_code_lexilla"

# Exact token-aware counts for the pinned inputs (excluding comments/literals).
# Filled from the pinned audit and enforced on every run.
EXPECTED_TOTALS: dict[str, int] = {
    "array_make_unique": 2,
    "single_pass_history_guard": 20,
    "pinned_lexer_grammar_asy": 3,
    "pinned_lexer_grammar_sml_eof": 1,
    "pinned_lexer_grammar_gui4cli_eof": 19,
    "pinned_lexer_grammar_metapost": 5,
    "pinned_lexer_grammar_magik": 3,
    "pinned_lexer_grammar_powerbasic": 3,
    "array_unique_ptr": 4,
    "class_allocator_injection": 4,
    "delete_mapss": 1,
    "dmis_fold_uppercase_rewrite": 1,
    "factory_private_module_declarations": 139,
    "factory_private_qualified_refs": 141,
    "lazy_token_buffer_c_str_rewrites": 17,
    "lazy_token_buffer_clears": 7,
    "lazy_token_buffer_counters_removed": 3,
    "lazy_token_buffer_declarations": 3,
    "lazy_token_buffer_deletes_removed": 3,
    "lazy_token_buffer_null_terminators_removed": 7,
    "lazy_token_buffer_pushes": 12,
    "lexer_namespace_wrappers": 125,
    "lexerbase_constructor_unwind": 1,
    "lexilla_namespace_identifier_renames": 157,
    "local_array_declaration": 6,
    "local_array_default_init": 6,
    "local_array_delete_removed": 9,
    "local_identifier_rewrites": 38,
    "new_mapss": 1,
    "raw_array_delete": 3,
    "raw_array_new:char": 1,
    "std::map": 15,
    "std::set": 2,
    "std::string": 233,
    "std::to_string": 1,
    "std::vector": 29,
    "wordlist_code_array_index_rewrites": 5,
}

ALLOWED_ARRAY_TYPES = {"char", "bool", "Sci_Position"}
CONTAINER_RE = re.compile(r"\bstd\s*::\s*(string|vector|map|set)\b")
TO_STRING_RE = re.compile(r"\bstd\s*::\s*to_string\b")
UNIQUE_ARRAY_RE = re.compile(r"\bstd\s*::\s*unique_ptr\s*<\s*([^<>]+?)\s*\[\s*\]\s*>")
MAKE_ARRAY_RE = re.compile(r"\bstd\s*::\s*make_unique\s*<\s*([^<>]+?)\s*\[\s*\]\s*>\s*\(([^()]*)\)")
RAW_ARRAY_NEW_RE = re.compile(r"\bnew\s+([A-Za-z_]\w*(?:\s*\*)?)\s*\[\s*([^\[\]]+?)\s*\]")
RAW_ARRAY_DELETE_RE = re.compile(r"\bdelete\s*\[\s*\]\s*([^;\n]+?)\s*;")
NEW_MAPSS_RE = re.compile(r"\bnew\s+mapss\b")
DELETE_MAPSS_RE = re.compile(r"\bdelete\s+props\s*;")
FORBIDDEN_STD_RE = re.compile(
    r"\bstd\s*::\s*(?:wstring|u16string|u32string|basic_string|multimap|multiset|"
    r"unordered_map|unordered_set|unordered_multimap|unordered_multiset|list|"
    r"forward_list|deque|regex|smatch|cmatch|match_results|stringstream|"
    r"istringstream|ostringstream|stringbuf|allocator|pmr|shared_ptr|"
    r"make_shared|allocate_shared|weak_ptr|unique_ptr|make_unique|to_string|function)\b"
)
FORBIDDEN_FUNCTION_RE = re.compile(r"\b(?:malloc|calloc|realloc|strdup|_strdup|wcsdup|alloca|_alloca)\b")
RAW_NEW_RE = re.compile(r"\bnew\s+([A-Za-z_]\w*)")
ALL_NEW_RE = re.compile(r"\bnew\b")
ALL_DELETE_RE = re.compile(r"\bdelete\b")
CLASS_DECL_RE = re.compile(
    r"\b(?:class|struct)\s+([A-Za-z_]\w*)\s*(?:final\s*)?:\s*public\s+([A-Za-z_][\w:]*)",
    re.S,
)
MODULE_DECL_RE = re.compile(r"extern\s+const\s+LexerModule\s+([A-Za-z_]\w*)\s*\((.*?)\)\s*;", re.S)
STRING_LITERAL_RE = re.compile(r'"([^"\\]*)"')


class GeneratorError(RuntimeError):
    pass


def fail(message: str) -> None:
    raise GeneratorError(message)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def read_text_exact(path: Path) -> str:
    try:
        with path.open("r", encoding="utf-8", newline="") as handle:
            return handle.read()
    except (OSError, UnicodeError) as error:
        fail(f"cannot read UTF-8 input {path}: {error}")


def write_bytes(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        with path.open("wb") as handle:
            handle.write(data)
    except OSError as error:
        fail(f"cannot write {path}: {error}")


def split_segments(text: str) -> list[tuple[bool, str]]:
    """Split into (is_code, chunk) preserving comments, strings, chars and raw strings."""
    segments: list[tuple[bool, str]] = []
    n = len(text)
    i = 0
    code_start = 0

    def emit_code(end: int) -> None:
        nonlocal code_start
        if end > code_start:
            segments.append((True, text[code_start:end]))
        code_start = end

    while i < n:
        ch = text[i]
        if ch == "/" and i + 1 < n and text[i + 1] == "/":
            emit_code(i)
            j = i + 2
            while j < n and text[j] not in "\r\n":
                j += 1
            segments.append((False, text[i:j]))
            i = j
            code_start = i
            continue
        if ch == "/" and i + 1 < n and text[i + 1] == "*":
            emit_code(i)
            end = text.find("*/", i + 2)
            if end < 0:
                fail("unterminated block comment")
            end += 2
            segments.append((False, text[i:end]))
            i = end
            code_start = i
            continue
        previous = text[i - 1] if i > 0 else " "
        boundary = not (previous.isalnum() or previous == "_")
        raw_prefix = None
        if boundary:
            for prefix in ('u8R"', 'uR"', 'UR"', 'LR"', 'R"'):
                if text.startswith(prefix, i):
                    raw_prefix = prefix
                    break
        if raw_prefix is not None:
            emit_code(i)
            delim_start = i + len(raw_prefix)
            paren = text.find("(", delim_start)
            if paren < 0 or paren - delim_start > 16:
                fail("invalid raw string literal")
            delimiter = text[delim_start:paren]
            marker = ")" + delimiter + '"'
            end = text.find(marker, paren + 1)
            if end < 0:
                fail("unterminated raw string literal")
            end += len(marker)
            segments.append((False, text[i:end]))
            i = end
            code_start = i
            continue
        if ch in ('"', "'"):
            emit_code(i)
            quote = ch
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == quote:
                    j += 1
                    break
                j += 1
            else:
                fail("unterminated string/character literal")
            segments.append((False, text[i:j]))
            i = j
            code_start = i
            continue
        i += 1
    emit_code(n)
    return segments


def add_count(counts: dict[str, int], key: str, amount: int = 1) -> None:
    if amount:
        counts[key] = counts.get(key, 0) + amount


def transform_code_segment(code: str, relpath: str, counts: dict[str, int]) -> str:
    def unique_array(match: re.Match[str]) -> str:
        element_type = "".join(match.group(1).split())
        add_count(counts, "array_unique_ptr")
        return f"portals::detail::CodeArray<{element_type}>"

    code = UNIQUE_ARRAY_RE.sub(unique_array, code)

    def make_array(match: re.Match[str]) -> str:
        element_type = "".join(match.group(1).split())
        args = match.group(2).strip()
        add_count(counts, "array_make_unique")
        return f"portals::detail::codeVendorMakeArray<{element_type}>({args})"

    code = MAKE_ARRAY_RE.sub(make_array, code)

    def container(match: re.Match[str]) -> str:
        name = match.group(1)
        add_count(counts, f"std::{name}")
        return f"portals::detail::Code{name.capitalize()}"

    code = CONTAINER_RE.sub(container, code)

    def to_string(_match: re.Match[str]) -> str:
        add_count(counts, "std::to_string")
        return "portals::detail::codeVendorToString"

    code = TO_STRING_RE.sub(to_string, code)

    def raw_array_new(match: re.Match[str]) -> str:
        element_type = "".join(match.group(1).split())
        if element_type not in ALLOWED_ARRAY_TYPES:
            fail(f"{relpath}: unaccounted raw new[] element type {element_type!r}")
        expression = match.group(2).strip()
        add_count(counts, f"raw_array_new:{element_type}")
        return f"portals::detail::codeVendorNewArray<{element_type}>({expression})"

    code = RAW_ARRAY_NEW_RE.sub(raw_array_new, code)

    def raw_array_delete(match: re.Match[str]) -> str:
        expression = match.group(1).strip()
        add_count(counts, "raw_array_delete")
        return f"portals::detail::codeVendorDeleteArray({expression});"

    code = RAW_ARRAY_DELETE_RE.sub(raw_array_delete, code)

    def new_mapss(match: re.Match[str]) -> str:
        if relpath != "lexlib/PropSetSimple.cxx":
            fail(f"{relpath}: unexpected new mapss form")
        add_count(counts, "new_mapss")
        return "portals::detail::codeVendorNewObject<mapss>()"

    code = NEW_MAPSS_RE.sub(new_mapss, code)

    def delete_props(match: re.Match[str]) -> str:
        if relpath != "lexlib/PropSetSimple.cxx":
            fail(f"{relpath}: unexpected delete props form")
        add_count(counts, "delete_mapss")
        return "portals::detail::codeVendorDeleteObject(props);"

    code = DELETE_MAPSS_RE.sub(delete_props, code)
    return code


def replace_code_regex(text: str, regex: re.Pattern[str], repl, relpath: str, label: str) -> tuple[str, int]:
    pieces: list[str] = []
    total = 0
    for is_code, chunk in split_segments(text):
        if is_code:
            replacement, count = regex.subn(repl, chunk)
            total += count
            pieces.append(replacement)
        else:
            pieces.append(chunk)
    if total == 0:
        fail(f"{relpath}: no match for {label}")
    return "".join(pieces), total


def transform_simple_local_array(text: str, relpath: str, counts: dict[str, int], element_type: str, variable: str,
                                 declaration_regex: str, expected_deletes: int, expected_uses: int) -> str:
    placeholder = f"__PRTLS_CODEARRAY_{variable.upper()}__"
    if placeholder in text:
        fail(f"{relpath}: placeholder collision {placeholder}")
    text, declaration_count = replace_code_regex(
        text,
        re.compile(declaration_regex, re.S),
        lambda match: (
            f"portals::detail::CodeArray<{element_type}> {placeholder} = "
            f"portals::detail::codeVendorMakeDefaultArray<{element_type}>({match.group(1).strip()});"
        ),
        relpath,
        f"local array declaration {variable}",
    )
    if declaration_count != 1:
        fail(f"{relpath}: local array declaration {variable} count {declaration_count} != 1")
    add_count(counts, "local_array_declaration")
    add_count(counts, "local_array_default_init")
    text, delete_count = replace_code_regex(
        text,
        re.compile(r"\bdelete\s*\[\s*\]\s*" + re.escape(variable) + r"\s*;"),
        "",
        relpath,
        f"local array delete {variable}",
    )
    if delete_count != expected_deletes:
        fail(f"{relpath}: local array delete {variable} count {delete_count} != {expected_deletes}")
    add_count(counts, "local_array_delete_removed", delete_count)
    text, use_count = replace_code_regex(
        text,
        re.compile(r"\b" + re.escape(variable) + r"\b"),
        lambda _match: f"{variable}.get()",
        relpath,
        f"local array uses {variable}",
    )
    if use_count != expected_uses:
        fail(f"{relpath}: local array uses {variable} count {use_count} != {expected_uses}")
    add_count(counts, "local_identifier_rewrites", use_count)
    return text.replace(placeholder, variable)


def transform_mysql_local_arrays(text: str, relpath: str, counts: dict[str, int]) -> str:
    placeholder = "__PRTLS_CODEARRAY_MYSQL_S__"
    if placeholder in text:
        fail(f"{relpath}: placeholder collision")
    text, declaration_count = replace_code_regex(
        text,
        re.compile(r"\bchar\s*\*\s*s\s*=\s*new\s+char\s*\[\s*length\s*\]\s*;"),
        lambda _match: (
            f"portals::detail::CodeArray<char> {placeholder} = "
            "portals::detail::codeVendorMakeDefaultArray<char>(length);"
        ),
        relpath,
        "MySQL local array declarations",
    )
    if declaration_count != 2:
        fail(f"{relpath}: MySQL local array declaration count {declaration_count} != 2")
    add_count(counts, "local_array_declaration", 2)
    add_count(counts, "local_array_default_init", 2)
    text, delete_count = replace_code_regex(
        text,
        re.compile(r"\bdelete\s*\[\s*\]\s*s\s*;"),
        "",
        relpath,
        "MySQL local array deletes",
    )
    if delete_count != 2:
        fail(f"{relpath}: MySQL local array delete count {delete_count} != 2")
    add_count(counts, "local_array_delete_removed", delete_count)
    text, lowered_count = replace_code_regex(
        text,
        re.compile(r"\bsc\.GetCurrentLowered\(\s*s\s*,\s*length\s*\)"),
        lambda _match: f"sc.GetCurrentLowered({placeholder}.get(), length)",
        relpath,
        "MySQL GetCurrentLowered uses",
    )
    if lowered_count != 2:
        fail(f"{relpath}: MySQL GetCurrentLowered count {lowered_count} != 2")
    add_count(counts, "local_identifier_rewrites", lowered_count)
    text, inlist_count = replace_code_regex(
        text,
        re.compile(r"\bkeywordlists\[([0-9]+)\]->InList\(\s*s\s*\)"),
        lambda match: f"keywordlists[{match.group(1)}]->InList({placeholder}.get())",
        relpath,
        "MySQL InList uses",
    )
    if inlist_count != 8:
        fail(f"{relpath}: MySQL InList(s) count {inlist_count} != 8")
    add_count(counts, "local_identifier_rewrites", inlist_count)
    text, offset_count = replace_code_regex(
        text,
        re.compile(r"\bkeywordlists\[4\]->InList\(\s*&\s*s\s*\[\s*2\s*\]\s*\)"),
        lambda _match: f"keywordlists[4]->InList(&{placeholder}.get()[2])",
        relpath,
        "MySQL InList(&s[2]) use",
    )
    if offset_count != 1:
        fail(f"{relpath}: MySQL InList(&s[2]) count {offset_count} != 1")
    add_count(counts, "local_identifier_rewrites", offset_count)
    return text.replace(placeholder, "s")


def transform_dmis_local_array(text: str, relpath: str, counts: dict[str, int]) -> str:
    start = text.find("void SCI_METHOD LexerDMIS::Fold")
    if start < 0:
        fail(f"{relpath}: missing DMIS Fold")
    end = text.find("extern const LexerModule lmDMIS", start)
    if end < 0:
        fail(f"{relpath}: missing DMIS module declaration")
    placeholder = "__PRTLS_CODEARRAY_DMIS_TMP__"
    region = text[start:end]
    if placeholder in region:
        fail(f"{relpath}: placeholder collision")
    region, declaration_count = replace_code_regex(
        region,
        re.compile(r"\bchar\s*\*\s*tmpStr\s*;"),
        lambda _match: f"portals::detail::CodeArray<char> {placeholder};",
        relpath,
        "DMIS local tmpStr declaration",
    )
    if declaration_count != 1:
        fail(f"{relpath}: DMIS local tmpStr declaration count {declaration_count} != 1")
    add_count(counts, "local_array_declaration")
    region, allocation_count = replace_code_regex(
        region,
        re.compile(r"\btmpStr\s*=\s*new\s+char\s*\[\s*MAX_STR_LEN\s*\]\s*;"),
        lambda _match: (
            f"{placeholder} = portals::detail::codeVendorMakeDefaultArray<char>(MAX_STR_LEN);"
        ),
        relpath,
        "DMIS local tmpStr allocation",
    )
    if allocation_count != 1:
        fail(f"{relpath}: DMIS local tmpStr allocation count {allocation_count} != 1")
    add_count(counts, "local_array_default_init")
    region, delete_count = replace_code_regex(
        region,
        re.compile(r"\bdelete\s*\[\s*\]\s*tmpStr\s*;"),
        "",
        relpath,
        "DMIS local tmpStr delete",
    )
    if delete_count != 1:
        fail(f"{relpath}: DMIS local tmpStr delete count {delete_count} != 1")
    add_count(counts, "local_array_delete_removed", delete_count)
    region, use_count = replace_code_regex(
        region,
        re.compile(r"\btmpStr\b"),
        lambda _match: "tmpStr.get()",
        relpath,
        "DMIS local tmpStr uses",
    )
    if use_count != 8:
        fail(f"{relpath}: DMIS local tmpStr use count {use_count} != 8")
    add_count(counts, "local_identifier_rewrites", use_count)
    region, uppercase_count = replace_code_regex(
        region,
        re.compile(r"\btmpStr\.get\(\)\s*=\s*this->UpperCase\(\s*tmpStr\.get\(\)\s*\)\s*;"),
        lambda _match: "(void)this->UpperCase(tmpStr.get());",
        relpath,
        "DMIS Fold UpperCase reassignment",
    )
    if uppercase_count != 1:
        fail(f"{relpath}: DMIS Fold UpperCase count {uppercase_count} != 1")
    add_count(counts, "dmis_fold_uppercase_rewrite", uppercase_count)
    region = region.replace(placeholder, "tmpStr")
    return text[:start] + region + text[end:]


def transform_lazy_token_buffers(relpath: str, text: str, counts: dict[str, int]) -> str:
    """Replace unconditional whole-input word buffers with token-local CodeString."""
    expected = {
        "lexers/LexConf.cxx": {"clears": 2, "pushes": 4, "terminators": 2, "c_str": 5},
        "lexers/LexCrontab.cxx": {"clears": 2, "pushes": 4, "terminators": 2, "c_str": 3},
        "lexers/LexInno.cxx": {"clears": 3, "pushes": 4, "terminators": 3, "c_str": 9},
    }.get(relpath)
    if expected is None:
        return text

    def replace_expected(pattern: str, replacement, label: str, key: str, count: int) -> None:
        nonlocal text
        text, actual = replace_code_regex(text, re.compile(pattern), replacement, relpath, label)
        if actual != count:
            fail(f"{relpath}: {label} count {actual} != {count}")
        add_count(counts, key, count)

    replace_expected(
        r"\bchar\s*\*\s*buffer\s*=\s*new\s+char\s*\[\s*length\s*\+\s*1\s*\]\s*;",
        "std::string buffer;",
        "lazy token buffer declaration",
        "lazy_token_buffer_declarations",
        1,
    )
    replace_expected(
        r"\bSci_Position\s+bufferCount\s*=\s*0\s*;",
        "",
        "lazy token buffer counter declaration",
        "lazy_token_buffer_counters_removed",
        1,
    )
    replace_expected(
        r"\bbufferCount\s*=\s*0\s*;",
        "buffer.clear();",
        "lazy token buffer clear",
        "lazy_token_buffer_clears",
        expected["clears"],
    )
    replace_expected(
        r"\bbuffer\s*\[\s*bufferCount\+\+\s*\]\s*=\s*([^;]+);",
        lambda match: f"buffer.push_back({match.group(1).strip()});",
        "lazy token buffer push",
        "lazy_token_buffer_pushes",
        expected["pushes"],
    )
    terminator_pattern = re.compile(r"\bbuffer\s*\[\s*bufferCount\s*\]\s*=\s*'\\0'\s*;")
    text, terminator_count = terminator_pattern.subn("", text)
    if terminator_count != expected["terminators"]:
        fail(f"{relpath}: lazy token buffer terminator count {terminator_count} != {expected['terminators']}")
    add_count(counts, "lazy_token_buffer_null_terminators_removed", terminator_count)
    replace_expected(
        r"\b(InList|strchr|CompareCaseInsensitive)\(\s*buffer\b",
        lambda match: f"{match.group(1)}(buffer.c_str()",
        "lazy token buffer C API use",
        "lazy_token_buffer_c_str_rewrites",
        expected["c_str"],
    )
    replace_expected(
        r"\bdelete\s*\[\s*\]\s*buffer\s*;",
        "",
        "lazy token buffer delete",
        "lazy_token_buffer_deletes_removed",
        1,
    )
    for is_code, chunk in split_segments(text):
        if not is_code:
            continue
        if re.search(r"\bbufferCount\b", chunk):
            fail(f"{relpath}: leftover bufferCount after lazy token transform")
        if re.search(r"\bbuffer\s*\[", chunk):
            fail(f"{relpath}: leftover indexed buffer after lazy token transform")
        if re.search(r"\bdelete\s*\[\s*\]\s*buffer\b", chunk):
            fail(f"{relpath}: leftover buffer delete after lazy token transform")
    return text


def transform_local_arrays(relpath: str, text: str, counts: dict[str, int]) -> str:
    if relpath == "lexers/LexFortran.cxx":
        text = transform_simple_local_array(
            text,
            relpath,
            counts,
            "bool",
            "comL",
            r"\bbool\s*\*\s*comL\s*=\s*new\s+bool\s*\[\s*([^\[\]]+?)\s*\]\s*;",
            1,
            7,
        )
        return transform_simple_local_array(
            text,
            relpath,
            counts,
            "Sci_Position",
            "nComCol",
            r"\bSci_Position\s*\*\s*nComCol\s*=\s*new\s+Sci_Position\s*\[\s*([^\[\]]+?)\s*\]\s*;",
            1,
            7,
        )
    if relpath == "lexers/LexMySQL.cxx":
        return transform_mysql_local_arrays(text, relpath, counts)
    if relpath == "lexers/LexOpal.cxx":
        return transform_simple_local_array(
            text,
            relpath,
            counts,
            "char",
            "ide",
            r"\bchar\s*\*\s*ide\s*=\s*new\s+char\s*\[\s*([^\[\]]+?)\s*\]\s*;",
            4,
            5,
        )
    if relpath == "lexers/LexDMIS.cxx":
        return transform_dmis_local_array(text, relpath, counts)
    return text


def transform_single_pass_history(relpath: str, text: str, counts: dict[str, int]) -> str:
    """Guard only reviewed restart caches; preserve normal vendor default path."""
    rewrites: list[tuple[str, str, int]] = []
    if relpath == "lexers/LexCPP.cxx":
        rewrites = [
            ("vlls.Add(lineCurrent, preproc);", "if (!portals::detail::codeVendorSinglePass()) vlls.Add(lineCurrent, preproc);", 4),
            ("SparseState<std::string> rawSTNew(lineCurrent);", "SparseState<std::string> rawSTNew(lineCurrent);\n\tbool portalsRawStateRecorded = false;", 1),
            ("rawSTNew.Set(lineCurrent-1, rawStringTerminator);", "if (portals::detail::codeVendorSinglePass()) portalsRawStateRecorded = true; else rawSTNew.Set(lineCurrent-1, rawStringTerminator);", 1),
            ("rawSTNew.Set(lineCurrent - 1, rawStringTerminator);", "if (portals::detail::codeVendorSinglePass()) portalsRawStateRecorded = true; else rawSTNew.Set(lineCurrent - 1, rawStringTerminator);", 1),
            ("interpolatingAtEol[sc.currentLine] = interpolatingStack;", "if (!portals::detail::codeVendorSinglePass()) interpolatingAtEol[sc.currentLine] = interpolatingStack;", 1),
            ("ppDefineHistory.emplace_back(lineCurrent, def.name, def.value, false, def.arguments);", "if (!portals::detail::codeVendorSinglePass()) ppDefineHistory.emplace_back(lineCurrent, def.name, def.value, false, def.arguments);", 1),
            ('ppDefineHistory.emplace_back(lineCurrent, key, "", true, "");', 'if (!portals::detail::codeVendorSinglePass()) ppDefineHistory.emplace_back(lineCurrent, key, "", true, "");', 1),
            ("const bool rawStringsChanged = rawStringTerminators.Merge(rawSTNew, lineCurrent);", "const bool rawStringsChanged = portals::detail::codeVendorSinglePass() ? portalsRawStateRecorded : rawStringTerminators.Merge(rawSTNew, lineCurrent);", 1),
        ]
    elif relpath == "lexers/LexPython.cxx":
        rewrites = [("ftripleStateAtEol.insert({sc.currentLine, fstringStateStack});", "if (!portals::detail::codeVendorSinglePass()) ftripleStateAtEol.insert({sc.currentLine, fstringStateStack});", 1)]
    elif relpath == "lexers/LexVerilog.cxx":
        rewrites = [
            ("LinePPState preproc = vlls.ForLine(curLine);",
             "LinePPState preproc = portals::detail::codeVendorSinglePass() ? LinePPState() : vlls.ForLine(curLine);", 1),
            ("vlls.Add(curLine, preproc);",
             "if (!portals::detail::codeVendorSinglePass()) vlls.Add(curLine, preproc);", 3),
            ("ppDefineHistory.push_back(PPDefinition(curLine, key, value, false, args));",
             "if (!portals::detail::codeVendorSinglePass()) ppDefineHistory.push_back(PPDefinition(curLine, key, value, false, args));", 1),
            ("ppDefineHistory.push_back(PPDefinition(curLine, key, value));",
             "if (!portals::detail::codeVendorSinglePass()) ppDefineHistory.push_back(PPDefinition(curLine, key, value));", 1),
            ('ppDefineHistory.push_back(PPDefinition(curLine, itDef->first, "", true));',
             'if (!portals::detail::codeVendorSinglePass()) ppDefineHistory.push_back(PPDefinition(curLine, itDef->first, "", true));', 1),
            ('ppDefineHistory.push_back(PPDefinition(curLine, key, "", true));',
             'if (!portals::detail::codeVendorSinglePass()) ppDefineHistory.push_back(PPDefinition(curLine, key, "", true));', 1),
        ]
    for old, new, expected in rewrites:
        if text.count(old) != expected:
            fail(f"{relpath}: single-pass history guard count mismatch for {old}")
        text = text.replace(old, new)
        add_count(counts, "single_pass_history_guard", expected)
    return text


def transform_pinned_lexer_grammar(relpath: str, text: str, counts: dict[str, int]) -> str:
    """Apply reviewed narrow grammar fixes to pinned lexers with exact anchors."""
    rewrites: list[tuple[str, str, int]] = []
    count_key = ""
    if relpath == "lexers/LexASY.cxx":
        count_key = "pinned_lexer_grammar_asy"
        rewrites = [
            (
                "\tStyleContext sc(startPos, length, initStyle, styler);",
                "\tbool numberDecimal = false;\n"
                "\tbool numberExponent = false;\n"
                "\tbool numberExponentSign = false;\n"
                "\n"
                "\tStyleContext sc(startPos, length, initStyle, styler);",
                1,
            ),
            (
                "\t\t\tcase SCE_ASY_NUMBER:\n"
                "\t\t\t\tif (!setWord.Contains(sc.ch)) {\n"
                "\t\t\t\t\tsc.SetState(SCE_ASY_DEFAULT);\n"
                "\t\t\t\t}\n"
                "\t\t\t\tbreak;",
                "\t\t\tcase SCE_ASY_NUMBER: {\n"
                "\t\t\t\tbool keep = false;\n"
                "\t\t\t\tif (IsADigit(sc.ch)) {\n"
                "\t\t\t\t\tkeep = true;\n"
                "\t\t\t\t} else if (sc.ch == '.') {\n"
                "\t\t\t\t\tif (!numberDecimal && !numberExponent && IsADigit(sc.GetRelativeCharacter(1))) {\n"
                "\t\t\t\t\t\tnumberDecimal = true;\n"
                "\t\t\t\t\t\tkeep = true;\n"
                "\t\t\t\t\t}\n"
                "\t\t\t\t} else if ((sc.ch == 'e' || sc.ch == 'E') && !numberExponent) {\n"
                "\t\t\t\t\tconst int next = sc.GetRelativeCharacter(1);\n"
                "\t\t\t\t\tif (IsADigit(next) ||\n"
                "\t\t\t\t\t\t((next == '+' || next == '-') && IsADigit(sc.GetRelativeCharacter(2)))) {\n"
                "\t\t\t\t\t\tnumberExponent = true;\n"
                "\t\t\t\t\t\tnumberExponentSign = (next == '+' || next == '-');\n"
                "\t\t\t\t\t\tkeep = true;\n"
                "\t\t\t\t\t}\n"
                "\t\t\t\t} else if ((sc.ch == '+' || sc.ch == '-') && numberExponent && numberExponentSign &&\n"
                "\t\t\t\t\tIsADigit(sc.GetRelativeCharacter(1))) {\n"
                "\t\t\t\t\tnumberExponentSign = false;\n"
                "\t\t\t\t\tkeep = true;\n"
                "\t\t\t\t}\n"
                "\t\t\t\tif (!keep)\n"
                "\t\t\t\t\tsc.SetState(SCE_ASY_DEFAULT);\n"
                "\t\t\t\tbreak;\n"
                "\t\t\t}",
                1,
            ),
            (
                "\t\t\t} else if (isoperator(static_cast<char>(sc.ch))) {\n"
                "\t\t\t\tsc.SetState(SCE_ASY_OPERATOR);",
                "\t\t\t} else if (IsADigit(sc.ch) ||\n"
                "\t\t\t\t(sc.ch == '.' && IsADigit(sc.chNext) && !setWord.Contains(sc.chPrev))) {\n"
                "\t\t\t\tnumberDecimal = (sc.ch == '.');\n"
                "\t\t\t\tnumberExponent = false;\n"
                "\t\t\t\tnumberExponentSign = false;\n"
                "\t\t\t\tsc.SetState(SCE_ASY_NUMBER);\n"
                "\t\t\t} else if (isoperator(static_cast<char>(sc.ch))) {\n"
                "\t\t\t\tsc.SetState(SCE_ASY_OPERATOR);",
                1,
            ),
        ]
    elif relpath == "lexers/LexSML.cxx":
        count_key = "pinned_lexer_grammar_sml_eof"
        rewrites = [
            (
                "\t\t\tstyler.ColourTo(chColor, sc.state), sc.ChangeState(state2);",
                "\t\t\t// The StyleContext sentinel is not a document byte.\n"
                "\t\t\tstyler.ColourTo(chColor < styler.Length() ? chColor : styler.Length() - 1, sc.state),\n"
                "\t\t\t\tsc.ChangeState(state2);",
                1,
            ),
        ]
    elif relpath == "lexers/LexGui4Cli.cxx":
        count_key = "pinned_lexer_grammar_gui4cli_eof"
        rewrites = [
            (
                "\t\t\t\telse if (sc.state != SCE_GC_COMMENTBLOCK)\n",
                "\t\t\t\tif (sc.state != SCE_GC_COMMENTBLOCK)\n",
                1,
            ),
            (
                "styler.ColourTo(",
                "colourToDocument(styler, ",
                17,
            ),
            (
                "#define debug Platform::DebugPrintf\n",
                "#define debug Platform::DebugPrintf\n"
                "\n"
                "// Direct legacy colour calls may include the StyleContext EOF sentinel.\n"
                "// Clip that sentinel only; no byte or synthetic newline is appended.\n"
                "static void colourToDocument(Accessor &styler, Sci_PositionU pos, int style) {\n"
                "\tconst auto length = static_cast<Sci_PositionU>(styler.Length());\n"
                "\tconst auto end = pos + 1; // unsigned -1 denotes the empty prefix\n"
                "\tstyler.ColourTo(end > length ? length - 1 : pos, style);\n"
                "}\n",
                1,
            ),
        ]
    elif relpath == "lexers/LexMetapost.cxx":
        count_key = "pinned_lexer_grammar_metapost"
        rewrites = [
            (
                "using namespace Lexilla;\n",
                "using namespace Lexilla;\n"
                "\n"
                "// Local pinned-lexer styles; upstream 0..6 remain unchanged.\n"
                "static constexpr int SCE_METAPOST_COMMENT = 7;\n"
                "static constexpr int SCE_METAPOST_NUMBER = 8;\n",
                1,
            ),
            (
                "    bool inTeX     = false ;\n"
                "\tbool inComment = false ;\n"
                "\tbool inString  = false ;\n"
                "\tbool inClause  = false ;",
                "    bool inTeX     = false ;\n"
                "\tbool inComment = false ;\n"
                "\tbool inString  = false ;\n"
                "\tbool inClause  = false ;\n"
                "\tbool inNumberDecimal = false ;",
                1,
            ),
            (
                "\t\t\tif (isMETAPOSTcomment(sc.ch)) {\n"
                "\t\t\t\tif (! inTeX) {\n"
                "\t\t\t\t\tsc.SetState(SCE_METAPOST_SYMBOL) ;\n"
                "\t\t\t\t\tsc.ForwardSetState(SCE_METAPOST_DEFAULT) ;\n"
                "\t\t\t\t\tinComment = ! processComment ;",
                "\t\t\tif (isMETAPOSTcomment(sc.ch)) {\n"
                "\t\t\t\tif (! inTeX) {\n"
                "\t\t\t\t\tsc.SetState(SCE_METAPOST_COMMENT) ;\n"
                "\t\t\t\t\tinComment = ! processComment ;",
                1,
            ),
            (
                "\t\t\t} else if (isMETAPOSTthree(sc.ch)) {",
                "\t\t\t} else if (! inTeX && sc.ch == '.' && isMETAPOSTnumber(sc.chNext) &&\n"
                "\t\t\t\t((sc.state == SCE_METAPOST_NUMBER && ! inNumberDecimal) ||\n"
                "\t\t\t\t (sc.state != SCE_METAPOST_NUMBER && sc.chPrev != '.'))) {\n"
                "\t\t\t\tif (sc.state != SCE_METAPOST_NUMBER) {\n"
                "\t\t\t\t\tinNumberDecimal = false ;\n"
                "\t\t\t\t\tsc.SetState(SCE_METAPOST_NUMBER) ;\n"
                "\t\t\t\t}\n"
                "\t\t\t\tinNumberDecimal = true ;\n"
                "\t\t\t} else if (isMETAPOSTthree(sc.ch)) {",
                1,
            ),
            (
                "\t\t\t} else if (isMETAPOSTnumber(sc.ch)) {\n"
                "\t\t\t\t// rather redundant since for the moment we don't handle numbers\n"
                "\t\t\t\tsc.SetState(SCE_METAPOST_TEXT) ;",
                "\t\t\t} else if (isMETAPOSTnumber(sc.ch)) {\n"
                "\t\t\t\tif (inTeX) {\n"
                "\t\t\t\t\tsc.SetState(SCE_METAPOST_TEXT) ;\n"
                "\t\t\t\t} else if (sc.state != SCE_METAPOST_NUMBER) {\n"
                "\t\t\t\t\tinNumberDecimal = false ;\n"
                "\t\t\t\t\tsc.SetState(SCE_METAPOST_NUMBER) ;\n"
                "\t\t\t\t}",
                1,
            ),
        ]
    elif relpath == "lexers/LexMagik.cxx":
        count_key = "pinned_lexer_grammar_magik"
        rewrites = [
            (
                "\tStyleContext sc(startPos, length, initStyle, styler);",
                "\tStyleContext sc(startPos, length, initStyle, styler);\n"
                "    bool numberDecimal = false;",
                1,
            ),
            (
                "            // Operators\n",
                "            // Numeric literal\n"
                "            else if(IsADigit(sc.ch) && !IsAlNum(sc.chPrev) && sc.chPrev != '.') {\n"
                "                numberDecimal = false;\n"
                "                sc.SetState(SCE_MAGIK_NUMBER);\n"
                "            }\n"
                "\n"
                "            // Operators\n",
                1,
            ),
            (
                "\t    // It is an operator\n",
                "\t    // It is a number\n"
                "\t    else if(sc.state == SCE_MAGIK_NUMBER) {\n"
                "\t        bool consumed = false;\n"
                "\t        if(IsADigit(sc.ch)) {\n"
                "\t            consumed = true;\n"
                "\t        } else if(sc.ch == '.' && !numberDecimal && IsADigit(sc.chNext)) {\n"
                "\t            numberDecimal = true;\n"
                "\t            consumed = true;\n"
                "\t        }\n"
                "\t        if(!consumed) {\n"
                "\t            sc.SetState(SCE_MAGIK_DEFAULT);\n"
                "\t            goto repeat;\n"
                "\t        }\n"
                "\t    }\n"
                "\n"
                "\t    // It is an operator\n",
                1,
            ),
        ]
    elif relpath == "lexers/LexPB.cxx":
        count_key = "pinned_lexer_grammar_powerbasic"
        rewrites = [
            (
                "    StyleContext sc(startPos, length, initStyle, styler);\n"
                "\n"
                "    for (; sc.More(); sc.Forward()) {\n"
                "        switch (sc.state)",
                "    StyleContext sc(startPos, length, initStyle, styler);\n"
                "\n"
                "    bool atLinePrefix = true;\n"
                "    for (; sc.More(); sc.Forward()) {\n"
                "        if (sc.atLineStart) {\n"
                "            atLinePrefix = true;\n"
                "        }\n"
                "        switch (sc.state)",
                1,
            ),
            (
                "            case SCE_B_ASM:\n"
                "            {\n"
                "                if (sc.atLineEnd) {sc.SetState(SCE_B_DEFAULT);}\n"
                "                break;\n"
                "            }\n"
                "        }  //switch (sc.state)",
                "            case SCE_B_ASM:\n"
                "            {\n"
                "                if (sc.atLineEnd) {sc.SetState(SCE_B_DEFAULT);}\n"
                "                break;\n"
                "            }\n"
                "            case SCE_B_PREPROCESSOR:\n"
                "            {\n"
                "                if (sc.atLineEnd) {sc.SetState(SCE_B_DEFAULT);}\n"
                "                break;\n"
                "            }\n"
                "        }  //switch (sc.state)",
                1,
            ),
            (
                "            else if (sc.ch == '#') {sc.SetState(SCE_B_KEYWORD);}\n"
                "            else if (sc.ch == '!') {sc.SetState(SCE_B_ASM);}\n"
                "            else if (isoperator(static_cast<char>(sc.ch)) || (sc.ch == '\\\\')) {sc.SetState(SCE_B_OPERATOR);}\n"
                "        }\n"
                "    }      //for (; sc.More(); sc.Forward())",
                "            else if (sc.ch == '#' && atLinePrefix) {sc.SetState(SCE_B_PREPROCESSOR);}\n"
                "            else if (sc.ch == '#') {sc.SetState(SCE_B_KEYWORD);}\n"
                "            else if (sc.ch == '!') {sc.SetState(SCE_B_ASM);}\n"
                "            else if (isoperator(static_cast<char>(sc.ch)) || (sc.ch == '\\\\')) {sc.SetState(SCE_B_OPERATOR);}\n"
                "        }\n"
                "        if (sc.ch != ' ' && sc.ch != '\\t') {\n"
                "            atLinePrefix = false;\n"
                "        }\n"
                "    }      //for (; sc.More(); sc.Forward())",
                1,
            ),
        ]
    for old, new, expected in rewrites:
        actual = text.count(old)
        if actual != expected:
            fail(f"{relpath}: pinned lexer grammar anchor count mismatch for {count_key}: "
                 f"found {actual}, expected {expected}: {old!r}")
        text = text.replace(old, new)
        add_count(counts, count_key, expected)
    return text


def mask_non_code(text: str) -> str:
    pieces: list[str] = []
    for is_code, chunk in split_segments(text):
        if is_code:
            pieces.append(chunk)
        else:
            pieces.append("".join(ch if ch in "\r\n" else " " for ch in chunk))
    masked = "".join(pieces)
    if len(masked) != len(text):
        fail("internal mask length mismatch")
    return masked


def analyze_preprocessor(text: str) -> tuple[list[tuple[int, int, str]], str, str]:
    masked = mask_non_code(text)
    lines = masked.splitlines(keepends=True)
    spans: list[tuple[int, int, str]] = []
    offset = 0
    i = 0
    while i < len(lines):
        line = lines[i]
        if line.lstrip().startswith("#"):
            start = offset
            logical = line
            j = i
            while logical.rstrip("\r\n").endswith("\\") and j + 1 < len(lines):
                j += 1
                logical += lines[j]
            end = start + len(logical)
            match = re.match(r"\s*#\s*([A-Za-z_]\w*)", line)
            spans.append((start, end, match.group(1) if match else ""))
            offset = end
            i = j + 1
        else:
            offset += len(line)
            i += 1
    chars = list(masked)
    for start, end, _directive in spans:
        for k in range(start, end):
            if chars[k] not in "\r\n":
                chars[k] = " "
    return spans, masked, "".join(chars)


def transform_namespace_identifier(relpath: str, text: str, counts: dict[str, int]) -> str:
    """Rename only comment/literal-aware C++ identifier token Lexilla."""
    spans, masked, _blanked = analyze_preprocessor(text)
    for start, end, _directive in spans:
        if re.search(r"\bLexilla\b", masked[start:end]):
            fail(f"{relpath}: refusing to rename Lexilla token inside preprocessor directive")
    rename_count = 0
    pieces: list[str] = []
    for is_code, chunk in split_segments(text):
        if not is_code:
            pieces.append(chunk)
            continue

        def replace_token(_match: re.Match[str]) -> str:
            nonlocal rename_count
            rename_count += 1
            return PRIVATE_NAMESPACE

        pieces.append(re.sub(r"\bLexilla\b", replace_token, chunk))
    if rename_count == 0:
        fail(f"{relpath}: missing expected Lexilla identifier token for namespace rename")
    add_count(counts, "lexilla_namespace_identifier_renames", rename_count)
    return "".join(pieces)


def wrap_lexer_namespace(relpath: str, text: str, counts: dict[str, int]) -> str:
    """Wrap all lexer code after the last include in one private namespace."""
    spans, _masked, blanked = analyze_preprocessor(text)
    depth = 0
    last_include: tuple[int, int] | None = None
    last_include_depth = 0
    for start, end, directive in spans:
        if directive in ("if", "ifdef", "ifndef"):
            depth += 1
        elif directive == "endif":
            if depth <= 0:
                fail(f"{relpath}: namespace wrapper unsafe: unmatched #endif")
            depth -= 1
        elif directive in ("else", "elif"):
            if depth <= 0:
                fail(f"{relpath}: namespace wrapper unsafe: unmatched #{directive}")
        elif directive in ("include", "include_next"):
            last_include = (start, end)
            last_include_depth = depth
    if depth != 0:
        fail(f"{relpath}: namespace wrapper unsafe: unbalanced preprocessor conditionals at EOF")
    if last_include is None:
        fail(f"{relpath}: namespace wrapper unsafe: no #include directive")
    if last_include_depth != 0:
        fail(f"{relpath}: namespace wrapper unsafe: last #include inside conditional depth {last_include_depth}")
    last_start, last_end = last_include
    if blanked[:last_start].strip():
        fail(f"{relpath}: namespace wrapper unsafe: C++ tokens before last #include")
    newline = "\r\n" if "\r\n" in text else "\n"
    opening = f"namespace {PRIVATE_NAMESPACE} {{"
    closing = f"}} // namespace {PRIVATE_NAMESPACE}"
    wrapped = text[:last_end] + opening + newline + text[last_end:]
    if not wrapped.endswith(("\n", "\r")):
        wrapped += newline
    wrapped += closing + newline
    add_count(counts, "lexer_namespace_wrappers")
    return wrapped


def transform_file(relpath: str, text: str) -> tuple[str, dict[str, int]]:
    counts: dict[str, int] = {}
    text = transform_lazy_token_buffers(relpath, text, counts)
    text = transform_local_arrays(relpath, text, counts)
    text = transform_single_pass_history(relpath, text, counts)
    text = transform_pinned_lexer_grammar(relpath, text, counts)
    pieces: list[str] = []
    for is_code, chunk in split_segments(text):
        pieces.append(transform_code_segment(chunk, relpath, counts) if is_code else chunk)
    text = "".join(pieces)
    if relpath == "lexlib/WordList.cxx":
        text, index_count = replace_code_regex(
            text,
            re.compile(r"\b(keywords|listTemp|wordsTemp)\s*\["),
            lambda match: f"{match.group(1)}.get()[",
            relpath,
            "WordList CodeArray indexing",
        )
        if index_count != 5:
            fail(f"{relpath}: WordList CodeArray indexing count {index_count} != 5")
        add_count(counts, "wordlist_code_array_index_rewrites", index_count)
    text = transform_namespace_identifier(relpath, text, counts)
    if relpath.startswith("lexers/"):
        text = wrap_lexer_namespace(relpath, text, counts)
    return text, counts


def audit_file(relpath: str, text: str, derived: set[str]) -> None:
    for is_code, chunk in split_segments(text):
        if not is_code:
            continue
        forbidden = FORBIDDEN_STD_RE.search(chunk)
        if forbidden:
            fail(f"{relpath}: unaccounted dynamic-form token {forbidden.group(0)!r}")
        forbidden_function = FORBIDDEN_FUNCTION_RE.search(chunk)
        if forbidden_function:
            fail(f"{relpath}: unaccounted allocation function {forbidden_function.group(0)!r}")
        if re.search(r"\boperator\s+new\b", chunk):
            fail(f"{relpath}: unaccounted operator new form")
        if re.search(r"\bnew\s*\(", chunk):
            fail(f"{relpath}: unaccounted placement/nothrow new form")
        if re.search(r"\bnew\s+[A-Za-z_]\w*(?:\s*\*)?\s*\[", chunk):
            fail(f"{relpath}: unaccounted raw array new remains")
        if re.search(r"\bdelete\s*\[\s*\]", chunk):
            fail(f"{relpath}: unaccounted raw array delete remains")
        for declaration in re.finditer(r"\bCodeArray\s*<[^<>]+>\s+([A-Za-z_]\w*)", chunk):
            variable = declaration.group(1)
            if re.search(r"\b" + re.escape(variable) + r"\s*\[", chunk):
                fail(f"{relpath}: CodeArray variable {variable!r} used with unrewritten [] indexing")
        all_new = list(ALL_NEW_RE.finditer(chunk))
        target_new = list(RAW_NEW_RE.finditer(chunk))
        if len(all_new) != len(target_new):
            fail(f"{relpath}: unaccounted new expression shape")
        for match in target_new:
            target = match.group(1)
            if target not in {"WordList", "LexerCPP"} and target not in derived:
                fail(f"{relpath}: unexpected new target type {target!r}")
        for match in ALL_DELETE_RE.finditer(chunk):
            prefix = chunk[:match.start()].rstrip()
            if prefix.endswith("=") or re.search(r"\boperator$", prefix):
                continue
            tail = chunk[match.end():]
            semi = tail.find(";")
            if semi < 0:
                fail(f"{relpath}: unaccounted delete without terminator")
            expression = tail[:semi].strip()
            if expression == "this":
                continue
            if re.fullmatch(r"keyWordLists\s*\[\s*\w+\s*\]", expression):
                continue
            fail(f"{relpath}: unaccounted delete expression {expression!r}")


def inject_class_allocators(text: str, class_name: str, relpath: str) -> tuple[str, int]:
    class_token = f"class {class_name}"
    class_pos = text.find(class_token)
    if class_pos < 0:
        fail(f"{relpath}: missing class {class_name}")
    public_pos = text.find("public:\n", class_pos)
    if public_pos < 0:
        fail(f"{relpath}: missing public section for {class_name}")
    insert_at = public_pos + len("public:\n")
    block = (
        "\tstatic void *operator new(std::size_t size) {\n"
        "\t\treturn portals::detail::codeVendorAllocatePayload(size, alignof(std::max_align_t));\n"
        "\t}\n"
        "\tstatic void *operator new(std::size_t size, std::align_val_t alignment) {\n"
        "\t\treturn portals::detail::codeVendorAllocatePayload(size, static_cast<std::size_t>(alignment));\n"
        "\t}\n"
        "\tstatic void operator delete(void *pointer) noexcept {\n"
        "\t\tportals::detail::codeVendorDeallocatePayload(pointer);\n"
        "\t}\n"
        "\tstatic void operator delete(void *pointer, std::size_t) noexcept {\n"
        "\t\tportals::detail::codeVendorDeallocatePayload(pointer);\n"
        "\t}\n"
        "\tstatic void operator delete(void *pointer, std::align_val_t) noexcept {\n"
        "\t\tportals::detail::codeVendorDeallocatePayload(pointer);\n"
        "\t}\n"
        "\tstatic void operator delete(void *pointer, std::size_t, std::align_val_t) noexcept {\n"
        "\t\tportals::detail::codeVendorDeallocatePayload(pointer);\n"
        "\t}\n"
    )
    return text[:insert_at] + block + text[insert_at:], 1


def apply_dmis_patch(original: str, patch_text: str) -> tuple[str, int]:
    normalized = patch_text.replace("\r\n", "\n")
    lines = normalized.splitlines(keepends=True)
    hunk_index = next((i for i, line in enumerate(lines) if line.startswith("@@")), -1)
    if hunk_index < 0:
        fail("DMIS patch has no hunk")
    if sum(1 for line in lines if line.startswith("@@")) != 1:
        fail("DMIS patch must contain exactly one hunk")
    if not any(line.startswith("--- a/lexers/LexDMIS.cxx") for line in lines[:hunk_index]):
        fail("DMIS patch does not target lexers/LexDMIS.cxx")
    old_parts: list[str] = []
    new_parts: list[str] = []
    for line in lines[hunk_index + 1:]:
        if line.startswith("\\"):
            continue
        if line.startswith(" "):
            old_parts.append(line[1:])
            new_parts.append(line[1:])
        elif line.startswith("-"):
            old_parts.append(line[1:])
        elif line.startswith("+"):
            new_parts.append(line[1:])
        elif line.startswith("@@") or line.startswith("diff ") or line.startswith("--- "):
            break
        else:
            fail(f"DMIS patch unrecognized line: {line!r}")
    old_block = "".join(old_parts)
    new_block = "".join(new_parts)
    if not old_block or original.count(old_block) != 1:
        fail("DMIS patch old fragment does not match exactly once")
    return original.replace(old_block, new_block, 1), 1


def collect_derived(texts: list[str]) -> set[str]:
    edges: dict[str, set[str]] = {}
    for text in texts:
        for match in CLASS_DECL_RE.finditer(text):
            derived_name = match.group(1)
            base = match.group(2).split("::")[-1]
            edges.setdefault(derived_name, set()).add(base)
    derived = {"DefaultLexer", "LexerBase"}
    changed = True
    while changed:
        changed = False
        for name, bases in edges.items():
            if name not in derived and bases & derived:
                derived.add(name)
                changed = True
    return derived


def collect_modules(relpaths: list[str], texts: dict[str, str]) -> list[tuple[str, str]]:
    modules: list[tuple[str, str]] = []
    seen_symbols: set[str] = set()
    seen_names: set[str] = set()
    for relpath in relpaths:
        if not relpath.startswith("lexers/"):
            continue
        text = texts[relpath]
        for match in MODULE_DECL_RE.finditer(text):
            symbol = match.group(1)
            args = match.group(2)
            literal = STRING_LITERAL_RE.search(args)
            if not literal:
                fail(f"{relpath}: module {symbol} lacks language-name string")
            language_name = literal.group(1)
            if symbol in seen_symbols:
                fail(f"duplicate module symbol {symbol}")
            if language_name in seen_names:
                fail(f"duplicate module language name {language_name}")
            seen_symbols.add(symbol)
            seen_names.add(language_name)
            modules.append((symbol, language_name))
    if len(modules) != EXPECTED_MODULE_COUNT:
        fail(f"module count {len(modules)} != expected {EXPECTED_MODULE_COUNT}")
    modules.sort(key=lambda item: (item[1], item[0]))
    return modules


def top_level_tokens_outside_namespace(text: str, namespace_name: str) -> tuple[list[str], list[str]]:
    _spans, _masked, blanked = analyze_preprocessor(text)
    tokens = re.findall(r"[A-Za-z_]\w*|[^\sA-Za-z0-9_]", blanked)
    stack: list[str] = []
    outside: list[str] = []
    i = 0
    while i < len(tokens):
        token = tokens[i]
        if token == "namespace":
            j = i + 1
            while j < len(tokens) and tokens[j] != "{":
                j += 1
            if j < len(tokens):
                stack.append("ns" if i + 1 < j and tokens[i + 1] == namespace_name else "other-ns")
                i = j + 1
                continue
        if token == "{":
            stack.append("block")
            i += 1
            continue
        if token == "}":
            if stack:
                stack.pop()
            else:
                outside.append(token)
            i += 1
            continue
        if "ns" not in stack:
            outside.append(token)
        i += 1
    return outside, stack


def audit_namespace_isolation(
    relpaths: list[str],
    texts: dict[str, str],
    modules: list[tuple[str, str]],
    factory_text: str,
    factory_counts: dict[str, int],
) -> None:
    symbols = [symbol for symbol, _name in modules]
    if len(symbols) != EXPECTED_MODULE_COUNT:
        fail(f"namespace audit: module count {len(symbols)} != {EXPECTED_MODULE_COUNT}")
    wrapped_count = 0
    module_definitions: list[str] = []
    opening = f"namespace {PRIVATE_NAMESPACE} {{"
    closing = f"}} // namespace {PRIVATE_NAMESPACE}"
    for relpath in relpaths:
        text = texts[relpath]
        _spans, masked, _blanked = analyze_preprocessor(text)
        if re.search(r"\bLexilla\b", masked):
            fail(f"{relpath}: generated Lexilla identifier token remains outside comments/literals")
        if relpath.startswith("lexlib/") and relpath.endswith(".h"):
            outside, stack = top_level_tokens_outside_namespace(text, PRIVATE_NAMESPACE)
            if outside or stack:
                fail(f"{relpath}: lexlib header helper/code outside {PRIVATE_NAMESPACE}: {outside[:8]!r} stack={stack!r}")
        if relpath.startswith("lexers/"):
            if text.count(opening) != 1:
                fail(f"{relpath}: private namespace opening count {text.count(opening)} != 1")
            if text.count(closing) != 1:
                fail(f"{relpath}: private namespace closing count {text.count(closing)} != 1")
            if not text.rstrip().endswith(closing):
                fail(f"{relpath}: private namespace closing is not the final line")
            open_pos = text.find(opening)
            close_pos = text.rfind(closing)
            if not (0 <= open_pos < close_pos):
                fail(f"{relpath}: invalid private namespace wrapper positions")
            for match in MODULE_DECL_RE.finditer(text):
                symbol = match.group(1)
                module_definitions.append(symbol)
                if not (open_pos < match.start() < close_pos):
                    fail(f"{relpath}: module {symbol} definition is outside private namespace")
            wrapped_count += 1
    if wrapped_count != EXPECTED_LEXER_FILE_COUNT:
        fail(f"namespace audit: lexer wrapper count {wrapped_count} != {EXPECTED_LEXER_FILE_COUNT}")
    if len(module_definitions) != len(symbols) or sorted(module_definitions) != sorted(symbols):
        fail("namespace audit: private module definitions do not match modules")

    _spans, factory_masked, _blanked = analyze_preprocessor(factory_text)
    if re.search(r"\bLexilla\b", factory_masked):
        fail("generated factory: Lexilla identifier token remains outside comments/literals")
    if factory_text.count(opening) != 1:
        fail("generated factory: private declaration namespace block count != 1")
    if factory_text.count(closing) != 1:
        fail("generated factory: private declaration namespace closing count != 1")
    ns_start = factory_text.find(opening)
    ns_end = factory_text.rfind(closing)
    declarations = list(re.finditer(r"\bextern\s+const\s+LexerModule\s+([A-Za-z_]\w*)\s*;", factory_text))
    if len(declarations) != len(symbols) or sorted(match.group(1) for match in declarations) != sorted(symbols):
        fail("generated factory: private module declarations do not match modules")
    for match in declarations:
        if not (ns_start < match.start() < ns_end):
            fail(f"generated factory: module declaration {match.group(1)} outside private namespace")
    addresses = list(re.finditer(rf"&\s*{re.escape(PRIVATE_NAMESPACE)}\s*::\s*([A-Za-z_]\w*)", factory_text))
    if len(addresses) != len(symbols) or sorted(match.group(1) for match in addresses) != sorted(symbols):
        fail("generated factory: private qualified module addresses do not match modules")
    qualified_refs = len(re.findall(rf"\b{re.escape(PRIVATE_NAMESPACE)}\s*::", factory_masked))
    if qualified_refs != len(symbols) + 2:
        fail(f"generated factory: private qualified refs {qualified_refs} != {len(symbols) + 2}")
    if factory_counts != {
        "factory_private_module_declarations": len(symbols),
        "factory_private_qualified_refs": len(symbols) + 2,
    }:
        fail(f"generated factory: private counts mismatch {factory_counts!r}")
    for symbol in symbols:
        for match in re.finditer(rf"\b{re.escape(symbol)}\b", factory_masked):
            prefix = factory_masked[max(0, match.start() - len(PRIVATE_NAMESPACE) - 4):match.start()]
            if re.search(rf"\b{re.escape(PRIVATE_NAMESPACE)}\s*::\s*$", prefix):
                continue
            line_start = factory_masked.rfind("\n", 0, match.start()) + 1
            line_end = factory_masked.find("\n", match.start())
            line = factory_masked[line_start:line_end if line_end >= 0 else len(factory_masked)]
            if re.search(rf"\bextern\s+const\s+LexerModule\s+{re.escape(symbol)}\s*;", line):
                continue
            fail(f"generated factory: module symbol {symbol} used without private namespace qualification")
    if factory_text.count("namespace portals::detail {") != 1:
        fail("generated factory: portals::detail boundary namespace count != 1")
    if "Scintilla::ILexer5 *createVendorLexer(std::string_view name)" not in factory_masked:
        fail("generated factory: missing unique createVendorLexer boundary signature")


def generate_vendor_factory(modules: list[tuple[str, str]]) -> tuple[str, dict[str, int]]:
    lines = [
        "// Generated private fixed module table for PRTLS-436 vendor-budget pilot.",
        "// No Lexilla.cxx/CatalogueModules std::vector registry is compiled.",
        '#include "code_vendor_budget.hpp"',
        '#include "LexerModule.h"',
        "",
        f"namespace {PRIVATE_NAMESPACE} {{",
    ]
    for symbol, _name in modules:
        lines.append(f"extern const LexerModule {symbol};")
    lines += [
        f"}} // namespace {PRIVATE_NAMESPACE}",
        "",
        "namespace portals::detail {",
        "namespace {",
        f"const {PRIVATE_NAMESPACE}::LexerModule *const VENDOR_MODULES[] = {{",
    ]
    for symbol, _name in modules:
        lines.append(f"    &{PRIVATE_NAMESPACE}::{symbol},")
    lines += [
        "};",
        f"static_assert(sizeof(VENDOR_MODULES) / sizeof(VENDOR_MODULES[0]) == {EXPECTED_MODULE_COUNT});",
        "} // namespace",
        "",
        "Scintilla::ILexer5 *createVendorLexer(std::string_view name) {",
        "  if (!portals::detail::currentCodeAllocationBudget()) {",
        "    throw std::bad_alloc{};",
        "  }",
        f"  for (const {PRIVATE_NAMESPACE}::LexerModule *module : VENDOR_MODULES) {{",
        "    if (module->languageName && name == module->languageName) {",
        "      return module->Create();",
        "    }",
        "  }",
        "  return nullptr;",
        "}",
        "} // namespace portals::detail",
        "",
    ]
    counts = {
        "factory_private_module_declarations": len(modules),
        "factory_private_qualified_refs": len(modules) + 2,
    }
    return "\n".join(lines), counts


def validate_trusted_baseline(trusted_path: Path, root: Path) -> tuple[str, dict[str, str]]:
    if not trusted_path.is_file():
        fail(f"missing trusted inputs baseline: {trusted_path}")
    try:
        raw = trusted_path.read_bytes()
    except OSError as error:
        fail(f"cannot read trusted inputs baseline {trusted_path}: {error}")
    baseline_sha = sha256_bytes(raw)
    if baseline_sha.lower() != TRUSTED_BASELINE_SHA256.lower():
        fail(f"trusted baseline SHA256 mismatch: {baseline_sha}")
    try:
        data = json.loads(raw.decode("utf-8"))
    except (UnicodeError, json.JSONDecodeError) as error:
        fail(f"trusted baseline is not valid UTF-8 JSON: {error}")
    if not isinstance(data, dict):
        fail("trusted baseline root must be an object")
    if data.get("schemaVersion") != 1:
        fail(f"trusted baseline schemaVersion unsupported: {data.get('schemaVersion')!r}")
    if data.get("lexillaRevision") != PINNED_COMMIT:
        fail(f"trusted baseline revision mismatch: {data.get('lexillaRevision')!r}")
    archive_sha = data.get("archiveSha256")
    if not isinstance(archive_sha, str) or archive_sha.lower() != TRUSTED_ARCHIVE_SHA256.lower():
        fail(f"trusted baseline archiveSha256 mismatch: {archive_sha!r}")
    if data.get("archiveUrl") != TRUSTED_ARCHIVE_URL:
        fail(f"trusted baseline archiveUrl mismatch: {data.get('archiveUrl')!r}")
    if data.get("warmSourceDifferences") != []:
        fail("trusted baseline warmSourceDifferences is not empty")
    inputs = data.get("inputs")
    if not isinstance(inputs, dict):
        fail("trusted baseline inputs must be an object")
    if len(inputs) != EXPECTED_TRUSTED_INPUT_COUNT:
        fail(f"trusted baseline input count {len(inputs)} != {EXPECTED_TRUSTED_INPUT_COUNT}")
    normalized: dict[str, str] = {}
    for relpath, expected_digest in inputs.items():
        if not isinstance(relpath, str) or not relpath or relpath.startswith("/") or "\\" in relpath:
            fail(f"trusted baseline contains unsafe path: {relpath!r}")
        if any(part in ("", ".", "..") for part in relpath.split("/")):
            fail(f"trusted baseline contains unsafe path component: {relpath!r}")
        if not isinstance(expected_digest, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", expected_digest):
            fail(f"trusted baseline contains invalid SHA256 for {relpath}")
        normalized[relpath] = expected_digest.lower()
    for relpath in sorted(normalized):
        path = root / relpath
        if not path.is_file():
            fail(f"trusted baseline input missing from Lexilla root: {relpath}")
        try:
            actual_digest = sha256_bytes(path.read_bytes())
        except OSError as error:
            fail(f"cannot read trusted input {relpath}: {error}")
        if actual_digest != normalized[relpath]:
            fail(f"trusted input SHA256 mismatch: {relpath} actual {actual_digest} expected {normalized[relpath]}")
    for directory in ("lexlib", "lexers", "include"):
        dir_path = root / directory
        if not dir_path.is_dir():
            fail(f"missing Lexilla directory: {directory}")
        for path in sorted(dir_path.iterdir()):
            relpath = path.relative_to(root).as_posix()
            if not path.is_file():
                fail(f"unexpected non-file entry in trusted source selection: {relpath}")
            if relpath not in normalized:
                fail(f"unexpected unlisted source/header file: {relpath}")
    expected_lexlib = {key for key in normalized if key.startswith("lexlib/")}
    selected_lexlib = expected_lexlib - {f"lexlib/{name}" for name in EXCLUDED_LEXLIB}
    expected_lexers = {key for key in normalized if key.startswith("lexers/")}
    expected_include = {key for key in normalized if key.startswith("include/")}
    expected_excluded = {key for key in normalized if key in ("lexlib/CatalogueModules.h", "src/Lexilla.cxx")}
    expected_license = {"License.txt"}
    if len(selected_lexlib) != EXPECTED_LEXLIB_SELECTED_COUNT:
        fail(f"unexpected selected lexlib count: {len(selected_lexlib)}")
    if len(expected_lexers) != EXPECTED_LEXER_FILE_COUNT:
        fail(f"unexpected selected lexer count: {len(expected_lexers)}")
    if len(selected_lexlib) + len(expected_lexers) != EXPECTED_USED_INPUT_COUNT:
        fail("unexpected selected used input count")
    if len(expected_include) != 3 or len(expected_excluded) != 2 or expected_license != {"License.txt"}:
        fail("unexpected trusted baseline include/excluded/license selection")
    classified = selected_lexlib | expected_lexers | expected_include | expected_excluded | expected_license
    if classified != set(normalized):
        unexpected = sorted(set(normalized) - classified)
        missing = sorted(classified - set(normalized))
        fail(f"trusted baseline selection mismatch: unexpected={unexpected} missing={missing}")
    return baseline_sha, normalized


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--lexilla-root", required=True, type=Path, help="pinned read-only Lexilla source tree")
    parser.add_argument("--trusted-inputs", required=True, type=Path,
                        help="immutable trusted baseline JSON (validated by known SHA256)")
    parser.add_argument("--dmis-patch", required=True, type=Path, help="reviewed in-place DMIS patch (read only)")
    parser.add_argument("--output", required=True, type=Path, help="NEW output directory (must not exist)")
    parser.add_argument("--dry-run", action="store_true", help="validate and print counts without writing output")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(sys.argv[1:] if argv is None else argv)
    root: Path = args.lexilla_root
    trusted_path: Path = args.trusted_inputs
    patch_path: Path = args.dmis_patch
    output: Path = args.output

    if not (root / "lexlib").is_dir() or not (root / "lexers").is_dir():
        fail(f"invalid Lexilla root: {root}")
    if not patch_path.is_file():
        fail(f"missing DMIS patch: {patch_path}")
    if output.exists():
        fail(f"refusing existing output path: {output}")
    if not output.parent.is_dir():
        fail(f"output parent directory does not exist: {output.parent}")

    baseline_sha, trusted_inputs = validate_trusted_baseline(trusted_path, root)
    expected_selected = (
        {key for key in trusted_inputs if key.startswith("lexlib/")} - {f"lexlib/{name}" for name in EXCLUDED_LEXLIB}
    ) | {key for key in trusted_inputs if key.startswith("lexers/")}

    lexlib_files = sorted(
        path for path in (root / "lexlib").iterdir()
        if path.is_file() and path.suffix in (".h", ".cxx") and path.name not in EXCLUDED_LEXLIB
    )
    lexer_files = sorted(
        path for path in (root / "lexers").iterdir()
        if path.is_file() and path.name.startswith("Lex") and path.suffix == ".cxx"
    )
    selected_paths = {path.relative_to(root).as_posix() for path in lexlib_files + lexer_files}
    if selected_paths != expected_selected:
        fail(f"unexpected source selection: extra={sorted(selected_paths - expected_selected)} "
             f"missing={sorted(expected_selected - selected_paths)}")
    if not any(path.name == "LexDMIS.cxx" for path in lexer_files):
        fail("LexDMIS.cxx missing from lexer selection")

    patch_text = read_text_exact(patch_path)
    patch_sha = sha256_bytes(patch_path.read_bytes())
    excluded_inputs = [
        {
            "path": relpath,
            "sha256": trusted_inputs[relpath],
            "reason": "excluded from generated copy; fixed generated module table avoids Lexilla.cxx/CatalogueModules dynamic catalogue",
        }
        for relpath in ("lexlib/CatalogueModules.h", "src/Lexilla.cxx")
    ]
    include_inputs = [
        {"path": relpath, "sha256": trusted_inputs[relpath]}
        for relpath in sorted(trusted_inputs) if relpath.startswith("include/")
    ]

    input_records: dict[str, dict[str, object]] = {}
    original_texts: dict[str, str] = {}
    patched_texts: dict[str, str] = {}
    relpaths: list[str] = []

    for path in lexlib_files + lexer_files:
        relpath = path.relative_to(root).as_posix()
        relpaths.append(relpath)
        raw = path.read_bytes()
        original = read_text_exact(path)
        original_texts[relpath] = original
        if relpath == "lexers/LexDMIS.cxx":
            patched, hunks = apply_dmis_patch(original, patch_text)
            patched_texts[relpath] = patched
            input_records[relpath] = {
                "sha256": sha256_bytes(raw),
                "dmisPatchHunks": hunks,
                "dmisPatchedSha256": sha256_bytes(patched.encode("utf-8")),
            }
        else:
            patched_texts[relpath] = original
            input_records[relpath] = {"sha256": sha256_bytes(raw)}

    derived = collect_derived(list(patched_texts.values()))
    modules = collect_modules(relpaths, patched_texts)
    derived_with_base = set(derived)
    derived_with_base.update({"DefaultLexer", "LexerBase"})
    # Audit/inject needs all derived classes known; collect from transformed texts too.
    transformed_texts: dict[str, str] = {}
    per_file_counts: dict[str, dict[str, int]] = {}

    for relpath in relpaths:
        text, counts = transform_file(relpath, patched_texts[relpath])
        transformed_texts[relpath] = text
        per_file_counts[relpath] = counts

    derived = collect_derived(list(transformed_texts.values()))
    for relpath in relpaths:
        text = transformed_texts[relpath]
        audit_file(relpath, text, derived)

    # Apply audited constructor unwind and base-class allocation functions after audits.
    unwind_old = (
        "\tfor (int wl = 0; wl < numWordLists; wl++)\n"
        "\t\tkeyWordLists[wl] = new WordList;\n"
        "\tkeyWordLists[numWordLists] = nullptr;\n"
    )
    unwind_new = (
        "\tfor (int wl = 0; wl < numWordLists; wl++) {\n"
        "\t\ttry {\n"
        "\t\t\tkeyWordLists[wl] = new WordList;\n"
        "\t\t} catch (...) {\n"
        "\t\t\tfor (int cleanup = 0; cleanup < wl; cleanup++) {\n"
        "\t\t\t\tdelete keyWordLists[cleanup];\n"
        "\t\t\t\tkeyWordLists[cleanup] = nullptr;\n"
        "\t\t\t}\n"
        "\t\t\tthrow;\n"
        "\t\t}\n"
        "\t}\n"
        "\tkeyWordLists[numWordLists] = nullptr;\n"
    )
    lexerbase_rel = "lexlib/LexerBase.cxx"
    if transformed_texts[lexerbase_rel].count(unwind_old) != 1:
        fail("LexerBase constructor unwind fragment not found exactly once")
    transformed_texts[lexerbase_rel] = transformed_texts[lexerbase_rel].replace(unwind_old, unwind_new, 1)
    add_count(per_file_counts[lexerbase_rel], "lexerbase_constructor_unwind")

    for relpath, class_name in [
        ("lexlib/LexerBase.h", "LexerBase"),
        ("lexlib/DefaultLexer.h", "DefaultLexer"),
        ("lexlib/WordList.h", "WordList"),
        ("lexers/LexCPP.cxx", "LexerCPP"),
    ]:
        new_text, injected = inject_class_allocators(transformed_texts[relpath], class_name, relpath)
        transformed_texts[relpath] = new_text
        add_count(per_file_counts[relpath], "class_allocator_injection", injected)

    factory_text, factory_counts = generate_vendor_factory(modules)
    audit_namespace_isolation(relpaths, transformed_texts, modules, factory_text, factory_counts)

    totals: dict[str, int] = {}
    for counts in per_file_counts.values():
        for key, value in counts.items():
            totals[key] = totals.get(key, 0) + value
    for key, value in factory_counts.items():
        totals[key] = totals.get(key, 0) + value
    if EXPECTED_TOTALS and totals != EXPECTED_TOTALS:
        missing = {key: EXPECTED_TOTALS[key] for key in EXPECTED_TOTALS if totals.get(key) != EXPECTED_TOTALS[key]}
        extra = {key: totals[key] for key in totals if key not in EXPECTED_TOTALS}
        fail(f"replacement totals mismatch: missing={missing} extra={extra} actual={totals}")

    license_path = root / "License.txt"
    license_bytes = license_path.read_bytes() if license_path.is_file() else b""
    if not license_bytes:
        fail("missing Lexilla License.txt")
    if sha256_bytes(license_bytes) != trusted_inputs["License.txt"]:
        fail("License.txt hash mismatch against trusted baseline")

    generated_files: dict[str, bytes] = {}
    for relpath in relpaths:
        generated_files[relpath] = transformed_texts[relpath].encode("utf-8")
    generated_files["vendor_lexers.cxx"] = factory_text.encode("utf-8")
    generated_files["License.txt"] = license_bytes

    manifest_inputs = []
    for relpath in relpaths:
        record = dict(input_records[relpath])
        record["path"] = relpath
        record["output"] = relpath
        record["outputSha256"] = sha256_bytes(generated_files[relpath])
        record["replacements"] = {key: per_file_counts[relpath][key] for key in sorted(per_file_counts[relpath])}
        manifest_inputs.append(record)

    manifest = {
        "schemaVersion": 1,
        "pinnedLexillaCommit": PINNED_COMMIT,
        "trustedBaselineSha256": baseline_sha,
        "archiveSha256": TRUSTED_ARCHIVE_SHA256,
        "trustedBaseline": {
            "file": trusted_path.name,
            "sha256": baseline_sha,
            "schemaVersion": 1,
            "archiveSha256": TRUSTED_ARCHIVE_SHA256,
            "archiveUrl": TRUSTED_ARCHIVE_URL,
            "validatedInputCount": len(trusted_inputs),
            "selectedInputCount": len(manifest_inputs),
            "includeInputs": include_inputs,
            "excludedInputs": excluded_inputs,
        },
        "expectedModuleCount": EXPECTED_MODULE_COUNT,
        "moduleCount": len(modules),
        "modules": [{"symbol": symbol, "languageName": name} for symbol, name in modules],
        "inputs": manifest_inputs,
        "inputCount": len(manifest_inputs),
        "excludedInputs": excluded_inputs,
        "dmisPatch": {
            "file": patch_path.name,
            "sha256": patch_sha,
            "appliedHunks": 1,
        },
        "replacementTotals": {key: totals[key] for key in sorted(totals)},
        "generatedFiles": [
            {"path": path, "sha256": sha256_bytes(data)} for path, data in sorted(generated_files.items())
        ],
    }
    manifest_bytes = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode("utf-8")

    if args.dry_run:
        print(json.dumps({
            "inputCount": len(manifest_inputs),
            "validatedTrustedInputCount": len(trusted_inputs),
            "trustedBaselineSha256": baseline_sha,
            "archiveSha256": TRUSTED_ARCHIVE_SHA256,
            "moduleCount": len(modules),
            "replacementTotals": manifest["replacementTotals"],
            "excludedInputs": [item["path"] for item in excluded_inputs],
            "output": str(output),
            "wouldCreateFiles": len(generated_files) + 1,
        }, indent=2, sort_keys=True))
        return 0

    try:
        output.mkdir()
    except OSError as error:
        fail(f"cannot create output directory {output}: {error}")
    for relpath, data in generated_files.items():
        write_bytes(output / relpath, data)
    write_bytes(output / "manifest.json", manifest_bytes)
    print(f"generated {len(generated_files)} files + manifest.json in {output}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except GeneratorError as error:
        print(f"error: {error}", file=sys.stderr)
        raise SystemExit(1)
