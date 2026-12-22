# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0
"""Offline fixtures: python tools/ci/test_release_qualification.py."""

import copy
import base64
import hashlib
import json
import re
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "release"))
import qualification

COMMIT = "a" * 40
TAG = "v0.8.0"
REPO = "owner/portals"
RUN = 123


class FakeAPI:
    def __init__(self):
        self.workflow = {"id": 9, "path": qualification.WORKFLOW_PATH}
        self.run = {"id": RUN, "workflow_id": 9, "path": qualification.WORKFLOW_PATH,
                    "repository": {"full_name": REPO}, "head_repository": {"full_name": REPO},
                    "head_sha": COMMIT, "event": "workflow_dispatch", "status": "completed", "conclusion": "failure", "run_attempt": 1}
        self.jobs = [{"name": name, "status": "completed", "conclusion": "success", "run_attempt": 1} for name in sorted(qualification.REQUIRED_JOBS)]
        self.jobs += [{"name": "wasm / selection", "status": "completed", "conclusion": "success", "run_attempt": 1},
                      {"name": "Package gcc14 / Release", "status": "completed", "conclusion": "failure", "run_attempt": 1},
                      {"name": "assemble", "status": "completed", "conclusion": "skipped", "run_attempt": 1}]
        self.artifacts = [{"name": name, "id": index + 1, "expired": False, "workflow_run": {"id": RUN, "head_sha": COMMIT}}
                          for index, name in enumerate(sorted(qualification.ARTIFACTS))]

    def get(self, endpoint, paginated=False):
        if "/workflows/" in endpoint:
            return self.workflow
        if "/jobs?" in endpoint:
            assert paginated
            return [{"jobs": self.jobs[:3]}, {"jobs": self.jobs[3:]}]
        if "/artifacts?" in endpoint:
            assert paginated
            return [{"artifacts": self.artifacts[:2]}, {"artifacts": self.artifacts[2:]}]
        return self.run


def receipt(toolchain, configuration):
    return {"schema_version": 1, "tag": TAG, "commit": COMMIT, "toolchain": toolchain,
            "configuration": configuration, "platform": "windows" if toolchain == "msvc" else "linux",
            "c_compiler": "cl" if toolchain == "msvc" else "gcc-14",
            "cxx_compiler": "cl" if toolchain == "msvc" else "g++-14", "headless": "passed",
            "cxx_flags": "/DWIN32 /EHsc /bigobj" if toolchain == "msvc" else ""}


