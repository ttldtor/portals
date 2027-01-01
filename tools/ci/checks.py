"""Select PR checks from a Git diff and validate the required CI result."""

import argparse
import json
import os
from pathlib import Path, PurePosixPath
import re
import subprocess
import sys
import tempfile


def select_mode(paths):
    """Only explicitly recognized documentation paths may skip C++ checks."""
    def is_documentation(path):
        file = PurePosixPath(path)
        if path in {"README.md", "ReleaseNotes.md", "docs/diagrams.css",
                    "docs/DoxygenLayout.xml", "docs/mermaid.json"}:
            return True
        if file.parts[:3] == ("libs", "drawing", "docs"):
            return file.suffix == ".md"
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
    if matrix.get("schema") != 1 or not isinstance(profiles, dict) or set(profiles) != {"file-dialog", "sixel-tests", "windows-terminal", "loading-gallery", "progress-effect-gallery"}:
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



def leaf_profiles():
    """Validate the finite, explicit test-only source registry."""
    matrix = json.loads(Path(__file__).with_name("check_contracts.json").read_text(encoding="utf-8"))
    leaves = matrix.get("hosted_leaf_profiles")
    if matrix.get("schema") != 1 or not isinstance(leaves, dict) or not leaves:
        raise ValueError("Invalid leaf profile registry")
    paths, test_names = set(), set()
    for name, profile in leaves.items():
        if not isinstance(name, str) or not re.fullmatch(r"leaf-[A-Za-z0-9_][A-Za-z0-9_.+-]*", name) or not isinstance(profile, dict):
            raise ValueError("Invalid leaf profile name")
        source = profile.get("paths")
        targets = profile.get("required_targets")
        tests = profile.get("test_targets")
        if (not isinstance(source, list) or len(source) != 1 or not isinstance(source[0], str)
                or not re.fullmatch(r"(?:tests/[A-Za-z0-9_]+|docs/examples/guide_[A-Za-z0-9_]+)\.cpp", source[0])
                or source[0] in paths or targets != [] or not isinstance(tests, dict) or not tests):
            raise ValueError("Invalid leaf profile")
        if any(not isinstance(value, str) or not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.+-]*", value)
               for value in [*tests, *tests.values()]):
            raise ValueError("Invalid leaf test or target")
        if len(set(tests.values())) != 1 or name != "leaf-" + next(iter(tests.values())) or test_names.intersection(tests):
            raise ValueError("Duplicate or ambiguous leaf registration")
        paths.add(source[0])
        test_names.update(tests)
    return leaves

def tooling_paths():
    matrix = json.loads(Path(__file__).with_name("check_contracts.json").read_text(encoding="utf-8"))
    paths = matrix.get("hosted_tooling_paths")
    if matrix.get("schema") != 1 or not isinstance(paths, list) or not paths or any(
            not isinstance(path, str) or not (re.fullmatch(r"tools/ci/[A-Za-z0-9_]+\.(?:py|json)", path)
            or path in {".github/workflows/wasm.yml", ".github/workflows/release.yml",
                        "tools/package/bundle.cmake", "tools/package/common.cmake",
                        "tests/bundle_script_test.cmake", "tools/release/qualification.py",
                        "tools/package/verify_prepared.cmake", "tools/release/msvc_debug_consumer.cmake"}) for path in paths
    ) or len(paths) != len(set(paths)):
        raise ValueError("Invalid hosted tooling paths")
    return set(paths)


def tooling_additions():
    """Only explicitly qualified verifier/profile bootstrap files may be added."""
    matrix = json.loads(Path(__file__).with_name("check_contracts.json").read_text(encoding="utf-8"))
    paths = matrix.get("hosted_tooling_additions")
    expected = {"tools/release/qualification.py", "tools/ci/test_release_qualification.py",
                "tools/release/msvc_debug_consumer.cmake"}
    if not isinstance(paths, list) or len(paths) != len(expected) or set(paths) != expected:
        raise ValueError("Invalid hosted tooling additions")
    return expected


