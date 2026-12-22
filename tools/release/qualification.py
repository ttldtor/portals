# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0
"""Verify same-commit release qualification for an explicitly selected run."""

import argparse
import base64
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import shutil
import xml.etree.ElementTree as ET

from metadata import TAG_PATTERN

WORKFLOW_PATH = ".github/workflows/release.yml"
REQUIRED_JOBS = {"prepare", "naming", "wasm / WASM debug", "wasm / WASM release"} | {
    f"Validate {toolchain} / {configuration}"
    for toolchain in ("msvc", "gcc14") for configuration in ("Debug", "Release")
}
PACKAGE_JOBS = {f"Package {toolchain} / Release" for toolchain in ("msvc", "gcc14")}
ARTIFACTS = {f"validation-{toolchain}-{configuration}"
             for toolchain in ("msvc", "gcc14") for configuration in ("Debug", "Release")}
SDK_ARTIFACTS = {f"prepared-sdk-{toolchain}-Release" for toolchain in ("msvc", "gcc14")}
ARTIFACTS |= SDK_ARTIFACTS
RECEIPTS = {f"{toolchain}-{configuration}.json": (toolchain, configuration)
            for toolchain in ("msvc", "gcc14") for configuration in ("Debug", "Release")}
REPAIR_JOB = "Validate msvc / Debug"
REPAIR_ARTIFACT = "validation-msvc-Debug"
REPAIR_FILES = {"msvc-Debug.json", "msvc-Debug-origin.json", "ctest-inventory.json", "ctest-results.xml"}
ORIGINAL_REPAIR_ARTIFACTS = ARTIFACTS - {REPAIR_ARTIFACT}
# GitHub retains the literal display template when skipping before matrix expansion.
PACKAGE_MATRIX_PLACEHOLDER = "Package ${{ matrix.toolchain }} / ${{ matrix.configuration }}"
PACKAGE_AGGREGATE_SKIPS = {"package", PACKAGE_MATRIX_PLACEHOLDER}
DEPENDENT_SKIPS = PACKAGE_JOBS | PACKAGE_AGGREGATE_SKIPS | {"assemble", "publish"}


def release_mode(repair_only, publish, original_run, repair_run, repair_tooling, packaging_tooling,
                 profile_hash, workflow_sha, branch, event, attempt):
    """Internal prepare-step admission; reject mixed modes before expensive work."""
    if type(repair_only) is not bool or type(publish) is not bool:
        raise ValueError("release mode flags must be booleans")
    if repair_only or repair_run:
        if event != "workflow_dispatch" or branch != "main" or attempt != "1":
            raise ValueError("MSVC Debug recovery requires a new manual main run, attempt1")
        require_hash(repair_tooling, 40)
        require_hash(profile_hash)
    if repair_only:
        if original_run or repair_run or packaging_tooling or publish or repair_tooling != workflow_sha:
            raise ValueError("repair-only rejects publication/reuse/mismatched tooling inputs")
        return "repair-only"
    if repair_run:
        positive_int(original_run)
        positive_int(repair_run)
        require_hash(packaging_tooling, 40)
        if packaging_tooling != workflow_sha:
            raise ValueError("packaging tooling differs from reviewed workflow")
        return "paired"
    if repair_tooling or packaging_tooling or profile_hash:
        raise ValueError("unexpected repair metadata outside MSVC Debug recovery")
    if original_run:
        positive_int(original_run)
        return "full"
    return "fresh"


def validation_matrix(mode):
    """The ordinary four profiles are unchanged; repair-only selects MSVC Debug."""
    profiles = []
    for toolchain, os_name, platform, c, cxx, packages in (
            ("msvc", "windows-2022", "windows", "cl", "cl", ""),
            ("gcc14", "ubuntu-24.04", "linux", "gcc-14", "g++-14", "gcc-14 g++-14 ninja-build")):
        for configuration in ("Debug", "Release"):
            profiles.append({"os": os_name, "platform": platform, "toolchain": toolchain,
                             "c_compiler": c, "cxx_compiler": cxx, "configuration": configuration,
                             "msvc_runtime": ("MultiThreadedDebug" if configuration == "Debug" else "MultiThreaded") if toolchain == "msvc" else "",
                             "cxx_flags": "/bigobj" if toolchain == "msvc" else "", "toolchain_packages": packages})
    return {"include": profiles[:1] if mode == "repair-only" else profiles}


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def debug_policy_bytes(blob):
    """Keep the measured Windows execution bytes independent of checkout EOL."""
    return blob.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")


