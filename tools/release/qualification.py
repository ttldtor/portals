# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0
"""Verify same-commit release qualification for an explicitly selected run."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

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
    parser = argparse.ArgumentParser(description=__doc__, epilog="Read-only verification; --output creates a new JSON file and never overwrites. Exit 0: verified; 1: verification or I/O failure; 2: invalid command line. --help performs no work. Requires authenticated gh for verify-run.")
    commands = parser.add_subparsers(dest="command", required=True)
    run = commands.add_parser("verify-run", help="Verify an original same-commit release run and its four receipts plus two SDK artifacts")
    run.add_argument("--repository", required=True, help="GitHub OWNER/REPO")
    run.add_argument("--run-id", type=positive_int, required=True, help="positive Actions run ID")
    receipts = commands.add_parser("verify-receipts", help="Verify exactly four downloaded release validation receipts")
    receipts.add_argument("--directory", type=Path, required=True, help="directory containing four regular receipt files")
    for command in (run, receipts):
        command.add_argument("--commit", required=True, help="exact lowercase 40-hex source commit")
        command.add_argument("--tag", required=True, help="release tag vX.Y.Z or vX.Y.Z-rcN")
        command.add_argument("--output", type=Path, help="optional new JSON evidence file (default: stdout only)")
    args = parser.parse_args(argv)
    try:
        result = (verify_run(GitHubAPI(), args.repository, args.run_id, args.commit, args.tag)
                  if args.command == "verify-run" else verify_receipts(args.directory, args.commit, args.tag))
        encoded = json.dumps(result, indent=2, sort_keys=True) + "\n"
        if args.output:
            with args.output.open("x", encoding="utf-8") as output:
                output.write(encoded)
        print(encoded, end="")
        return 0
    except (OSError, ValueError, TypeError, KeyError) as error:
        print(f"qualification: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
