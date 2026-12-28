# toolkit

tinkerglass's UI toolkit, `device/lib/ui` and its helper `device/runtime/common/tgc.[ch]` at
[a468511](https://github.com/tinkerglass-org/tinkerglass/tree/a46851175a16e9b1bed8e7032f50c9a7c409bd9e), with
the changes of [PR #333](https://github.com/tinkerglass-org/tinkerglass/pull/333) by juliensnz (ef57d94) to it and
nothing else: it converts a frame with NEON, which on the Goggles N3 raises this mod from about 17 to 25 pictures a second
together with its own faster drawing. AGPL-3.0-or-later, as tinkerglass.

It is to go again, for `"use": ["ui"]` in mod.json, once that change is in tinkerglass.