def debug_policy_blob(directory, revision):
    require_hash(revision, 40)
    return subprocess.check_output(["git", "-C", str(directory), "show",
                                    revision + ":tools/release/msvc_debug_consumer.cmake"])


def materialize_debug_policy(directory, revision, expected_hash, output):
    """Internal workflow caller: create one new exact measured policy, no build."""
    require_hash(expected_hash)
    blob = debug_policy_blob(directory, revision)
    contents = debug_policy_bytes(blob)
    if hashlib.sha256(contents).hexdigest() != expected_hash:
        raise ValueError("committed repair profile differs from reviewed execution bytes")
    with Path(output).open("xb") as stream:
        stream.write(contents)
    return {"workflow_sha": revision, "profile_sha256": expected_hash,
            "profile_blob_sha256": hashlib.sha256(blob).hexdigest()}


def require_hash(value, length=64):
    if not isinstance(value, str) or not re.fullmatch(r"[0-9a-f]{" + str(length) + "}", value):
        raise ValueError("invalid lowercase identity hash")


def read_json(path):
    return json.loads(Path(path).read_text(encoding="utf-8-sig"), object_pairs_hook=unique_json_pairs)


def repair_tests(inventory, junit):
    """Require every configured headless test, including installed consumers."""
    tests = read_json(inventory).get("tests")
    if not isinstance(tests, list) or not tests:
        raise ValueError("empty repair CTest inventory")
    expected = [test["name"] for test in tests if test["name"] != "portals.line-edit.native"]
    cases = ET.parse(junit).findall(".//testcase")
    actual = [case.get("name") for case in cases]
    if (len(set(expected)) != len(expected) or sorted(actual) != sorted(expected)
            or any(case.find("failure") is not None or case.find("error") is not None
                   or case.find("skipped") is not None for case in cases)):
        raise ValueError("repair did not pass the complete configured headless suite")
    if "portals.package-install" not in expected:
        raise ValueError("repair inventory lacks installed-consumer qualification")
    return len(expected)


def read_cache(path):
    values = {}
    for line in Path(path).read_text(encoding="utf-8-sig").splitlines():
        match = re.fullmatch(r"([^/#][^:]*):[^=]+=(.*)", line)
        if match:
            if match[1] in values:
                raise ValueError("duplicate cache field")
            values[match[1]] = match[2]
    return values