def present_regular(root, path):
    if not path or "\\" in path or PurePosixPath(path).is_absolute() or any(
            part in {"", ".", ".."} for part in path.split("/")):
        return False
    current = Path(root)
    for part in path.split("/"):
        current = current / part
        if current.is_symlink():
            return False
    return current.is_file()


def release_preparation(changes, root, base, head, head_ref):
    """Use the release preparer's exact transformation contract, or fail closed."""
    if not head_ref or not changes or any(change["status"] != "M" or
            change["path"] not in {"CMakeLists.txt", "ReleaseNotes.md"} or
            not present_regular(root, change["path"]) for change in changes):
        return False
    release_dir = Path(__file__).resolve().parents[1] / "release"
    sys.path.insert(0, str(release_dir))
    try:
        import start as release_start
    except ImportError:
        return False
    finally:
        sys.path.pop(0)
    try:
        match = release_start.BRANCH_PATTERN.fullmatch(head_ref)
        if not match:
            return False
        branch, title = release_start.release_identity(match["task"], match["tag"])
        if branch != head_ref:
            return False
        base_commit = release_start.git(Path(root), "rev-parse", f"{base}^{{commit}}")
        head_commit = release_start.git(Path(root), "rev-parse", f"{head}^{{commit}}")
        parents = release_start.git(Path(root), "rev-list", "--parents", "-n", "1", head_commit).split()
        if len(parents) != 2 or parents[1] != base_commit:
            return False
        release_start.validate_branch(Path(root), head_commit, base_commit, match["tag"], title)
        return True
    except (OSError, ValueError, UnicodeError):
        return False


def select_hosted_mode(changes, root, base, head, head_ref):
    """Select hosted-only lightweight modes with strict evidence requirements."""
    if release_preparation(changes, root, base, head, head_ref):
        return "release-metadata"
    if head_ref and re.fullmatch(r"task/.*-BUILD-prepare-release-.*", head_ref):
        return "full"
    qualified = tooling_paths()
    additions = tooling_additions()
    if any(change["path"] in qualified for change in changes) and all(
            (change["status"] == "M" or (change["status"] == "A" and change["path"] in additions))
            and (change["path"] in qualified or select_mode([change["path"]]) == "docs")
            and present_regular(root, change["path"]) for change in changes):
        return "tooling"
    return select_mode([change["path"] for change in changes])


def wasm_required(changes, root, base, head, head_ref):
    """Only exact release-only tooling can skip PR WASM; unknowns stay required."""
    mode = select_hosted_mode(changes, root, base, head, head_ref)
    if mode == "release-metadata":
        return False
    release_only = {".github/workflows/release.yml", "tools/release/qualification.py",
                    "tools/release/msvc_debug_consumer.cmake", "tools/package/verify_prepared.cmake",
                    "tools/ci/test_release_qualification.py", "tools/ci/checks.py",
                    "tools/ci/check_contracts.json", "tools/ci/test_checks.py", "tests/bundle_script_test.cmake"}
    if selected_profiles(changes, root) == ["windows-terminal"]:
        return False
    return mode != "tooling" or any(change["path"] not in release_only
                                     and select_mode([change["path"]]) != "docs" for change in changes)



def docs_required(mode, profile, paths):
    """Keep docs mandatory except for focused changes without documentation."""
    return mode != "full" or profile == "full" or any(
        path.startswith("docs/") or select_mode([path]) == "docs" for path in paths)


def parse_changes(diff):
    """Decode --name-status --no-renames -z without losing native path bytes."""
    if not diff:
        return []
    fields = diff.split(b"\0")
    if fields.pop() != b"" or len(fields) % 2:
        raise ValueError("Malformed Git name-status output")
    return [{"status": os.fsdecode(fields[index]), "path": os.fsdecode(fields[index + 1])}
            for index in range(0, len(fields), 2)]


