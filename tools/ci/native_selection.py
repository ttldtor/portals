"""Verify native CI profiles against configured CMake and CTest evidence.

ci.yml calls verify_selection (focused) or verify_registry (full) after configure
and again after build. The first call validates registrations and source owners;
the second also requires real executable commands to match target artifacts.
Success returns a receipt; missing/inconsistent evidence raises an exception and
stops CI. These internal helpers do not compile or execute tests.
"""

import json
import re
from pathlib import Path

from tools.ci.checks import hosted_profiles, leaf_profiles


def _read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def _identity(root, value):
    path = Path(value)
    return (path if path.is_absolute() else root / path).resolve()


def _configured_targets(build, source):
    reply = build / ".cmake/api/v1/reply"
    indexes = sorted(reply.glob("index-*.json"))
    if not indexes:
        raise ValueError("CMake File API reply missing")
    index = _read(indexes[-1])
    models = [item for item in index["objects"] if item["kind"] == "codemodel" and item["version"]["major"] == 2]
    if len(models) != 1:
        raise ValueError("Expected one codemodel-v2")
    model = _read(reply / models[0]["jsonFile"])
    if _identity(build, model["paths"]["build"]) != build or _identity(source, model["paths"]["source"]) != source:
        raise ValueError("CMake source/build identity mismatch")
    if len(model["configurations"]) != 1:
        raise ValueError("Expected a single-config CI build")
    targets, identities, owners = {}, {}, {}
    for item in model["configurations"][0]["targets"]:
        target = _read(reply / item["jsonFile"])
        if target["name"] in targets or target["id"] in identities:
            raise ValueError("Duplicate CMake target")
        targets[target["name"]] = target
        identities[target["id"]] = target["name"]
        for entry in target.get("sources", []):
            owners.setdefault(_identity(source, entry["path"]), set()).add(target["name"])
    return targets, identities, owners


def _closure(requested, targets, identities):
    if not requested <= targets.keys():
        raise ValueError("Selected CMake target missing")
    closure = set(requested)
    pending = list(closure)
    while pending:
        for dependency in targets[pending.pop()].get("dependencies", []):
            name = identities[dependency["id"]]
            if name not in closure:
                closure.add(name)
                pending.append(name)
    return closure


def _referenced_cpp(source):
    referenced = set()
    for folder in ("src", "include", "tests", "examples", "docs/examples", "tools"):
        for path in (source / folder).rglob("*"):
            if path.suffix not in {".cpp", ".hpp", ".h", ".hh", ".hxx", ".ipp", ".tpp", ".inc"} or not path.is_file():
                continue
            for include in re.finditer(r'^\s*#\s*include\s+([^\n]+)', path.read_text(encoding="utf-8-sig"), re.MULTILINE):
                literal = re.match(r'[<"]([^>"]+)[>"]', include[1].strip())
                if literal is None:
                    raise ValueError(f"Macro include prevents standalone-source qualification: {path}")
                name = literal[1].replace("\\", "/").rsplit("/", 1)[-1]
                if name.endswith(".cpp"):
                    referenced.add(name.casefold())
    return referenced


def verify_selection(build_dir, selection, inventory, source_dir, registry=None, require_executables=True, _configured=None, _referenced=None):
    """Require exact whole-suite plans with matching executable/source ownership."""
    build, source = Path(build_dir).resolve(), Path(source_dir).resolve()
    registry = {**hosted_profiles(), **leaf_profiles()} if registry is None else registry
    names = selection["related_profiles"]
    if not names or len(set(names)) != len(names) or any(name not in registry for name in names):
        raise ValueError("Invalid related profiles")
    profiles = [registry[name] for name in names]
    referenced = _referenced_cpp(source) if _referenced is None else _referenced
    declared = {}
    for profile in profiles:
        for name, target in profile["test_targets"].items():
            if name in declared and declared[name] != target:
                raise ValueError("Conflicting CTest targets")
            declared[name] = target
    requested = {target for profile in profiles for target in profile["required_targets"]} | set(declared.values())
    if set(selection["targets"]) != requested or set(selection["tests"]) != set(declared):
        raise ValueError("Selected targets/tests differ from the profile union")
    targets, identities, owners = _configured or _configured_targets(build, source)
    _closure(requested, targets, identities)
    registered = {test["name"]: test for test in inventory["tests"]}
    if len(registered) != len(inventory["tests"]) or not set(declared) <= registered.keys():
        raise ValueError("Selected CTest registration missing or duplicated")
    for name, target_name in declared.items():
        target = targets[target_name]
        if target["type"] != "EXECUTABLE":
            raise ValueError(f"CTest target is not an executable: {name}")
        command = registered[name].get("command", [])
        if command or require_executables:
            artifacts = {_identity(build, entry["path"]) for entry in target.get("artifacts", [])}
            if not command or _identity(build, command[0]) not in artifacts:
                raise ValueError(f"CTest executable does not match target: {name}")
        properties = {entry["name"]: entry["value"] for entry in registered[name].get("properties", [])}
        if set(properties.get("DEPENDS", [])) - declared.keys() or properties.get("FIXTURES_REQUIRED"):
            raise ValueError(f"Focused CTest has an undeclared dependency/fixture: {name}")
    # Check each profile independently: a union must not conceal an incomplete
    # source-to-target mapping in one of its constituent profiles.
    for profile in profiles:
        scope = set(profile["required_targets"]) | set(profile["test_targets"].values())
        closure = _closure(scope, targets, identities)
        for path in profile["paths"]:
            if Path(path).name.casefold() in referenced:
                raise ValueError(f"Source is included by another translation unit: {path}")
            source_owners = owners.get(_identity(source, path), set())
            if not source_owners or not source_owners <= closure:
                raise ValueError(f"Source has missing or unselected target owners: {path}")
    return {"profiles": names, "targets": sorted(requested), "tests": sorted(declared),
            "executable_commands_verified": require_executables}


def verify_registry(build_dir, inventory, source_dir, require_executables=True):
    """Audit all profiles, collecting every mismatch from one model read."""
    registry = {**hosted_profiles(), **leaf_profiles()}
    configured = _configured_targets(Path(build_dir).resolve(), Path(source_dir).resolve())
    referenced = _referenced_cpp(Path(source_dir).resolve())
    errors = {}
    for name, profile in registry.items():
        selection = {"related_profiles": [name],
                     "targets": list(set(profile["required_targets"]) | set(profile["test_targets"].values())),
                     "tests": list(profile["test_targets"])}
        try:
            verify_selection(build_dir, selection, inventory, source_dir, registry,
                             require_executables, _configured=configured, _referenced=referenced)
        except (ValueError, KeyError) as error:
            errors[name] = str(error)
    if errors:
        raise ValueError("Invalid configured profiles: " + json.dumps(errors, sort_keys=True))
    return {"profiles_verified": len(registry), "executable_commands_verified": require_executables}