def record_debug_repair(source, build, directory, commit, tag, repository, run_id, tooling, profile_hash, policy):
    """Called only after full CTest succeeds; bind actual checkout/cache/results."""
    validate_identity(commit, tag)
    validate_identity(tooling, tag)
    validate_repository(repository)
    require_hash(profile_hash)
    if type(run_id) is not int or run_id < 1:
        raise ValueError("repair run ID must be positive")
    source, build, directory, policy = map(Path, (source, build, directory, policy))
    if sha256(policy) != profile_hash:
        raise ValueError("repair profile differs from reviewed policy")
    head = subprocess.check_output(["git", "-C", str(source), "rev-parse", "HEAD"], text=True).strip()
    dirty = subprocess.run(["git", "-C", str(source), "diff", "--quiet", "HEAD", "--"], check=False)
    if head != commit or dirty.returncode:
        raise ValueError("repair checkout differs from immutable source")
    cache = read_cache(build / "CMakeCache.txt")
    expected = {"CMAKE_BUILD_TYPE": "Debug", "CMAKE_GENERATOR": "Ninja", "CMAKE_MSVC_RUNTIME_LIBRARY": "MultiThreadedDebug",
                "PORTALS_BUILD_TESTS": "ON", "PORTALS_BUILD_EXAMPLES": "ON", "PORTALS_BUILD_TOOLS": "ON", "PORTALS_ENABLE_SIXEL": "ON"}
    # Older published releases predate the optional drawing component.
    # Require it only for releases whose SDK promises that component.
    match = re.fullmatch(r"v(\d+)\.(\d+)\.(\d+)(?:-rc\d+)?", tag)
    if match and tuple(map(int, match.groups())) >= (0, 12, 0):
        expected["PORTALS_ENABLE_DRAWING"] = "ON"
    if any(cache.get(key) != value for key, value in expected.items()):
        raise ValueError("repair producer profile differs")
    flags = cache.get("CMAKE_CXX_FLAGS_DEBUG", "")
    if (cache.get("CMAKE_TOOLCHAIN_FILE") or "NDEBUG" in cache.get("CMAKE_CXX_FLAGS", "") or "NDEBUG" in flags
            or not re.search(r"[/\-]Z[i7](?:\s|$)", flags)
            or not re.search(r"/Od(?:\s|$)", flags) or not re.search(r"/RTC1(?:\s|$)", flags)):
        raise ValueError("repair producer symbols/assertions or toolchain differ")
    count = repair_tests(directory / "ctest-inventory.json", directory / "ctest-results.xml")
    consumers = []
    for path in build.rglob("CMakeCache.txt"):
        values = read_cache(path)
        if values.get("CMAKE_PROJECT_NAME") != "PortalsPackageConsumer":
            continue
        flags = values.get("CMAKE_CXX_FLAGS_DEBUG", "")
        if (values.get("CMAKE_EXE_LINKER_FLAGS_DEBUG") != "/DEBUG:FULL /INCREMENTAL:NO"
                or not re.search(r"[/\-]Z[i7](?:\s|$)", flags)
                or not re.search(r"/Od(?:\s|$)", flags) or not re.search(r"/RTC1(?:\s|$)", flags)
                or "NDEBUG" in flags or "NDEBUG" in values.get("CMAKE_CXX_FLAGS", "")
                or values.get("CMAKE_MSVC_RUNTIME_LIBRARY") != "MultiThreadedDebug"):
            raise ValueError("repair consumer symbols/assertions/runtime/profile differs")
        consumers.append(sha256(path))
    if not consumers:
        raise ValueError("repair has no actual installed-consumer cache evidence")
    receipt = directory / "msvc-Debug.json"
    result = {"schema": 1, "kind": "msvc-debug-repair-origin", "repository": repository, "source_commit": commit,
              "tag": tag, "run_id": run_id, "run_attempt": 1, "workflow_path": WORKFLOW_PATH,
              "workflow_ref": f"{repository}/{WORKFLOW_PATH}@refs/heads/main", "workflow_sha": tooling,
              "profile_sha256": profile_hash, "full_headless_tests": count, "consumer_cache_sha256": consumers,
              "files": {name: sha256(directory / name) for name in ("msvc-Debug.json", "ctest-inventory.json", "ctest-results.xml")}}
    # Validate the standard receipt with the existing schema1 rules at composition;
    # this envelope preserves its bytes and records separate run/tooling identity.
    if not receipt.is_file():
        raise ValueError("missing repair native receipt")
    with (directory / "msvc-Debug-origin.json").open("x", encoding="utf-8") as output:
        json.dump(result, output, indent=2)
        output.write("\n")
    return result


