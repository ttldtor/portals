"""Select PR checks from a Git diff and validate the required CI result."""

import argparse
import json
import os
from pathlib import Path, PurePosixPath
import re
import subprocess


def select_mode(paths):
    """Only explicitly recognized documentation paths may skip C++ checks."""
    def is_documentation(path):
        file = PurePosixPath(path)
        if path in {"README.md", "ReleaseNotes.md", "docs/diagrams.css",
                    "docs/DoxygenLayout.xml", "docs/mermaid.json"}:
            return True
        if file.parts[:1] != ("docs",):
            return False
        return file.suffix == ".md" or (
            file.parts[:2] == ("docs", "images")
            and file.suffix in {".svg", ".png", ".jpg", ".jpeg", ".gif", ".webp"})

    return "docs" if paths and all(is_documentation(path) for path in paths) else "full"


def hosted_profiles():
    """Read the explicit hosted policy, independently of local planner contracts."""
    matrix = json.loads(Path(__file__).with_name("check_contracts.json").read_text(encoding="utf-8"))
    profiles = matrix.get("hosted_profiles")
    if matrix.get("schema") != 1 or not isinstance(profiles, dict) or set(profiles) != {"file-dialog"}:
        raise ValueError("Invalid hosted profile registry")
    for profile in profiles.values():
        if not isinstance(profile, dict):
            raise ValueError("Invalid hosted profile")
        paths = profile.get("paths")
        targets = profile.get("required_targets")
        tests = profile.get("test_targets")
        if not isinstance(paths, list) or not paths or any(
                not isinstance(path, str) or not path or "\\" in path
                or PurePosixPath(path).is_absolute()
                or any(part in {"", ".", ".."} for part in path.split("/"))
                for path in paths) or len(set(paths)) != len(paths):
            raise ValueError("Invalid hosted profile paths")
        if not isinstance(targets, list) or not targets or not isinstance(tests, dict) or not tests:
            raise ValueError("Hosted profiles require targets and tests")
        if any(not isinstance(value, str) or not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.+-]*", value)
               for value in [*targets, *tests, *tests.values()]):
            raise ValueError("Invalid hosted test or target name")
        if len(set(targets)) != len(targets):
            raise ValueError("Duplicate hosted targets")
    return profiles


def parse_changes(diff):
    """Decode --name-status --no-renames -z without losing native path bytes."""
    if not diff:
        return []
    fields = diff.split(b"\0")
    if fields.pop() != b"" or len(fields) % 2:
        raise ValueError("Malformed Git name-status output")
    return [{"status": os.fsdecode(fields[index]), "path": os.fsdecode(fields[index + 1])}
            for index in range(0, len(fields), 2)]


def select_native_profile(changes, root):
    """Only modified, present, qualified files may narrow hosted native checks."""
    profiles = hosted_profiles()
    paths = [change["path"] for change in changes]
    if select_mode(paths) == "docs" or not changes:
        return "full"
    qualified = set(profiles["file-dialog"]["paths"])
    for change in changes:
        path = change["path"]
        file = Path(root) / path
        if (change["status"] != "M" or not file.is_file() or file.is_symlink()
                or (path not in qualified and select_mode([path]) != "docs")):
            return "full"
    return "file-dialog"


def profile_outputs(name):
    """Return safe, owning workflow values from the one hosted registry."""
    profiles = hosted_profiles()
    if name == "full":
        return {"native_profile": name, "targets": [], "tests": [], "ctest_regex": ""}
    if name not in profiles:
        raise ValueError("Unrecognized native profile")
    profile = profiles[name]
    tests = list(profile["test_targets"])
    targets = list(dict.fromkeys([*profile["required_targets"], *profile["test_targets"].values()]))
    return {"native_profile": name, "targets": targets, "tests": tests,
            "ctest_regex": "^(" + "|".join(re.escape(test) for test in tests) + ")$"}


def validate_results(needs):
    """Fail closed when selection or any selected check did not succeed."""
    changes = needs.get("changes", {})
    mode = changes.get("outputs", {}).get("mode")
    if changes.get("result") != "success" or mode not in {"docs", "full"}:
        raise ValueError("Check selection failed or returned an invalid mode")
    if mode == "full":
        profile = changes.get("outputs", {}).get("native_profile")
        if not isinstance(profile, str) or profile not in {"full", *hosted_profiles()}:
            raise ValueError("Check selection returned a missing or invalid native profile")
    required = ("docs", "naming", "smoke") if mode == "full" else ("docs",)
    for job in required:
        result = needs.get(job, {}).get("result")
        if result != "success":
            raise ValueError(f"Required job {job}: {result!r}")
    for job in ("naming", "smoke"):
        if mode == "docs" and needs.get(job, {}).get("result") not in {"success", "skipped"}:
            raise ValueError(f"Unexpected result for {job}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    select = commands.add_parser("select", help="Choose docs/full from the complete base...head Git diff", description="Reads Git only. Prints mode/native_profile, targets/tests JSON arrays and anchored ctest_regex; appends outputs/summary to GITHUB_OUTPUT/GITHUB_STEP_SUMMARY when set. Exit 0 on success, nonzero on Git or output failure.")
    select.add_argument("--base", required=True, help="Existing base Git revision; compare using its merge base with head")
    select.add_argument("--head", required=True, help="Existing candidate Git revision")
    commands.add_parser("gate", help="Validate CI_NEEDS JSON from completed jobs", description="Requires CI_NEEDS containing jobs/results JSON; full mode also requires a qualified native_profile output from changes. Exit 0 only when all selected jobs succeeded; failures return nonzero. Does not run tests or change repository files.")
    args = parser.parse_args()
    if args.command == "gate":
        validate_results(json.loads(os.environ["CI_NEEDS"]))
        print("All selected checks succeeded")
        return

    # Disabling rename detection exposes both old and new paths. NUL separators
    # preserve spaces, newlines and non-ASCII names without quoting ambiguities.
    diff = subprocess.check_output([
        "git", "diff", "--name-status", "--no-renames", "-z",
        f"{args.base}...{args.head}", "--"])
    changes = parse_changes(diff)
    paths = [change["path"] for change in changes]
    mode = select_mode(paths)
    native = profile_outputs(select_native_profile(changes, Path.cwd()))
    if mode == "docs":
        reason = "Every changed path is recognized documentation"
    elif native["native_profile"] == "file-dialog":
        reason = "Only modified, present file-dialog and recognized documentation files changed"
    else:
        reason = "Unqualified paths, statuses, missing files, or an empty diff require all native checks"
    selection = {"mode": mode, "reason": reason, "paths": paths, **native}
    print(json.dumps(selection))
    if os.environ.get("GITHUB_OUTPUT"):
        with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as output:
            for key in ("mode", "native_profile", "targets", "tests", "ctest_regex"):
                value = selection[key]
                if isinstance(value, list):
                    value = json.dumps(value, separators=(",", ":"))
                output.write(f"{key}={value}\n")
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
            summary.write(f"## Selected checks: {mode}\n\n{reason}.\n\nNative profile: {selection['native_profile']}.\n\nChanged paths: {len(paths)}.\n")


if __name__ == "__main__":
    main()
