# RSM models — `.rsm` and `.rsm2`

Two formats sharing one `GRSM` magic and nothing else. The client keeps them on
separate classes: `C3dModelRes::Load` at `0x787F60` (the `Load` slot of the
vtable at `0xEF9124`) handles major 1, and `C3dModelRes2::Load` at `0x789290`
dispatches major 2 by minor to `0x790EB0` (2.1), `0x791B00` (2.2) and
`0x7928C0` (2.3), all building `C3dNodeResV2` nodes.

**Corpus: 7,053 `.rsm` (13,335 nodes; v1.4 ×6,565 and v1.5 ×488 only) and 2,045
`.rsm2` (v2.3 ×1,682, v2.2 ×363). All parse clean and land on the last byte.**

Readers: [`src/model/rsm.cpp`](../../src/model/rsm.cpp),
[`src/model/rsm2.cpp`](../../src/model/rsm2.cpp). Both fill the same
`rsm::Model`, so everything downstream sees one format.

---

## RSM 1.x

```
char  magic[4] = "GRSM"
u8    major, minor            major 1, minor 1..5
i32   animation_length
i32   shade_type
u8    alpha                   minor >= 4 only, otherwise 255
u8    reserved[16]
i32   texture_count;  char texture_name[40][texture_count]
char  root_node_name[40]
i32   node_count;     Node[node_count]
i32   volume_box_count;  VolumeBox[...]        shadow/collision volumes
```

and per node:

```
char  name[40], parent_name[40]
i32   texture_count;   i32 texture_index[texture_count]
f32   offset[12]                3x3 basis (column-major) plus a translation
f32   pos[3], rot_angle, rot_axis[3], scale[3]
i32   vertex_count;    f32 xyz[3] each
i32   texcoord_count;  minor == 1 ? {f32 u,v} : {u32 color, f32 u,v}
i32   face_count;      minor == 1 ? 20 bytes : 24 bytes (adds smooth_group)
i32   rot_key_count;   {i32 frame, f32 quat[4]}[rot_key_count]
```

The two minor-version splits — the colour word on texcoords and the smoothing
group on faces, both introduced after 1.1 — change the record stride, so
guessing them wrong desyncs the node list rather than producing slightly wrong
data.

**The client bakes `offset` into vertex positions as it reads them.** This
reader does the same, so `Node::vertices` are already in the node's own space
and `offset` is kept only for reference.

A handful of retail models carry keyframe data past the node table that the
client itself never reads, so trailing bytes are tolerated rather than treated
as corruption.

### What the animation corpus actually looks like

- 528 models (7.5%) have keyframed nodes: 1,450 keyframed nodes, 1,449 of them
  with more than one key. All quaternions are unit length.
- Where a node has both keyframes and a `rot_angle`/`rot_axis` pair, **the first
  key matches the axis-angle in 476 of 484 cases**. So the choice between the
  two rules — which looks like a fundamental fork — moves only **21 nodes across
  15 models**.
- No negative scales, no dangling parent names, no `root_name` mismatches.

### Do not "fix" these without a named broken model

4,806 models have a root node with non-zero `pos`, 578 have a rotated root, and
116 have more than one root. These are the untested divergence points against
BrowEdit/roBrowser-style renderers. Changing how any of them is handled has a
blast radius of most of the corpus, so it wants a specific model that renders
wrong as evidence first.

---

## RSM 2.x

After the shared magic and version bytes:

```
i32 animation_length, i32 shade_type, u8 alpha, i32 frames_per_second
i32 count; length-prefixed texture names
2.2 only: a second length-prefixed string list
i32 node_count, then per node:
  length-prefixed name and parent name
  i32 count; 2.2 takes texture indices, 2.3 takes texture names
  f32 offset[12]
  i32 vertex_count;    f32 xyz[3] each
  i32 texcoord_count;  u32 colour + f32 uv each
  i32 face_count; each face is a length-prefixed record whose first 20 bytes
    match RSM1's, followed by (length - 20) / 4 smoothing groups
  three keyframe streams, each i32 count + 20 bytes per key
  2.3 only: a track map (sub_60E8C0)
optional trailing volume boxes
```

Everything is length-prefixed rather than fixed-width — that is the real
difference between the majors, not the field set.

### v2.3 has no root-name field

And no second name list either: `node_count` follows the texture list directly.
Getting this wrong **silently desyncs all 1,682 v2.3 files while every v2.2 file
still parses**, which is the worst possible failure shape — it looks like a
version-specific bug in something else.

### The three keyframe streams

Position, **rotation**, scale, in that order, confirmed in all three loaders.
The rotation stream is identifiable because `sub_60E740` alone seeds each record
with the identity quaternion from `0xED5220` before reading.

This matters because **RSM2 nodes have no `rot_angle`/`rot_axis` at all**.
Orientation lives in either the baked `offset` 3×3 or the middle stream, and
nowhere else. 377 nodes carry a rotation stream; 235 have a non-identity first
key. Of those:

- **156 have a pure-scale offset** — the rotation lives only in the key, so
  skipping the stream draws them unrotated.
- **79 already have the rotation in the offset** — the stream animates around
  that rest pose, so applying the first key *as well* double-rotates them.

So the rule is: read the rotation stream, then discard it when the offset is
not pure scale.

Unlike RSM1 the client does not transform vertices at load, so the offset
carries the node's placement. It is baked in here — but only the 3×3, not the
translation: the transform walk still applies the translation after any
rotation, and baking it would swing a rotated node around the model origin
instead of its own pivot. With no rotation the two are identical, which is
exactly why this is easy to get wrong and hard to notice.

---

## The two formats disagree on which way is up

RSM1 authors **+Y down**: 4,188 models sit below y=0 against 142 above.
RSM2 authors **+Y up**: 1,255 above against 75 below.

The renderer flips Y once for the whole scene. That is correct for RSM1 and for
the GND ground, and it stands **every RSM2 model on its head**. RSM2 is
therefore normalised into RSM1's convention at parse time (`v.y = -v.y`),
leaving one convention downstream.

The mirror is safe at the rasteriser — the state is `D3D11_CULL_NONE` and the
pixel shader lights two-sided with `abs(dot(n, -l))` — but it **does** require
the rotation keys to be conjugated: `(x, y, z, w) → (-x, y, -z, w)`.

Because only about one placed prop in eleven is an RSM2, the symptom of getting
this wrong is not a broken map. It is a map that looks right with scattered
props upside down, which is easy to blame on the placement code instead.

---

## Testing against the corpus

`bifrost_format` links with no Win32 or D3D dependency, so a hypothesis can be
checked against every model in `data.grf` in one headless run instead of
clicking through the GUI. Compile a scratch `main()` against the reader sources
with the project's MinGW `g++`:

```bash
g++ -std=c++20 -O2 -I src -I build/zlib -I ../../external_source/zlib-1.3.2 scan.cpp src/grf/grf_archive.cpp src/grf/grf_des.cpp src/model/rsm.cpp src/model/rsm2.cpp src/model/mesh.cpp src/util/encoding.cpp build/zlib/libzsd.a -o scan.exe
```

Opening `data.grf` and walking every `.rsm` takes well under a minute. Model
names are CP949, so print `Entry::name` as raw bytes and match on the path
prefix rather than trying to pass names on a command line.
