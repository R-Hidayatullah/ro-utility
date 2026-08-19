# ro-utility

Research repository for Ragnarok Online client reverse engineering, file formats
and tooling.

Each subdirectory is a self-contained project with its own build and its own
documentation. Nothing here ships game data — the tools read files you already
have.

## Projects

### [`bifrost/`](bifrost)

A browser for the client's data. Open a GRF archive, decode the formats inside
it, and preview models, maps, sprites, effects and audio without launching the
game. A second executable, **Midgard**, assembles a whole map from the same
readers and walks you around it.

Win32 + Direct3D 11, C++20, MinGW-w64. Builds two executables and three static
libraries; the reader library links with no windowing or graphics dependency, so
a format hypothesis can be tested headlessly against every file in `data.grf`.

Formats covered: GRF/GPak containers and their content cipher, `.rsm` and
`.rsm2` models, the `.gat`/`.gnd`/`.rsw` map trio, `.spr`/`.pal`/`.act`/`.imf`
sprites, `.str` effect animations, `.gr2` Granny containers, compiled Lua, and
rAthena placement scripts.

- [README](bifrost/README.md) — what it does and how to run it
- [docs/building.md](bifrost/docs/building.md) — toolchain and dependencies
- [docs/architecture.md](bifrost/docs/architecture.md) — how the layers fit
- [docs/research/](bifrost/docs/research) — the reverse-engineering notes
- [ida/](bifrost/ida) — reconstructed types, symbol tables, re-apply script

## Where the knowledge is

Every format in this repository was recovered from `Ragexe.exe` in IDA and then
re-validated against the shipping archives — a reader is only accepted once it
consumes **every file of its format to the last byte**.
[`bifrost/docs/research/`](bifrost/docs/research) is that work written down: not
just the layouts, but which version gates exist, which fields are certain versus
inferred, and which single retail file breaks each rule.

## Licence

MIT — see [LICENSE](LICENSE).

Not affiliated with or endorsed by Gravity Co., Ltd. Ragnarok Online and its
assets are their property.
