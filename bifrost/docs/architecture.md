# Architecture

Two executables sit on one stack of readers. The rule that shapes everything
else is that **the readers know nothing about Windows**: `bifrost_format` takes
bytes and returns structs, so the same code drives the browser's preview pane,
Midgard's scene builder, and the offline harnesses that validated it against
every file in `data.grf`.

```
Bifrost.exe                          Midgard.exe
  src/main.cpp                         src/client/main.cpp
  src/app_window*.cpp                       │
        │                                   │
        └──────────► bifrost_render ◄───────┘
                     src/render/model_view.cpp
                            │
                     bifrost_format
   ┌──────────┬────────────┬─────────┬──────────┬─────────┐
  grf/      model/      sprite/   formats/    world/    util/
```

Dependencies point downward only. Nothing under `bifrost_format` includes a UI
header or a D3D header; `render` is the only place `d3d11.h` appears.

## The layers

### `src/grf/` — the container

`grf::Archive` opens a GRF, parses its whole file table into a flat
`std::vector<Entry>`, and builds a normalised-path index for lookup. `Entry`
carries the raw archive bytes of the name *and* a decoded `display_name`,
because archive names are CP949 with backslash separators and the UI needs
UTF-16 while `read_entry` and every path in an RSW needs the original bytes.

`read_entry` does the whole pipeline for one entry: seek, read
`size_aligned` bytes, run the content cipher if the flags ask for it, then
inflate if the compressed flag is set. See
[research/grf-archive.md](research/grf-archive.md).

### `src/model/` — geometry

- `rsm.cpp` / `rsm2.cpp` — the two model formats, parsing into one shared
  `rsm::Model`. Both bake the node's offset matrix into its vertices so
  everything downstream sees a single convention.
- `gnd.cpp` — the ground mesh.
- `rsw.cpp` — the world file: what the map is made of and where.
- `mesh.cpp` — the small row-major `Mat4`, the node-hierarchy walk that turns a
  model's tree into per-node world transforms, and the triangle conversion the
  vertex shader consumes. Rotation keys are sampled here, wrapping within each
  node's key range so a caller can hand it a free-running frame counter.
- `map_scene.cpp` — GND + RSW into one `mapscene::Scene`: a single vertex
  buffer, one `Batch` per texture, and a short list of `AnimatedInstance` for
  the placements that move (Prontera has seven), which are re-posed per frame
  rather than baked into the static buffer.

Coordinates follow the client's: **x east, z north, y up**. Heights and model
positions are both stored growing downward, so both are negated on the way in.
RSW positions are relative to the ground's centre, so an instance lands at its
stored position plus half the map.

### `src/sprite/` — the 2D stack

`.spr` frames (indexed or RGBA), `.pal` palettes, `.act` animations and `.imf`
layer tables, plus `compose()`, which draws one motion's layers into a canvas.
`action_bounds()` computes a box covering every motion of an action first, so a
playing animation does not jump around as frames change size.

### `src/formats/` — inspectors

The read-only end: GAT, compiled Lua, Granny containers, STR effects. These
produce a summary line and a human-readable field dump for the preview's
**Parsed** tab rather than a structure the rest of the app consumes. GAT and
GND also render to a top-down `Image` here, one pixel per cell.

### `src/render/` — the viewport

`render::ModelView` is a child window that owns its device, swap chain, shaders
and buffers. It never touches the archive: textures arrive through a
caller-supplied `TextureLoader` callback taking an archive-native path. That is
the seam that lets the browser and Midgard share one renderer while sourcing
textures differently.

### `src/world/` — placement

The archive knows what every NPC looks like but never where any of them stands
— that lives in the server's scripts. `rathena.cpp` reads them off disk;
nothing here talks to a server. See
[research/rathena-placement.md](research/rathena-placement.md).

### `src/util/`

CP949 ⇄ UTF-16 (`encoding`), the map→BGM name table (`bgm`), WAV description
and playback (`audio`, browser-only).

## The browser shell

`AppWindow` is split across three files by concern:

| file | what it holds |
| --- | --- |
| `app_window.cpp` | window creation, the folder tree rebuilt from the archive's flat path list, the list view, filtering, extraction, menu and accelerator handling |
| `app_window_preview.cpp` | the preview notebook — three tabs (View / Parsed / Hex) over one area, showing exactly the child windows the active tab needs |
| `app_window_media.cpp` | the per-format preview dispatch: sprite playback and its timer, palettes, IMF, Lua, Granny, STR, the map trio, audio |

The archive is a flat list of paths, so `DirNode` reconstructs a folder tree
from it once at open time; the tree view and the list view both index back into
`Archive::entries()` rather than copying entries around.

The preview opens whichever tab actually has something on it — the rendered
view when there is one, otherwise Parsed, otherwise Hex — and the hex dump is
built lazily from a bounded copy of the entry, so selecting a 40 MB file does
not format 40 MB of text.

## Midgard

`src/client/main.cpp` is deliberately small (~450 lines). It opens an archive,
resolves a map name to its `.rsw`, reads the `.gnd` the RSW names (with a
fallback to the retail naming for the few that name it wrongly), builds a
`mapscene::Scene`, and hands it to the same `ModelView`. BGM comes from
`data\mp3nametable.txt` inside the archive resolving to a loose `.mp3` beside
the executable, played through MCI so no decoder or streaming thread is
needed. Given an rAthena `npc\` directory it also loads placements and draws
the actors.

It is the first milestone of a client target: no server, no protocol, no UI
chrome — just the world, so the asset layer can be exercised on its own.
