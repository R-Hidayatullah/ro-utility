# bifrost

A browser for the Ragnarok Online client's data: open a GRF archive, decode the
formats inside it, and preview models, maps, sprites, effects and audio without
launching the game. A second executable, **Midgard**, assembles a whole map from
the same readers and walks you around it.

Win32 + Direct3D 11, C++20, built with MinGW-w64.

Every format below was recovered from `Ragexe.exe` in IDA and then re-validated
against the whole of `data.grf` — the reader is only considered correct when it
consumes each file to its last byte. Those notes are in
[`docs/research/`](docs/research); the annotations that produced them are in
[`ida/`](ida).

## The two executables

| | |
| --- | --- |
| **`Bifrost.exe`** | The archive browser. Folder tree, file list, filter box, extraction, and a three-tab preview (View / Parsed / Hex) that dispatches on what the entry actually is. |
| **`Midgard.exe`** | The world explorer. Takes a map name, builds the GND ground and every RSW model placement into one scene, plays the map's BGM, and — given an rAthena checkout — drops NPCs, warps and spawns in their scripted positions. |

## What it previews

| entry | what you get |
| --- | --- |
| `.rsm`, `.rsm2` | The model, textured, in a Direct3D viewport with its node hierarchy posed and rotation keys sampled. |
| `.gnd`, `.gat` | A top-down image, one pixel per cell — hillshaded surface heights for GND, colour-by-attribute for GAT. |
| `.rsw` | The full world description: water, lighting, and every model, light, sound and effect it places. |
| `.spr` + `.act` | The composited sprite animation, playing, with action stepping and the motion's sound effect. |
| `.pal`, `.imf` | Palette swatch; layer/action frame tables. |
| `.bmp`, `.jpg`, `.tga`, `.png` | Decoded through stb_image. |
| `.wav` | Header summary plus playback. |
| `.str` | The effect animation's layers, texture lists and keyframes, fully decoded. |
| `.lub` | Lua 5.0 and 5.1 bytecode headers and function trees; plain-source `.lub` falls back to text. |
| `.gr2` | Granny container header and section table (payloads stay Oodle-compressed). |
| anything else | Text if it decodes as text, hex otherwise — nothing errors out. |

## Running it

```bash
Bifrost.exe
```

Or open an archive straight away:

```bash
Bifrost.exe "C:/Program Files (x86)/Steam/steamapps/common/Ragnarok/data.grf"
```

Midgard takes a map name and, optionally, the archive:

```bash
Midgard.exe prontera "C:/Program Files (x86)/Steam/steamapps/common/Ragnarok/data.grf"
```

With no arguments it looks for `data.grf` beside the executable, then in the
retail Steam location, and opens Prontera. The map argument accepts either
`prontera` or `prontera.rsw`. BGM is read from the `BGM\` folder next to the
archive — those tracks are loose files, not archive entries.

## Layout

| directory | what lives there |
| --- | --- |
| `src/grf/` | the GRF container and its DES content cipher |
| `src/model/` | RSM/RSM2 models, GND ground, RSW worlds, and the scene assembler |
| `src/sprite/` | SPR/PAL/ACT/IMF, plus frame composition |
| `src/formats/` | the read-only inspectors: GAT, Lua, Granny, STR |
| `src/render/` | the Direct3D 11 viewport |
| `src/world/` | rAthena placement scripts |
| `src/util/` | CP949 decoding, WAV playback, the BGM name table |
| `src/client/` | Midgard's `WinMain` |
| `docs/` | architecture, build guide, and the reverse-engineering notes |
| `ida/` | reconstructed C types, symbol tables and the IDA re-apply script |

## The stack

Dependencies point downward only. Nothing below `render` touches Direct3D, and
nothing in `bifrost_format` opens a window — which is what lets the corpus-scan
harnesses link the readers on their own.

```
Bifrost.exe / Midgard.exe        WinMain and the Win32 shell
 └── bifrost_render              Direct3D 11 model and scene viewport
      └── bifrost_format         archive + asset readers, no windowing
           ├── grf   model   sprite   formats   world
           └── util                             (encoding, bgm)
```

## Building

Needs MinGW-w64 (GCC 13+), CMake 3.21+, Ninja, and zlib + stb unpacked into a
sibling `external_source/` directory.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build
```

Full details, including how to point the build at a different third-party
directory, are in [`docs/building.md`](docs/building.md).

## Where the knowledge is

bifrost is the readable form of a reverse-engineering effort against
`Ragexe.exe`: the formats it parses came out of the client binary, not from
documentation. [`docs/research/`](docs/research) holds those notes — the GRF file
table and its collapsed DES cipher, the map trio, RSM and RSM2 geometry, the
sprite stack, the STR effect timeline, the Granny 2.1.0.5 type deltas. Each one
says what the client does and, more usefully, how it was confirmed.

## Licence

MIT — see [LICENSE](../LICENSE).

Not affiliated with or endorsed by Gravity Co., Ltd. Ragnarok Online and its
assets are their property; bifrost ships none of them and reads only files you
already have.
