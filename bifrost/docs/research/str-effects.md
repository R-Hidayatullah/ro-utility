# `.str` effect animations

Loader: `CEZeffectRes::Load` at `sub_784770`. The class registers itself for
extension `str` under `texture\effect\` in `sub_4463E0`; its vftable is
`??_7CEZeffectRes@@6B@` at `0xEF8D84`.

**Corpus: all 2,324 `.str` entries in `data.grf` are consumed to the last byte,
with no trailing bytes and no truncations.** The shipped reader in
[`src/formats/inspect.cpp`](../../src/formats/inspect.cpp) agrees with an
independent Python reader on layer, texture and keyframe counts for all 2,324.

Types: [`ida/str_effect_types.h`](../../ida/str_effect_types.h).

## Two things the loader tells you

**The magic is never checked.** It reads the four-byte signature and throws it
away — and the string `"STRM"` appears nowhere in `Ragexe.exe`. Only the version
is checked, against **148**, failing with `"LoadAniClip: Version is incorrect"`.

**Its ceilings come from the allocation, not from the format.** `sub_784680`
does `operator new(0xD350)` and then 60 layer sub-objects of `0x380` bytes
each: **60 layers, 110 texture names per layer**. Names past a layer's own count
are pointed at the literal `"1.bmp"`. A file exceeding either limit would be
quietly truncated rather than rejected. No retail file does — observed maxima
are 60 layers, 54 names and 221 keyframes.

## Header — 36 bytes

```c
struct StrHeader {
  char magic[4];        /* "STRM", read and discarded  */
  u32  version;         /* must be 148                 */
  u32  fps;             /* -> res+276                  */
  u32  frames;          /* -> res+272                  */
  u32  layerCount;      /* -> res+280; <= 60           */
  u32  reserved[4];     /* skipped; zero in all 2,324  */
};
```

Field order at offsets 8 and 12 is worth stating because it is the reverse of
the natural guess. The loader stores the value at **+8 into `this+276` (rate)**
and the one at **+12 into `this+272` (duration)**, i.e. the earlier field on
disk is the rate. The corpus agrees flatly: offset 8 is `60` in every single
file, while offset 12 varies (60, 120, 59, 90, 40, 30, …).

## Layers

`layerCount` variable-sized records, packed back to back:

```
u32          textureCount;
char         textureNames[textureCount][128];   NUL-padded, CP949
u32          keyCount;
StrKeyframe  keys[keyCount];                    124 bytes each
```

In memory a layer is a fixed 896-byte record: names land at `layer+448` as 110
pointers, the key count at `layer+888`, the key array at `layer+892`. The 444
bytes between the count and the names are runtime state, not file data.

## Keyframes — 124 bytes, and how much of it is actually known

The record size and count come straight from the loader — it allocates
`124 * keyCount` and reads into it. But **the loader never looks inside a
keyframe**; the renderer does, and it caches the array pointer in a register, so
the field layout was reconstructed from the corpus rather than read off the
client. Confidence therefore differs by field, and it is worth being honest
about which is which.

**Certain, from 185,898 keyframes:**

- `+4 type` is 0 or 1 only. Both blend fields are zero in exactly the 47,254
  keyframes where `type == 1`, and non-zero in all 138,644 where it is 0 — so
  type-1 records carry no render state at all.
- `+112` and `+116` only ever hold valid `D3DBLEND` values (1–12). The dominant
  pair is `SRCALPHA → DESTALPHA`.

**Inferred from value ranges, consistent across the corpus:**

- `+8`/`+12` track position.
- `+48..+79` an axis-aligned quad, `x0..x3` then `y0..y3` — the corner pairs
  share ranges exactly as that ordering predicts.
- `+16..+47` a UV rect, which is the trivial `(0,0,1,1,0,0,1,1)` mapping in
  every retail file.
- `+96..+108` a colour, 0–255 per component.

```c
struct StrKeyframe {
  int   frame;        /* +0    0..619 observed                          */
  int   type;         /* +4    0 = full key, 1 = interpolation          */
  float x, y;         /* +8                                             */
  float uv[8];        /* +16   always (0,0,1,1,0,0,1,1) in retail        */
  float xy[8];        /* +48   x0..x3 then y0..y3                       */
  float animFrame;    /* +80   -1 for a still texture, else 0..30       */
  int   animType;     /* +84   0..6, overwhelmingly 0                   */
  float delay;        /* +88   +inf where nothing animates; finite
                               values are 1/N rates, 1/150 .. 1         */
  float angle;        /* +92                                            */
  float color[4];     /* +96   0..255 per component                     */
  u32   srcBlend;     /* +112  D3DBLEND, 0 when type == 1               */
  u32   dstBlend;     /* +116  D3DBLEND, 0 when type == 1               */
  u32   mtPreset;     /* +120  0 or 1; 1 in only 60 keyframes           */
};
```