class QualificationRunTests(unittest.TestCase):
    def setUp(self):
        self.api = FakeAPI()

    def verify(self):
        return qualification.verify_run(self.api, REPO, RUN, COMMIT, TAG)

    def test_allowed_packaging_failure_and_six_artifacts(self):
        result = self.verify()
        self.assertEqual(result["run_conclusion"], "failure")
        self.assertEqual(result["schema"], 2)
        self.assertEqual(set(result["artifacts"]), qualification.ARTIFACTS)
        self.api.jobs = [job for job in self.api.jobs if job["name"] not in {"assemble", "Package gcc14 / Release"}]
        self.api.run["conclusion"] = "success"
        self.assertEqual(self.verify()["run_conclusion"], "success")

    def test_successful_manual_run_can_skip_publish_but_not_qualification(self):
        self.api.run["conclusion"] = "success"
        self.api.jobs = [job for job in self.api.jobs if job["name"] not in {"assemble", "Package gcc14 / Release"}]
        for name in ("Package gcc14 / Release", "Package msvc / Release", "assemble"):
            self.api.jobs.append({"name": name, "status": "completed", "conclusion": "success", "run_attempt": 1})
        self.api.jobs.append({"name": "publish", "status": "completed", "conclusion": "skipped", "run_attempt": 1})
        self.assertEqual(self.verify()["run_conclusion"], "success")
        self.api.jobs = [job for job in self.api.jobs if job["name"] != "Validate msvc / Debug"]
        with self.assertRaises(ValueError):
            self.verify()

    def test_rejects_wrong_identity_repository_event_and_workflow(self):
        mutations = [("head_sha", "b" * 40), ("event", "pull_request"), ("status", "in_progress"),
                     ("conclusion", "cancelled"), ("workflow_id", 10), ("path", "other.yml"),
                     ("repository", {"full_name": "other/portals"}), ("head_repository", {"full_name": "fork/portals"})]
        for field, value in mutations:
            with self.subTest(field=field):
                api = FakeAPI()
                api.run[field] = value
                with self.assertRaises(ValueError):
                    qualification.verify_run(api, REPO, RUN, COMMIT, TAG)
        self.api.workflow["path"] = ".github/workflows/other.yml"
        with self.assertRaises(ValueError):
            self.verify()

    def test_rejects_incomplete_or_failed_matrix_and_unknown_failures(self):
        for name in qualification.REQUIRED_JOBS:
            with self.subTest(name=name):
                api = FakeAPI()
                api.jobs = [job for job in api.jobs if job["name"] != name]
                with self.assertRaises(ValueError):
                    qualification.verify_run(api, REPO, RUN, COMMIT, TAG)
        for job in ({"name": "wasm / selection", "status": "completed", "conclusion": "failure"},
                    {"name": "unknown", "status": "completed", "conclusion": "failure"},
                    {"name": "unknown", "status": "completed", "conclusion": "cancelled"},
                    {"name": "unknown", "status": "completed", "conclusion": "skipped"}):
            api = FakeAPI()
            job["run_attempt"] = 1
            api.jobs = [item for item in api.jobs if item["name"] != job["name"]] + [job]
            with self.assertRaises(ValueError):
                qualification.verify_run(api, REPO, RUN, COMMIT, TAG)
        self.api.jobs.append(copy.deepcopy(self.api.jobs[0]))
        with self.assertRaises(ValueError):
            self.verify()

    def test_rejects_missing_expired_duplicate_or_foreign_artifacts(self):
        for mutation in ("missing", "expired", "duplicate", "foreign", "id"):
            api = FakeAPI()
            if mutation == "missing": api.artifacts.pop()
            if mutation == "expired": api.artifacts[0]["expired"] = True
            if mutation == "duplicate": api.artifacts.append(copy.deepcopy(api.artifacts[0]))
            if mutation == "foreign": api.artifacts[0]["workflow_run"]["id"] = 999
            if mutation == "id": api.artifacts[0]["id"] = api.artifacts[1]["id"]
            with self.subTest(mutation=mutation), self.assertRaises(ValueError):
                qualification.verify_run(api, REPO, RUN, COMMIT, TAG)

    def test_rejects_false_success_and_unexplained_failure(self):
        self.api.run["conclusion"] = "success"
        with self.assertRaises(ValueError): self.verify()
        self.api.run["conclusion"] = "failure"
        self.api.jobs = [job for job in self.api.jobs if not job["name"].startswith("Package ")]
        with self.assertRaises(ValueError): self.verify()

    def test_receipts_without_sdk_binaries_cannot_recover(self):
        self.api.artifacts = [a for a in self.api.artifacts if a["name"].startswith("validation-")]
        self.assertEqual(len(self.api.artifacts), 4)
        with self.assertRaisesRegex(ValueError, "artifact matrix"):
            self.verify()

    def test_release_bundle_failure_cannot_be_reused_as_validation(self):
        selected = next(job for job in self.api.jobs if job["name"] == "Validate msvc / Release")
        selected["conclusion"] = "failure"
        with self.assertRaises(ValueError):
            self.verify()

    def test_pins_attempt_and_detects_concurrent_rerun(self):
        class ChangingAPI(FakeAPI):
            def __init__(self):
                super().__init__()
                self.run_reads = 0

            def get(self, endpoint, paginated=False):
                if endpoint.endswith(f"/runs/{RUN}"):
                    self.run_reads += 1
                    value = copy.deepcopy(self.run)
                    if self.run_reads == 2:
                        value["run_attempt"] = 2
                    return value
                if "/jobs?" in endpoint:
                    assert f"/attempts/1/jobs?" in endpoint
                return super().get(endpoint, paginated)
        with self.assertRaisesRegex(ValueError, "metadata changed"):
            qualification.verify_run(ChangingAPI(), REPO, RUN, COMMIT, TAG)
        self.api.jobs[0]["run_attempt"] = 2
        with self.assertRaises(ValueError): self.verify()


class ReceiptTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        for name, (toolchain, configuration) in qualification.RECEIPTS.items():
            (self.root / name).write_text(json.dumps(receipt(toolchain, configuration)), encoding="utf-8-sig")

    def test_bom_receipts_and_empty_gnu_flags(self):
        self.assertEqual(len(qualification.verify_receipts(self.root, COMMIT, TAG)["receipts"]), 4)

    def test_rejects_wrong_fields_flags_and_extra_files(self):
        path = self.root / "msvc-Debug.json"
        for key, value in (("commit", "b" * 40), ("tag", "v0.8.1"), ("schema_version", True),
                           ("platform", "linux"), ("configuration", "Release"), ("toolchain", "gcc14"),
                           ("c_compiler", "gcc-14"), ("cxx_compiler", "clang"), ("headless", "failed"),
                           ("cxx_flags", "/bigobj"), ("cxx_flags", "/EHsc")):
            value_map = receipt("msvc", "Debug")
            value_map[key] = value
            path.write_text(json.dumps(value_map), encoding="utf-8")
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                qualification.verify_receipts(self.root, COMMIT, TAG)
        path.write_text(json.dumps(receipt("msvc", "Debug")), encoding="utf-8")
        (self.root / "extra.txt").write_text("extra")
        with self.assertRaises(ValueError): qualification.verify_receipts(self.root, COMMIT, TAG)

    def test_missing_and_duplicate_json_key(self):
        path = self.root / "msvc-Debug.json"
        path.write_text('{"schema_version":1,"schema_version":1}', encoding="utf-8")
        with self.assertRaises(ValueError): qualification.verify_receipts(self.root, COMMIT, TAG)
        path.unlink()
        with self.assertRaises(ValueError): qualification.verify_receipts(self.root, COMMIT, TAG)

    def test_symbolic_link_rejected(self):
        path = self.root / "msvc-Debug.json"
        target = self.root.parent / (self.root.name + "-target.json")
        target.write_text(path.read_text(encoding="utf-8-sig"), encoding="utf-8")
        self.addCleanup(target.unlink, missing_ok=True)
        path.unlink()
        try:
            path.symlink_to(target)
        except OSError:
            self.skipTest("symbolic links unavailable")
        with self.assertRaises(ValueError): qualification.verify_receipts(self.root, COMMIT, TAG)


