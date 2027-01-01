# Build and documentation tools {#developer-tools-build}

[Русская версия](ru/developer-tools-build.md)

This reference covers build measurements, naming checks, CI selection and generated HTML.
Run the PowerShell commands from the repository root. Use Python 3.10 or newer;
these Python tools use the standard library. Paths below are examples and may
be replaced with your build directories.

## APT download cache {#tool-apt-cache}

`tools/ci/apt_cache.py DIRECTORY` validates disposable `.deb` downloads for the
Ubuntu naming job. It requires `apt-cache` and freshly updated, signed APT indices.
It removes archives with missing metadata, mismatched package/version/architecture
or incorrect SHA256. It does not install packages or change process environment.
Only regular matching archives are retained; symbolic links are removed without
following them. Unrelated files are preserved. Run before installation, while
the cache directory has no concurrent writer.

```powershell
python tools/ci/apt_cache.py --help
python -m unittest discover -s tools/ci -p test_apt_cache.py -v
```

`DIRECTORY` is required and must exist; there is no default directory. The command
prints verified/discarded counts. Exit codes: 0 scan completed, 1 I/O or tool failure,
2 invalid arguments. `--help` needs no cache directory or APT. Cache contents are
untrusted until checked against APT metadata; they do not replace signed repository
verification. This helper is for disposable CI download directories.

<a id="tool-architecture"></a>
## Architecture snapshot exports

`tools/docs/architecture.py` generates SVG in EN/RU and a self-contained offline
HTML viewer from a snapshot's `maps.json` and the checked-in viewer template.
Python 3.10+ with its standard library is an authoring dependency only. Reading
the exports needs no server or package installation. See the
[snapshot maintenance process](architecture.md).

```powershell
python tools/docs/architecture.py --help
python tools/docs/architecture.py
python tools/docs/architecture.py --check
python tools/docs/architecture.py --source docs/architecture/snapshots/m1-968651a/maps.json --check
python tools/docs/architecture_test.py
```

`--source` selects an existing UTF-8 JSON manifest; by default it selects
`docs/architecture/snapshots/m1-968651a/maps.json` relative to this repository,
regardless of the working directory. Generation replaces only generated
`<map>-<language>.svg` and `index.html` beside that manifest. Preserve frozen
snapshots by creating a new directory before changing the data. `--check`
validates public repository path syntax, positive integer line numbers and exact
export bytes without writing. Historical line bounds and anchors are checked
against their pinned Git revisions when those revisions are available; source
archives do not compare historical coordinates with current files.
There are no units or workload parameters. Exit status is 0 for success,
1 for invalid data, I/O failure or stale exports, and 2 for invalid CLI syntax.
`--help`/`-h` needs no manifest and performs no workload or writes. The exporter
does not use Git or network and does not verify that a source line expresses the
claimed contract; pinned-revision checks and fact review supply that evidence.

`architecture_test.py` is an internal regression driver invoked by the command
above. It checks side-effect-free help in an empty directory, deterministic
exports, source references against the pinned Git revision, SVG geometry and
offline resources. It returns the standard unittest success/failure status and
uses temporary directories for CLI checks. Browser and independent fact review
remain separate checks.

<a id="tool-build-phases"></a>
## Measure build categories

