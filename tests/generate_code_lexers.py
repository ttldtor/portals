#!/usr/bin/env python3
"""Pure-Python negative tests for tools/generate_code_lexers.py.

Uses only the Python standard library, runs no compiler and performs no
network access. --help needs no inputs and creates no files. Read-only mode
checks help, existing-output refusal and trusted-baseline hash refusal without
writing files. Full mode copies the 160 trusted inputs into a unique temporary
directory under --work-root (default: the system temporary directory outside
the source tree), mutates only that copy, and removes only its own temporary
path.
"""
from __future__ import annotations

import argparse
import hashlib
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