class CLITests(unittest.TestCase):
    def test_help_requires_no_inputs_or_network(self):
        for arguments in (["--help"], ["verify-run", "--help"], ["verify-receipts", "--help"],
                          ["verify-debug-repair", "--help"], ["compose-debug-receipts", "--help"], ["record-debug-repair", "--help"]):
            with self.subTest(arguments=arguments), patch.object(qualification.subprocess, "run") as invoke:
                with self.assertRaises(SystemExit) as result:
                    qualification.main(arguments)
                self.assertEqual(result.exception.code, 0)
                invoke.assert_not_called()

    def test_invalid_identity_does_not_call_api(self):
        api = FakeAPI()
        for commit, tag in (("f" * 39, TAG), (COMMIT.upper(), TAG), (COMMIT, "v01.2.3")):
            with self.subTest(commit=commit, tag=tag), self.assertRaises(ValueError):
                qualification.verify_run(api, REPO, RUN, commit, tag)




class SingleBuildWorkflowTests(unittest.TestCase):
    def test_release_payload_is_produced_by_validation_and_never_rebuilt_by_package(self):
        workflow = (Path(__file__).resolve().parents[2] / ".github/workflows/release.yml").read_text()
        validation = workflow.split("  validation:\n", 1)[1].split("  package:\n", 1)[0]
        package = workflow.split("  package:\n", 1)[1].split("  assemble:\n", 1)[0]
        self.assertLess(validation.index("Run the full headless suite"), validation.index("Seal the tested Release outputs"))
        self.assertLess(validation.index("Seal the tested Release outputs"), validation.index("Prepare the tested Release archive"))
        self.assertIn("-DVALIDATED_BUILD_DIR=$env:RUNNER_TEMP/validation-build", validation)
        self.assertIn("--target portals_docs", validation)
        self.assertIn("name: prepared-sdk-${{ matrix.toolchain }}-Release", validation)
        self.assertNotIn("bundle.cmake", package)
        self.assertNotIn("cmake --build", package)
        self.assertIn("qualification_sdk_artifact_ids)[matrix.toolchain]", package)
        self.assertIn("Package source, documentation and the checked platform manifest", package)
        self.assertIn("full_matrix: true", workflow)


REPAIR_RUN = 124
REPAIR_TOOLING = "b" * 40
PACKAGE_TOOLING = "c" * 40
PROFILE = hashlib.sha256(b"reviewed policy").hexdigest()


class PairAPI:
    def __init__(self):
        original = FakeAPI()
        self.workflow = original.workflow
        self.runs = {RUN: copy.deepcopy(original.run), REPAIR_RUN: copy.deepcopy(original.run)}
        self.runs[REPAIR_RUN].update(id=REPAIR_RUN, head_sha=REPAIR_TOOLING, head_branch="main", conclusion="success")
        original_jobs = [dict(job, conclusion="failure" if job["name"] == qualification.REPAIR_JOB else "success")
                         for job in original.jobs if job["name"] in qualification.REQUIRED_JOBS or job["name"] == "wasm / selection"]
        skipped = [{"name": name, "status": "completed", "conclusion": "skipped", "run_attempt": 1}
                   for name in (qualification.PACKAGE_MATRIX_PLACEHOLDER, "assemble", "publish")]
        repair_jobs = [{"name": name, "status": "completed", "conclusion": "success", "run_attempt": 1}
                       for name in ("prepare", qualification.REPAIR_JOB)]
        repair_jobs += skipped + [{"name": name, "status": "completed", "conclusion": "skipped", "run_attempt": 1}
                                  for name in ("naming", "wasm")]
        self.jobs = {RUN: [dict(job, id=index + 10) for index, job in enumerate(original_jobs + skipped)],
                     REPAIR_RUN: [dict(job, id=index + 100) for index, job in enumerate(repair_jobs)]}
        self.artifacts = {RUN: [dict(a, size_in_bytes=100) for a in original.artifacts if a["name"] != qualification.REPAIR_ARTIFACT],
                          REPAIR_RUN: [{"name": qualification.REPAIR_ARTIFACT, "id": 900, "expired": False,
                                        "size_in_bytes": 100, "workflow_run": {"id": REPAIR_RUN, "head_sha": REPAIR_TOOLING}}]}

    def get(self, endpoint, paginated=False):
        if "/workflows/" in endpoint:
            return self.workflow
        if "/commits/" in endpoint:
            return {"sha": COMMIT}
        if "/compare/" in endpoint:
            return {"status": "ahead"}
        if "/contents/" in endpoint:
            return {"encoding": "base64", "content": base64.b64encode(b"reviewed policy").decode()}
        selected = REPAIR_RUN if f"/runs/{REPAIR_RUN}" in endpoint else RUN
        if "/jobs?" in endpoint:
            assert paginated and "/attempts/1/jobs?" in endpoint
            return [{"jobs": self.jobs[selected]}]
        if "/artifacts?" in endpoint:
            assert paginated
            return [{"artifacts": self.artifacts[selected]}]
        return copy.deepcopy(self.runs[selected])


