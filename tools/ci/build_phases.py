# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0
"""Build configured Ninja targets in measured, sequential categories."""

import argparse
from collections import Counter
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

PHASES = ("library", "examples", "tests", "tools")
LIBRARY_TYPES = {"STATIC_LIBRARY", "SHARED_LIBRARY", "MODULE_LIBRARY", "OBJECT_LIBRARY"}


def utc_now():
    return datetime.now(timezone.utc).isoformat()


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def classify(target):
    if target["type"] not in LIBRARY_TYPES | {"EXECUTABLE"}:
        return None
    categories = set()
    has_test_support = False
    has_other_source = False
    for source in target.get("sources", []):
        if source.get("isGenerated"):
            continue
        path = source["path"].replace("\\", "/")
        parts = path.split("/")
        if parts[:2] != ["tests", "support"]:
            has_other_source = True
        if parts[:2] == ["docs", "examples"] or parts[:1] == ["examples"]:
            categories.add("examples")
        elif parts[:2] == ["tests", "support"]:
            has_test_support = True
        elif parts[:1] == ["tests"] or parts[:3] == ["libs", "drawing", "tests"]:
            categories.add("tests")
        elif parts[:1] == ["tools"]:
            categories.add("tools")
    if not categories and has_test_support and not has_other_source:
        categories.add("tests")
    if "tests" in categories:
        return "tests"
    if target["type"] in LIBRARY_TYPES:
        return "library"
    if len(categories) != 1:
        raise ValueError(f"executable {target['name']} has ambiguous or unknown sources: {sorted(categories)}")
    return next(iter(categories))


def load_model(build_dir, config):
    reply = build_dir / ".cmake/api/v1/reply"
    indexes = sorted(reply.glob("index-*.json"))
    if not indexes:
        raise ValueError("CMake File API index missing; request codemodel-v2 before configure")
    index = read_json(indexes[-1])
    generator = index["cmake"]["generator"]["name"]
    if generator not in ("Ninja", "Ninja Multi-Config"):
        raise ValueError(f"unsupported generator: {generator}")
    objects = index.get("objects", [])
    models = [obj for obj in objects if obj.get("kind") == "codemodel" and obj.get("version", {}).get("major") == 2]
    if len(models) != 1:
        raise ValueError("expected exactly one codemodel-v2 reply")
    model = read_json(reply / models[0]["jsonFile"])
    if Path(model["paths"]["build"]).resolve() != build_dir.resolve():
        raise ValueError("codemodel build directory does not match --build-dir")
    configurations = model["configurations"]
    matches = [item for item in configurations if item["name"] == config] if config is not None else configurations
    if len(matches) != 1:
        raise ValueError("specify an unambiguous --config matching the codemodel")
    selected = matches[0]
    targets = {}
    for item in selected["targets"]:
        target = read_json(reply / item["jsonFile"])
        source_root = Path(model["paths"]["source"]).resolve()
        for source in target.get("sources", []):
            path = Path(source["path"])
            if path.is_absolute():
                try:
                    source["path"] = path.resolve().relative_to(source_root).as_posix()
                except ValueError:
                    pass
        name = target["name"]
        if name in targets:
            raise ValueError(f"duplicate target name: {name}")
        category = classify(target)
        if category:
            targets[name] = {"category": category, "type": target["type"], "artifacts": target.get("artifacts", [])}
    return index, model, selected["name"], targets


def cache_provenance(build_dir):
    result = {}
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        raise ValueError("CMakeCache.txt missing")
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        if ":" not in line or "=" not in line or line.startswith(("//", "#")):
            continue
        key, value = line.split("=", 1)
        key = key.split(":", 1)[0]
        if key in {"CMAKE_C_COMPILER", "CMAKE_CXX_COMPILER", "CMAKE_BUILD_TYPE", "CMAKE_GENERATOR", "CMAKE_MAKE_PROGRAM"}:
            result[key] = value
    return result


def ninja_command(build_dir, config, generator, ninja):
    if not ninja:
        raise ValueError("CMAKE_MAKE_PROGRAM missing from CMakeCache.txt")
    command = [ninja, "-C", str(build_dir)]
    if generator == "Ninja Multi-Config":
        if not config or not re.fullmatch(r"[A-Za-z0-9_.+-]+", config):
            raise ValueError("invalid Ninja Multi-Config configuration")
        command += ["-f", f"build-{config}.ninja"]
    return command