def repair_run_snapshot(api, repository, workflow, run_id, head, conclusion, repair=False):
    prefix = f"repos/{repository}/actions"
    run = api.get(f"{prefix}/runs/{run_id}")
    if (run.get("id") != run_id or run.get("workflow_id") != workflow["id"] or run.get("path") != WORKFLOW_PATH
            or run.get("head_sha") != head or run.get("status") != "completed" or run.get("conclusion") != conclusion
            or type(run.get("run_attempt")) is not int or run["run_attempt"] != 1
            or any(run.get(key, {}).get("full_name", "").casefold() != repository.casefold()
                   for key in ("repository", "head_repository"))
            or run.get("event") not in ({"workflow_dispatch"} if repair else {"push", "workflow_dispatch"})
            or (repair and run.get("head_branch") != "main")):
        raise ValueError("ineligible original/repair official run identity or completion")
    jobs = page_items(api.get(f"{prefix}/runs/{run_id}/attempts/1/jobs?per_page=100", paginated=True), "jobs")
    by_name = {}
    for job in jobs:
        name = job.get("name")
        if (not isinstance(name, str) or name in by_name or job.get("status") != "completed"
                or job.get("run_attempt") != 1 or type(job.get("id")) is not int or job["id"] < 1):
            raise ValueError("ambiguous/incomplete attempt-specific job")
        by_name[name] = job
    successful = {"prepare", REPAIR_JOB} if repair else REQUIRED_JOBS - {REPAIR_JOB}
    if "wasm / selection" in by_name and not repair:
        successful |= {"wasm / selection"}
    for name in successful:
        if by_name.get(name, {}).get("conclusion") != "success":
            raise ValueError(f"missing successful required job: {name}")
    for name, job in by_name.items():
        expected = "success" if name in successful else "skipped" if name in DEPENDENT_SKIPS or (repair and name in {"naming", "wasm"}) else None
        if not repair and name == REPAIR_JOB:
            expected = "failure"
        if expected is None or job.get("conclusion") != expected:
            raise ValueError(f"unexpected original/repair job: {name}")
    if not repair and by_name.get(REPAIR_JOB, {}).get("conclusion") != "failure":
        raise ValueError("original run must have exactly the MSVC Debug failure")
    aggregates = PACKAGE_AGGREGATE_SKIPS & by_name.keys()
    if len(aggregates) > 1 or (aggregates and PACKAGE_JOBS & by_name.keys()):
        raise ValueError("ambiguous dependent package jobs")
    expected_artifacts = {REPAIR_ARTIFACT} if repair else ORIGINAL_REPAIR_ARTIFACTS
    artifacts = page_items(api.get(f"{prefix}/runs/{run_id}/artifacts?per_page=100", paginated=True), "artifacts")
    found = {}
    for artifact in artifacts:
        name = artifact.get("name")
        if name not in ARTIFACTS:
            continue
        origin = artifact.get("workflow_run", {})
        if (name not in expected_artifacts or name in found or artifact.get("expired") is not False
                or type(artifact.get("id")) is not int or artifact["id"] < 1
                or type(artifact.get("size_in_bytes")) is not int or artifact["size_in_bytes"] < 1
                or origin.get("id") != run_id or origin.get("head_sha") != head):
            raise ValueError("foreign/empty/expired/duplicate artifact origin")
        job_name = REPAIR_JOB if repair else "Validate " + name.removeprefix("prepared-sdk-").removeprefix("validation-").replace("-", " / ")
        found[name] = {"artifact_id": artifact["id"], "run_id": run_id, "run_attempt": 1,
                       "job_id": by_name[job_name]["id"], "workflow_id": workflow["id"],
                       "workflow_path": WORKFLOW_PATH, "workflow_sha": head, "source_commit": None,
                       "name": name}
    if set(found) != expected_artifacts or len({a["artifact_id"] for a in found.values()}) != len(found):
        raise ValueError("incomplete/ambiguous paired artifact matrix")
    if api.get(f"{prefix}/runs/{run_id}") != run:
        raise ValueError("run metadata changed during paired verification")
    return run, found


def verify_debug_repair(api, repository, run_id, repair_run_id, commit, tag, repair_tooling, packaging_tooling, profile_hash):
    validate_repository(repository)
    for sha in (commit, repair_tooling, packaging_tooling):
        validate_identity(sha, tag)
    require_hash(profile_hash)
    if any(type(value) is not int or value < 1 for value in (run_id, repair_run_id)) or run_id == repair_run_id:
        raise ValueError("original and repair run IDs must be distinct positive integers")
    prefix = f"repos/{repository}"
    if api.get(f"{prefix}/commits/{tag}").get("sha") != commit:
        raise ValueError("immutable release tag source differs")
    for tooling in (repair_tooling, packaging_tooling):
        if api.get(f"{prefix}/compare/{tooling}...main").get("status") not in {"ahead", "identical"}:
            raise ValueError("tooling is not a trusted main revision")
    policy = api.get(f"{prefix}/contents/tools/release/msvc_debug_consumer.cmake?ref={repair_tooling}")
    if (policy.get("encoding") != "base64" or not isinstance(policy.get("content"), str)
            or hashlib.sha256(debug_policy_bytes(base64.b64decode(policy["content"]))).hexdigest() != profile_hash):
        raise ValueError("reviewed repair tooling policy hash differs")
    workflow = api.get(f"{prefix}/actions/workflows/release.yml")
    if workflow.get("path") != WORKFLOW_PATH or type(workflow.get("id")) is not int:
        raise ValueError("unexpected official workflow")
    original_run, original = repair_run_snapshot(api, repository, workflow, run_id, commit, "failure")
    repaired_run, repair = repair_run_snapshot(api, repository, workflow, repair_run_id, repair_tooling, "success", repair=True)
    if {a["artifact_id"] for a in original.values()} & {a["artifact_id"] for a in repair.values()}:
        raise ValueError("artifact IDs overlap across runs")
    artifacts = original | repair
    for artifact in artifacts.values():
        artifact["source_commit"] = commit
    if (api.get(f"{prefix}/actions/runs/{run_id}") != original_run
            or api.get(f"{prefix}/actions/runs/{repair_run_id}") != repaired_run
            or api.get(f"{prefix}/commits/{tag}").get("sha") != commit):
        raise ValueError("paired run/tag metadata changed during verification")
    return {"schema": 3, "kind": "verified-msvc-debug-repair", "repository": repository, "commit": commit,
            "tag": tag, "run_id": run_id, "repair_run_id": repair_run_id, "repair_tooling_commit": repair_tooling,
            "packaging_tooling_commit": packaging_tooling, "profile_sha256": profile_hash, "artifacts": artifacts}


