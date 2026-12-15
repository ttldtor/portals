#!/usr/bin/env python3
"""Pure-Python negative tests for tools/generate_code_lexers.py.

Uses only the Python standard library, runs no compiler and performs no
network access. --help needs no inputs and creates no files. Read-only mode
checks help, pinned grammar anchor counts/fail-closed transforms, dry-run audit
counts, existing-output refusal and trusted-baseline hash refusal without
writing files. Full mode copies the 160 trusted inputs into a unique temporary
directory under --work-root (default: the system temporary directory outside
the source tree), mutates only that copy, and removes only its own temporary
path.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_GENERATOR = REPO_ROOT / "tools/generate_code_lexers.py"
DEFAULT_TRUSTED = REPO_ROOT / "vendor/lexilla/trusted-inputs.json"
DEFAULT_PATCH = REPO_ROOT / "vendor/lexilla/lexilla-dmis-in-place.patch"
CONTRACT_HELP_MARKERS = (
    "usage:",
    "Purpose:",
    "Required inputs:",
    "Defaults:",
    "Results:",
    "Limitations:",
    "Errors:",
    "Effects:",
    "--lexilla-root",
    "--trusted-inputs",
    "--dmis-patch",
    "--output",
    "--dry-run",
    "offline",
    "network",
    "Exit status 0",
    "existing output paths are refused",
)
GRAMMAR_CASES = (
    {
        "relpath": "lexers/LexSML.cxx",
        "key": "pinned_lexer_grammar_sml_eof",
        "count": 1,
        "anchor": "\t\t\tstyler.ColourTo(chColor, sc.state), sc.ChangeState(state2);",
        "markers": ("chColor < styler.Length() ? chColor : styler.Length() - 1",),
        "forbidden": ("styler.ColourTo(chColor, sc.state), sc.ChangeState(state2);",),
    },
    {
        "relpath": "lexers/LexGui4Cli.cxx",
        "key": "pinned_lexer_grammar_gui4cli_eof",
        "count": 19,
        "anchor": "#define debug Platform::DebugPrintf\n",
        "markers": ("static void colourToDocument(", "end > length ? length - 1 : pos",
                    "\t\t\t\tif (sc.state != SCE_GC_COMMENTBLOCK)\n"),
        "forbidden": ("\t\t\t\telse if (sc.state != SCE_GC_COMMENTBLOCK)\n",),
    },
    {
        "relpath": "lexers/LexASY.cxx",
        "key": "pinned_lexer_grammar_asy",
        "count": 3,
        "anchor": "\tStyleContext sc(startPos, length, initStyle, styler);",
        "markers": (
            "bool numberDecimal = false;",
            "bool numberExponent = false;",
            "bool numberExponentSign = false;",
            "if (!numberDecimal && !numberExponent && IsADigit(sc.GetRelativeCharacter(1))) {",
            "const int next = sc.GetRelativeCharacter(1);",
            "((next == '+' || next == '-') && IsADigit(sc.GetRelativeCharacter(2)))) {",
            "numberExponentSign = (next == '+' || next == '-');",
            "sc.SetState(SCE_ASY_NUMBER);",
            "(sc.ch == '.' && IsADigit(sc.chNext) && !setWord.Contains(sc.chPrev))",
        ),
        "forbidden": (
            "\t\t\tcase SCE_ASY_NUMBER:\n\t\t\t\tif (!setWord.Contains(sc.ch)) {",
            "numberExponentSign = true;",
        ),
    },
    {
        "relpath": "lexers/LexMetapost.cxx",
        "key": "pinned_lexer_grammar_metapost",
        "count": 5,
        "anchor": "using namespace Lexilla;\n",
        "markers": (
            "static constexpr int SCE_METAPOST_COMMENT = 7;",
            "static constexpr int SCE_METAPOST_NUMBER = 8;",
            "bool inNumberDecimal = false ;",
            "sc.SetState(SCE_METAPOST_COMMENT) ;",
            "sc.ch == '.' && isMETAPOSTnumber(sc.chNext)",
            "sc.chPrev != '.'",
            "sc.SetState(SCE_METAPOST_NUMBER) ;",
        ),
        "forbidden": (
            "sc.SetState(SCE_METAPOST_SYMBOL) ;\n\t\t\t\t\tsc.ForwardSetState(SCE_METAPOST_DEFAULT) ;",
            "// rather redundant since for the moment we don't handle numbers",
            "inNumberExponent",
            "! isMETAPOSTidentifier(sc.chPrev)",
        ),
    },
    {
        "relpath": "lexers/LexMagik.cxx",
        "key": "pinned_lexer_grammar_magik",
        "count": 3,
        "anchor": "\tStyleContext sc(startPos, length, initStyle, styler);",
        "markers": (
            "bool numberDecimal = false;",
            "else if(IsADigit(sc.ch) && !IsAlNum(sc.chPrev) && sc.chPrev != '.') {",
            "sc.SetState(SCE_MAGIK_NUMBER);",
            "else if(sc.ch == '.' && !numberDecimal && IsADigit(sc.chNext)) {",
        ),
        "forbidden": (
            "numberExponent",
            "numberRadix",
            "IsUpperOrLowerCase(sc.ch)",
        ),
    },
    {
        "relpath": "lexers/LexPB.cxx",
        "key": "pinned_lexer_grammar_powerbasic",
        "count": 3,
        "anchor": "    StyleContext sc(startPos, length, initStyle, styler);\n\n    for (; sc.More(); sc.Forward()) {\n        switch (sc.state)",
        "markers": (
            "bool atLinePrefix = true;",
            "if (sc.atLineStart) {",
            "case SCE_B_PREPROCESSOR:",
            "else if (sc.ch == '#' && atLinePrefix) {sc.SetState(SCE_B_PREPROCESSOR);}",
            "else if (sc.ch == '#') {sc.SetState(SCE_B_KEYWORD);}",
            "atLinePrefix = false;",
            r"if (sc.ch != ' ' && sc.ch != '\t') {",
        ),
        "forbidden": (
            "        switch (sc.state)\n        {\n            case SCE_B_PREPROCESSOR:",
        ),
    },
)


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def load_generator_module(generator: Path):
    spec = importlib.util.spec_from_file_location("_generate_code_lexers_under_test", generator)
    require(spec is not None and spec.loader is not None, f"cannot load generator module: {generator}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def expect_grammar_error(module, relpath: str, text: str, expected_count: str) -> None:
    try:
        module.transform_pinned_lexer_grammar(relpath, text, {})
    except module.GeneratorError as error:
        message = str(error)
        require(relpath in message, f"missing relpath in generator error: {message}")
        require("pinned lexer grammar anchor count mismatch" in message, f"wrong generator error: {message}")
        require(f"found {expected_count}, expected 1" in message, f"wrong anchor count in error: {message}")
    else:
        raise AssertionError(f"expected fail-closed grammar error for {relpath} with found {expected_count}")


def check_pinned_grammar_transforms(generator: Path, lexilla_root: Path) -> list[str]:
    module = load_generator_module(generator)
    passed: list[str] = []
    expected_keys = {case["key"] for case in GRAMMAR_CASES}
    actual_keys = {key for key in module.EXPECTED_TOTALS if key.startswith("pinned_lexer_grammar_")}
    require(actual_keys == expected_keys, f"EXPECTED_TOTALS grammar keys mismatch: {sorted(actual_keys)}")
    for case in GRAMMAR_CASES:
        key = case["key"]
        count = case["count"]
        relpath = case["relpath"]
        require(module.EXPECTED_TOTALS.get(key) == count,
                f"EXPECTED_TOTALS[{key!r}]={module.EXPECTED_TOTALS.get(key)!r}, expected {count}")
        source_path = lexilla_root / relpath
        require(source_path.is_file(), f"missing pinned target input {relpath}: {source_path}")
        raw = source_path.read_text(encoding="utf-8")
        require(raw.count(case["anchor"]) == 1, f"test control anchor is not unique in {relpath}")
        counts: dict[str, int] = {}
        transformed = module.transform_pinned_lexer_grammar(relpath, raw, counts)
        require(counts == {key: count}, f"{relpath} grammar counts {counts!r} do not match {key}:{count}")
        require(transformed != raw, f"{relpath} transform produced no semantic change")
        for marker in case["markers"]:
            require(marker in transformed, f"{relpath} missing semantic marker: {marker!r}")
        for forbidden in case["forbidden"]:
            require(forbidden not in transformed, f"{relpath} retained forbidden old fragment: {forbidden!r}")
        second_counts: dict[str, int] = {}
        second = module.transform_pinned_lexer_grammar(relpath, raw, second_counts)
        require(second == transformed and second_counts == counts, f"{relpath} transform is not deterministic")
        full_text, full_counts = module.transform_file(relpath, raw)
        require(full_counts.get(key) == count, f"{relpath} transform_file lost grammar count: {full_counts!r}")
        require(full_counts.get("lexer_namespace_wrappers") == 1,
                f"{relpath} missing namespace wrapper count: {full_counts!r}")
        require(full_counts.get("lexilla_namespace_identifier_renames") == 1,
                f"{relpath} missing namespace rename count: {full_counts!r}")
        require("namespace portals_code_lexilla {" in full_text, f"{relpath} missing private namespace opener")
        require("} // namespace portals_code_lexilla" in full_text, f"{relpath} missing private namespace closer")
        require("using namespace Lexilla;" not in full_text, f"{relpath} left unrenamed namespace using")
        for marker in case["markers"]:
            require(marker in full_text, f"{relpath} transform_file lost semantic marker: {marker!r}")
        missing = raw.replace(case["anchor"], "", 1)
        expect_grammar_error(module, relpath, missing, "0")
        duplicate = raw.replace(case["anchor"], case["anchor"] + case["anchor"], 1)
        expect_grammar_error(module, relpath, duplicate, "2")
        try:
            module.transform_file(relpath, missing)
        except module.GeneratorError as error:
            require("pinned lexer grammar anchor count mismatch" in str(error),
                    f"{relpath} transform_file fail-closed did not propagate grammar error: {error}")
        else:
            raise AssertionError(f"{relpath} transform_file accepted a missing grammar anchor")
        passed.append(f"pinned grammar semantics/counts/fail-closed for {relpath}")
    for relpath in ("lexers/LexCPP.cxx", "lexlib/WordList.cxx"):
        control_counts: dict[str, int] = {}
        control_text = "// untouched control text\n"
        require(module.transform_pinned_lexer_grammar(relpath, control_text, control_counts) == control_text
                and control_counts == {}, f"{relpath} was unexpectedly changed by grammar transform")
    passed.append("non-target lexer transform control")
    return passed


def check_generator_dry_run(generator: Path, lexilla_root: Path, trusted: Path, patch: Path,
                            passive_root: Path) -> str:
    output = passive_root / f"_generate_code_lexers_grammar_dry_run_{os.getpid()}"
    require(not output.exists(), f"dry-run output path unexpectedly exists: {output}")
    result = run_generator(generator, [
        "--lexilla-root", str(lexilla_root),
        "--trusted-inputs", str(trusted),
        "--dmis-patch", str(patch),
        "--output", str(output),
        "--dry-run",
    ])
    require(result.returncode == 0, f"generator dry-run failed: {result.stderr}")
    require(not output.exists(), f"generator dry-run created output: {output}")
    try:
        payload = json.loads(result.stdout)
    except json.JSONDecodeError as error:
        raise AssertionError(f"generator dry-run output is not JSON: {error}") from error
    totals = payload.get("replacementTotals", {})
    for case in GRAMMAR_CASES:
        require(totals.get(case["key"]) == case["count"],
                f"dry-run replacementTotals[{case['key']!r}]={totals.get(case['key'])!r}, expected {case['count']}")
    return "generator dry-run validates pinned grammar totals and audit counts"


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run_generator(generator: Path, args: list[str]) -> subprocess.CompletedProcess[str]:
    return subprocess.run([sys.executable, "-B", str(generator), *args], capture_output=True, text=True, check=False)


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generator", type=Path, default=DEFAULT_GENERATOR,
                        help="generator script under test")
    parser.add_argument("--lexilla-root", type=Path, required=True,
                        help="pinned read-only Lexilla source tree (upstream is not vendored)")
    parser.add_argument("--trusted-inputs", type=Path, default=DEFAULT_TRUSTED,
                        help="immutable trusted baseline JSON")
    parser.add_argument("--dmis-patch", type=Path, default=DEFAULT_PATCH,
                        help="reviewed in-place DMIS patch")
    parser.add_argument("--work-root", type=Path, default=None,
                        help="existing directory for temporary test copies (default: system temporary directory)")
    parser.add_argument("--readonly", action="store_true",
                        help="run help and refusal checks that create no files")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    passed: list[str] = []

    help_result = run_generator(args.generator, ["--help"])
    missing_markers = [marker for marker in CONTRACT_HELP_MARKERS if marker.casefold() not in help_result.stdout.casefold()]
    if help_result.returncode != 0 or missing_markers:
        print("FAIL: --help contract", help_result.stdout, help_result.stderr, missing_markers, file=sys.stderr)
        return 1
    passed.append("generator --help without inputs")

    self_help = subprocess.run([sys.executable, "-B", str(Path(__file__).resolve()), "--help"],
                               capture_output=True, text=True, timeout=15, check=False)
    if self_help.returncode != 0 or "usage:" not in self_help.stdout or "--lexilla-root" not in self_help.stdout:
        print("FAIL: test --help without inputs", self_help.stdout, self_help.stderr, file=sys.stderr)
        return 1
    passed.append("test --help without inputs")

    try:
        passed.extend(check_pinned_grammar_transforms(args.generator, args.lexilla_root))
        passive_root = args.work_root if args.work_root is not None else Path(tempfile.gettempdir())
        require(passive_root.is_dir(), f"work-root is not an existing directory: {passive_root}")
        passed.append(check_generator_dry_run(args.generator, args.lexilla_root, args.trusted_inputs,
                                               args.dmis_patch, passive_root))
    except AssertionError as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1

    if args.readonly:
        existing = args.generator
        existing_result = run_generator(args.generator, [
            "--lexilla-root", str(args.lexilla_root),
            "--trusted-inputs", str(args.trusted_inputs),
            "--dmis-patch", str(args.dmis_patch),
            "--output", str(existing),
        ])
        if existing_result.returncode != 1 or "refusing existing output path" not in existing_result.stderr:
            print("FAIL: existing output refusal", existing_result.stdout, existing_result.stderr, file=sys.stderr)
            return 1
        passed.append("existing output refusal")
        passive = args.work_root if args.work_root is not None else Path(tempfile.gettempdir())
        if not passive.is_dir():
            print(f"FAIL: work-root is not an existing directory: {passive}", file=sys.stderr)
            return 1
        unused_output = passive / f"_generate_code_lexers_should_not_exist_{os.getpid()}"
        if unused_output.exists():
            print("FAIL: readonly output path unexpectedly exists", file=sys.stderr)
            return 1
        baseline_result = run_generator(args.generator, [
            "--lexilla-root", str(args.lexilla_root),
            "--trusted-inputs", str(args.generator),
            "--dmis-patch", str(args.dmis_patch),
            "--output", str(unused_output),
        ])
        if baseline_result.returncode != 1 or "trusted baseline SHA256 mismatch" not in baseline_result.stderr:
            print("FAIL: baseline hash refusal", baseline_result.stdout, baseline_result.stderr, file=sys.stderr)
            return 1
        if unused_output.exists():
            print("FAIL: refused baseline created output", file=sys.stderr)
            return 1
        passed.append("baseline hash refusal without output creation")
        print("PASS (readonly): " + "; ".join(passed))
        return 0

    base_work = args.work_root if args.work_root is not None else Path(tempfile.gettempdir())
    work_root = base_work.resolve(strict=True)
    temp_root = Path(tempfile.mkdtemp(prefix="_generate_code_lexers_test_tmp_", dir=str(work_root)))
    verified_temp_root = temp_root.resolve(strict=True)
    if verified_temp_root.parent != work_root or not verified_temp_root.name.startswith("_generate_code_lexers_test_tmp_"):
        raise ValueError("unexpected temporary test path")
    try:
        existing = temp_root / "existing-output"
        existing.mkdir()
        (existing / "sentinel.txt").write_text("keep\n", encoding="utf-8")
        existing_result = run_generator(args.generator, [
            "--lexilla-root", str(args.lexilla_root),
            "--trusted-inputs", str(args.trusted_inputs),
            "--dmis-patch", str(args.dmis_patch),
            "--output", str(existing),
        ])
        if existing_result.returncode != 1 or "refusing existing output path" not in existing_result.stderr:
            print("FAIL: existing output refusal", existing_result.stdout, existing_result.stderr, file=sys.stderr)
            return 1
        if (existing / "sentinel.txt").read_text(encoding="utf-8") != "keep\n":
            print("FAIL: existing output was modified", file=sys.stderr)
            return 1
        passed.append("existing output refusal")

        baseline_raw = args.trusted_inputs.read_bytes()
        baseline = json.loads(baseline_raw.decode("utf-8"))
        copied_root = temp_root / "Lexilla"
        for relpath in baseline["inputs"]:
            source = args.lexilla_root / relpath
            destination = copied_root / relpath
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, destination)

        mutated_baseline = temp_root / "mutated-trusted.json"
        mutated_baseline.write_bytes(baseline_raw + b" ")
        baseline_output = temp_root / "out-mutated-baseline"
        baseline_result = run_generator(args.generator, [
            "--lexilla-root", str(args.lexilla_root),
            "--trusted-inputs", str(mutated_baseline),
            "--dmis-patch", str(args.dmis_patch),
            "--output", str(baseline_output),
        ])
        if baseline_result.returncode != 1 or "trusted baseline SHA256 mismatch" not in baseline_result.stderr:
            print("FAIL: mutated trusted baseline refusal", baseline_result.stdout, baseline_result.stderr, file=sys.stderr)
            return 1
        if baseline_output.exists():
            print("FAIL: mutated trusted baseline created output", file=sys.stderr)
            return 1
        passed.append("mutated trusted baseline refusal without output creation")

        warm_conf = args.lexilla_root / "lexers" / "LexConf.cxx"
        warm_before = sha256_file(warm_conf)
        mutated_input = copied_root / "lexers" / "LexConf.cxx"
        mutated_input.write_bytes(mutated_input.read_bytes() + b"\n// test mutation\n")
        input_output = temp_root / "out-mutated-input"
        input_result = run_generator(args.generator, [
            "--lexilla-root", str(copied_root),
            "--trusted-inputs", str(args.trusted_inputs),
            "--dmis-patch", str(args.dmis_patch),
            "--output", str(input_output),
        ])
        if input_result.returncode != 1 or "trusted input SHA256 mismatch: lexers/LexConf.cxx" not in input_result.stderr:
            print("FAIL: mutated input refusal", input_result.stdout, input_result.stderr, file=sys.stderr)
            return 1
        if input_output.exists():
            print("FAIL: mutated input created output", file=sys.stderr)
            return 1
        if sha256_file(warm_conf) != warm_before:
            print("FAIL: warm input was modified", file=sys.stderr)
            return 1
        passed.append("mutated input refusal without output creation (warm tree unchanged)")
        print("PASS: " + "; ".join(passed))
        return 0
    finally:
        if temp_root.exists():
            resolved = temp_root.resolve(strict=True)
            if resolved != verified_temp_root or resolved.parent != work_root or not resolved.is_relative_to(work_root):
                raise ValueError("refusing cleanup outside the verified temporary test directory")
            shutil.rmtree(resolved)


if __name__ == "__main__":
    raise SystemExit(main())