def all_targets(build_dir, config, generator, ninja, targets):
    command = ninja_command(build_dir, config, generator, ninja) + ["-t", "graph", "all"]
    result = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", check=False)
    if result.returncode:
        raise ValueError(f"Ninja all graph failed ({result.returncode}): {result.stderr.strip()}")
    labels = set()
    for line in result.stdout.splitlines():
        match = re.fullmatch(r'"[^"\\]+" \[label="((?:[^"\\]|\\.)*)"\]', line)
        if match:
            raw = match.group(1)
            if re.search(r'\\(?!["\\])', raw):
                raise ValueError("unsupported escaping in Ninja graph label")
            labels.add(re.sub(r'\\(["\\])', r'\1', raw))
    if "all" not in labels:
        raise ValueError("Ninja all graph missing root node")
    def normalized(path):
        path = Path(path)
        return os.path.normcase(os.path.normpath(str(path if path.is_absolute() else build_dir / path)))
    paths = {normalized(label) for label in labels}
    eligible = set()
    for name, target in targets.items():
        if any(normalized(artifact["path"]) in paths for artifact in target["artifacts"]):
            eligible.add(name)
        elif target["type"] == "OBJECT_LIBRARY" and any(f"CMakeFiles/{name}.dir/" in label.replace("\\", "/") for label in labels):
            eligible.add(name)
    return eligible, command


def ninja_entries(path):
    if not path.exists():
        return []
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    if not lines or lines[0] not in {"# ninja log v5", "# ninja log v7"}:
        raise ValueError("unsupported or malformed .ninja_log")
    for line in lines[1:]:
        fields = line.split("\t")
        if len(fields) != 5 or not all(value.isdecimal() for value in fields[:3]) or not fields[3] or not fields[4]:
            raise ValueError("malformed .ninja_log entry")
    return lines[1:]


def object_summary(before, after, targets):
    old = Counter(before)
    counts = Counter()
    for line in after:
        if old[line]:
            old[line] -= 1
            continue
        fields = line.split("\t")
        if len(fields) != 5:
            raise ValueError("malformed .ninja_log entry")
        output = fields[3].replace("\\", "/")
        if not output.endswith((".o", ".obj")):
            continue
        matches = [entry["category"] for name, entry in targets.items() if f"CMakeFiles/{name}.dir/" in output]
        counts[matches[0] if len(matches) == 1 else "unattributed"] += 1
    if any(old.values()):
        raise ValueError(".ninja_log was rewritten during the build; object delta is unavailable")
    return dict(counts)


def artifact_sizes(build_dir, names, targets):
    sizes = []
    for name in names:
        for artifact in targets[name]["artifacts"]:
            path = Path(artifact["path"])
            path = path if path.is_absolute() else build_dir / path
            sizes.append({"target": name, "path": str(path), "bytes": path.stat().st_size if path.is_file() else None})
    return sizes


def positive_int(value):
    number = int(value)
    if number < 1:
        raise argparse.ArgumentTypeError("must be positive")
    return number


def parser():
    result = argparse.ArgumentParser(description="Measure sequential incremental builds of File API targets. Requires a codemodel-v2 query before configure and a Ninja build tree. By default selects targets in Ninja all graph; --target explicitly selects even excluded targets. A full selection ends with a measured all build for remaining custom and maintenance work; any remaining object compilation fails coverage. Creates output directory, JSON receipt and .ninja_log snapshots without overwriting existing output. Does not clean or configure.", epilog="Help requires no build inputs and performs no work. Exit 0 on success; returns the failed build command's status, or 1 for invalid inputs, diagnostics and I/O errors. Later phases include effects of earlier phases; durations are wall time, not CPU time.")
    result.add_argument("--build-dir", type=Path, required=True, help="existing configured build directory")
    result.add_argument("--output-dir", type=Path, required=True, help="directory for receipt.json and Ninja log snapshots")
    result.add_argument("--config", help="CMake configuration; required when the model has multiple configurations")
    result.add_argument("--jobs", type=positive_int, default=2, help="parallel build jobs (default: 2)")
    result.add_argument("--phases", nargs="+", choices=PHASES, default=list(PHASES), help="phase subset, always executed in library/examples/tests/tools order (default: all)")
    result.add_argument("--target", action="append", default=[], help="explicit named targets, including excluded targets; repeatable (default: Ninja all graph)")
    return result


