# Activity spinner frame data

The single-line frame sequences are adapted from
[cli-kit spinners.json at 2b892172d279584452d2340d90168ed527df89b2](https://github.com/benjilx/cli-kit/blob/2b892172d279584452d2340d90168ed527df89b2/spinners.json).
Copyright (c) 2026 Ben Gordon. MIT license; see [LICENSE.txt](LICENSE.txt).

Only static text data is used. Consecutive identical frames are stored once with
an interval multiplier, preserving the original cycle. No JavaScript, process
runner, network client or third-party media is included.

The native procedural progress renderers adapt `bars.js` and `toys.js` from the same pinned revision. They use C++ cell/dot preparation, explicit application-supplied time and the existing theme/renderer; no JavaScript runtime or reference source execution is required. The original MIT copyright and permission notice remains in LICENSE.txt and the installed SDK notices.
