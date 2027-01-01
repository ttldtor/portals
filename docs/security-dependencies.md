# Dependency inventory and published advisories

The source inventory in `tools/security/inventory.json` includes native libraries,
adapted code, embedded data, optional components and development dependencies.
It records the public identities used to query OSV. Metadata hashes are computed
from UTF-8 text with normalized LF endings, so Windows Git checkout conversion
does not invalidate the inventory.

| Developer command | Purpose and result |
| --- | --- |
| `python tools/security/dependencies.py --help` | Full English and Russian usage, defaults, limits, side effects and exit codes. No working inputs or network required. |
| `python tools/security/dependencies.py check` | Offline metadata and dependency coverage check. |
| `python tools/security/dependencies.py sbom --output NEW_FILE` | Offline CycloneDX 1.6 pre-build SBOM. The output must be new. |
| `python tools/security/dependencies.py audit --output NEW_FILE` | Query the public OSV service and retain a JSON report. Sends public commit hashes or Git repository/tag identities. |
| `python tools/security/test_dependencies.py` | Offline source-drift, pagination, failure and CLI contracts using temporary fixtures. |

The default source root is inferred from the script. `--root` overrides it.
`--inventory` selects a manifest relative to that root. The Python standard
library is sufficient. `audit` uses four concurrent queries, a 20-second request
timeout, at most three attempts per HTTP request and at most twenty pages per
component. Output files are never overwritten.

Exit codes are 0 for successful operation/help, 1 for advisory matches and 2 for
invalid arguments, metadata drift, filesystem errors or incomplete network
queries. A partial response, repeated pagination token or network failure cannot
produce a successful scan result. Withdrawn advisory records are ignored.

The workflow checks pull requests offline. It queries OSV on matching main
updates, weekly and through manual dispatch. The service receives no source
text, build artifacts, credentials or local paths. Actions use complete commit
identities, the checkout persists no credentials, and the workflow has only
read access to repository contents. Reports are retained for fourteen days.

## Coverage and updating dependencies

Every declaration of `FetchContent_Declare` in the configured CMake roots and
every immediate component directory in the configured vendor roots must have an
inventory entry. New declarations/directories fail validation until reviewed.
Changes to recorded metadata also fail validation. Review the new public
version, source URL, archive hash and selected build components before updating
the inventory's identity and normalized metadata SHA-256. A changed checksum
alone does not establish that the dependency selection was reviewed.

The SBOM declares incomplete composition. It covers the source selection before
configuration, including optional and development components, and does not
claim the contents or reachability of a particular shipped executable.
Record build options, SDK overrides, target OS and compiler/runtime provenance
with release evidence. Transitive identities without a separate revision remain
visible as advisory coverage gaps.

An advisory match requires maintainer triage against the selected source subset,
local adaptations and product configuration. The report retains identifiers,
aliases, summaries and references. No automatic dependency update or suppression
is performed. A no-match result only describes records returned by OSV for the
queried identities. OSV coverage, package metadata and upstream version mapping
are incomplete, so it cannot certify that a component is safe.

## Portals component selection

The inventory covers the top-level vendor directories and optional Drawing
component metadata. Native code, documentation assets, test libraries and static
palette/pattern data remain visible with their roles. Vendored subsets and
adaptations can differ from upstream, so public advisory matches require triage.
WHATWG data and Noto font data have incomplete upstream version metadata and are
listed as unqueried. Compiler runtimes and OS libraries require target-specific
build and release provenance.

Primary references are [OSV query and pagination](https://google.github.io/osv.dev/post-v1-query/)
and the [CycloneDX 1.6 JSON specification](https://cyclonedx.org/docs/1.6/json/).

## Русская справка

Реестр учитывает библиотеки, адаптированный код, данные и зависимости разработки.
Команда `check` проверяет метаданные и полноту покрытия `FetchContent`/vendor
без сети. Команда `sbom` создаёт предварительный состав CycloneDX 1.6, а `audit`
запрашивает опубликованные advisory по публичным ревизиям и тегам. Новые файлы
результатов обязательны, перезапись исключена. Изменение метаданных или появление
новой зависимости требует обновления реестра после проверки версии и источника.

Коды завершения — 0 для успеха и справки, 1 при совпадении advisory, 2 при ошибках
ввода, метаданных, сети или файловой системы. В запросы не входят исходники,
локальные пути, секреты и пользовательские документы. Для PR выполняются
автономные проверки без сети OSV, для main — проверка advisory, также еженедельно
и вручную. Полнота базы и транзитивных версий ограничена. Успешный запрос
без совпадений не доказывает отсутствие уязвимостей.