def standalone_qualification(source):
    referenced, uncertainties = set(), []
    for folder in ("src", "include", "tests", "examples", "docs/examples", "tools"):
        for path in (source / folder).rglob("*"):
            if path.suffix not in {".cpp", ".hpp", ".h", ".hh", ".hxx", ".ipp", ".tpp", ".inc"} or not path.is_file():
                continue
            for include in re.finditer(r'^\s*#\s*include\s+([^\n]+)', path.read_text(encoding="utf-8-sig"), re.MULTILINE):
                literal = re.match(r'[<"]([^>"]+)[>"]', include[1].strip())
                if literal is None:
                    uncertainties.append(f"Macro include prevents standalone-source qualification: {path}")
                    continue
                include_name = literal[1].replace("\\", "/")
                name = include_name.rsplit("/", 1)[-1]
                if name.endswith(".cpp"):
                    # A quoted, explicitly relative include resolves from this
                    # file first. Ambiguous forms retain the basename fallback.
                    if include[1].strip().startswith('"') and include_name.startswith(("./", "../")):
                        target = (path.parent / include_name).resolve()
                        try:
                            relative = target.relative_to(source.resolve())
                        except ValueError:
                            relative = None
                        if relative is not None and target.is_file():
                            referenced.add(relative.as_posix().casefold())
                            continue
                    referenced.add(name.casefold())
    return referenced, uncertainties


def source_is_included(path, referenced):
    """Match exact resolved includes and conservative unresolved basenames."""
    return path.casefold() in referenced or PurePosixPath(path).name.casefold() in referenced


def selected_profiles(changes, root):
    """Return exact qualified scopes, or an empty list for the full fallback."""
    profiles = {**hosted_profiles(), **leaf_profiles()}
    paths = [change["path"] for change in changes]
    if not changes or select_mode(paths) == "docs":
        return []
    selected = []
    for change in changes:
        path = change["path"]
        if change["status"] != "M" or not present_regular(root, path):
            return []
        matches = [name for name, profile in profiles.items() if path in profile["paths"]]
        if len(matches) > 1:
            matches = [name for name in matches if name.startswith("leaf-")]
        if len(matches) > 1:
            return []
        if matches:
            if matches[0] not in selected:
                selected.append(matches[0])
        elif select_mode([path]) != "docs":
            return []
    # A platform-only profile cannot be combined with portable scopes.
    if "windows-terminal" in selected and len(selected) != 1:
        return []
    referenced, uncertainties = standalone_qualification(Path(root))
    if uncertainties or any(source_is_included(path, referenced)
                            for name in selected for path in profiles[name]["paths"]):
        return []
    return sorted(selected)


def select_native_profile(changes, root):
    """Keep the existing single-profile API while reporting unions as related."""
    selected = selected_profiles(changes, root)
    if len(selected) == 1 and selected[0] in hosted_profiles():
        return selected[0]
    return "related" if selected else "full"


def profile_outputs(name, related_profiles=None):
    """Return workflow values from the explicit registry."""
    profiles = {**hosted_profiles(), **leaf_profiles()}
    if name in {"full", "none"}:
        return {"native_profile": name, "targets": [], "tests": [], "ctest_regex": ""}
    if name == "related":
        selected = related_profiles
        if (not isinstance(selected, list) or not selected or any(not isinstance(item, str) or item not in profiles for item in selected)
                or selected != sorted(set(selected))):
            raise ValueError("Invalid related profile set")
    elif name in hosted_profiles():
        selected = [name]
    else:
        raise ValueError("Unrecognized native profile")
    tests = list(dict.fromkeys(test for item in selected for test in profiles[item]["test_targets"]))
    targets = list(dict.fromkeys(target for item in selected for target in
                   [*profiles[item]["required_targets"], *profiles[item]["test_targets"].values()]))
    return {"native_profile": name, "targets": targets, "tests": tests,
            "ctest_regex": "^(" + "|".join(re.escape(test) for test in tests) + ")$"}


