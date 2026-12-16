# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0
"""Offline fixtures: python tools/ci/test_release_qualification.py."""

import copy
import json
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
        for arguments in (["--help"], ["verify-run", "--help"], ["verify-receipts", "--help"]):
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

if __name__ == "__main__":
    unittest.main()
