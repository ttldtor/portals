"""Qualify Windows naming and check the two terminal translation units."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCES = {"src/terminal/windows.cpp", "tests/terminal_windows.cpp"}


def validate_receipt(path):
    report = json.loads(path.read_text(encoding="utf-8"))
    units = report["translation_units"]
    if (len(units) != len(SOURCES) or {unit["source"] for unit in units} != SOURCES
            or any(unit["returncode"] != 0 for unit in units)
            or report["selection"]["selected_count"] != len(SOURCES)):
        raise ValueError("Windows naming receipt does not cover both required sources successfully")


def validate_control(result, bad):
    output = result.stdout + result.stderr
    if bad:
        if result.returncode == 0 or "readability-identifier-naming" not in output or "Bad_windows_name" not in output:
            raise ValueError("Bad Windows identifier did not produce the expected naming diagnostic")
    elif result.returncode != 0:
        raise ValueError("Valid Windows identifier did not pass clang-tidy")


def main():
    parser = argparse.ArgumentParser(description=__doc__, epilog="Requires Windows and a configured MSVC environment. Writes control logs and timing receipt under BUILD/windows-naming. Exit 0 on success; nonzero on invalid input, tool failure or incomplete checks.")
    parser.add_argument("--build-dir", type=Path, required=True, help="Configured build directory containing compile_commands.json")
    parser.add_argument("--clang-tidy", required=True, help="Path or executable name of clang-tidy")
    args = parser.parse_args()
    if os.name != "nt":
        parser.error("Windows host required")
    build = args.build_dir.resolve()
    output = build / "windows-naming"
    output.mkdir(parents=True, exist_ok=True)
    fixture = '#include <windows.h>\n#ifndef _WIN32\n#error Windows required\n#endif\nunsigned long FUNCTION() { return GetCurrentProcessId(); }\n'
    with tempfile.TemporaryDirectory(prefix="windows-naming-") as temporary:
        temp = Path(temporary)
        source = temp / "control.cpp"
        (temp / "compile_commands.json").write_text(json.dumps([dict(directory=str(temp), file=str(source), arguments=["clang-cl", "/std:c++latest", "/c", str(source)])]), encoding="utf-8")
        for bad, name in ((True, "Bad_windows_name"), (False, "windowsProbe")):
            source.write_text(fixture.replace("FUNCTION", name), encoding="utf-8")
            result = subprocess.run([args.clang_tidy, str(source), "-p", str(temp), "--quiet", f"--config-file={ROOT / '.clang-tidy'}", "--header-filter=.*"], cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
            (output / ("bad-control.log" if bad else "good-control.log")).write_text(result.stdout + result.stderr, encoding="utf-8")
            validate_control(result, bad)
    receipt = output / "timings.json"
    receipt.unlink(missing_ok=True)
    subprocess.run([sys.executable, str(ROOT / "tools/check_naming.py"), str(build), "--clang-tidy", args.clang_tidy, "--jobs", "2", "--source", "src/terminal/windows.cpp", "--source", "tests/terminal_windows.cpp", "--timings", str(receipt)], cwd=ROOT, check=True)
    validate_receipt(receipt)
    print("Windows naming controls and required sources passed")


if __name__ == "__main__":
    main()