def native_matrix(profile):
    """Select Windows only for the exact platform profile; otherwise retain both."""
    windows = {"os": "windows-2022", "preset": "windows-msvc-debug",
               "minimal_consumer_debug_info": "OFF", "embedded_consumer_debug_info": "ON"}
    linux = {"os": "ubuntu-24.04", "preset": "linux-gcc-debug",
             "minimal_consumer_debug_info": "ON", "embedded_consumer_debug_info": "OFF"}
    return {"include": [windows] if profile == "windows-terminal" else [windows, linux]}


def validate_results(needs):
    """Fail closed when selection or any selected check did not succeed."""
    changes = needs.get("changes", {})
    mode = changes.get("outputs", {}).get("mode")
    if changes.get("result") != "success" or mode not in {"docs", "full", "tooling", "release-metadata"}:
        raise ValueError("Check selection failed or returned an invalid mode")
    outputs = changes.get("outputs", {})
    profile = outputs.get("native_profile")
    if mode == "full":
        if not isinstance(profile, str) or profile not in {"full", "related", *hosted_profiles()}:
            raise ValueError("Check selection returned a missing or invalid native profile")
        if profile in {"windows-terminal", "loading-gallery", "progress-effect-gallery"}:
            expected = profile_outputs(profile)
            for key in ("targets", "tests"):
                if json.loads(outputs.get(key, "null")) != expected[key]:
                    raise ValueError("Focused profile outputs do not match registry")
            if (outputs.get("ctest_regex") != expected["ctest_regex"]
                    or json.loads(outputs.get("related_profiles", "null")) != [profile]
                    or json.loads(outputs.get("native_matrix", "null")) != native_matrix(profile)):
                raise ValueError("Focused profile matrix or scope is invalid")
        if profile == "related":
            try:
                selected = json.loads(outputs["related_profiles"])
                expected = profile_outputs("related", selected)
                if (json.loads(outputs["targets"]) != expected["targets"]
                        or json.loads(outputs["tests"]) != expected["tests"]
                        or outputs["ctest_regex"] != expected["ctest_regex"]):
                    raise ValueError("Related profile outputs do not match registry")
            except (KeyError, TypeError, json.JSONDecodeError) as error:
                raise ValueError("Missing or invalid related profile outputs") from error
    elif mode in {"tooling", "release-metadata"} and profile != "none":
        raise ValueError("Lightweight selection requires native_profile none")
    docs_required = outputs.get("docs_required", "true")
    if not isinstance(docs_required, str) or docs_required not in {"true", "false"}:
        raise ValueError("Invalid docs_required output")
    if docs_required == "false" and (mode != "full" or profile == "full"):
        raise ValueError("Only focused full-mode checks can skip documentation")
    for job in ("docs", "naming", "smoke"):
        required = ((job == "docs" and docs_required == "true")
                    or (mode == "full" and job == "smoke")
                    or (mode == "full" and job == "naming" and profile != "windows-terminal"))
        result = needs.get(job, {}).get("result")
        if result != "success" and (required or result != "skipped"):
            raise ValueError(f"Invalid result for {job}: {result!r}")



