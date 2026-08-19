# Research notes

How the Ragnarok Online client reads its own data, recovered from `Ragexe.exe`
and confirmed against the shipping archives.

The method throughout is the same. Locate the loader in IDA, read what it
actually does field by field (not what the format "should" be), write a reader
that mirrors it, then run that reader over every file of the format in
`data.grf` and require it to land **exactly on the last byte of every file**.
Off-by-one and version-gate mistakes are invisible in a spot check and glaring
in a corpus scan — most of what is written down here was found that way, not by
reading the disassembly harder.

Where a note says "all 1,012 files are consumed to the last byte", that is what
happened.

| note | covers | corpus |
| --- | --- | --- |
| [grf-archive.md](grf-archive.md) | the GRF/GPak container, its three file-table formats, and the DES content cipher | `data.grf`, `event.grf` |
| [map-trio.md](map-trio.md) | `.gat` altitude grids, `.gnd` ground meshes, `.rsw` world files | 1,012 / 1,003 / 1,012 |
| [rsm-models.md](rsm-models.md) | `.rsm` (1.1–1.5) and `.rsm2` (2.1–2.3) models | 7,053 + 2,045 |
| [sprites.md](sprites.md) | `.spr`, `.pal`, `.act`, `.imf` | 107,818 + 120,276 |
| [str-effects.md](str-effects.md) | `.str` effect animations | 2,324 |
| [granny.md](granny.md) | `.gr2` containers and the Granny 2.1.0.5 runtime types | 21 |
| [misc-formats.md](misc-formats.md) | compiled Lua, WAV, the BGM name table | — |
| [rathena-placement.md](rathena-placement.md) | where NPCs, warps and spawns actually stand | rAthena `npc/` |

The IDA-side artefacts these were written from — reconstructed C headers,
symbol/comment tables and a re-apply script — are in [`../../ida/`](../../ida).

## Conventions

**Version checks.** Every one of Gravity's formats stores major and minor as two
separate bytes and the client compares them as one 16-bit value, so "1.9 or
later" is a single `>= 0x0109` test. Fields appear only at or past the version
that introduced them, and when a field is absent the client substitutes a
default rather than failing — which means a reader that assumes the newest
layout silently desyncs on old files instead of erroring.

**Strings.** Fixed-width `char` arrays, NUL-padded, in the client's ANSI code
page — CP949 for every official archive — with `\` separators. They are not
guaranteed NUL-terminated when the name fills the field.

**Coordinates.** The client puts +Y downwards. Both this codebase and these
notes flip to +Y up at the reader boundary and say so where it matters.
