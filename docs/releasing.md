# Releasing Portals

The release workflow builds an existing tag from its exact commit. It accepts
`vMAJOR.MINOR.PATCH` and `vMAJOR.MINOR.PATCH-rcN`, where `N` is positive.
The commit must already be included in `origin/main`. Neither the workflow nor
the publisher creates or moves tags.

## Release with one command

Reserve a release task ID in the project registry. The examples below use
`PRTLS-143`; replace it with the ID actually reserved for your release.
From a clean checkout, run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/release/start.ps1 -Tag v0.2.0 -TaskId PRTLS-143
```

For a release candidate, use `v0.2.0-rc1` instead. PowerShell, Git, and an
authenticated GitHub CLI (`gh`) with access to the origin repository are required.
The local command does not require or invoke Python. With PowerShell 7 on Windows,
Linux or macOS, replace `powershell` with `pwsh`.
Alternatively, with Python 3.10 or newer:

```powershell
python tools/release/start.py v0.2.0 --task-id PRTLS-143
```

Both standalone entrypoints implement the same preparation contract. Python is
not a dependency of the PowerShell entrypoint. `-ExecutionPolicy Bypass` applies
only to this PowerShell process; the command does not change global policy.
The release workflows must already have been merged into `main`. Add `-DryRun` (PowerShell) or `--dry-run` (Python)
to validate and preview without changing local or remote refs or files. Preview
requires the current remote `main` commit to be available locally; fetch it first
if your checkout is stale. The preview itself does not fetch objects.

The task ID is required, including in preview mode. A task such as `PRTLS-143`
uses branch `task/PRTLS-143-BUILD-prepare-release-v0.2.0` and commit/PR title
`[PRTLS-143][BUILD] Prepare release v0.2.0`. Existing legacy `task/release-*`
preparations require explicit migration before starting again.
See the [tool reference](developer-tools-release.md) for parameters and retry rules.

The command prepares the numeric CMake version and dates the release-notes
heading in an isolated worktree, commits only those two files, pushes a release
preparation branch, and opens a PR. Write release-note entries manually in the
single `Unreleased` section during development; the command preserves their
text. A stable release leaves an empty, unversioned `## Unreleased` section for
future entries, so developers need not choose the next version in advance.
Existing versioned `Unreleased` headings remain accepted. An RC keeps the working
section available for development and copies its
entries into a dated section for that exact RC. CMake keeps the numeric version,
while tags and archives retain the full RC suffix.

Review and merge the linked PR. Merging a same-repository
`task/PRTLS-<number>-BUILD-prepare-release-v*` PR into `main` is the explicit release approval: Actions checks
the merged version and notes, creates the tag at the merge commit, and dispatches
the release workflow. No second terminal command is required. Closing the PR
without merging does not release anything.

