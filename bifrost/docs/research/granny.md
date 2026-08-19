# Granny — `.gr2` and the 2.1.0.5 runtime

The client uses RAD Game Tools' Granny for a small number of 3D models.
`granny2.dll` in a retail install is **230,455 bytes, ImageBase `0x10000000`,
x86 (PE32), 522 exports**, and the client gates on it with
`GrannyVersionsMatch_(2, 1, 0, 5)` at `sub_78A7A0` / `sub_78E4A0`.

bifrost reads the container — magic block, file header, section table — and
stops there. This note explains why, and records the type layouts so the work is
not lost.

Types: [`ida/granny_2105_types.h`](../../ida/granny_2105_types.h).
Container reader: [`src/formats/inspect.cpp`](../../src/formats/inspect.cpp).

## The payoff is 21 files

`data.grf` holds **21 `.gr2` entries in total**:

- 6 models under `data/model/3dmob/` — `aguardian90_8`, `empelium90_0`,
  `guildflag90_1`, `kguardian90_7`, `sguardian90_9`, `treasurebox_2`
- 15 animation files under `data/model/3dmob_bone/`

For scale: `.str` is 2,324 files and the map trio is ~3,027.

All 21 are version 6, type tag `0x8000000F`, with **Oodle0-compressed main
sections** — unreadable without a Granny runtime. Only the texture sections are
stored uncompressed. And of the six models, **exactly one (`aguardian90_8`) has
rigid vertices**; the rest are deformable-only, so a viewer needs the full
deformer + world-pose path, not the easy `GrannyCopyMeshVertices` one.

## Why "just LoadLibrary granny2.dll" does not work

bifrost builds **x64** (MinGW g++). `granny2.dll` is **x86/PE32**. They cannot
share a process.

That kills the obvious plan. What is left is three costed options, none of them
cheap:

1. a 32-bit helper process that hosts the DLL and marshals meshes across,
2. an own Oodle0 decoder,
3. defer.

The point worth carrying forward: this is **not** the short hop it looks like,
and it buys six renderable models.

## The 2.1.0.5 type deltas

Two independent sources agree byte-for-byte on every offset below: the client's
own field accesses (addresses noted per struct), and the type tables
`granny2.dll` exports about itself (`GrannyFileInfoType`, `GrannyModelType`, …)
walked as `granny_data_type_definition` records.

One detail makes that walk work at all: **`granny_data_type_definition` is 32
bytes in this build**, not the 28 a 2.1-era header would suggest —

```c
int32 Type; char *Name; def *ReferenceType; int32 ArrayWidth; int32 Extra[3];
```

— it already carries the trailing pointer slot. A 28-byte walk terminates after
the first member, which is how this was detected.

### Only three structs differ from the modern SDK

| struct | delta |
| --- | --- |
| `granny_file_info` | **every field sits 4 bytes later** |
| `granny_skeleton` | no `LODType`, no `ExtendedData` — 12 bytes, not 24 |
| `granny_model` | no `ExtendedData` — 84 bytes, not 92 |

`granny_mesh`, `granny_texture`, `granny_pixel_layout`,
`granny_material_binding`, `granny_model_mesh_binding` and the PNT332 vertex
layout are unchanged.

**The first one is the trap.** 2.1.0.5 begins `granny_file_info` with a
string-table reference that later versions dropped, shifting everything after
it. Building against a modern `granny.h` and talking to this DLL reads
`TextureCount` out of `FromFileName` and `Models` out of `TrackGroupCount` —
plausible-looking garbage rather than a crash.

```c
struct granny_file_info_2105 {
  void *_GrannyFileStringTable;    /* +0   absent in the modern SDK */
  granny_art_tool_info  *ArtToolInfo;   /* +4  */
  granny_exporter_info  *ExporterInfo;  /* +8  */
  const char            *FromFileName;  /* +12 */
  int TextureCount;                     /* +16 */
  granny_texture       **Textures;      /* +20 */
  /* ... MaterialCount +24, SkeletonCount +32, VertexDataCount +40,
         TriTopologyCount +48, MeshCount +56, ModelCount +64,
         TrackGroupCount +72, AnimationCount +80 ... */
};                                      /* 88 bytes, no ExtendedData */
```

Client reads: `+16`/`+20` textures and `+36` skeletons in `sub_78A7A0`;
`+64`/`+68` models and `+80`/`+84` animations in `sub_78E4A0`.

### What the client demands of a texture

`sub_78A7A0` tests `tex[1] || tex[15] != 1` — that is `TextureType(+4) == 0`
(ColorMap) and `ImageCount(+60) == 1` — and otherwise reports *"This sample only
works with single-image : ColorMapTextureType textures"*. The message is
RAD sample-code boilerplate that Gravity never rewrote, which is a small hint
about how this path was built.

### Vertex format

`GrannyPNT332VertexType` everywhere: `Position[3]`, `Normal[3]`,
`TextureCoordinates0[2]` — 32 bytes, confirming the `32 * GrannyGetMeshVertexCount(mesh)`
scratch sizing seen at the call sites.

### Gravity's own runtime record

Not a Granny type — built by `sub_78FED0` and by an inlined copy of it in
`sub_78E4A0`:

```c
struct C3dGrannyMeshBinding {          /* 28 bytes */
  granny_mesh_2105 *Mesh;              /* +0   Model->MeshBindings[i].Mesh   */
  void *MeshBinding;                   /* +4   GrannyNewMeshBinding(m,s,s)   */
  void *MeshDeformer;                  /* +8   0 when GrannyMeshIsRigid      */
  unsigned short *Indices;             /* +12  2 bytes per index             */
  granny_pnt332_vertex *Vertices;      /* +16  rigid only; 0 if deformable   */
  int MaterialCount;                   /* +20                                */
  void **Textures;                     /* +24  resolved by FromFileName strcmp */
};
```

`MeshDeformer` being non-null for five of the six models is the same fact as
"deformable-only" above, seen from the client's side.
