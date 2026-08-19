# The smaller formats

Compiled Lua, audio, and the one text table that ties maps to their music.

Readers: [`src/formats/inspect.cpp`](../../src/formats/inspect.cpp),
[`src/util/audio.cpp`](../../src/util/audio.cpp),
[`src/util/bgm.cpp`](../../src/util/bgm.cpp).

## Compiled Lua — `.lub`

The archive mixes **two bytecode versions and one non-bytecode case**:

- `\x1bLuaP` — Lua 5.0
- `\x1bLuaQ` — Lua 5.1
- a handful of `.lub` files that are really plain source

So a reader has to sniff rather than trust the extension, and fall back to the
text path when the signature does not match.

Both headers start with the 4-byte signature and a version byte. 5.1 then
carries format, endianness and type sizes, and its function tree is walked in
full. For 5.0 only the header and chunk name are reported — its prototype layout
differs, and only a few dozen files use it, so the walk was not worth writing
twice.

## `.wav`

Plain RIFF/WAVE, almost all **22.05 kHz 16-bit mono PCM**. Nothing Gravity-
specific here; `PlaySound` takes them straight from memory. The one constraint
is that the buffer has to outlive the call, so the player keeps its own copy
until playback is replaced or stopped.

## The BGM name table

Map music is *not* in the archive — exactly one `.mp3` is. The tracks sit loose
in the `BGM\` folder beside the executable, which is why the table stores a
relative filesystem path rather than an archive path.

The mapping lives in `data\mp3nametable.txt` **inside** the archive, one record
per line, `#`-delimited, with `//` starting a comment:

```
prontera.rsw#bgm\08.mp3#
```

`bgm_for_map()` accepts a map name with or without the `.rsw` suffix and returns
the track relative to the game directory. Midgard then hands that path to MCI,
which plays it off disk with no decoder and no streaming thread — and loops it,
where the codec honours `repeat`.

## Images

`.bmp`, `.jpg`, `.tga` and `.png` go through stb_image unchanged. Worth noting
only because sprite palettes make index 0 transparent while these do not, so the
preview paths differ.