The dispatcher uses `contents: write` to create the tag and `actions: write`
to start the release workflow. It dispatches explicitly because a tag created
with `GITHUB_TOKEN` does not itself trigger a push workflow; `workflow_dispatch`
is an exception to that restriction. See [GitHub token event rules](https://docs.github.com/en/actions/concepts/security/github_token).

The release workflow verifies Windows/Linux builds and package consumers before
publication. Both WASM Debug and Release must also have passed at that exact
commit before `publish` can run. Normally it calls the reusable WASM workflow
with `checkout_ref: needs.prepare.outputs.commit` and `full_matrix: true`;
the validated qualification-reuse path below may instead provide that proof.
A lightweight release-preparation PR does not replace these release checks. RC releases are prereleases and never become `latest`. A qualifying
release includes a versioned HTML archive. The live documentation site updates independently from main through Actions Pages.

## Existing tags and manual recovery

Tags are immutable release identities: never move an existing tag to another
commit. To rebuild an existing tag without publication:

```powershell
gh workflow run release.yml --ref main -f tag=v0.2.0-rc1 -F publish=false
gh run list --workflow release.yml
gh run download <run-id> --dir "C:/artifacts/portals-release-check"
```

For an explicitly approved retry of publication, use `-F publish=true`.
Manual runs default to build-only. A release-start workflow failure after merging
can be rerun from the Actions page; an existing tag must still identify the same
merge commit. The publisher verifies existing assets and refuses to replace
changed bytes. A pushed `v*` tag also remains a supported manual release trigger.

### Reuse exact-source qualification for a packaging repair

Manual `release.yml` dispatch accepts optional `qualification_run_id` (empty by
default). Leaving it empty retains the full native, naming and WASM validation
path. Supplying it requests reuse of completed qualification from the official
release workflow in the same repository at exactly the tag's source commit.
It does not move the tag, change the version or waive a validation gate.
Set `$qualificationRunId` to the verified positive Actions run ID and append
`-f qualification_run_id=$qualificationRunId` to the build-only manual command
above. An unverified or ineligible run makes preparation fail.

The verifier requires successful prepare, naming, all four native configuration
jobs and both WASM configurations. It rejects PR/fork runs, another source
commit, cancellation, partial or malformed evidence. A failed packaging job in
the earlier run does not by itself invalidate its completed qualification.
The latest run attempt is checked against its attempt-specific jobs;
four unique, nonexpired native receipt artifacts and two prepared SDK artifacts
must match the source/run identity. Receipts retain the exact tag, platform,
configuration and toolchain; receipts without SDK bytes cannot be reused. Downloads use the verified immutable
artifact IDs, not names that a later attempt could replace. See the
[qualification verifier reference](developer-tools-release.md#tool-release-qualification).

Each native Release job compiles Portals once, runs full CTest, builds HTML in
that same configured tree, and seals source/cache/compiler/runtime/receipt and
library/example hashes. It installs and prepares the SDK archive from those
outputs without another native library/example build. Debug validation, both
WASM configurations and naming remain mandatory.

`Package` jobs verify fresh unpack, payload hashes, public help and a relocated
installed consumer before final packaging. Linux additionally builds the
independent offline source-archive consumer. That source-consumer compilation
is intentional and is not another build of the distributable binary SDK.

Recovery uses the immutable `prepared-sdk-msvc-Release` and
`prepared-sdk-gcc14-Release` artifacts from the verified original official run.
A fresh package workspace reruns artifact checks against those exact bytes;
it does not configure/build Portals or repeat native CTest. A package-check
failure remains recoverable when native jobs and complete prepared artifacts
succeeded. A native failure, incomplete preparation, expired/missing artifacts
or an old receipt-only run fails closed. Run-proof schema 2 requires all six
artifacts; native receipt schema 1 remains unchanged. Mutable build directories
are never promoted across jobs/runs. The standalone fresh-bundle CLI remains
available for a new build, with its normal checks and no-overwrite behavior.
No fixed wall-clock saving is promised; other validation jobs can dominate.

## Release assets and compatibility

### Repair only a failed MSVC Debug qualification

The explicit `repair_only` dispatch mode runs the complete MSVC Debug suite and
installed consumers against the existing immutable tag. It cannot package or
publish, even when publication is requested. It has separate, non-cancelling
concurrency, so other original qualification jobs may finish independently.
Only a reviewed main workflow revision and the exact `repair_profile_sha256`
are accepted. The consumer-only toolchain is scoped to the CTest process;
producer compilation retains its original settings, full Debug symbols and CRT.
Disk snapshots before/after producer compilation and after CTest retain free
bytes, extension totals and largest owned outputs. This mode deletes no files.

After both runs complete, `qualification_run_id` together with
`debug_repair_run_id`, `repair_tooling_sha`, `packaging_tooling_sha` and
`repair_profile_sha256` requests the separate schema3 paired proof. The original
run must have passed both Release jobs, produced both complete SDKs, and passed
GNU Debug, naming and both WASM configurations. Only its MSVC Debug failure and
the enumerated consequent packaging/publication skips are permitted. The repair
must pass full MSVC Debug on exactly the same tagged source. Both source runs
must be first attempts; use a new repair run rather than mixing rerun artifacts.

Schema3 retains each artifact's original run, job, workflow revision and
immutable artifact ID. Original receipt bytes and Release SDK bytes are kept;
the new repair envelope separately records actual source/cache/profile and the
complete CTest inventory/results. Packaging verifies the original SDK tooling
identity before executing payload code, retains fresh unpack/relocation and
the independent Linux source consumer, and reconfirms the remote tag before
publication. Missing, foreign, expired, duplicate or incomplete evidence fails.
Source, repair workflow and packaging workflow commits are distinct identities.
The ordinary full-matrix path and schema2 recovery retain their existing rules.

Repair-only qualification may overlap implementation of the final verifier,
after its own profile, source binding and publication guards have been reviewed.
It does not itself authorize artifact reuse or release publication. See the
[qualification tool reference](developer-tools-release.md#msvc-debug-repair-proof).

The first release set contains:

- Windows x64 MSVC Release ZIP with five examples, installed static SDK including
  `portals::sixel`, and HTML.
  The SDK uses `MultiThreaded` (`/MT`); applications must use a compatible
  compiler, architecture, configuration and CRT. It is not interchangeable with
  an `/MD` SDK. The compiler version and DLL imports are recorded.
- Linux x64 GCC 14 Release tar.gz with the same payload, built on Ubuntu 24.04.
  The manifest records compiler, libc and executable dependencies. Compatible
  glibc and libstdc++ are required; this is not a universal Linux binary.
- Source ZIP and tar.gz produced by `git archive`, including vendored
  dependencies and licenses. A source consumer is built from the extracted
  archive with dependency downloading disabled. `.git`, private `.work` state
  and untracked build output are excluded.
- HTML documentation ZIP with Mermaid SVG and local resources, plus per-platform
  build manifests and final `release-manifest.json` and `SHA256SUMS`.

Archive names include the complete tag. Manifests record the exact commit,
configuration, compiler/runtime tuple and asset hashes. Hashes detect corruption;
they are not signatures. The publisher validates the tag again before writing
the release.

The published SDK is Release only. Debug is a required verification configuration,
not a second published SDK. There are no macOS/ARM packages, symbol archives or
external dxFeed SDK assets in this release set.

## Verification and documentation tools

Release naming, validation, binary bundles and the offline source consumer enable
`PORTALS_ENABLE_SIXEL=ON`. The published SDK therefore supports clients that require
that component; ordinary source builds keep their opt-in default.

Windows Server 2022/MSVC and Ubuntu 24.04/GCC 14 builders each run the full
headless CTest suite in Debug and Release, including installed-package consumers.
Only the interactive `portals.line-edit.native` test is excluded. Native terminal
acceptance remains a separate gate. After all validation and naming jobs pass,
separate packaging jobs call the existing `tools/package/bundle.cmake` directly.
It builds the tagged source snapshot, checks a freshly extracted bundle,
relocates the SDK, builds its consumer, and validates HTML links.
`tools/release/package.cmake` adds source/documentation archives and checked
platform manifests. Debug and Release test receipts identify the exact tag,
commit, platform and successful configuration used by those manifests.

The workflows pin Doxygen 1.18.0 official binaries by SHA-256 and Mermaid CLI
12.0.0. Node.js 24 supplies the established diagram toolchain. Python 3.12 is used
for the small metadata, publication and checking utilities; build orchestration
uses explicit CMake commands in YAML. Actions use full commit SHAs. Tool versions
are visible in workflow `env`, while Doxygen platform digests are in the package
matrix. These tool downloads require a network connection; vendored source
dependencies do not make toolchain or documentation generator installation
offline. Ordinary library builds do not require Doxygen or Mermaid.

## Selecting compilers and configurations

The `validation` matrix in `release.yml` explicitly lists runner OS, C and C++
compilers, a unique toolchain ID, Debug/Release configuration, MSVC CRT and Linux
toolchain packages. Artifact and receipt names include that toolchain ID, so a
new compiler entry does not collide with another compiler for the same OS.
Configure, build and CTest are separate workflow steps. To verify an additional
compiler, add its entries to this matrix and provide its runner setup/packages.
The naming checker keeps its own explicit Clang toolchain.

The `package` matrix is a separate publication baseline: Windows x64 MSVC `/MT`
and Ubuntu 24.04 x64 GCC 14 Release. Adding a validation compiler does not
automatically add another binary distribution. The existing runnable bundle
packager explicitly requires MSVC for the Windows C and C++ SDK; changing that
binary baseline requires deliberate packager support and compatibility checks.

GNU native validation enables `PORTALS_PACKAGE_CONSUMER_MINIMAL_DEBUG_INFO`,
matching Linux PR CI. Only nested installed-package test consumers use `-g1` in
Debug; the SDK producer, assertions, header checks, runtime tests and their limits
stay unchanged. This bounds repeated consumer debug information on hosted runners.
Release consumers and the published Release SDK keep their existing flags.

Before native compilation, GitHub-hosted Linux validation removes the unused
preinstalled Android (`/usr/local/lib/android`) and Swift (`/usr/share/swift`)
SDKs. The fixed paths must be canonical and separate from the workspace,
runner temporary directory and tool cache. Windows and self-hosted runners do
not run this step. Available bytes and inodes are reported before cleanup;
reclaimed and remaining bytes are recorded in the job summary. Compilation
requires `VALIDATION_MIN_FREE_GIB` (30 GiB by default) to remain available. This
is an admission estimate, not a measured peak or a guarantee against exhaustion.
The native toolchain, SDK build flags and complete test matrix are unchanged.

Windows Debug release validation gives the complete `portals.ui-file-dialog`
test `FILE_DIALOG_QUALIFICATION_TIMEOUT` seconds (120 by default). Its large
native-directory fixture performs repeated filesystem enumeration; the source
checkout's 30-second budget has timed out on a hosted Windows runner. The
workflow checks the effective CTest property before building and runs every
case and assertion without retries. This is a finite qualification budget,
not proof that the earlier timeout had an infrastructure cause. Other tests
and configurations retain their source-defined properties.

The policy uses the documented
[CMake project include hook](https://cmake.org/cmake/help/v3.24/variable/CMAKE_PROJECT_PROJECT-NAME_INCLUDE.html)
and [deferred call](https://cmake.org/cmake/help/v3.24/command/cmake_language.html#deferring-calls)
to set the property after test registration. It changes no tagged source file
or SDK compiler flags; the qualification workflow revision remains separate
from the immutable source commit.

For local builds, choose a project preset and override compilers with
`-DCMAKE_C_COMPILER=...` and `-DCMAKE_CXX_COMPILER=...`, or pass the same options
to a direct `cmake -S ... -B ...` configure command. Always choose a **new build
directory when changing toolchains**: CMake stores compiler selection and checks
in its build cache. Changing a matrix entry is straightforward; reusing an old
compiler cache is not.

To repeat the Windows gates and bundle locally, start an x64 MSVC developer PowerShell with
Git, CMake 3.24+, Ninja, Python 3.12+, Doxygen 1.18.0, Node.js 24 and Mermaid CLI
12.0.0 on PATH. Select an existing tag and a fresh work directory outside the
checkout:

```powershell
$releaseTag = 'v0.2.0-rc1'
$releaseCommit = git rev-parse --verify "refs/tags/$releaseTag`^{commit}"
git switch --detach $releaseCommit
python tools/release/metadata.py prepare --tag $releaseTag --repository ttldtor/portals --source . --output-dir "C:/artifacts/portals-metadata-run-001"
cmake --preset windows-msvc-debug -B "C:/temp/portals-validation-debug-run-001" -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDebug
cmake --build "C:/temp/portals-validation-debug-run-001" --parallel 2
ctest --test-dir "C:/temp/portals-validation-debug-run-001" -C Debug --output-on-failure --no-tests=error -E '^portals\.line-edit\.native$'
cmake --preset windows-msvc-release -B "C:/temp/portals-validation-release-run-001" -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
cmake --build "C:/temp/portals-validation-release-run-001" --parallel 2
ctest --test-dir "C:/temp/portals-validation-release-run-001" -C Release --output-on-failure --no-tests=error -E '^portals\.line-edit\.native$'
cmake "-DSOURCE_DIR=$((Get-Location).Path)" "-DSOURCE_REVISION=$releaseCommit" "-DWORK_DIR=C:/temp/portals-bundle-run-001" "-DOUTPUT_ARCHIVE=C:/artifacts/portals-$releaseTag-windows-x64-release.zip" "-DC_COMPILER=$((Get-Command cl).Source)" "-DCXX_COMPILER=$((Get-Command cl).Source)" "-DMSVC_RUNTIME_LIBRARY=MultiThreaded" "-DPYTHON_EXECUTABLE=$((Get-Command python).Source)" -P tools/package/bundle.cmake
```

Never reuse staging or output paths. Existing paths are refused and evidence is
retained. These commands create no GitHub release. For the complete source,
documentation and manifest set, use the manual build-only Actions run above.

## Publication, retries and latest

Build jobs have `contents: read`. Only the publication job has `contents: write`.
Publication is serialized globally so tags cannot race to change stable latest;
build concurrency is grouped by tag without cancelling a running build.

The publisher creates a draft, uploads the complete checked asset set, verifies
it, and publishes it. RC releases have `prerelease=true` and never become latest.
A stable version becomes latest only when its numeric version is newer than the
current stable latest. Releasing an older patch series preserves the newer
latest release.

A retry can resume an incomplete draft when its commit and existing asset bytes
match. An already published matching release is a verified no-op. A mismatch in
commit, notes, metadata, asset inventory or checksums stops the run; published
assets are never silently overwritten. Rebuilt binaries can differ between
runner images or toolchain updates, so a mismatch needs investigation rather
than automatic replacement. Retain the original verified Actions artifacts.

## GitHub Pages through Actions

The documentation site follows `main`. `docs.yml` builds and deploys it on each
push to `main`, or on a manual run from `main`; a release is not required.
Deployment uses an Actions artifact and the `github-pages` environment, without
a `gh-pages` branch. Set **Settings → Pages → Build and deployment → Source** to
**GitHub Actions**, and allow `main` in the environment's deployment policy if
it restricts refs. The workflow does not change these administrator settings.

The site identifies its source as `VERSION · dev (COMMIT · DATE UTC)`.
The header shows the compact `VERSION · dev` label; its tooltip and text for
assistive technology contain the complete build identity.
`VERSION` is the project version, `COMMIT` is the first 12 characters of the
checked-out revision, and `DATE` is the UTC configuration date. The `dev` marker
means the site may describe changes not yet released. The label does not change
the library version. Local documentation has the plain project version unless
configured with `-DPORTALS_DOCS_DEVELOPMENT=ON`; that option requires Git metadata.

Release HTML archives retain the plain project version and exact tagged source.
Publishing a release does not replace the development site. Download the HTML
archive from the corresponding release to read documentation for that version.

Only the deploy job receives `pages: write` and `id-token: write`. Runs are
serialized, and deployment checks that the built commit still matches `main`.
If `main` changes during a build, the stale run fails before deployment; the run
for the newer push publishes the current site. To rebuild or retry manually:

```powershell
gh workflow run docs.yml --ref main
```

References:
[manual workflows](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/manually-run-a-workflow),
[reusable workflows](https://docs.github.com/en/actions/how-tos/reuse-automations/reuse-workflows),
[GITHUB_TOKEN event restrictions](https://docs.github.com/en/actions/how-tos/write-workflows/choose-when-workflows-run/trigger-a-workflow),
[Pages custom workflows](https://docs.github.com/en/pages/getting-started-with-github-pages/using-custom-workflows-with-github-pages),
[release API](https://docs.github.com/en/rest/releases/releases),
[Doxygen 1.18.0 release](https://github.com/doxygen/doxygen/releases/tag/Release_1_18_0),
[Mermaid CLI](https://github.com/mermaid-js/mermaid-cli),
[MSVC runtime selection](https://cmake.org/cmake/help/latest/prop_tgt/MSVC_RUNTIME_LIBRARY.html).