class DebugRepairTests(unittest.TestCase):
    def verify(self, api=None):
        return qualification.verify_debug_repair(api or PairAPI(), REPO, RUN, REPAIR_RUN, COMMIT, TAG,
                                                  REPAIR_TOOLING, PACKAGE_TOOLING, PROFILE)

    def test_exact_origins_and_original_schema2_still_rejects_native_failure(self):
        api = PairAPI()
        proof = self.verify(api)
        self.assertEqual(proof["schema"], 3)
        self.assertEqual(set(proof["artifacts"]), qualification.ARTIFACTS)
        for name, origin in proof["artifacts"].items():
            self.assertEqual(origin["source_commit"], COMMIT)
            self.assertEqual(origin["run_id"], REPAIR_RUN if name == qualification.REPAIR_ARTIFACT else RUN)
            self.assertEqual(origin["workflow_sha"], REPAIR_TOOLING if name == qualification.REPAIR_ARTIFACT else COMMIT)
        with self.assertRaises(ValueError):
            qualification.verify_run(api, REPO, RUN, COMMIT, TAG)

    def test_rejects_incomplete_foreign_attempt_and_workflow(self):
        for run in (RUN, REPAIR_RUN):
            for key, value in (("status", "in_progress"), ("conclusion", "cancelled"), ("run_attempt", 2),
                               ("head_sha", "e" * 40), ("path", "other.yml"), ("event", "pull_request"),
                               ("head_repository", {"full_name": "fork/repo"})):
                api = PairAPI(); api.runs[run][key] = value
                with self.subTest(run=run, key=key), self.assertRaises(ValueError): self.verify(api)
        api = PairAPI(); api.runs[REPAIR_RUN]["head_branch"] = "unreviewed"
        with self.assertRaises(ValueError): self.verify(api)

    def test_rejects_missing_failed_or_extra_jobs(self):
        for run in (RUN, REPAIR_RUN):
            for index in range(len(PairAPI().jobs[run])):
                api = PairAPI(); api.jobs[run][index]["conclusion"] = "cancelled"
                with self.subTest(run=run, index=index), self.assertRaises(ValueError): self.verify(api)
        api = PairAPI(); api.jobs[RUN] = [j for j in api.jobs[RUN] if j["name"] != "Validate gcc14 / Debug"]
        with self.assertRaises(ValueError): self.verify(api)
        api = PairAPI(); api.jobs[RUN].append(dict(api.jobs[RUN][0], name="unknown", id=500))
        with self.assertRaises(ValueError): self.verify(api)

    def test_exact_unexpanded_package_job_from_original_and_repair_runs(self):
        # This is the actual official skipped-job display shape, not a wildcard.
        placeholder = "Package ${{ matrix.toolchain }} / ${{ matrix.configuration }}"
        self.assertEqual(qualification.PACKAGE_MATRIX_PLACEHOLDER, placeholder)
        self.verify(PairAPI())
        for run in (RUN, REPAIR_RUN):
            for conclusion in ("success", "failure", "cancelled"):
                api = PairAPI()
                selected = next(job for job in api.jobs[run] if job["name"] == placeholder)
                selected["conclusion"] = conclusion
                with self.subTest(run=run, conclusion=conclusion), self.assertRaises(ValueError): self.verify(api)
            for name in ("package", "Package msvc / Release", "Package gcc14 / Release"):
                api = PairAPI()
                selected = next(job for job in api.jobs[run] if job["name"] == placeholder)
                api.jobs[run].append(dict(selected, id=9000, name=name))
                with self.subTest(run=run, coexist=name), self.assertRaisesRegex(ValueError, "ambiguous dependent"):
                    self.verify(api)
            api = PairAPI()
            next(job for job in api.jobs[run] if job["name"] == placeholder)["name"] = "package"
            self.verify(api)
            api = PairAPI()
            selected = next(job for job in api.jobs[run] if job["name"] == placeholder)
            api.jobs[run] = [job for job in api.jobs[run] if job["name"] != placeholder]
            api.jobs[run] += [dict(selected, id=9000 + index, name=name)
                              for index, name in enumerate(sorted(qualification.PACKAGE_JOBS))]
            self.verify(api)
            for name in ("Package anything / Release", "Package ${{ matrix.other }} / ${{ matrix.configuration }}"):
                api = PairAPI()
                next(job for job in api.jobs[run] if job["name"] == placeholder)["name"] = name
                with self.subTest(run=run, unknown=name), self.assertRaises(ValueError): self.verify(api)

    def test_rejects_missing_expired_empty_duplicate_and_foreign_artifacts(self):
        for run in (RUN, REPAIR_RUN):
            for change in ("missing", "expired", "empty", "duplicate", "foreign", "overlap"):
                api = PairAPI(); artifacts = api.artifacts[run]
                if change == "missing": artifacts.pop()
                if change == "expired": artifacts[0]["expired"] = True
                if change == "empty": artifacts[0]["size_in_bytes"] = 0
                if change == "duplicate": artifacts.append(copy.deepcopy(artifacts[0]))
                if change == "foreign": artifacts[0]["workflow_run"]["head_sha"] = "e" * 40
                if change == "overlap": artifacts[0]["id"] = api.artifacts[REPAIR_RUN if run == RUN else RUN][0]["id"]
                with self.subTest(run=run, change=change), self.assertRaises(ValueError): self.verify(api)

    def test_pair_rechecks_original_after_repair_verification_and_tag(self):
        class ChangingAPI(PairAPI):
            def __init__(self):
                super().__init__(); self.original_reads = 0

            def get(self, endpoint, paginated=False):
                value = super().get(endpoint, paginated)
                if endpoint.endswith(f"/runs/{RUN}"):
                    self.original_reads += 1
                    if self.original_reads >= 3:
                        value["run_attempt"] = 2
                return value
        with self.assertRaisesRegex(ValueError, "metadata changed"):
            self.verify(ChangingAPI())
        for endpoint, replacement in (("/commits/", {"sha": REPAIR_TOOLING}),
                                       ("/compare/", {"status": "diverged"}),
                                       ("/contents/", {"encoding": "base64", "content": "d3Jvbmc="})):
            api = PairAPI(); original_get = api.get
            def changed(path, paginated=False):
                return replacement if endpoint in path else original_get(path, paginated)
            with self.subTest(endpoint=endpoint), patch.object(api, "get", side_effect=changed), self.assertRaises(ValueError):
                self.verify(api)

    def test_composed_receipts_keep_original_bytes_and_bind_repair_results(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary); original = root / "original"; repair = root / "repair"
            original.mkdir(); repair.mkdir()
            proof = self.verify(); (root / "proof.json").write_text(json.dumps(proof))
            for name, (toolchain, configuration) in qualification.RECEIPTS.items():
                target = repair if name == "msvc-Debug.json" else original
                (target / name).write_text(json.dumps(receipt(toolchain, configuration)), encoding="utf-8-sig")
            (repair / "ctest-inventory.json").write_text(json.dumps({"tests": [{"name": "fixture"}, {"name": "portals.package-install"}]}))
            (repair / "ctest-results.xml").write_text('<testsuite><testcase name="fixture"/><testcase name="portals.package-install"/></testsuite>')
            envelope = {"schema": 1, "kind": "msvc-debug-repair-origin", "repository": REPO, "source_commit": COMMIT,
                        "tag": TAG, "run_id": REPAIR_RUN, "run_attempt": 1, "workflow_path": qualification.WORKFLOW_PATH,
                        "workflow_ref": f"{REPO}/{qualification.WORKFLOW_PATH}@refs/heads/main", "workflow_sha": REPAIR_TOOLING,
                        "profile_sha256": PROFILE, "full_headless_tests": 2, "consumer_cache_sha256": ["e" * 64],
                        "files": {name: qualification.sha256(repair / name) for name in ("msvc-Debug.json", "ctest-inventory.json", "ctest-results.xml")}}
            origin = repair / "msvc-Debug-origin.json"; origin.write_text(json.dumps(envelope))
            output = root / "composed"
            result = qualification.compose_debug_receipts(root / "proof.json", original, repair, output, COMMIT, TAG)
            self.assertEqual(result["schema"], 3)
            for name in qualification.RECEIPTS:
                self.assertEqual((output / name).read_bytes(), ((repair if name == "msvc-Debug.json" else original) / name).read_bytes())
            with self.assertRaisesRegex(ValueError, "must be new"):
                qualification.compose_debug_receipts(root / "proof.json", original, repair, output, COMMIT, TAG)
            for key, value in (("workflow_sha", COMMIT), ("run_id", RUN), ("profile_sha256", "e" * 64)):
                wrong = dict(envelope, **{key: value}); origin.write_text(json.dumps(wrong))
                with self.subTest(key=key), self.assertRaises(ValueError):
                    qualification.compose_debug_receipts(root / "proof.json", original, repair, root / "bad", COMMIT, TAG)
            origin.write_text(json.dumps(envelope))
            (repair / "ctest-results.xml").write_text('<testsuite><testcase name="fixture"/></testsuite>')
            with self.assertRaisesRegex(ValueError, "complete configured"):
                qualification.compose_debug_receipts(root / "proof.json", original, repair, root / "partial", COMMIT, TAG)