def compose_debug_receipts(proof_file, original_directory, repair_directory, output_directory, commit, tag):
    proof = read_json(proof_file)
    if (proof.get("schema") != 3 or proof.get("kind") != "verified-msvc-debug-repair"
            or proof.get("commit") != commit or proof.get("tag") != tag):
        raise ValueError("wrong paired proof identity/schema")
    original, repair, output = map(Path, (original_directory, repair_directory, output_directory))
    for directory, expected in ((original, set(RECEIPTS) - {"msvc-Debug.json"}), (repair, REPAIR_FILES)):
        if (directory.is_symlink() or not directory.is_dir() or {p.name for p in directory.iterdir()} != expected
                or any(p.is_symlink() or not p.is_file() for p in directory.iterdir())):
            raise ValueError("downloaded paired receipt files differ")
    envelope = read_json(repair / "msvc-Debug-origin.json")
    expected = {"schema": 1, "kind": "msvc-debug-repair-origin", "repository": proof["repository"],
                "source_commit": commit, "tag": tag, "run_id": proof["repair_run_id"], "run_attempt": 1,
                "workflow_path": WORKFLOW_PATH, "workflow_ref": f"{proof['repository']}/{WORKFLOW_PATH}@refs/heads/main",
                "workflow_sha": proof["repair_tooling_commit"], "profile_sha256": proof["profile_sha256"]}
    if (any(envelope.get(key) != value for key, value in expected.items())
            or type(envelope.get("schema")) is not int or type(envelope.get("run_attempt")) is not int
            or type(envelope.get("run_id")) is not int):
        raise ValueError("repair receipt origin/profile differs")
    count = repair_tests(repair / "ctest-inventory.json", repair / "ctest-results.xml")
    if (type(envelope.get("full_headless_tests")) is not int or envelope["full_headless_tests"] != count
            or not isinstance(envelope.get("consumer_cache_sha256"), list) or not envelope["consumer_cache_sha256"]):
        raise ValueError("missing actual full-suite/consumer profile evidence")
    for digest in envelope["consumer_cache_sha256"]:
        require_hash(digest)
    for name in ("msvc-Debug.json", "ctest-inventory.json", "ctest-results.xml"):
        if envelope.get("files", {}).get(name) != sha256(repair / name):
            raise ValueError("repair receipt/result bytes differ")
    if output.exists() or output.is_symlink():
        raise ValueError("composed receipt directory must be new")
    output.mkdir()
    for name in RECEIPTS:
        shutil.copyfile((repair if name == "msvc-Debug.json" else original) / name, output / name)
    result = verify_receipts(output, commit, tag)
    result.update(schema=3, kind="verified-msvc-debug-repair-receipts", artifacts=proof["artifacts"],
                  receipt_sha256={name: sha256(output / name) for name in RECEIPTS},
                  repair_envelope_sha256=sha256(repair / "msvc-Debug-origin.json"))
    return result