def run(args):
    build_dir = args.build_dir.resolve()
    index, model, config, targets = load_model(build_dir, args.config)
    provenance = cache_provenance(build_dir)
    unknown = set(args.target) - targets.keys()
    if unknown:
        raise ValueError(f"unknown or unsupported targets: {', '.join(sorted(unknown))}")
    graph_command = None
    if args.target:
        chosen = set(args.target)
    else:
        eligible, graph_command = all_targets(build_dir, config, index["cmake"]["generator"]["name"], provenance.get("CMAKE_MAKE_PROGRAM"), targets)
        if not eligible:
            raise ValueError("Ninja all graph contains no classifiable File API targets")
        chosen = {name for name in eligible if targets[name]["category"] in args.phases}
    omitted = [name for name in chosen if targets[name]["category"] not in args.phases]
    if omitted:
        raise ValueError(f"selected targets outside requested phases: {', '.join(sorted(omitted))}")
    check_all = not args.target and set(args.phases) == set(PHASES)
    args.output_dir.mkdir(parents=True, exist_ok=True)
    receipt_path = args.output_dir / "receipt.json"
    output_paths = [receipt_path] + [args.output_dir / f"ninja-{phase}.log" for phase in args.phases]
    if check_all:
        output_paths.append(args.output_dir / "ninja-finalize-all.log")
    existing = [str(path) for path in output_paths if path.exists()]
    if existing:
        raise ValueError(f"output already exists: {', '.join(existing)}")
    receipt_file = receipt_path.open("x", encoding="utf-8")
    receipt = {"schema": 1, "started_utc": utc_now(), "source_dir": model["paths"]["source"], "build_dir": str(build_dir), "configuration": config, "generator": index["cmake"]["generator"]["name"], "cmake_version": index["cmake"]["version"], "cache": provenance, "selection": {"mode": "explicit" if args.target else "ninja-all-graph", "graph_command": graph_command}, "notes": ["Sequential incremental phases include dependencies built by earlier commands; timings are wall time, not CPU time.", "Artifact sizes are per selected target after its phase; missing outputs are null. Shared outputs may be listed more than once.", "Ninja object counts attribute output paths to target directories; unattributed includes generated or external targets. Counts are not CPU time."], "phases": []}
    receipt["all_verification"] = {"status": "not_run", "reason": "prior phase failed" if check_all else "explicit target or phase subset"}
    log = build_dir / ".ninja_log"
    overall = time.perf_counter()
    try:
        for phase in (*PHASES, "finalize-all"):
            if phase == "finalize-all" and not check_all:
                continue
            if phase != "finalize-all" and phase not in args.phases:
                continue
            names = ["all"] if phase == "finalize-all" else sorted(name for name in chosen if targets[name]["category"] == phase)
            if not names:
                receipt["phases"].append({"phase": phase, "targets": [], "status": "empty"})
                continue
            before = ninja_entries(log)
            command = ["cmake", "--build", str(build_dir)]
            if config:
                command += ["--config", config]
            command += ["--target", *names, "--parallel", str(args.jobs)]
            phase_result = {"phase": phase, "targets": names, "command": command, "started_utc": utc_now()}
            receipt["phases"].append(phase_result)
            start = time.perf_counter()
            try:
                completed = subprocess.run(command, check=False)
                phase_result["exit_code"] = completed.returncode
            finally:
                phase_result["wall_seconds"] = time.perf_counter() - start
                phase_result["finished_utc"] = utc_now()
                try:
                    if log.exists():
                        with log.open("rb") as source, (args.output_dir / f"ninja-{phase}.log").open("xb") as snapshot:
                            shutil.copyfileobj(source, snapshot)
                        phase_result["compiled_objects"] = object_summary(before, ninja_entries(log), targets)
                    else:
                        phase_result["compiled_objects"] = {}
                    if phase_result.get("exit_code") == 0 and phase != "finalize-all":
                        phase_result["artifacts"] = artifact_sizes(build_dir, names, targets)
                except (OSError, ValueError) as error:
                    phase_result["diagnostic_error"] = str(error)
            if completed.returncode:
                if phase == "finalize-all":
                    receipt["all_verification"] = {"status": "failed", "reason": "finalize-all build failed"}
                return completed.returncode if completed.returncode > 0 else 1
            if "diagnostic_error" in phase_result:
                if phase == "finalize-all":
                    receipt["all_verification"] = {"status": "failed", "reason": phase_result["diagnostic_error"]}
                return 1
            if phase == "finalize-all":
                if sum(phase_result["compiled_objects"].values()):
                    message = "uncategorized compile work remained in finalize-all; inspect the object log and target classification"
                    receipt["all_verification"] = {"status": "failed", "reason": message}
                    print(message, file=sys.stderr)
                    return 1
                receipt["all_verification"] = {"status": "passed"}
        return 0
    finally:
        receipt["finished_utc"] = utc_now()
        receipt["elapsed_wall_seconds"] = time.perf_counter() - overall
        with receipt_file:
            receipt_file.write(json.dumps(receipt, indent=2) + "\n")


def main(argv=None):
    args = parser().parse_args(argv)
    try:
        return run(args)
    except (OSError, ValueError, KeyError, TypeError, json.JSONDecodeError) as error:
        print(f"build_phases: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