class RepairAdmissionTests(unittest.TestCase):
    def mode(self, **overrides):
        values = dict(repair_only=False, publish=False, original_run="", repair_run="", repair_tooling="",
                      packaging_tooling="", profile_hash="", workflow_sha=REPAIR_TOOLING, branch="main",
                      event="workflow_dispatch", attempt="1")
        values.update(overrides)
        return qualification.release_mode(**values)

    def test_explicit_modes_and_unchanged_four_profiles(self):
        self.assertEqual(self.mode(), "fresh")
        self.assertEqual(self.mode(original_run=str(RUN)), "full")
        repair = dict(repair_only=True, repair_tooling=REPAIR_TOOLING, profile_hash=PROFILE)
        self.assertEqual(self.mode(**repair), "repair-only")
        self.assertEqual(self.mode(original_run=str(RUN), repair_run=str(REPAIR_RUN), repair_tooling=REPAIR_TOOLING,
                                   packaging_tooling=REPAIR_TOOLING, profile_hash=PROFILE), "paired")
        profiles = qualification.validation_matrix("fresh")["include"]
        self.assertEqual({(p["toolchain"], p["configuration"]) for p in profiles},
                         {(t, c) for t in ("msvc", "gcc14") for c in ("Debug", "Release")})
        self.assertEqual(qualification.validation_matrix("repair-only")["include"], [profiles[0]])
        self.assertEqual((profiles[0]["toolchain"], profiles[0]["configuration"], profiles[0]["msvc_runtime"]),
                         ("msvc", "Debug", "MultiThreadedDebug"))

    def test_repair_only_rejects_mixed_inputs_unreviewed_workflow_and_publication(self):
        repair = dict(repair_only=True, repair_tooling=REPAIR_TOOLING, profile_hash=PROFILE)
        for key, value in (("publish", True), ("original_run", str(RUN)), ("repair_run", str(REPAIR_RUN)),
                           ("packaging_tooling", PACKAGE_TOOLING), ("repair_tooling", COMMIT),
                           ("profile_hash", "bad"), ("branch", "feature/unreviewed"), ("event", "pull_request"), ("attempt", "2")):
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.mode(**(repair | {key: value}))
        for field in ("repair_tooling", "packaging_tooling", "profile_hash"):
            with self.subTest(field=field), self.assertRaises(ValueError): self.mode(**{field: PROFILE})

    def test_full_debug_test_evidence_rejects_subsets_and_failed_or_skipped_cases(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary); inventory = root / "inventory.json"; junit = root / "junit.xml"
            inventory.write_text(json.dumps({"tests": [{"name": name} for name in ("fixture", "portals.package-install", "portals.line-edit.native")]}))
            valid = '<testsuite><testcase name="fixture"/><testcase name="portals.package-install"/></testsuite>'
            junit.write_text(valid)
            self.assertEqual(qualification.repair_tests(inventory, junit), 2)
            for wrong in ('<testsuite><testcase name="fixture"/></testsuite>',
                          valid.replace('name="fixture"/>', 'name="fixture"><failure/></testcase>'),
                          valid.replace('name="fixture"/>', 'name="fixture"><skipped/></testcase>')):
                junit.write_text(wrong)
                with self.assertRaises(ValueError): qualification.repair_tests(inventory, junit)

    def test_profile_is_the_measured_consumer_only_policy(self):
        source = Path(__file__).resolve().parents[2]
        policy = source / "tools/release/msvc_debug_consumer.cmake"
        measured = "b2a7ad9cc237964362ca7d9eaa3f10cdfa5dc75534dbd7ca79874007f3dbb13e"
        self.assertEqual(hashlib.sha256(qualification.debug_policy_bytes(policy.read_bytes())).hexdigest(), measured)
        with tempfile.TemporaryDirectory() as temporary:
            for project in ("Portals", "UnrelatedProfileControl", "PortalsPackageConsumer"):
                script = Path(temporary) / (project + ".cmake")
                expected = "/DEBUG:FULL /INCREMENTAL:NO" if project == "PortalsPackageConsumer" else "/debug /INCREMENTAL"
                script.write_text('cmake_minimum_required(VERSION 3.24)\n'
                    f'set(CMAKE_PROJECT_NAME "{project}")\n'
                    'set(CMAKE_EXE_LINKER_FLAGS_DEBUG "/debug /INCREMENTAL" CACHE STRING "")\n'
                    'set(CMAKE_CXX_FLAGS_DEBUG "/Zi /Od /RTC1")\n'
                    'set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreadedDebug)\n'
                    f'include("{policy.as_posix()}")\n'
                    f'if(NOT CMAKE_EXE_LINKER_FLAGS_DEBUG STREQUAL "{expected}" OR '
                    'NOT CMAKE_CXX_FLAGS_DEBUG STREQUAL "/Zi /Od /RTC1" OR '
                    'NOT CMAKE_MSVC_RUNTIME_LIBRARY STREQUAL MultiThreadedDebug)\n'
                    'message(FATAL_ERROR "Consumer-only profile contract differs")\nendif()\n', encoding="utf-8")
                result = subprocess.run(["cmake", "-P", str(script)], capture_output=True)
                self.assertEqual(result.returncode, 0, result.stderr.decode(errors="replace"))

    def test_exact_profile_execution_bytes_ignore_checkout_eol_and_never_overwrite(self):
        policy = Path(__file__).resolve().parents[2] / "tools/release/msvc_debug_consumer.cmake"
        measured = "b2a7ad9cc237964362ca7d9eaa3f10cdfa5dc75534dbd7ca79874007f3dbb13e"
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary) / "tooling"
            destination = source / "tools/release/msvc_debug_consumer.cmake"
            destination.parent.mkdir(parents=True)
            destination.write_bytes(policy.read_bytes().replace(b"\r\n", b"\n"))
            def git(*args):
                return subprocess.check_output(["git", "-c", "core.autocrlf=false", "-c", "user.name=Fixture",
                                                "-c", "user.email=fixture@example.invalid", "-C", str(source), *args])
            git("init", "-q"); git("add", "."); git("commit", "-qm", "profile fixture")
            revision = git("rev-parse", "HEAD").decode().strip()
            blob = qualification.debug_policy_blob(source, revision)
            expected = qualification.debug_policy_bytes(blob)
            self.assertEqual(hashlib.sha256(expected).hexdigest(), measured)
            self.assertEqual(qualification.debug_policy_bytes(blob.replace(b"\r\n", b"\n")), expected)
            self.assertEqual(qualification.debug_policy_bytes(expected), expected)
            output = Path(temporary) / "consumer.cmake"
            result = qualification.materialize_debug_policy(source, revision, measured, output)
            self.assertEqual(output.read_bytes(), expected)
            self.assertEqual(result["profile_sha256"], measured)
            self.assertEqual(result["profile_blob_sha256"], hashlib.sha256(blob).hexdigest())
            with self.assertRaises(FileExistsError): qualification.materialize_debug_policy(source, revision, measured, output)
            with self.assertRaises(ValueError): qualification.materialize_debug_policy(source, revision, "f" * 64, output.with_suffix('.bad'))
            self.assertFalse(output.with_suffix('.bad').exists())

    def test_recording_checks_actual_caches_checkout_and_full_results_without_rewriting_receipt(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary); build = root / "build"; directory = root / "receipt"
            consumer = build / "package-install-Debug-fixture/consumer build"
            consumer.mkdir(parents=True); directory.mkdir()
            policy = Path(__file__).resolve().parents[2] / "tools/release/msvc_debug_consumer.cmake"
            cache = {"CMAKE_BUILD_TYPE": "Debug", "CMAKE_GENERATOR": "Ninja", "CMAKE_MSVC_RUNTIME_LIBRARY": "MultiThreadedDebug",
                     "PORTALS_BUILD_TESTS": "ON", "PORTALS_BUILD_EXAMPLES": "ON", "PORTALS_BUILD_TOOLS": "ON", "PORTALS_ENABLE_SIXEL": "ON", "PORTALS_ENABLE_DRAWING": "ON",
                     "CMAKE_CXX_FLAGS_DEBUG": "/Zi /Ob0 /Od /RTC1", "CMAKE_CXX_FLAGS": "/EHsc /bigobj"}
            def write_cache(path, values):
                path.write_text(''.join(f'{key}:STRING={value}\n' for key, value in values.items()), encoding="utf-8")
            write_cache(build / "CMakeCache.txt", cache)
            write_cache(consumer / "CMakeCache.txt", cache | {"CMAKE_PROJECT_NAME": "PortalsPackageConsumer", "CMAKE_EXE_LINKER_FLAGS_DEBUG": "/DEBUG:FULL /INCREMENTAL:NO"})
            native = directory / "msvc-Debug.json"; native.write_text(json.dumps(receipt("msvc", "Debug")), encoding="utf-8-sig")
            native_bytes = native.read_bytes()
            (directory / "ctest-inventory.json").write_text(json.dumps({"tests": [{"name": "portals.package-install"}]}))
            (directory / "ctest-results.xml").write_text('<testsuite><testcase name="portals.package-install"/></testsuite>')
            args = (root, build, directory, COMMIT, TAG, REPO, REPAIR_RUN, REPAIR_TOOLING, qualification.sha256(policy), policy)
            with patch.object(qualification.subprocess, "check_output", return_value=COMMIT), \
                    patch.object(qualification.subprocess, "run", return_value=subprocess.CompletedProcess([], 0)):
                result = qualification.record_debug_repair(*args)
                self.assertEqual(result["full_headless_tests"], 1)
                self.assertEqual(native.read_bytes(), native_bytes)
                with self.assertRaises(FileExistsError): qualification.record_debug_repair(*args)
                (directory / "msvc-Debug-origin.json").unlink()
                for key, value in (("CMAKE_CXX_FLAGS_DEBUG", "/O2 /DNDEBUG"), ("CMAKE_BUILD_TYPE", "Release"),
                                   ("CMAKE_MSVC_RUNTIME_LIBRARY", "MultiThreaded"), ("CMAKE_TOOLCHAIN_FILE", str(policy))):
                    write_cache(build / "CMakeCache.txt", cache | {key: value})
                    with self.subTest(key=key), self.assertRaises(ValueError): qualification.record_debug_repair(*args)
                # New releases require drawing; previously published tags remain repairable.
                without_drawing = {key: value for key, value in cache.items() if key != "PORTALS_ENABLE_DRAWING"}
                write_cache(build / "CMakeCache.txt", without_drawing)
                newer = args[:4] + ("v0.12.0",) + args[5:]
                with self.assertRaisesRegex(ValueError, "producer profile"):
                    qualification.record_debug_repair(*newer)
                older = args[:4] + ("v0.11.0",) + args[5:]
                old_result = qualification.record_debug_repair(*older)
                self.assertEqual(old_result["full_headless_tests"], 1)
                (directory / "msvc-Debug-origin.json").unlink()
                write_cache(build / "CMakeCache.txt", cache)
                write_cache(consumer / "CMakeCache.txt", cache | {"CMAKE_PROJECT_NAME": "PortalsPackageConsumer", "CMAKE_EXE_LINKER_FLAGS_DEBUG": "/debug /INCREMENTAL"})
                with self.assertRaisesRegex(ValueError, "consumer symbols"):
                    qualification.record_debug_repair(*args)
            with patch.object(qualification.subprocess, "check_output", return_value=REPAIR_TOOLING), \
                    patch.object(qualification.subprocess, "run", return_value=subprocess.CompletedProcess([], 0)):
                with self.assertRaisesRegex(ValueError, "immutable source"):
                    qualification.record_debug_repair(*args)

    def test_persistent_debug_consumer_routing_and_fresh_receipt_boundaries(self):
        workflow = (Path(__file__).resolve().parents[2] / ".github/workflows/release.yml").read_text()

        def step(name):
            return workflow.split("      - name: " + name + "\n", 1)[1].split("      - ", 1)[0]

        def applies(section, mode, toolchain, configuration):
            condition = re.search(r"^        if: (.+)$", section, re.MULTILINE).group(1)
            for key, value in (("needs.prepare.outputs.mode", mode), ("matrix.toolchain", toolchain),
                               ("matrix.configuration", configuration)):
                condition = condition.replace(key, repr(value))
            return eval(condition.replace("&&", " and ").replace("||", " or "), {"__builtins__": {}}, {})

        checkout = step("Check out the pinned packaging toolchain")
        policy = step("Check the reviewed Debug consumer toolchain without applying it to producer")
        guard = step("Reject a mismatched recovery policy before producer work")
        ordinary = step("Run the full headless suite and installed consumers")
        debug = step("Run the full MSVC Debug suite and installed consumers")
        for mode in ("fresh", "repair-only"):
            profiles = qualification.validation_matrix(mode)["include"]
            for profile in profiles:
                toolchain, configuration = profile["toolchain"], profile["configuration"]
                is_debug = (toolchain, configuration) == ("msvc", "Debug")
                with self.subTest(mode=mode, toolchain=toolchain, configuration=configuration):
                    self.assertEqual(applies(checkout, mode, toolchain, configuration), configuration == "Release" or is_debug)
                    self.assertEqual(applies(policy, mode, toolchain, configuration), is_debug)
                    self.assertEqual(applies(debug, mode, toolchain, configuration), is_debug)
                    self.assertEqual(applies(ordinary, mode, toolchain, configuration), not is_debug)
                    self.assertEqual(applies(guard, mode, toolchain, configuration), mode == "repair-only")
        self.assertIn("ref: ${{ github.workflow_sha }}", checkout)
        self.assertIn("CONSUMER_WORKFLOW_SHA: ${{ github.workflow_sha }}", policy)
        self.assertIn("os.environ['MSVC_DEBUG_CONSUMER_SHA256']", policy)
        self.assertNotIn("inputs.", policy)
        profile = Path(__file__).resolve().parents[2] / "tools/release/msvc_debug_consumer.cmake"
        measured = hashlib.sha256(qualification.debug_policy_bytes(profile.read_bytes())).hexdigest()
        self.assertIn("MSVC_DEBUG_CONSUMER_SHA256: '" + measured + "'", workflow)
        self.assertIn("$env:REQUESTED_REPAIR_PROFILE_SHA256 -ne $env:MSVC_DEBUG_CONSUMER_SHA256", guard)
        self.assertIn("throw 'Repair input differs", guard)
        self.assertLess(workflow.index("Reject a mismatched recovery policy"), workflow.index("      - name: Build\n"))
        before_ctest = workflow.split("      - name: Run the full MSVC Debug suite", 1)[0]
        self.assertNotRegex(before_ctest, r"\$env:CMAKE_TOOLCHAIN_FILE\s*=")
        self.assertNotRegex(workflow, r"CMAKE_TOOLCHAIN_FILE[^\n]*GITHUB_ENV")
        self.assertIn('/msvc-debug-results/ctest-results.xml', debug)
        provenance = step("Bind repaired Debug results to actual source, policy and workflow")
        self.assertEqual(re.search(r"^        if: (.+)$", provenance, re.MULTILINE).group(1),
                         "needs.prepare.outputs.mode == 'repair-only'")
        self.assertIn("/msvc-debug-results/ctest-inventory.json", provenance)
        # Fresh native receipts remain schema1-only; additional results stay outside validation/.
        receipt = step("Record the successful validation gate")
        self.assertNotIn("Copy-Item", receipt)
        self.assertNotIn("origin", receipt)
        validation = workflow.split("  validation:\n", 1)[1].split("    needs: prepare", 1)[0]
        self.assertIn("if: needs.prepare.outputs.mode == 'fresh' || needs.prepare.outputs.mode == 'repair-only'", validation)

    def test_workflow_repair_cannot_reach_package_or_publish_and_hook_is_step_local(self):
        workflow = (Path(__file__).resolve().parents[2] / ".github/workflows/release.yml").read_text()
        for name, next_name in (("package", "assemble"), ("assemble", "publish")):
            section = workflow.split(f"  {name}:\n", 1)[1].split(f"  {next_name}:\n", 1)[0]
            self.assertIn("needs.prepare.outputs.mode != 'repair-only'", section)
        self.assertIn("needs.prepare.outputs.mode != 'repair-only'", workflow.split("  publish:\n", 1)[1])
        self.assertIn("release-msvc-debug-repair", workflow)
        self.assertIn("cancel-in-progress: false", workflow)
        self.assertNotIn('"CMAKE_TOOLCHAIN_FILE=$policy" >> $env:GITHUB_ENV', workflow)
        repair = workflow.split("Run the full MSVC Debug suite", 1)[1].split("Record repair disk capacity after CTest", 1)[0]
        self.assertIn('$env:CMAKE_TOOLCHAIN_FILE =', repair)
        self.assertIn('--output-junit', repair)
        self.assertNotIn(' -R ', repair)
        self.assertIn('HEADLESS_EXCLUSION', repair)

if __name__ == "__main__":
    unittest.main()