def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    select = commands.add_parser("select", help="Choose hosted checks from the complete base...head Git diff", description="Selects docs, full, tooling, or strictly validated release-metadata. Reads Git and file status. Prints mode/native_profile, related_profiles/targets/tests JSON arrays, docs_required and anchored ctest_regex; appends outputs/summary to GITHUB_OUTPUT/GITHUB_STEP_SUMMARY when set. Exit 0 on success, nonzero on Git or output failure.")
    select.add_argument("--base", required=True, help="Existing base Git revision; compare using its merge base with head")
    select.add_argument("--head", required=True, help="Existing candidate Git revision")
    select.add_argument("--head-ref", default=os.environ.get("GITHUB_HEAD_REF", ""), help="PR head branch (default: GITHUB_HEAD_REF, otherwise empty)")
    commands.add_parser("gate", help="Validate CI_NEEDS JSON from completed jobs", description="Requires CI_NEEDS containing jobs/results JSON; full mode also requires a qualified native_profile output. Tooling and release-metadata additionally run offline release metadata, publish, and start fixtures. Tooling also requires CMake and Ninja for compiler-free bundle contracts in temporary storage. Exit 0 only when all selected checks succeeded; failures return nonzero.")
    args = parser.parse_args()
    if args.command == "gate":
        needs = json.loads(os.environ["CI_NEEDS"])
        validate_results(needs)
        mode = needs["changes"]["outputs"]["mode"]
        if mode in {"tooling", "release-metadata"}:
            root = Path(__file__).resolve().parents[2]
            for name in ("release_metadata.py", "release_publish.py", "release_start.py"):
                subprocess.run([sys.executable, str(root / "tests" / name)], check=True)
        if mode == "tooling":
            with tempfile.TemporaryDirectory(prefix="portals-bundle-check-") as temporary:
                subprocess.run(["cmake", f"-DSOURCE_DIR={root.as_posix()}", f"-DBINARY_DIR={Path(temporary).as_posix()}",
                                "-P", str(root / "tests/bundle_script_test.cmake")], check=True,
                               env={**os.environ, "TMPDIR": temporary, "CMAKE_GENERATOR": "Ninja"})
        print("All selected checks succeeded")
        return

    # Disabling rename detection exposes both old and new paths. NUL separators
    # preserve spaces, newlines and non-ASCII names without quoting ambiguities.
    diff = subprocess.check_output([
        "git", "diff", "--name-status", "--no-renames", "-z",
        f"{args.base}...{args.head}", "--"])
    changes = parse_changes(diff)
    paths = [change["path"] for change in changes]
    mode = select_hosted_mode(changes, Path.cwd(), args.base, args.head, args.head_ref)
    selected = selected_profiles(changes, Path.cwd())
    name = "none" if mode in {"tooling", "release-metadata"} else select_native_profile(changes, Path.cwd())
    native = profile_outputs(name, selected if name == "related" else None)
    if mode == "docs":
        reason = "Every changed path is recognized documentation"
    elif mode == "tooling":
        reason = "Only modified, present, explicitly allowlisted CI tooling files changed"
    elif mode == "release-metadata":
        reason = "Exact official single-commit release preparation validated"
    elif native["native_profile"] in {"related", *hosted_profiles()}:
        reason = f"Only modified, present {native['native_profile']} and recognized documentation files changed"
    else:
        reason = "Unqualified paths, statuses, missing files, or an empty diff require all native checks"
    selection = {"mode": mode, "reason": reason, "paths": paths, **native,
                 "wasm_required": wasm_required(changes, Path.cwd(), args.base, args.head, args.head_ref),
                 "related_profiles": selected if name not in {"full", "none"} else [],
                 "docs_required": docs_required(mode, name, paths),
                 "native_matrix": native_matrix(name)}
    print(json.dumps(selection))
    if os.environ.get("GITHUB_OUTPUT"):
        with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as output:
            for key in ("mode", "native_profile", "targets", "tests", "ctest_regex", "wasm_required", "related_profiles", "docs_required", "native_matrix"):
                value = selection[key]
                if isinstance(value, (list, dict)):
                    value = json.dumps(value, separators=(",", ":"))
                elif type(value) is bool:
                    value = str(value).lower()
                output.write(f"{key}={value}\n")
    if os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
            summary.write(f"## Selected checks: {mode}\n\n{reason}.\n\nNative profile: {selection['native_profile']}.\n\nChanged paths: {len(paths)}.\n")


if __name__ == "__main__":
    main()
