# fast_float provenance

Pinned [fast_float v9.0.2](https://github.com/fastfloat/fast_float/releases/tag/v9.0.2),
commit `59cafef0c72a1d341484d89675eb97ef39efb370`. The nine headers and complete
MIT license (`LICENSE-MIT` in the source tree)
are unmodified upstream bytes. `manifest.json` records their immutable raw-file
origins, sizes and SHA-256 hashes. CMake verifies these files offline; Git text
conversion is disabled for this directory. No dependency download or generator is
needed to build Portals from its source archive.

This header-only implementation is private to the numeric parser on Apple libc++.
Apple's floating-point `std::from_chars` runtime symbols require macOS 26; the
adapter keeps Portals' earlier deployment target independent of those symbols.
Only `float` and `double` use this backend. Other platforms retain their native
standard-library conversion, and integral/long-double form constraints are
unchanged. No upstream types or include paths appear in the installed public
headers, exported targets or SDK consumer commands. There is no separate runtime
library. A scoped preprocessor namespace prefix keeps its private instantiated
symbols separate from applications using another fast_float version; the previous
macro state is restored, and the original upstream files remain unchanged.
The installed SDK retains this source record, manifest and MIT notice at
`share/Portals/licenses/fast_float-LICENSE-MIT.txt`.

The adapter preserves bounded ASCII/general-format parsing, exact suffix pointers,
rounding and range errors, with no allocation or locale access. It commits the
caller value only on success, including when a backend writes zero/infinity on a
range error. Widgets and forms retain their own full-consumption and finite-value
policies; the parser does not silently reject successfully parsed NaN/infinity.

`tests/floating_parse_contract.cpp` covers the private portable backend and the
exported adapter: grammar, suffixes, non-NUL ranges, error-value preservation,
signed zero, subnormals, maximum values, halfway rounding, finite bit-pattern
round trips, allocation/errno behavior and form codecs. On systems with the native
floating overloads it also compares pointer/error/successful-value results;
Apple's unavailable overload is deliberately not referenced by that comparison.
A non-C numeric locale is exercised when installed and reported when unavailable.

The upstream project offers MIT, Apache-2.0 and BSL-1.0 alternatives; this copy is
redistributed under MIT. Portals' own BSL-1.0 license is unchanged. For updates,
choose one immutable release/commit, preserve the complete notice and source
bytes, regenerate the manifest, and rerun the focused numeric/provenance checks
and installed Apple SDK consumer. Do not format upstream files.
