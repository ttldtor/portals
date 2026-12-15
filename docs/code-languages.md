# Shared code-language catalogue

Include `<portals/code_language.hpp>` and link `portals::core`.
`codeLanguageProfiles()` returns immutable process-lifetime metadata. Resolve
source hints and authored fence labels through `canonicalCodeLanguage()`;
`D`, `F#`, `fsharp`, `C++` and `python3` are recognized examples. Unknown names
return an empty view. Lookup does not allocate or inspect source content.

The catalogue contains languages, data formats and explicit family profiles.
A listed name does not assert backend availability, complete grammar coverage,
streaming state recovery or exact colors for an arbitrary source fragment.
These are separate execution contracts. Aliases do not add catalogue entries.

## Regenerating the data

`tools/generate_syntax_catalog.py` is an offline developer tool:

```powershell
python tools/generate_syntax_catalog.py --help
python tools/generate_syntax_catalog.py --lexilla-dir PATH --scite-dir PATH --output vendor/code-language-data/catalogue.inc
```

The input directories must match the revisions in the checked-in manifest.
The tool writes only the requested output file and creates its parent directory.
It performs no downloads. Exit0 means success/help,1 invalid upstream data or I/O,
and2 invalid arguments. Review regenerated content and update its manifest hash.
There are no implicit upstream-directory or output defaults.

See the [data notice](../vendor/code-language-data/README.md) for provenance and license.


Supplemental first-party keyword facts live in `vendor/code-language-data/keyword-facts.json`.
The generator reads that local file by default; `--keyword-facts PATH` selects another
reviewed file. Source URLs are provenance only and are never downloaded. Malformed
JSON, list indices or tokens fail before the output is replaced. Upstream directory
and output paths remain explicit. Review fact changes together with their sources,
regenerate the catalogue, and update both incorporated-file hashes in the manifest.

## Shared style roles

`codeStyleRole(lexer, style, tags, name)` returns a static `syntax.*` role key.
Runtime tags/names take precedence. Only when both are empty does the function
look up the numeric style in the pinned Lexilla `LexicalStyles.iface` data.
This covers legacy modules including D and F#, without format-specific tables.
Unknown styles return `syntax.normal`; metadata lookup does not run a lexer or
turn a provisional fragment into an exact result. The same role keys can be
interned in `TextAnnotations` and projected into application styles.

`findCodeLanguage()` borrows the same static profile entries. The immutable
`codeLanguageAliases()` table and `codeLanguageKeywords()` lists let consumers
reuse canonical spellings and NUL-terminated backend keyword facts. Reader uses
these APIs instead of keeping a generated catalogue. D keyword facts include
modern D2 spellings from the [language reference](https://dlang.org/spec/lex.html#keywords).
The historical `ps` spelling identifies PostScript; use `powershell` or `ps1` for PowerShell.