def validate_identity(commit, tag):
    if not isinstance(commit, str) or not re.fullmatch(r"[0-9a-f]{40}", commit):
        raise ValueError("commit must be a full lowercase 40-hex SHA-1")
    if not isinstance(tag, str) or not TAG_PATTERN.fullmatch(tag):
        raise ValueError("invalid release tag")


def validate_repository(repository):
    if not isinstance(repository, str) or not re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", repository):
        raise ValueError("repository must be OWNER/REPO")


def positive_int(value):
    try:
        number = int(value)
    except ValueError as error:
        raise argparse.ArgumentTypeError("expected a positive integer") from error
    if number < 1:
        raise argparse.ArgumentTypeError("expected a positive integer")
    return number


def unique_json_pairs(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON key: {key}")
        result[key] = value
    return result


class GitHubAPI:
    """Read authenticated GitHub Actions API responses through gh."""

    def get(self, endpoint, paginated=False):
        command = ["gh", "api", endpoint]
        if paginated:
            command += ["--paginate", "--slurp"]
        result = subprocess.run(command, capture_output=True, check=False)
        if result.returncode:
            raise ValueError(f"GitHub API request failed ({result.returncode}): " + result.stderr.decode("utf-8", errors="replace").strip())
        return json.loads(result.stdout.decode("utf-8"), object_pairs_hook=unique_json_pairs)


def page_items(pages, key):
    if not isinstance(pages, list) or not pages:
        raise ValueError(f"missing paginated {key}")
    items = []
    for page in pages:
        if not isinstance(page, dict) or not isinstance(page.get(key), list):
            raise ValueError(f"invalid paginated {key}")
        items.extend(page[key])
    return items


def verify_run(api, repository, run_id, commit, tag):
    validate_repository(repository)
    validate_identity(commit, tag)
    if isinstance(run_id, bool) or not isinstance(run_id, int) or run_id < 1:
        raise ValueError("run ID must be positive")
    prefix = f"repos/{repository}/actions"
    workflow = api.get(f"{prefix}/workflows/release.yml")
    run = api.get(f"{prefix}/runs/{run_id}")
    if (workflow.get("path") != WORKFLOW_PATH or type(workflow.get("id")) is not int
            or run.get("id") != run_id or run.get("workflow_id") != workflow["id"]
            or run.get("path") != WORKFLOW_PATH):
        raise ValueError("run does not belong to the official release workflow")
    if any(not isinstance(run.get(key), dict) or not isinstance(run[key].get("full_name"), str)
           or run[key]["full_name"].casefold() != repository.casefold()
           for key in ("repository", "head_repository")):
        raise ValueError("run repository or head repository differs")
    if run.get("head_sha") != commit or run.get("event") not in {"push", "workflow_dispatch"}:
        raise ValueError("run event or exact source commit differs")
    if run.get("status") != "completed" or run.get("conclusion") not in {"success", "failure"}:
        raise ValueError("run must be completed with success or packaging failure")
    attempt = run.get("run_attempt")
    if type(attempt) is not int or attempt < 1:
        raise ValueError("run attempt is missing or invalid")
    jobs = page_items(api.get(f"{prefix}/runs/{run_id}/attempts/{attempt}/jobs?per_page=100", paginated=True), "jobs")
    by_name = {}
    for job in jobs:
        if not isinstance(job, dict):
            raise ValueError("invalid job entry")
        name = job.get("name")
        if not isinstance(name, str) or not name or name in by_name:
            raise ValueError("duplicate or invalid job name")
        by_name[name] = job
        if job.get("status") != "completed" or job.get("run_attempt") != attempt:
            raise ValueError(f"job not completed: {name}")
        conclusion = job.get("conclusion")
        if conclusion == "success":
            continue
        if conclusion == "failure" and name in PACKAGE_JOBS:
            continue
        if conclusion == "skipped" and (name == "publish" or (name == "assemble" and run["conclusion"] == "failure")):
            continue
        raise ValueError(f"unqualified job result: {name}: {conclusion}")
    for name in REQUIRED_JOBS | ({"wasm / selection"} if "wasm / selection" in by_name else set()):
        if name not in by_name or by_name[name].get("conclusion") != "success":
            raise ValueError(f"missing or unsuccessful qualification job: {name}")
    if run["conclusion"] == "failure" and not any(by_name.get(name, {}).get("conclusion") == "failure" for name in PACKAGE_JOBS):
        raise ValueError("failed run has no permitted packaging failure")
    if run["conclusion"] == "success" and any(by_name.get(name, {}).get("conclusion") == "failure" for name in PACKAGE_JOBS):
        raise ValueError("successful run contains a failed packaging job")
    artifacts = page_items(api.get(f"{prefix}/runs/{run_id}/artifacts?per_page=100", paginated=True), "artifacts")
    found = {}
    for artifact in artifacts:
        if not isinstance(artifact, dict):
            raise ValueError("invalid artifact entry")
        name = artifact.get("name")
        if name not in ARTIFACTS:
            continue
        if (name in found or artifact.get("expired") is not False or
                not isinstance(artifact.get("workflow_run"), dict) or artifact["workflow_run"].get("id") != run_id or
                artifact["workflow_run"].get("head_sha") != commit):
            raise ValueError(f"invalid, duplicate or expired artifact: {name}")
        found[name] = artifact.get("id")
        if isinstance(found[name], bool) or not isinstance(found[name], int) or found[name] < 1:
            raise ValueError(f"invalid artifact ID: {name}")
    if set(found) != ARTIFACTS or len(set(found.values())) != len(found):
        raise ValueError("qualification artifact matrix is incomplete or ambiguous")
    final_run = api.get(f"{prefix}/runs/{run_id}")
    if any(final_run.get(key) != run.get(key) for key in ("id", "workflow_id", "path", "head_sha", "event", "run_attempt", "status", "conclusion", "repository", "head_repository")):
        raise ValueError("run metadata changed during verification")
    return {"schema": 2, "kind": "verified-release-run", "repository": repository, "run_id": run_id,
            "commit": commit, "tag": tag, "workflow_id": workflow["id"], "run_attempt": attempt,
            "run_conclusion": run["conclusion"], "artifacts": dict(sorted(found.items()))}


def verify_receipts(directory, commit, tag):
    validate_identity(commit, tag)
    directory = Path(directory)
    if directory.is_symlink() or not directory.is_dir():
        raise ValueError("receipt directory must be an existing non-symlink directory")
    entries = list(directory.iterdir())
    if {entry.name for entry in entries} != set(RECEIPTS) or any(entry.is_symlink() or not entry.is_file() for entry in entries):
        raise ValueError("receipt directory must contain exactly four regular, non-symlink files")
    for path in entries:
        toolchain, configuration = RECEIPTS[path.name]
        receipt = json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=unique_json_pairs)
        expected = {"schema_version": 1, "tag": tag, "commit": commit, "toolchain": toolchain,
                    "configuration": configuration, "platform": "windows" if toolchain == "msvc" else "linux",
                    "c_compiler": "cl" if toolchain == "msvc" else "gcc-14",
                    "cxx_compiler": "cl" if toolchain == "msvc" else "g++-14", "headless": "passed"}
        if not isinstance(receipt, dict) or any(receipt.get(key) != value or
                (key == "schema_version" and type(receipt.get(key)) is not int) for key, value in expected.items()):
            raise ValueError(f"receipt identity or validation differs: {path.name}")
        flags = receipt.get("cxx_flags")
        if not isinstance(flags, str) or (toolchain == "msvc" and any(
                not re.search(r"(?:^|\s)" + re.escape(flag) + r"(?:\s|$)", flags)
                for flag in ("/bigobj", "/EHsc"))):
            raise ValueError(f"receipt compiler flags invalid: {path.name}")
    return {"schema": 1, "kind": "verified-release-receipts", "commit": commit, "tag": tag,
            "receipts": sorted(RECEIPTS)}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, epilog="Run/receipt verification is read-only. Repair composition creates a new directory; repair recording creates a new envelope after full CTest. Failures preserve evidence. --output creates a new JSON file and never overwrites. Exit 0: verified; 1: verification or I/O failure; 2: invalid command line. --help performs no work. Online run verification requires authenticated gh. No build, dispatch or publication.")
    commands = parser.add_subparsers(dest="command", required=True)
    run = commands.add_parser("verify-run", help="Verify an original same-commit release run and its four receipts plus two SDK artifacts")
    run.add_argument("--repository", required=True, help="GitHub OWNER/REPO")
    run.add_argument("--run-id", type=positive_int, required=True, help="positive Actions run ID")
    receipts = commands.add_parser("verify-receipts", help="Verify exactly four downloaded release validation receipts")
    receipts.add_argument("--directory", type=Path, required=True, help="directory containing four regular receipt files")
    pair = commands.add_parser("verify-debug-repair", help="Verify completed original qualification plus a full MSVC Debug repair; schema3 only")
    pair.add_argument("--repository", required=True, help="same official GitHub OWNER/REPO")
    pair.add_argument("--run-id", type=positive_int, required=True, help="original official run with only MSVC Debug failure")
    pair.add_argument("--repair-run-id", type=positive_int, required=True, help="distinct successful repair-only run on main; attempt1 only")
    pair.add_argument("--repair-tooling-commit", required=True, help="exact reviewed repair workflow SHA; separate from source commit")
    pair.add_argument("--packaging-tooling-commit", required=True, help="exact reviewed current packaging workflow SHA on main")
    pair.add_argument("--profile-sha256", required=True, help="reviewed consumer-only full-symbol nonincremental policy SHA256")
    compose = commands.add_parser("compose-debug-receipts", help="Check per-origin schema3 receipts/results and copy four unchanged native receipts into a NEW directory")
    compose.add_argument("--proof-file", type=Path, required=True, help="verified paired-run schema3 JSON")
    compose.add_argument("--original-directory", type=Path, required=True, help="three original native receipt files downloaded by verified artifact IDs")
    compose.add_argument("--repair-directory", type=Path, required=True, help="repair native receipt, origin envelope, full CTest inventory and JUnit results")
    compose.add_argument("--output-directory", type=Path, required=True, help="new directory for byte-identical copies; failure evidence retained, no overwrite")
    record = commands.add_parser("record-debug-repair", help="After successful full CTest, record actual source/cache/profile/result origins without modifying the native receipt")
    record.add_argument("--source", type=Path, required=True, help="actual immutable source checkout")
    record.add_argument("--build", type=Path, required=True, help="actual complete MSVC Debug build and retained installed-consumer caches")
    record.add_argument("--directory", type=Path, required=True, help="existing native receipt/inventory/JUnit directory; creates new origin envelope")
    record.add_argument("--repository", required=True, help="official GitHub OWNER/REPO")
    record.add_argument("--run-id", type=positive_int, required=True, help="current repair-only run ID; attempt1 only")
    record.add_argument("--tooling-commit", required=True, help="actual current reviewed workflow SHA on main")
    record.add_argument("--profile-sha256", required=True, help="expected reviewed policy hash")
    record.add_argument("--policy", type=Path, required=True, help="actual applied toolchain policy file")
    for command in (run, receipts, pair, compose, record):
        command.add_argument("--commit", required=True, help="exact lowercase 40-hex source commit")
        command.add_argument("--tag", required=True, help="release tag vX.Y.Z or vX.Y.Z-rcN")
        command.add_argument("--output", type=Path, help="optional new JSON evidence file (default: stdout only)")
    args = parser.parse_args(argv)
    try:
        if args.command == "verify-run":
            result = verify_run(GitHubAPI(), args.repository, args.run_id, args.commit, args.tag)
        elif args.command == "verify-receipts":
            result = verify_receipts(args.directory, args.commit, args.tag)
        elif args.command == "verify-debug-repair":
            result = verify_debug_repair(GitHubAPI(), args.repository, args.run_id, args.repair_run_id, args.commit, args.tag,
                                         args.repair_tooling_commit, args.packaging_tooling_commit, args.profile_sha256)
        elif args.command == "compose-debug-receipts":
            result = compose_debug_receipts(args.proof_file, args.original_directory, args.repair_directory,
                                            args.output_directory, args.commit, args.tag)
        else:
            result = record_debug_repair(args.source, args.build, args.directory, args.commit, args.tag,
                                         args.repository, args.run_id, args.tooling_commit, args.profile_sha256, args.policy)
        encoded = json.dumps(result, indent=2, sort_keys=True) + "\n"
        if args.output:
            with args.output.open("x", encoding="utf-8") as output:
                output.write(encoded)
        print(encoded, end="")
        return 0
    except (OSError, ValueError, TypeError, KeyError, ET.ParseError, subprocess.SubprocessError) as error:
        print(f"qualification: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
