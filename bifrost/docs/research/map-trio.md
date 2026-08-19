# The map trio — `.gat`, `.gnd`, `.rsw`

Every map is three files with the same stem. The `.rsw` is the entry point and
names the other two.

| | loader | tag | accepted | in `data.grf` |
| --- | --- | --- | --- | --- |
| `.gat` | `C3dAttr` `sub_77FF90` | `GRAT` | 1.0 – 1.3 | 1,012: **1.2** ×924, **1.3** ×88 |
| `.gnd` | `C3dGround` `sub_785140` → `sub_785AB0` → `sub_785CD0` | `GRGN` | 1.7 and later | 1,003: **1.7** ×915, **1.8** ×12, **1.9** ×76 |
| `.rsw` | `CWorld` `sub_798A90` (+ `sub_A330F0` for the tail) | `GRSW` | up to 2.6 | 1,012: 1.9 and 2.1–2.6 (**2.1** ×849, **2.6** ×88) |

All three open the same way: a four-byte tag, then major and minor as two
separate bytes that the client compares as one 16-bit value.

**Corpus: all 1,012 `.gat` and all 1,012 `.rsw` in `data.grf` are consumed to
the last byte. 1,002 of 1,003 `.gnd` are — the exception is explained below.**

Readers: [`src/model/gnd.cpp`](../../src/model/gnd.cpp),
[`src/model/rsw.cpp`](../../src/model/rsw.cpp),
[`src/formats/inspect.cpp`](../../src/formats/inspect.cpp) (GAT).
Types: [`ida/map_types.h`](../../ida/map_types.h).

---

## `.gat` — the altitude and attribute grid

The simple one. A 14-byte header and then one fixed 20-byte cell per grid
square, so a whole file is exactly `14 + 20 * width * height` — which makes it
trivial to verify and, usefully, trivial to reject a mis-parse.

```c
struct GatHeader { char magic[4]; u8 major, minor; u32 width, height; };
struct GatCell   { float height[4]; u32 type; };
```

`height[4]` is the square's four corner heights. `type` is 0 walkable, 1
blocked, 5 cliff-snipeable, with 6 also appearing. **Version 1.3 keeps a flag in
bit 31 that the loader masks off as it reads** — take the type without masking
and every 1.3 map looks like it is made of unknown cell types.

Observed grids run from 48×48 to 416×404.

---

## `.gnd` — the ground mesh

Variable-length and read strictly in order:

```
char  magic[4]                  "GRGN"
u8    major, minor              major 1, minor >= 7
u32   width, height
f32   zoom                      world units per cell -- 10 throughout retail data
u32   textureCount
u32   textureNameLength         80 in every retail file
char  textures[textureCount][textureNameLength]
u32   lightmapCount
u32   lightmapW, lightmapH, lightmapCells      always 8, 8, 1
u8    lightmaps[lightmapCount][256]            8x8 of {intensity, r, g, b}
u32   tileCount
u8    tiles[tileCount][40]
u8    cells[width*height][28]
```

`textureNameLength` is a field, not a constant — it is 80 everywhere in retail
data, but it is read from the file and must be honoured.

For **minor 8 and later only**, `sub_785CD0` then appends a 24-byte record, two
counts `a` and `b`, and `a*b` entries whose stride is **4 bytes on 1.8 and 24
bytes on 1.9**. Nothing in that tail is needed to draw the ground.

A tile is a rectangle of one texture plus the lightmap page and vertex colour
that go with it; corner order matches the cell's — south-west, south-east,
north-west, north-east.

### The one file that does not end cleanly

`data\2009rwc_03.gnd`: version 1.7, 50×50, with **90,792 bytes past its cell
array**. Since 1.7 has no tail block, the client stops after the cells and never
reads them either. A faithful reader should report the surplus rather than call
the file corrupt — this codebase records it in a dedicated field.

---

## `.rsw` — the world

The most version-dependent of the three, and the one where a missed gate costs
you the whole file. Reading order, with the version that introduces each field:

