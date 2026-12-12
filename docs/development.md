# Developing Portals {#development}

[Русская версия](ru/development.md)

This chapter is for library contributors. To write an application instead,
start with the [documentation guide](index.md).

## Choose a developer tool

The [tool catalog](developer-tools.md) lists entry points by task, with complete
parameter references for build/CI/documentation, measurements, packaging and
releases. It also identifies internal helpers and private workspace scripts.

## Verify changes

Use a task preflight to find failures early, then retain integration and milestone
qualification for the applicable scope. A local subset is never evidence that
the omitted runtime contracts passed.

| Level | Checks and evidence |
| --- | --- |
| Task | Explicit changed-contract regression/negative cases, format/static checks, relevant public consumer and docs; pure documentation uses strict docs/links rather than invented runtime targets |
| Integration | For runtime/API changes: MSVC and GCC Debug/Release presets, full configured CTest, installed/relocated and standalone consumers, naming/static checks, strict EN/RU docs; applicable sanitizer/lifetime checks |
| Milestone | Integration plus supported-platform native terminal smoke, comparable benchmarks and limitations, SDK qualification, delivered docs artifact/browser checks and independent review |

The [local check planner](developer-tools-build.md#tool-check-plan) provides an
auditable focus order from exact contracts and a real CTest inventory. Its bounded
pilot does not qualify runtime test exclusions: C++ changes remain full plans.
Only registered non-C++ Python fixtures may narrow task preflight. Added,
deleted, renamed, unknown or uncovered files fall back to full. Integration and
milestone obligations persist; unavailable checks stay NOT_RUN. This local
policy is separate from the [audited hosted native profiles](developer-tools-build.md#tool-ci),
which permit a bounded file-dialog selection while retaining both Debug platforms,
naming and strict documentation checks.

### Final integration qualification

For a final runtime/API qualification, configure and build each native preset
on its matching host, then run its complete configured CTest suite. The four
presets are `windows-msvc-debug`, `windows-msvc-release`, `linux-gcc-debug` and
`linux-gcc-release`:

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug

cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release

cmake --preset linux-gcc-debug
cmake --build --preset linux-gcc-debug
ctest --preset linux-gcc-debug

cmake --preset linux-gcc-release
cmake --build --preset linux-gcc-release
ctest --preset linux-gcc-release
```

Run each group on its matching host. The MSVC presets require an initialized
Visual Studio developer environment.

The bundle-script fixture uses a fresh child directory under `TMPDIR` when
that environment variable is nonempty and names an existing directory. With
`TMPDIR` unset or empty, it uses the build directory. This selects scratch
storage without changing the registered timeout or contract checks. The test
prints the selected path before staging and leaves the directory for diagnosis.

Do not pass `-R`, `-E` or another selection to this final CTest run: `ctest
--preset` runs all tests registered by that configure, including the installed
`portals.package-install` test that relocates the SDK and builds a fresh consumer.
A selected preflight is useful for iteration, but it does not replace this full
run.

The integration expectation also includes the separate standalone consumer.
On Linux, configure, build and run it with:

```powershell
cmake -S examples/consumer -B build/consumer -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/consumer
./build/consumer/portals_consumer
```

On Windows, use Ninja with the Debug configuration:

```powershell
cmake -S examples/consumer -B build/consumer -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/consumer
.\build\consumer\portals_consumer.exe
```

Check the remaining integration expectations, including naming/static checks, strict
English and Russian documentation with links, and applicable sanitizer and
lifetime checks, in the [contract registry](../tools/ci/check_contracts.json).
The PR workflow currently runs only Windows/MSVC Debug and Linux/GCC Debug in
its build/test matrix. In particular, Release presets require their own runs;
the current CI matrix does not qualify Release.

Use [headless testing](testing.md) for the normal test suite, naming checks
and terminal fixtures. [Fuzzing](../fuzz/README.md) describes the bounded input
and text targets and sanitizer setup. Automated checks must finish without
requiring someone to dismiss a window.

## Evaluate changes to the API

[Source comparison tool](compactness.md) and [quality measurements](quality.md)
are contributor references.

[Managed API measurements](managed-performance.md) records equivalent workloads,
raw samples and known scaling limits. [Design scenarios](api-design.md) are exploratory material, not the entry
point for current applications.

## Extend the UI API

For widget construction and layout, start with the public headers
[`ui_controls.hpp`](../include/portals/ui_controls.hpp),
[`ui_layout.hpp`](../include/portals/ui_layout.hpp), and
[`ui_primitives.hpp`](../include/portals/ui_primitives.hpp). Keep each subject
header independently includable; use [`ui.hpp`](../include/portals/ui.hpp) only
as the compatibility umbrella for broad application code. The recipes are
header-dependent, so a changed consumer handler rebuilds its translation unit;
it does not require rebuilding an installed SDK.

For reference and property behavior, read [`ui_ref.hpp`](../include/portals/ui_ref.hpp)
and the existing [`property` tests](../tests/property.cpp) and
[`ui_ref` tests](../tests/ui_ref.cpp). For scene factories and resource behavior,
start with [`ui_scene_resource.hpp`](../include/portals/ui_scene_resource.hpp),
then follow the parser and preparation implementation in
[`ui_scene_resource_parse.cpp`](../src/widgets/ui_scene_resource_parse.cpp) and
[`ui_scene_resource_prepare.cpp`](../src/widgets/ui_scene_resource_prepare.cpp).
Keep parsing and preparation within the existing synchronous scene lifecycle.

Control defaults and recipe overrides share the leaf-field map in
[`ui_control_context.cpp`](../src/widgets/ui_control_context.cpp). Preserve both
merge contracts when adding a field: control-context merging keeps per-leaf
provenance, while recipe merging replaces its origin metadata after applying
engaged values. False and zero remain valid overrides. Keep field visitation
and potentially throwing copy order stable; extend the existing control-context
and control-defaults tests.

Extend the focused tests beside the behavior: for example,
[`ui controls`](../tests/ui_control_defaults.cpp),
[`ui layout`](../tests/ui_layout.cpp),
[`ui scene resources`](../tests/ui_scene_resource.cpp), and direct-header
consumer checks such as [`ui_controls_header.cpp`](../tests/package_consumer/ui_controls_header.cpp),
[`ui_layout_header.cpp`](../tests/package_consumer/ui_layout_header.cpp), and
[`ui_scene_pipeline_header.cpp`](../tests/package_consumer/ui_scene_pipeline_header.cpp).
These verify that supported public headers compile as consumer includes.

## Maintain the documentation

### Pull request checks

CI selects `docs` when every changed file is a recognized documentation input:
Markdown below `docs/`, images below `docs/images/`, `README.md`, `ReleaseNotes.md`,
or the documentation layout, stylesheet and Mermaid configuration. Strict
Doxygen HTML and local links/anchors are checked in every hosted mode.

Two additional hosted modes, `tooling` and `release-metadata`, retain docs and
run offline release-contract fixtures at the final gate while skipping naming
and native builds. `tooling` additionally runs the compiler-free bundle-script
fixture in an isolated temporary directory. New files qualify only at the two
explicit bootstrap paths `tools/release/qualification.py` and
`tools/ci/test_release_qualification.py`; other added, deleted, renamed or
symlink paths retain full checks. Exact path/status or release-preparation
validation is required; a branch prefix or version-looking CMake edit is insufficient.
The [selector reference](developer-tools-build.md#tool-ci) defines their limits.
The local planner's legacy `select_mode` still reports only `docs`/`full`.

Other changes select `full`, retaining naming and Windows MSVC/Linux GCC
Debug jobs. A separate `native_profile` chooses the complete native suite or
an audited `file-dialog` subset: only exactly modified, present paths listed in
`hosted_profiles.file-dialog` in `tools/ci/check_contracts.json` qualify, with
recognized documentation changes allowed alongside them. The subset builds core,
the in-tree consumer and mapped targets, runs ten contract CTest registrations
and then the in-tree consumer executable. Headers, shared styles, build scripts,
workflows, vendor, unknown/new/deleted/renamed files and an empty diff retain the
full native profile. The full profile retains the complete CTest/package matrix
and separate standalone consumer build/run. Release qualification retains all
four configurations. See the [selector and build measurement reference](developer-tools-build.md#tool-ci)
for exact paths, tests and fail-closed selection. This is an implementation
candidate; measured hosted runs must establish any timing improvement.

The separate [WASM workflow](../.github/workflows/wasm.yml) runs Release on PRs
that touch `CMake*`, `cmake/`, `include/`, `src/`, `vendor/`,
`examples/wasm_gallery/`, `tests/wasm_gallery/`, `LICENSE.txt`, the WASM/release
workflows, or the exact
selector dependencies `tools/ci/checks.py`, `tools/ci/check_contracts.json`,
`tools/release/start.py` and `tools/release/metadata.py`. Dedicated Node and
Playwright tests under `tests/wasm_gallery/` trigger it; unrelated/native tests
elsewhere under `tests/` and `tools/package/` alone do not. It has no `main` push
trigger. An exactly validated release-preparation PR skips this WASM build;
ordinary source changes retain it. Path selection uses the accumulated PR diff,
not just its newest commit: an earlier source change keeps a later tooling-only
commit within WASM scope. See [GitHub's diff comparison rules](https://docs.github.com/en/actions/reference/workflows-and-actions/workflow-syntax#git-diff-comparisons).
Manual runs and reusable calls default to full Debug+Release through
`full_matrix=true`. Release publication calls the reusable workflow for the
exact prepared commit and requires its success; see [release qualification](releasing.md).

`CI result` runs after all jobs, including when a dependency fails. It rejects
failed selection and any selected job that fails, is cancelled or is skipped.
Repository branch protection must require `CI result`; requiring only the
conditional build jobs does not enforce the documentation check. When adopting
this workflow, add that required check after its first run. PR checks do not
publish Pages or create releases. Markdown code blocks are rendered, but are
not automatically compiled by the documentation job.

Run the selection and gate regression tests locally with:

```powershell
python -m unittest discover -s tools/ci -p test_checks.py -v
```

The naming job caches downloaded Debian packages, not installed tools or check
results. It always refreshes signed APT metadata, validates restored archives
against its SHA256 values and installs the same toolchain. Missing, obsolete or
corrupt archives are downloaded again. The cache key includes the runner platform,
architecture and package policy fingerprint. Cache availability is optional;
all translation units are checked on both hits and misses. See the
[APT cache validator](developer-tools-build.md#tool-apt-cache).

`Warm naming package cache` prepares the default-branch cache shared with PRs.
It runs when its action, workflow or validator changes on `main`, or manually
through Actions with `main` selected. It installs only the toolchain and does not repeat the project
test matrix. Use manual dispatch to refresh an evicted cache or changed package
candidates. A cache created only in a PR is not shared with unrelated PRs.

### Documentation content

Keep the [short library guide](index.md), [documentation contents](reference-map.md) and `docs/DoxygenLayout.xml` in agreement.
The short guide describes current usage; release notes, design sketches and dated
measurements keep their historical scope and link back to current contracts.
Use relative Markdown links that resolve in the checkout. When embedding a
compiled example with a Doxygen command, also provide a source link for GitHub
readers. Build `portals_docs` and run `tools/docs/check_links.py` as described in
[getting started](getting-started.md). Inspect the generated navigation as well
as checking links: a valid link does not establish a useful reading order.

Use fenced `mermaid` blocks for flow and ownership diagrams. The same Markdown
renders on GitHub and in Doxygen; do not maintain a separate hand-aligned ASCII
copy. Give each diagram an `accTitle` and an `accDescr`, keep labels short, and
prefer vertical flow or several smaller diagrams to one very wide graph.

The documentation build requires Mermaid CLI and renders SVG locally. Its
shared theme is configured in `docs/mermaid.json`. Diagrams scale down to the page width. The stylesheet adapts their SVG palette
to the active light or dark theme.
Check the generated images as well as parser success: valid Mermaid can still
produce an unreadable layout. Existing architecture SVG illustrations remain
ordinary image assets.

<a id="documentation-translations"></a>
### Languages and translation updates

The English source is `docs/<topic>.md`; its Russian translation is
`docs/ru/<topic>.md`. The relative topic path is the logical page name.
Keep existing page IDs and links stable. Each translated page links to the same
topic in the other language. Mark a link to untranslated material with its
language, such as **English**; do not redirect it to an unrelated landing page.

The short guide provides the quick start and a few next steps. Keep the full
task catalog in [user guides](guides.md), and group detailed contracts in the
[documentation contents](reference-map.md). Keep shared links in the same order
in EN/RU, and register pages in `docs/DoxygenLayout.xml`. Its large groups can
follow each language's reading path. Preserve the tutorial's shared source files
under `docs/examples/`; check code once and links in each language.

The header language links open the same topic in another language. A section
is retained when both pages define corresponding explicit IDs; otherwise the
link opens the page at its beginning. Missing translations are labelled in the
selector. Old Russian page URLs redirect into `ru/`; their fragments are retained.
Markdown language links continue to work when browsing the repository on GitHub.

Record the source revision in an HTML comment near the translated page's title.
The [Russian first-application tutorial](ru/first-application.md) is the pilot:

```text
<!-- translation-source: docs/first-application.md
source-revision: d6ef4e75340772de254ef7a2d7514856e5f8e7f5
status: current
-->
```

| State | Meaning and action |
|---|---|
| `current` | The translation was checked against the recorded source revision. When the source changes, compare and update both pages. |
| `outdated` | Source changes remain untranslated. Mark the translation as outdated visibly, link to the newer source language, and retain its last reviewed revision. |
| Missing | There is no translated page. Link to the available language and label it explicitly. |
| Not tracked | The page has no source-revision comment yet. Do not infer that it is current; add the comment after reviewing it. |

Before changing a translated topic, compare its source with the recorded revision:

```powershell
git diff d6ef4e75340772de254ef7a2d7514856e5f8e7f5 -- docs/first-application.md
```

The command includes working-tree source changes. Review changed explanations,
commands, API names, ownership/error conditions, TBD labels and milestones.
Update the translation and recorded revision together. If the source contains
uncommitted changes, record its revision after committing that source; do not
mark the translation current against a commit that lacks those changes. A changed
source requires this review even when the translation comment still says `current`.
The marker records a review; it does not detect drift automatically.

Keep Markdown current for its selected branch. Stable HTML follows the latest
release, and PR HTML is a preview. Release notes and measurements retain their
version/date scope. Before adding another language, choose its locale directory
and unique page IDs, add reciprocal links and navigation, and register it in `docs/languages.json` and `docs/DoxygenLayout.xml`.
The build generates a separate site and search index for each language.
Keep English as the default at the root. Test language links and legacy URLs
with the fixtures under `tools/docs/`.

Build `portals_docs`, check links, and inspect both themes. Confirm the root HTML
`lang` and `xml:lang`, language round trips, glossary definitions, API type links
and search routes to the tutorial and relevant contracts. Each language has its own navigation and search index. English HTML is at the
site root; Russian HTML is under `ru/`. C++ API reference remains in English,
with an explicit link from the Russian site. These checks
also apply to the local offline HTML directory. Translation state is maintained
in the translated Markdown; no separate catalog or generated translation is required.

## Licenses and provenance

Portals uses the Boost Software License 1.0 (`LICENSE.txt` in the repository root).
The [utf8proc provenance](../vendor/utf8proc/README.md) and
[license](../vendor/utf8proc/LICENSE.md) cover the private Unicode dependency.
The [Textual notice](../vendor/textual/README.md) identifies the adapted palette
colors and their MIT license. These notices also belong in distributed help
and packages.


User guides distinguish the implemented baseline from accepted direction and
proposed syntax. Mark every unavailable feature **TBD**, with its milestone and
owning task; an unscheduled importer or early slice keeps its schedule undecided.
Maintain English/Russian guide pairs together. Experimental compile-time APIs
have a separate reading path. New native examples show application code;
replay/check/stress fixtures remain test-owned. A candidate sketch must never be
presented as a compiling example or shipped API.
