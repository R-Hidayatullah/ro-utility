# Sprites — `.spr`, `.pal`, `.act`, `.imf`

Four files make up one animated character: frames, an optional palette swap,
the animation script, and a layer-priority table.

These layouts were pinned **against `data.grf` rather than against the client's
loaders** — the corpus is large enough that byte-exact consumption over every
file is stronger evidence than reading one loader. Every one of the archive's
**107,818 `.spr` and 120,276 `.act`** files is consumed to the byte by the
structures below, across every version present: SPR 2.0 and 2.1, ACT 2.1 through
2.5, IMF 1.01.

Reader: [`src/sprite/sprite.cpp`](../../src/sprite/sprite.cpp).

---

## `.spr` — the frames

```
"SP", u8 minor, u8 major
u16 indexed_frame_count
u16 rgba_frame_count                        version >= 2.0
indexed frames:  u16 w, u16 h, then w*h palette indices
rgba frames:     u16 w, u16 h, then w*h RGBA quads, bottom-up
u8  palette[1024]                           version >= 1.1
```

Two details that bite:

**From version 2.1 the indexed run is encoded**, with `0x00` acting as an escape
whose *next* byte is a repeat count for index 0. Only index 0 is ever run —
this is a transparency compressor, not general RLE.

**RGBA frames are stored bottom-up** while indexed frames are top-down. In one
file.

The palette sits at the *end*, after the frames, so it cannot be read without
walking the whole frame list first.

## `.pal` — palette swaps

256 RGBA entries, 1,024 bytes, no header. Index 0 is the transparency key. Used
to recolour a sprite without duplicating its frames — hair and clothing dyes are
exactly this.

## `.act` — the animation

```
"AC", u8 minor, u8 major
u16 action_count, 10 reserved bytes
per action:  u32 motion_count
per motion:  32 bytes of unused ranges, u32 layer_count, layers,
             i32 sound index (>= 2.0), anchor list (>= 2.3)
per layer:   i32 x, y, sprite, u32 mirror, then from 2.0 a tint, an x scale
             (y scale splits off in 2.4), rotation, sprite type, and from
             2.5 an explicit size
then:        sound file names (>= 2.1), per-action delays (>= 2.2)
```

The version gates stack here — 2.0 adds five fields to every layer, 2.4 splits
one of them in two, 2.5 adds another. A layer record's size is a function of the
file version and nothing else, so it has to be resolved before the first layer
is read.

`sprite` indexes into the SPR's frames, with `type` selecting which list: 0 is
an indexed frame, 1 an RGBA frame. They are numbered separately.

Per-action `delay` defaults to 4.0 playback units of roughly 25 ms each.

## `.imf` — layer table

```
f32 version, i32 checksum, i32 (layer_count - 1)
per layer: a per-action list of {i32 priority, i32 cx, i32 cy}
```

Note the count is stored **minus one**. The priority drives draw order between a
character's equipment layers.

---

## Compositing

`compose()` draws one motion's layers into a tightly packed RGBA canvas, honouring
mirror, tint, scale and rotation, with an optional palette override.

`action_bounds()` exists because frames within an action are different sizes. It
computes one box covering **every motion of the action** up front, so a playing
animation stays put instead of the image jumping around as the canvas resizes
frame to frame. Each canvas records where the sprite's origin landed inside it,
which is what lets successive motions line up.

`compose_frame()` handles sprites shipped with no `.act` beside them.