```
char  magic[4]                   "GRSW"
u8    major, minor               rejected past 2.6
u32   build                      2.5+
u8    unnamed                    2.2+
char  iniFile[40]                read and discarded
char  gndFile[40]
char  gatFile[40]                1.4+
char  scrFile[40]
-- water block, ABSENT ENTIRELY from 2.6:
f32   level                      1.3+
u32   type; f32 waveHeight, waveSpeed, wavePitch      1.8+
u32   animSpeed                  1.9+
-- light block:
i32   longitude, latitude        1.5+
f32   diffuse[3], ambient[3]     1.5+
u32   unnamed                    1.7+
i32   unnamed[4]                 1.6+
u32   objectCount
...objectCount records, each a u32 type then a fixed body...
RswTreeNode tree[1365]           major 2 with minor != 0
```

Three traps, all of which desync everything after them:

1. **2.6 drops the water block from the header entirely** rather than zeroing
   it.
2. **From build 186 on, 2.6 adds one byte to every model record.**
3. The four words gated on 1.6 default to `-500, 500, -500, 500` when absent,
   which reads exactly like a bounding box — but retail values do not have that
   shape (Prontera stores `9, 34004, 512, 0`), so they are left unnamed here.
   Their *offsets* are certain: every one of the 1,012 files still ends on its
   last byte.

### Objects

Bodies are fixed per type. Across the corpus: **757,115 models, 68,087 lights,
32,033 effects and 24,065 sounds, and no other type value occurs.**

That last clause is the important one. The client's switch **silently ignores an
unknown type without consuming its body**, so a single unexpected type value
would make it read every later object from the wrong offset. The corpus says it
never happens.

| type | struct | size |
| --- | --- | --- |
| 1 | model | 196-byte body, preceded on 1.3+ by name/animation fields |
| 2 | light | 108 |
| 3 | sound | 192; major 1 stops at 188 (no `cycle`) |
| 4 | effect | 116 |

```c
struct RswModelObject {
  /* 1.3 and later, ahead of the body: */
  char  name[40];
  u32   animationType;
  f32   animationSpeed;      /* forced to 1.0 unless 0 < speed <= 100 */
  u32   blockType;
  u8    unnamed;             /* 2.6 only, and only from build 186 on  */
  /* the 196-byte body: */
  char  modelName[80], nodeName[80];
  f32   position[3], rotation[3], scale[3];
};
```

### The tail tree

`sub_A330F0` reads twelve floats per node and recurses four ways until it has
gone five deep: `1 + 4 + 16 + 64 + 256 + 1024 = 1365` nodes of 48 bytes =
**65,520 bytes**, which is exactly what every version 2 file carries past its
object list. That arithmetic matching the observed remainder is what confirms
both the recursion depth and the node size.

```c
struct RswTreeNode { f32 max[3], min[3], halfSize[3], center[3]; };
```

Field order in the struct is *not* the read order — the loader stores max at
`+32`, min at `+20`, halfSize at `+56` and center at `+44`.

---

## Putting a map together

`mapscene::Scene` ([`src/model/map_scene.cpp`](../../src/model/map_scene.cpp))
builds the GND ground and every RSW model placement into one vertex buffer with
one batch per texture.

Coordinates: **x east, z north, y up**. Heights and model positions are both
stored growing downward and are negated on the way in. The ground spans
`[0, width*zoom]` by `[0, height*zoom]`, and RSW positions are relative to its
centre, so an instance is placed at its stored position **plus half the map**.

Placements whose model animates are kept out of the static buffer and re-posed
each frame. Maps carry only a handful — Prontera has seven.

GND cell heights across the corpus run `[-698.3, +324.3]` — the same +Y-down
convention as RSM1 — so the renderer's single scene-wide Y flip is right for the
ground. It is *not* right for RSM2, which is why those models are normalised at
parse time; see [rsm-models.md](rsm-models.md#the-two-formats-disagree-on-which-way-is-up).

RSW placements across all 1,012 maps are **690,064 `.rsm` against 67,051
`.rsm2`** — roughly one prop in eleven. That ratio is why the RSM2 orientation
bug read as "the map viewer looks mostly right, with scattered wrong props"
rather than as an obvious global failure.