[`tools/ci/build_phases.py`](../tools/ci/build_phases.py) measures sequential
`library`, `examples`, `tests` and `tools` builds in one configured Ninja or
Ninja Multi-Config tree, followed by a separate finalization for a full selection.
Configure the tree first; the tool never cleans it.
Create a `codemodel-v2` query **before configuring** the measured tree, as described
in the [CMake File API](https://cmake.org/cmake/help/latest/manual/cmake-file-api.7.html).
For example, from a developer shell with the preset's compiler available:

```powershell
$buildDir = 'build/windows-msvc-debug'
$query = Join-Path $buildDir '.cmake/api/v1/query/client-portals-ci/codemodel-v2'
New-Item -ItemType Directory -Force (Split-Path $query) | Out-Null
New-Item -ItemType File -Force $query | Out-Null
cmake --preset windows-msvc-debug
python tools/ci/build_phases.py --build-dir $buildDir --output-dir build/build-timings
python tools/ci/build_phases.py --help
python -m unittest discover -s tools/ci -p test_build_phases.py -v
```

Use a new configured tree to measure a clean library build. Later phases reuse
its outputs and may build further dependencies; they are incremental costs,
not independent clean-build measurements. Repeating the command on a warm tree
measures that warm state. Do not run another writer against the same tree or
Ninja log during measurement.

| Argument | Meaning | Default |
| --- | --- | --- |
| `--build-dir DIR` | Existing configured tree with a matching codemodel-v2 reply and CMake cache | Required |
| `--output-dir DIR` | Output directory for `receipt.json` and log snapshots; existing output files are rejected | Required |
| `--config NAME` | Exact configuration from the codemodel | Required when configuration is ambiguous |
| `--jobs N` | Positive parallel build job limit | `2` |
| `--phases PHASE ...` | Subset of `library examples tests tools`, always executed in that order | All four |
| `--target NAME` | Exact classifiable target; repeat for multiple targets, including excluded targets | Targets reachable from Ninja's `all` graph |

For example, append `--phases library examples tests` to omit the tools phase,
or `--target portals_core --target portals_consumer` to measure those targets
and their dependencies. Explicit targets must belong to requested phases.
The default graph excludes `EXCLUDE_FROM_ALL` negative fixtures. Target categories
come from the File API target type and source paths, not a hand-maintained target
list. Unsupported generators, unknown or ambiguous executable categories and
missing/mismatched model inputs fail with a diagnostic.

For the default target selection with all four phases, a final measured
`cmake --build ... --target all` runs after the category builds. Its
`phases[]` entry with `phase: finalize-all` and `targets: ["all"]` records the
command, exit status, wall seconds and Ninja log delta separately, with the log
snapshot in `ninja-finalize-all.log`. `all_verification.status` records `passed`,
`failed` or `not_run`, with a reason for failure or skipped scope. It accounts for generated build-system maintenance
and custom `ALL` actions; CMake glob checks may legitimately trigger maintenance
even when compiled targets are current. Finalization must compile zero remaining
object files. Any additional C++ compilation fails classification coverage instead
of silently adding it to a category's measurement. Explicit `--target` selections
and `--phases` subsets skip this full-tree finalization with the limited scope
recorded in the receipt. Finalization time is not library, example or test time.

The tool creates the output directory and writes a JSON receipt with toolchain,
configuration, commands, phase wall seconds, exit status, compiled-object deltas
and selected-target artifact bytes. It snapshots `.ninja_log` after nonempty
phases as `ninja-<phase>.log` when the log exists. Missing artifacts are null;
shared artifacts may be counted in more than one target. Object counts are
attributed from output paths; generated or external outputs may be unattributed.
Neither these counts nor wall seconds measure CPU time. A rewritten or malformed
Ninja log makes the object delta unavailable and fails diagnostics. Receipts
retain completed phase evidence on build failure; later phases are not run.

`--help`/`-h` needs no build inputs and performs no operations or writes. Exit
codes: `0` success, the positive failed build-command status on build failure,
`1` for invalid model/data, diagnostics or I/O errors, and `2` for invalid CLI
arguments. The PR workflow uploads receipts and log snapshots for both native
Debug jobs. This instrumentation is an implementation candidate; measured CI
results are required before claiming a timing improvement.

<a id="tool-check-plan"></a>
## Plan local contract checks

`tools/ci/check_plan.py` reads explicit change records and a captured CTest
inventory. It prints a JSON check plan; it executes no Git, tests, builds,
compiler, network or external application. Python 3.10+ standard library is an
authoring dependency only. See the [task/integration/milestone matrix](development.md).
The [audited contract registry](../tools/ci/check_contracts.json) maps exact paths
to named CTest registrations, source witnesses and cross-contract focus checks.
This is a bounded registry; it does not claim to classify every project file.
A source witness is an existing test source that supports the contract/test
mapping. Its byte hash makes the cited version auditable; the hash does not
prove that the behavior passed.

```powershell
ctest --test-dir build/windows-msvc-debug --show-only=json-v1 | Set-Content -Encoding utf8 build/check-inventory.json
@'
[{"path":"tools/ci/checks.py","status":"M"}]
'@ | Set-Content -Encoding utf8 build/changes.json
python tools/ci/check_plan.py --changes build/changes.json --inventory build/check-inventory.json
python tools/ci/check_plan.py --changes build/changes.json --inventory build/check-inventory.json --level integration
python tools/ci/check_plan.py --help
python tools/ci/test_check_plan.py
```

Capture the inventory from your chosen configured build. On POSIX use normal
stdout redirection to capture `ctest --show-only=json-v1`. UTF-8 with an optional
BOM is accepted. Change input is an array of `{path,status}` objects. Paths must
be normalized repository-relative POSIX paths, including on Windows. Only `M`
(modified) can qualify for narrow task preflight. Supply added/deleted/copied
files as `A`/`D`/`C`; include both paths for a rename with `R`. These and unknown
statuses force full. The planner trusts the declared complete change list; it
does not discover Git status or validate a caller's `M` declaration.

| Argument | Meaning | Default |
| --- | --- | --- |
| `--changes FILE` | Existing UTF-8 JSON change records | Required |
| `--inventory FILE` | Existing CTest JSON inventory | Absent: full with unknown configured test set |
| `--impact FILE` | Optional [Ninja dependency receipt](developer-tools-measure.md#tool-change-impact) | No dependency evidence |
| `--source-root DIR` | Checkout used to check exact changed paths and source witnesses | Repository containing the script |
| `--level LEVEL` | `task`, `integration` or `milestone` | `task` |
| `--output FILE` | New JSON file; parent must exist, existing files are rejected | stdout only |

There are no timing units or execution parameters. Exit 0 means a plan was
produced, including a full fallback; 1 means invalid data/I/O; 2 means invalid
arguments. `--help`/`-h` needs no operational inputs and writes nothing. Apart
from an explicitly requested new output file, inputs and the environment remain
unchanged. Source archives need neither `.git` nor private workspace data.

`focus_tests` is an ordering aid, with exact source witnesses and byte hashes.
`selected_tests` names actual registrations in the supplied inventory. A missing
inventory produces null, never a fabricated empty set. Full plans supply no
CTest filter; documentation-only plans supply no CTest command. A focused task
plan supplies an exact-name regex. The caller chooses build directory, compiler,
configuration and whether to execute it; a plan is not a PASS receipt. Policy
and inventory hashes identify canonical JSON content; witness hashes identify
source bytes.

The pilot permits a narrow task preflight only for explicitly mapped modified
Python tools with all registrations and witnesses present. C++ core, templates,
styles, consumers and runtime always retain the full configured suite. Include
graphs show rebuild dependencies, not semantic test coverage. Missing, stale,
unbuilt or unobserved dependency coverage is recorded and cannot authorize
skipping; even complete dependency coverage does not qualify runtime exclusions
in this pilot. Unknown/new/deleted/renamed paths, missing witnesses or missing
CTest names also give full.

The local planner retains integration and milestone obligations and reports the
legacy `docs`/`full` classification. It does not choose the hosted light modes or
native profile described [below](#tool-ci). C++ changes still receive full local
plans. A narrow Python task preflight alone does not authorize hosted exclusions;
the hosted selector independently validates its exact policy.
Integration/milestone plans select every configured test; applicability
of broader platform/native/docs checks follows the verification matrix. The
recorded pilot below predates the hosted file-dialog profile and supplies no
evidence of its runtime coverage or timing improvement.

The [recorded pilot](measurements/check-plan-pilot-968651a.json) uses 136 actual
CTest registrations from a Ninja Release configuration with tests enabled and
tools/examples/docs disabled. Fourteen hypothetical declared-change scenarios
produce 42 CLI plans across the three levels: 39 full plans retain all 136 tests,
two Python task preflights select two and one registered fixtures, and one
docs-only task plan has no CTest command. There are no unexpected omissions
against these asserted expectations. The runtime source baseline is
`968651a90b6a1542fd3ab2cec159b457e548681f`; the record hashes the planner/matrix
working-tree additions separately. The dependency input covers 46 of 51 compile
outputs and cannot justify a full-project exclusion. The pilot executes plans,
not runtime tests or hosted jobs, and measures no elapsed-time improvement.

`test_check_plan.py` is an internal unittest driver invoked above. It creates
temporary fixtures/source bundles and tests invalid/new/unknown/stale inputs,
cross-contract closure, full-suite preservation, deterministic plans, native
help, BOM input and no-overwrite output. It runs without `.git`, compilers or
runtime tests and returns unittest status. `portals.ci-selection` registers the
existing selector/gate fixtures; `portals.check-plan` registers this driver.

## Choose a command

| Task | Command or target | Changes |
|---|---|---|
| Check Windows terminal names | `python tools/ci/windows_naming.py --build-dir <build> --clang-tidy clang-tidy` | Windows controls and both required TU; writes evidence |
| Check C++ names | `python tools/check_naming.py <build>` | Runs clang-tidy; does not request fixes |
| Measure sequential build categories | `python tools/ci/build_phases.py --build-dir <build> --output-dir <new-output>` | Builds targets; writes receipt and Ninja log snapshots |
| Determine required PR checks | `python tools/ci/checks.py select --base <base> --head <head>` | Reads Git; optionally appends CI output files |
| Validate completed CI jobs | `python tools/ci/checks.py gate` | Reads `CI_NEEDS` |
| Build the complete HTML documentation | `cmake --build <build> --target portals_docs` | Generates and finalizes the HTML tree |
| Check generated links | `python tools/docs/check_links.py <html>` | Reads HTML and referenced local paths |
| Test the CI selector | `python -m unittest discover -s tools/ci -p test_checks.py -v` | Creates temporary Git repositories |
| Test HTML processing | `python -m unittest discover -s tools/docs -p "test_*.py" -v` | Creates temporary fixture files |

The [development guide](development.md) describes contributor workflows;
[testing](testing.md) covers the C++ suite and documentation build setup.

## Build and run the headless suite

Use an x64 Developer PowerShell on Windows, or a compatible C99/C++23 compiler
environment on POSIX, with CMake 3.24+ and Ninja. These commands use a separate
Release build directory:

```powershell
cmake -S . -B build/check -G Ninja -DCMAKE_BUILD_TYPE=Release -DPORTALS_BUILD_TESTS=ON -DPORTALS_BUILD_TOOLS=ON -DPORTALS_BUILD_EXAMPLES=ON -DPORTALS_BUILD_DOCS=OFF
cmake --build build/check
ctest --test-dir build/check --output-on-failure -E '^portals\.line-edit\.native$'
```

The excluded test requires interactive native-terminal input. Run native cleanup
checks separately as described in [terminal tools](developer-tools-measure.md#tool-native).
CTest reports individual failures and returns nonzero when checks fail.

<a id="tool-naming"></a>

## Naming checker

[Source: check_naming.py](../tools/check_naming.py).

Requires a configured `compile_commands.json`, a clang-tidy executable compatible
with the configured compiler and standard library, and the repository's
`.clang-tidy`. Run in the compiler environment used to configure the build.
For example, with Ninja available:

```powershell
cmake -S . -B build/naming -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
python tools/check_naming.py build/naming --clang-tidy clang-tidy
```

| Argument | Required/default | Meaning |
|---|---|---|
| `build` | Required positional path | Directory containing `compile_commands.json`; resolved from the current directory |
| `--clang-tidy EXE` | `clang-tidy` | Executable name on `PATH` or path to the executable |
| `--jobs N` | `1` | Positive maximum number of concurrent clang-tidy processes |
| `--base REV`, `--head REV` | Omitted together | Select affected translation units from the complete `base...head` diff; `head` must match the clean checked-out revision |
| `--timings JSON` | No report | Overwrite a JSON report at this path; its parent directory must exist |
| `-h`, `--help` | Optional | Print usage and exit |

The script selects unique translation units under `src`, `tests`, `tools`,
`examples`, `experiments` and `fuzz` in this checkout. Files outside the checkout
are skipped. The deliberately invalid `static_scene`, `static_styles` and
`ct_pss` fixtures named `tests/fixtures/<fixture>/invalid.cpp` are also skipped.
Only translation units present in the database are checked.

For a clean Git checkout and a POSIX Clang compilation database, pass both
`--base` and `--head` to select affected sources. The checker scans fresh
preprocessor dependencies for every eligible compilation command, including
different commands for the same source. It selects sources that include a
modified project C++ file directly or transitively. Conditional includes use
the macros and include paths in that command. No previous dependency cache or
previous successful naming result is reused.

```sh
python tools/check_naming.py build/naming --jobs 2 --base origin/main --head HEAD --timings build/naming/timings.json
```

The selector supports modifications to existing project C++ sources and headers,
`ReleaseNotes.md`, and Markdown files under `docs/`. Documentation stays in
the dependency graph: a source that includes it still gets checked. A mixed
C++/documentation change therefore does not expand naming to unrelated sources.
Added, deleted or renamed files, changes to build/tooling configuration, unknown
paths, missing Git history, a dirty tracked checkout, unsupported compiler
commands or a dependency-scan failure request the full check instead. The console
reports the mode, selected/total source counts and reason. A valid selection may
contain zero sources when no eligible command depends on the changed file.
Selection is limited to the configured compilation database; it does not prove
coverage of other platforms or macro configurations.
Untracked or ignored inputs under the project source roots or `docs/` request a full
check; ordinary Python bytecode and build artifacts outside those roots do not.

The PR naming job fetches the history and uses the target revision plus the
checked-out merge candidate as the diff endpoints. Running without these options,
including in the release workflow, always checks the complete eligible set.
The **Full naming check** workflow also runs the complete check every Monday at
03:17 UTC and supports manual dispatch from GitHub Actions.
The scan itself takes time; compare total scan-plus-analysis time with a full
check rather than comparing source counts alone.

For each file, it invokes clang-tidy with `-p <build>`, `--quiet` and the
repository `.clang-tidy` as `--config-file`, using the repository root as its
working directory. There is no `--fix` option. Diagnostics are grouped by
translation unit in sorted source order, with stdout and stderr retained on
their respective console streams. Output is spooled to temporary files for at
most `--jobs` units, replayed without loading the whole output into memory, and
removed on exit. A slow earlier unit can delay displaying later diagnostics
and starting the next unit. The final line reports checked and failed units.
The script reads no dedicated environment variables; executable
lookup and compiler discovery still depend on the process environment.

Exit codes: `0` if every invocation succeeds, `1` if any clang-tidy invocation
fails, `2` for invalid arguments or a database with no selected sources.
Unreadable or malformed JSON and process-launch errors terminate unsuccessfully
with a Python diagnostic. The script continues after a clang-tidy nonzero exit
to check the remaining files.

Use `--jobs 2` to allow two checks at once; the CI and release naming jobs use
this setting. With `--timings timings.json`,
the report contains `jobs`, `total_seconds` and a sorted `translation_units`
array of `source` (checkout-relative path), `seconds` and `returncode`.
The `selection` object records `mode`, `reason`, `changed_paths`, selected source
paths/counts, the total eligible count, dependency-scan seconds and command count.
Times use a monotonic wall clock: per-unit time covers process launch through
completion; total time includes database loading, scheduling and console replay,
but excludes writing the report. Timings are written after all checks finish,
including nonzero tool exits; input or process-launch errors produce no report.
Report-write failures terminate unsuccessfully with a Python diagnostic.
No tool version probe is run. Record toolchain and workload separately when
comparing measurements.

CI and release jobs save this report as the `naming-timings` artifact for 14 days.
An artifact-upload outage does not change the naming check result.

Run `python -m unittest tools.test_check_naming tools.ci.test_naming_selection -v` to test selection,
ordering, failures, bounded concurrency, timings and temporary-file cleanup
with real Python subprocesses; no clang-tidy installation is needed.
Dependency-selection integration tests additionally use Git and the Clang POSIX
driver on `PATH`; compiler-dependent cases are skipped when Clang is absent.

<a id="tool-ci"></a>

## CI selection and final gate

[Source: checks.py](../tools/ci/checks.py). These commands are used by
[the PR workflow](../.github/workflows/ci.yml). `select` reads Git and local file
status; `gate` also runs offline Python release fixtures in the two light modes.
Neither command launches builds, fetches refs, contacts GitHub or publishes
anything. Fixture tests use temporary files and repositories.

### Select checks

```powershell
python tools/ci/checks.py select --base origin/main --head HEAD
```

| Argument | Required/default | Meaning |
|---|---|---|
| `select` | Required subcommand | Select hosted `docs`, `tooling`, `release-metadata` or `full`, plus the native profile |
| `--base REF` | Required; no default | Base Git revision already available locally |
| `--head REF` | Required; no default | Head Git revision already available locally |
| `--head-ref NAME` | `GITHUB_HEAD_REF`, or empty when unset | PR head branch identity for exact release-preparation validation; not a Git ref to fetch |
| `-h`, `--help` | Optional on the main parser and each subcommand | Print the corresponding usage |

Requires Git on `PATH` and a current directory inside the intended checkout.
The exact comparison is `git diff --name-status --no-renames -z <base>...<head> --`:
it compares the merge base with the head. The checkout must contain the refs
and history needed to find that merge base. CI checks out the full history
and supplies the PR base and head SHAs. The command reads the full Git diff;
it does not use a paginated list of changed files from GitHub. NUL-separated
paths preserve spaces, non-ASCII characters and newlines. Disabling rename
detection includes both the old and new paths; deletions also participate.

The result is `docs` only for a nonempty list containing exclusively:

- `README.md` and `ReleaseNotes.md`;
- `.md` files anywhere under `docs/`;
- `.svg`, `.png`, `.jpg`, `.jpeg`, `.gif` and `.webp` files under `docs/images/`;
- `docs/diagrams.css`, `docs/DoxygenLayout.xml` and `docs/mermaid.json`.

Path and extension matching is case-sensitive. Paths outside this documentation
set require `full` unless the exact light-mode validation below qualifies.
Unknown paths, mixed unqualified changes and an empty diff retain `full`.
A C++ example under `docs/` and a documentation processing script require
`full`; the separately audited native profile may still apply within that mode.

| Environment variable | Default | Effect |
|---|---|---|
| `GITHUB_HEAD_REF` | Unset or empty | Default for `--head-ref`; an empty identity cannot qualify release preparation |
| `GITHUB_OUTPUT` | Unset or empty | Append `mode`, `native_profile`, JSON arrays `targets`/`tests` and `ctest_regex` as UTF-8 output entries |
| `GITHUB_STEP_SUMMARY` | Unset or empty | If nonempty, append a Markdown heading, selection reason and changed-path count to this UTF-8 file |

Standard output is one JSON object with `mode`, `reason`, `paths`,
`native_profile`, `native_matrix`, `targets`, `tests` and the anchored exact-name `ctest_regex`. The files
above are opened in append mode, so repeated calls append repeated entries.
Without these variables, no output files are written. A valid selection exits
`0`, including `full`. Argument errors exit `2`; Git or file-access errors
terminate unsuccessfully with a Python diagnostic.

### Hosted light modes

The local planner's `select_mode` remains `docs`/`full`. Hosted selection adds:

- `tooling`: at least one changed path must be explicitly listed in
  [`hosted_tooling_paths`](../tools/ci/check_contracts.json); every other path
  must be on that list or be recognized documentation. All changes must have
  status `M`, except `A` is accepted only for the two exact bootstrap entries in
  `hosted_tooling_additions`: `tools/release/qualification.py` and
  `tools/ci/test_release_qualification.py`. Every file must be present and regular
  with no symlink in its path. The exact modified-file list also includes
  `tools/package/bundle.cmake`, `tools/package/common.cmake`,
  `tests/bundle_script_test.cmake`, the named CI Python/JSON files and the
  WASM/release workflows; it excludes native `.github/workflows/ci.yml`.
  Documentation alone retains `docs`. Other additions, deletions, renames or
  unqualified paths reject `tooling`; this is not a wildcard for future files.
- `release-metadata`: the head branch must exactly match
  `task/PRTLS-<number>-BUILD-prepare-release-v<version>` (including a supported RC
  suffix). There must be one preparation commit whose sole parent is exactly
  `--base`, with the exact task/tag commit title. Only modified, present
  `CMakeLists.txt`/`ReleaseNotes.md` may change. The selector calls the official
  `tools/release/start.py` validation to check version, dated notes and the exact
  canonical transformation preserving the notes body. Any additional file,
  content change or failed identity check falls back to `full`. Release-shaped
  branches that fail validation also retain `full`.

Both modes return `native_profile=none`, empty `targets`/`tests` and an empty
CTest regex. Docs still run; naming and native jobs may be skipped. The final
gate additionally executes `tests/release_metadata.py`, `tests/release_publish.py`
and `tests/release_start.py` offline and rejects a failing fixture. `tooling`
also requires CMake on `PATH` to run `tests/bundle_script_test.cmake` in a
temporary directory, without a native compiler or native compilation. `release-metadata` retains only the three Python
fixtures here. Existing
`docs` behavior is unchanged, including its legacy `native_profile=full` output;
that value does not schedule native jobs in docs mode. Source, headers, CMake
and unknown changes retain full checks except the exact release transformation
above. These modes do not change release publication qualification and do not
establish a measured timing improvement.

### Audited hosted native profiles

Within `full`, `native_profile` is `full`, a registered hosted profile, or
`related` for a union of focused profiles.
Exact path allowlists and test/target mappings live in
[`hosted_profiles`](../tools/ci/check_contracts.json), separately from the local
planner's contract registry. Only present regular files with Git status exactly
`M` qualify.

#### File dialog

All native paths for `file-dialog` must be one of:

- `src/models/file_dialog.cpp`;
- `src/widgets/ui_file_dialog.cpp`;
- `tests/file_dialog.cpp`;
- `tests/ui_file_dialog.cpp`;
- `docs/examples/guide_file_dialog.cpp`.

Recognized documentation changes may accompany them. Outside the light-mode
validation above, headers, shared styles, CMake files, workflows, vendor files,
unknown paths, additions, deletions, renames, missing files and an empty diff
retain `native_profile=full`.

These native profiles retain naming, strict EN/RU docs and Windows MSVC/Linux GCC
Debug jobs. The focused profile builds `portals_core`, the in-tree
`portals_consumer` and the mapped test targets. It runs ten exact CTest names:
`portals.file-dialog`, `portals.ui-file-dialog`, `portals.ui-ref`,
`portals.ui-layout`, `portals.ui-click`, `portals.ui-scene`,
`portals.focus-layout`, `portals.style`, `portals.raster_paint` and
`portals.docs-file-dialog-help`. The workflow checks the configured inventory
against this exact set before running it, then runs the in-tree consumer
executable separately. The full profile keeps the complete configured CTest
suite, package/relocation checks and the separate standalone consumer build/run.
Release qualification retains its full four-configuration matrix.

Native builds use the [sequential category measurement](#tool-build-phases)
with two jobs; phase receipts are evidence of that run and do not establish
coverage of omitted tests. This profile is an implementation candidate;
no timing improvement is claimed before measured hosted runs.

#### Windows Debug file-dialog qualification budget

Hosted Windows Debug PR checks reuse the existing release qualification budget
of 120 seconds for the complete `portals.ui-file-dialog` CTest. Its native
19,501-name fixture includes filesystem setup and cleanup as well as all
45 UI cases; the source checkout's aggregate 30-second budget has timed out
on hosted Windows during this file work. This changes neither the assertions
nor the library's memory limits or SDK compiler flags.

The workflow verifies the effective property before building. The source
CTest default remains 30 seconds; Linux, other configurations and other tests
retain their properties. Failed earlier runs remain failed and are not
silently retried. See the [release qualification policy](releasing.md).

#### Related test and guide changes

Small means a qualified dependency scope, not a line-count threshold. The
`hosted_leaf_profiles` registry lists existing standalone C++ test sources and
finite executable guide examples. Only modifications to present regular files
qualify. Each entry selects its entire registered CTest suite and corresponding
executable; CMake builds the executable's dependencies. Several qualified scopes
are combined into one `related` plan. This does not build every example, the
relocated SDK consumer suite, or the standalone source consumer.

The existing `sixel-tests` profile builds the encoder test and its dependencies,
then runs the whole `portals.sixel` CTest. Test-only file-dialog edits use leaf
profiles; production file-dialog edits retain their broader qualified contract
and in-tree consumer. A consumer runs only when explicitly selected as a target.

For modifications to `examples/loading_gallery/main.cpp` or
`examples/progress_effects/main.cpp`, the gallery profiles select only the
corresponding executable and its registered CTest checks on Windows and Linux.
Changes to both select their union. Documentation changes still require docs;
shared gallery headers, CMake files, additions and deletions require the full
native plan. The usual naming check remains required. Release qualification is
unchanged. This policy does not itself measure the new profile's runtime.

The workflow verifies target existence, every source's target owners and CTest
registrations from the actual CMake File API on each platform before building.
After building it additionally verifies each CTest executable against the target
artifact. A profile cannot silently acquire an unrelated fixture or test
dependency. Included `.cpp` sources are shared; unresolved macro includes prevent
standalone-source qualification. The selector then chooses the full plan; the full
audit records uncertainty as a diagnostic and still runs the complete suite. Full native CI audits every registry entry in the same build.

Pure focused native changes set `docs_required=false`; recognized documentation
changes retain strict EN/RU docs and links. Naming remains dependency-based for
changed C++ sources, not a whole-project pass for a leaf edit. Its unsafe/unknown
input fallback stays full. Shared headers, CMake, toolchains, unknown scopes,
added/deleted files and invalid/missing/symlinked inputs retain full checks.
Release qualification retains its complete matrix and installed SDK checks.

The selector emits `related_profiles` as a JSON list alongside exact targets,
tests and anchored regex. The gate rejects incomplete or inconsistent unions,
failed/cancelled selected jobs and skipping required docs. The internal
`tools/ci/native_selection.py` helpers are called by the workflow; they configure
no projects, compile nothing and raise on missing or inconsistent evidence.
Their regression fixtures are in `tools/ci/test_native_selection.py`.
Selecting fewer targets does not establish a measured performance improvement.

### Validate results

`gate` takes no options of its own. It requires `CI_NEEDS`, a JSON object in the
GitHub Actions `needs` format. Example of successful documentation-only results:

```powershell
$env:CI_NEEDS = '{"changes":{"result":"success","outputs":{"mode":"docs"}},"docs":{"result":"success"},"naming":{"result":"skipped"},"smoke":{"result":"skipped"}}'
try {
  python tools/ci/checks.py gate
} finally {
  Remove-Item Env:CI_NEEDS
}
```

Run this example in a shell without an existing `CI_NEEDS` value. The workflow
sets the variable for its gate step from `toJSON(needs)`.

| Field | Required value |
|---|---|
| `changes.result` | `success` |
| `changes.outputs.mode` | `docs`, `tooling`, `release-metadata` or `full` |
| `changes.outputs.native_profile` in `full` mode | `full` or a qualified profile in the hosted registry |
| `docs.result` | `success`, or `skipped` only for a qualified focused native plan with `docs_required=false` |
| `naming.result`, `smoke.result` in `full` mode | Both `success`; Windows-terminal naming is mandatory inside Windows smoke instead |
| `naming.result`, `smoke.result` in `docs`, `tooling`, `release-metadata` | Each `success` or `skipped` |

Missing results, failure, cancellation or a skipped required job reject the
gate. `tooling` and `release-metadata` must also pass the three offline release
fixtures listed above; `docs`/`full` do not repeat them here. On success the
command prints `All selected checks succeeded` and exits `0`.
Missing `CI_NEEDS`, invalid JSON, invalid result structure or rejected jobs
terminate unsuccessfully with a Python diagnostic; argparse errors exit `2`.
It does not write reports or use `GITHUB_OUTPUT` or `GITHUB_STEP_SUMMARY`.

### Selector regression tests

[Test source: test_checks.py](../tools/ci/test_checks.py) has no project-specific
CLI options. Use unittest discovery as shown in the command table; standard
unittest options control verbosity and test selection. Requires Python and Git
on `PATH`. Tests call `select` and `gate` against fixtures, initialize temporary
repositories and set repository-local test identities there. They do not
configure the working checkout or push anything. Temporary directories are
removed on completion. Results are printed by unittest: `0` means success,
`1` means test failure or error; invalid CLI usage exits unsuccessfully.

## HTML link checker

[Source: check_links.py](../tools/docs/check_links.py). Run after the documentation
target finishes:

```powershell
python tools/docs/check_links.py build/documentation/docs/html
```

The only accepted argument is one positional path to an existing generated
HTML directory. There are no switches, defaults or dedicated environment
variables. `--help` / `-h` prints usage without scanning files. It recursively reads UTF-8 `*.html`
files and collects `href`, `src`, `id` and legacy anchor `name` attributes.
For local references it checks target existence and, for parsed HTML targets,
fragment existence after URL decoding. External URLs are skipped and never
requested. CSS references, JavaScript-generated links and the content of
non-HTML targets are outside this check. Relative paths are resolved from
the referring page and can refer outside the supplied directory.

It prints a JSON object with `html_files`, `local_links_checked` and `broken`.
Each broken entry contains the source page relative to the HTML root, original
link and `missing file` or `missing anchor`. It does not modify the HTML.
Exit `0` means no broken local links; `1` means broken links, an invalid
directory or no HTML files; `2` means invalid CLI syntax. Input/read errors also terminate
unsuccessfully with a Python diagnostic.

<a id="tool-documentation"></a>

## HTML finalization

The supported documentation build runs finalization automatically:

```powershell
cmake -S . -B build/documentation -DPORTALS_BUILD_DOCS=ON
cmake --build build/documentation --target portals_docs
python tools/docs/check_links.py build/documentation/docs/html
```

Configuration requires CMake 3.24+, the project's C/C++ toolchain, Doxygen 1.18+
and Mermaid CLI (`mmdc` or `mmdc.cmd` on `PATH`); CMake locates Python 3.10+.
`PORTALS_BUILD_DOCS` defaults to `OFF`. A successful target produces
`<build>/docs/html` and `<build>/docs/portals.tag`. It does not publish them.

<a id="tool-html-processor"></a>

### HTML processing and CMake highlighting

[Source: finalize_html.py](../tools/docs/finalize_html.py). For diagnosing a
generated copy, its complete CLI is:

```powershell
python tools/docs/finalize_html.py build/documentation/docs/html build/documentation/docs/portals.tag --language-sites ru=build/documentation/docs/portals-ru.tag
```

| Argument | Required/default | Meaning |
|---|---|---|
| `html` | Required positional path | Existing Doxygen HTML directory to modify |
| `tag_file` | Required positional path | Doxygen XML tag file from the same documentation build |
| `--language-sites CODE=TAG ...` | Optional; omitted for a single-site diagnostic | Finalize all configured language sites, using the default tag plus one tag per additional language |
| `-h`, `--help` | Optional | Print usage and exit |

Paths resolve from the current directory. There are no dedicated environment
variables. Keep the processor in its checkout: it finds repository sources
relative to its own file. This is an in-place processor for generated output;
use a disposable build directory when investigating its behavior.

It processes the main page and guide pages listed in the tag file, then:

- links inline class, struct and concept names when the tag file resolves them
  unambiguously, preserving existing links and code blocks;
- resolves supported relative Markdown links and copies linked repository
  sources into `html/source/<repository-path>` for offline use; source copies
  must resolve inside the checkout;
- initializes local search for recognized Doxygen layouts missing the configuration element; layouts that provide it keep their own initialization;
- sets root `lang` and `xml:lang` from the configured site language; the single-site diagnostic retains filename-based detection;
- colors recognized plain CMake fragments using Doxygen CSS classes;
- adds guide headings through level three to the navigation tree and rebuilds
  navigation-index chunks of up to 250 entries while retaining API entries.

CMake coloring recognizes selected command signatures and applies simple
line-based token rules for commands, `${variables}`, quoted strings and `#`
comments. It is not a complete CMake parser; bracket strings and bracket
comments are not handled as multiline constructs. Ambiguous short type names
remain unlinked. The processor does not check external URLs or validate all
resulting links; run the link checker afterwards.

It rewrites guide HTML, `navtreedata.js`, generated `navtreeindex*.js` and the
recognized shared `search/search.js`, and
copies referenced source files. Standard output is JSON with `guide_pages`
and `unambiguous_types`. Success exits `0`, CLI errors `2`; malformed XML,
missing navigation data or read/write failures terminate unsuccessfully with
a Python diagnostic. There is no rollback for a partially processed tree;
regenerate the documentation after a failure.

### Language build preparation

[Source: prepare_languages.py](../tools/docs/prepare_languages.py) runs during
CMake configuration:

```powershell
python tools/docs/prepare_languages.py docs/languages.json docs/DoxygenLayout.xml --output build/documentation/languages
```

The positional `docs/languages.json` selects language metadata;
`docs/DoxygenLayout.xml` supplies navigation per language; `--output`
names the generated configuration directory. All three paths are required and
resolve from the current directory. `--help` needs no inputs and does no work.
The helper writes `languages.cmake` and `layout-<code>.xml`, replacing existing
outputs. It does not invoke Doxygen or access the network. Success exits `0`,
invalid data or I/O exits `1`, invalid CLI syntax exits `2`.

Doxygen also invokes its internal filter mode with `manifest`,
`--filter-language CODE`, `--source-root ROOT` and `--filter-input FILE`. The
filter writes the source to stdout, converting links to another language into
HTML links for later resolution. It preserves source Markdown and code blocks.
This mode does not write configuration files. No dedicated environment variables
are used in either mode.

The internal [language_site.py](../tools/docs/language_site.py) is called by the
HTML finalizer after every configured language has been built. It reads the
manifest, tag files and HTML, rewrites language links, adds the page selector and
creates redirects for old translated URLs. Invalid inputs or I/O fail the build;
regenerate the site after failure. It has no separate CLI.

### Processor regression tests

[Test source: test_finalize_html.py](../tools/docs/test_finalize_html.py) uses
unittest with no project-specific options or environment variables. The
discovery command above checks portable source links, inline type linking,
ambiguous names, page-language metadata, guarded search initialization, CMake text preservation and navigation/idempotence against
temporary fixtures. It does not require Doxygen or Mermaid and does not
process the real documentation tree. A writable system temporary directory
is required; fixture directories are removed after the tests. Unittest prints
results; exit `0` means success, `1` means failure or error.

## Internal CMake helpers

These files implement configured build targets. Invoke the owning target
instead of treating their internal variables as standalone CLI options.
They have no project-specific environment-variable interface.

| Helper | Caller and inputs | Result and failure behavior |
|---|---|---|
| [FinalizeDocumentation.cmake](../cmake/FinalizeDocumentation.cmake) | `portals_docs` post-build command sets `HTML_DIR` to `<build>/docs/html`; no default | Includes diagram finalization, copies the linked source/license notices and fixes recognized Doxygen index/link defects in place. Rejects missing/non-directory `HTML_DIR` and unrecognized index structures with a fatal CMake error. Source paths are relative to the helper's checkout. |
| [FinalizeDiagrams.cmake](../cmake/FinalizeDiagrams.cmake) | Included by `FinalizeDocumentation.cmake`, inheriting `HTML_DIR` | Scans top-level HTML pages and replaces Doxygen Mermaid SVG objects with responsive images. Requires referenced SVGs to contain a recognized `viewBox` and accessibility `title`; missing dimensions/title fail the build. Rewrites changed HTML; SVG files remain available. |
| [TestProcesses.cmake](../cmake/TestProcesses.cmake) | Included during configuration only when `WIN32` and `PORTALS_BUILD_TESTS` are true. CMake calls `portals_configure_test_processes(directory)` with the current source directory; `directory` has no default | Recursively visits executable targets already defined in that directory and its subdirectories, adding the test process setup source. It changes build target sources, then those sources are compiled during the normal build. |

The Windows setup is [test-owned source](../tests/support/no_dialogs.cpp).
It suppresses interactive system/CRT error dialogs, sends fatal CRT reports
to standard error and terminates the affected test process. It is not linked
into the core library. Validate its behavior through the configured CTest
case after building a Windows test-enabled tree:

```powershell
ctest --test-dir build/windows-msvc-debug -C Debug -R '^portals\.test-processes$' --output-on-failure
```

This test has a 40-second CTest timeout. Its probe and CMake driver are
[test-owned implementation files](../tests/no_dialogs.cmake); the supported
entry point is CTest. Successful CMake helper execution returns success to its
caller; fatal CMake errors fail the owning configure/build command.

## Installed-package Debug information

The installed-package fixture checks a relocated SDK through a separate consumer build.
`PORTALS_PACKAGE_CONSUMER_EMBEDDED_DEBUG_INFO=ON` selects full `/Z7` information for
that consumer's MSVC Debug compilation (CMake 3.25+). It leaves the SDK producer,
assertions, `/MDd`, `/Od`, `/RTC1`, header checks and runtime tests unchanged. The option
is OFF by default; Windows CI enables it. RelWithDebInfo retains ProgramDatabase
information, while Release has no added debug-format flag. The existing GNU-only
`PORTALS_PACKAGE_CONSUMER_MINIMAL_DEBUG_INFO` option is a separate setting.

The fixture prepares and builds the consumer in two target groups, then performs a
default build before running the existing tests. The groups cover the default target
inventory and leave expected-failure targets to their diagnostic tests. With Ninja,
the final build also checks its build log for unexpected work; other generators run
the same default build but do not provide that no-work check. Each phase keeps the
existing timeout budget: the two-configuration fixture uses twice the single-configuration
budget.

The compiler stores `/Z7` symbols in object files; this is not reduced symbol detail.
The linker can still generate its ordinary executable PDB. Build time depends on the
compiler and runner; the format setting alone does not establish a speedup.

The relocated test consumer defaults `CMAKE_LINK_DEPENDS_USE_LINKER` to `OFF`
to avoid repeated links from linker dependency metadata on archive paths with
spaces. Explicit parent `ON` or `OFF` is forwarded unchanged. This fallback does
not change the SDK producer or ordinary installed-package consumers.

## Code-language catalogue {#tool-code-language-catalogue}

`tools/generate_syntax_catalog.py` regenerates the shared language/keyword data
from explicit pinned Lexilla and SciTE source directories. It downloads nothing;
only the requested output file and its parent directory may change. Missing or
incomplete upstream inputs fail before replacing output. Upstream paths are required;
`--keyword-facts` defaults to the reviewed local
`vendor/code-language-data/keyword-facts.json` and never fetches its cited URLs.

```powershell
python tools/generate_syntax_catalog.py --help
python tools/generate_syntax_catalog.py --lexilla-dir PATH --scite-dir PATH --output vendor/code-language-data/catalogue.inc
python tests/generate_syntax_catalog.py
```

Exit0 means success/help,1 invalid source data or I/O,2 invalid arguments.
After regeneration review the data and update the [manifest and license notice](../vendor/code-language-data/README.md).
See [the catalogue API](code-languages.md); catalogue membership is not runtime qualification.

## Native word-hyphenation tables {#tool-hyphenation}

`tools/generate_hyphenation.py` converts the pinned local RU/EN TeX pattern files
into private immutable C++ arrays. Python 3.10 or newer is needed only for regeneration;
ordinary builds consume checked-in tables. It requires no TeX, network access or runtime dictionary.

```powershell
python tools/generate_hyphenation.py --help
python tools/generate_hyphenation.py --check
python tools/generate_hyphenation.py
python tests/generate_hyphenation.py
```

`--source-dir` defaults to `vendor/hyphenation/upstream` in the source checkout;
only the exact pinned SHA256 inputs are accepted. `--output-dir` defaults to
`vendor/hyphenation/generated`. Normal generation creates that directory and
overwrites `en_us.inc`, `ru.inc` and `manifest.json`; it preserves all other files.
`--check` compares outputs without writing. `--help` and `--help-ru` work without
inputs or output directories and have no side effects. Exit codes: 0 for success/help,
1 for input/I/O errors or a check mismatch, 2 for invalid CLI arguments.
[Data authors, licenses and transformation](../vendor/hyphenation/README.md).

## Private code lexers {#tool-code-lexers}

`tools/generate_code_lexers.py` produces the pinned private-namespace lexer
implementation from an explicit upstream tree, trusted input manifest and reviewed
patch. All inputs are local; no build hook downloads or regenerates sources.

```powershell
python tools/generate_code_lexers.py --help
python tools/generate_code_lexers.py --lexilla-root PATH --trusted-inputs vendor/lexilla/trusted-inputs.json --dmis-patch vendor/lexilla/lexilla-dmis-in-place.patch --output NEW_PATH --dry-run
python tests/generate_code_lexers.py --lexilla-root PATH --work-root TEMP_PATH
```

All generator paths are required. The test driver defaults its repository inputs
and uses system temporary storage unless `--work-root` is supplied. Exit 0 means
success/help, 1 means validation or I/O failure, and 2 means invalid arguments.
Validation precedes output creation; a write failure may leave a partial new
output directory. Existing output is never replaced. See the [vendor contract,
modifications and licenses](../vendor/lexilla/README.md).


### Windows terminal PR profile

An exact modification-only diff containing `src/terminal/windows.cpp` and/or
`tests/terminal_windows.cpp` selects `windows-terminal`. Recognized documentation
may accompany it. The native matrix contains Windows MSVC Debug only: build
`portals_core` and `portals_terminal_windows`, then run the complete
`portals.terminal.windows` and `portals.terminal.windows.raster-probe` suites.
No examples, package consumers, standalone consumers, Linux or WASM builds are
scheduled for that profile. Documentation is still checked when documentation
changes. Other native profiles cannot be mixed into this platform-only profile.
Shared headers, build files, unknown paths, additions, deletions, renames and
missing files fall back to the existing broader policy. General changes and
release qualification retain their full platform/build/test requirements.

Windows naming runs inside the Windows native job for this profile and for full
native changes. The separate Linux naming job is skipped only for
`windows-terminal`; a successful native job includes a mandatory Windows naming
step. It checks both Windows translation units even for a test-only diff.
The checker first proves that an invalid identifier under `_WIN32`, using
`windows.h`, is rejected and its corrected form passes. Parse errors remain
failures. A missing required translation unit or incomplete receipt fails.
The Linux full-profile registry audit explicitly excludes this Windows-only
profile; the Windows audit includes it.

```powershell
python tools/ci/windows_naming.py --help
python tools/ci/windows_naming.py --build-dir build/windows-msvc-debug --clang-tidy clang-tidy
python tools/check_naming.py build/windows-msvc-debug --source src/terminal/windows.cpp --source tests/terminal_windows.cpp --jobs 2
```

`windows_naming.py` requires Windows, an initialized MSVC x64 environment,
clang-tidy and a configured compilation database. Both named options are required;
there is no default build or tool. It runs checks without fixes or project builds,
removes temporary control sources and overwrites logs/timings beneath
`BUILD/windows-naming`. Exit 0 means the controls and both sources passed;
invalid CLI/platform input exits 2; tool, I/O or coverage failures exit nonzero.
Help needs no build, compiler or Windows host. CI retains the evidence in the
native artifact for 14 days. `check_naming.py --source` is repeatable, requires
present eligible database entries and cannot be combined with `--base/--head`.
The default and affected-selection modes remain unchanged.

The selector also emits `native_matrix` JSON. The final gate requires its exact
Windows matrix and exact target/test scope for `windows-terminal`; the mandatory
Windows job must succeed. Changes to the shared CI workflow itself use full CI,
so the profile does not exempt its own implementation from qualification.
No timing reduction is claimed until an actual eligible PR is measured.
