// Readers for the archive's remaining odds and ends: compiled Lua chunks,
// Granny .gr2 containers and .str effect animations. All three produce a
// human-readable field dump for the preview's Parsed tab rather than a
// structure the rest of the app consumes.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace inspect {

// A compiled Lua chunk. The archive mixes Lua 5.0 (`\x1bLuaP`) and 5.1
// (`\x1bLuaQ`) bytecode, and a handful of files with a .lub extension are
// really plain source, so callers should fall back to the text path when this
// returns false.
//
// Both headers start with the 4-byte signature and a version byte; 5.1 then
// carries format/endianness/type sizes, and the function tree is walked in
// full. For 5.0 only the header and the chunk name are reported, since its
// prototype layout differs and only a few dozen files use it.
bool lua_chunk(std::span<const std::uint8_t> data, std::wstring& summary,
               std::wstring& report);

// True when `data` looks like compiled Lua of either version.
bool is_lua_chunk(std::span<const std::uint8_t> data);

// A Granny .gr2 container: the 32-byte magic block, the file header and the
// section table. Section payloads are Oodle-compressed and are not decoded
// here -- reading the meshes needs the Granny runtime, and the client's files
// carry an old type tag that a current runtime will not hand back directly.
bool granny_container(std::span<const std::uint8_t> data, std::wstring& summary,
                      std::wstring& report);

bool is_granny(std::span<const std::uint8_t> data);

// A .str effect animation: a fixed header, then one record per layer carrying
// that layer's texture names and its 124-byte keyframes. Unlike the two above
// this one is fully decoded -- the format is small, self-contained and every
// file in the retail archive is consumed to the last byte by this layout.
bool str_effect(std::span<const std::uint8_t> data, std::wstring& summary,
                std::wstring& report);

// True when `data` carries the STRM signature and a version this reader knows.
bool is_str_effect(std::span<const std::uint8_t> data);

// The three files that make up a map, each fully decoded:
//
//   .gat  the altitude/attribute grid the client walks characters over
//   .gnd  the ground mesh: textures, lightmaps, tiles and surface cells
//   .rsw  the world itself, naming the other two and listing every model,
//         light, sound and effect placed on the map
//
// Each has several versions live in the retail archive and the client gates
// most of its fields on them, so these follow its version checks field by
// field rather than assuming the newest layout.
bool gat_altitude(std::span<const std::uint8_t> data, std::wstring& summary,
                  std::wstring& report);
bool gnd_ground(std::span<const std::uint8_t> data, std::wstring& summary,
                std::wstring& report);
bool rsw_world(std::span<const std::uint8_t> data, std::wstring& summary,
               std::wstring& report);

bool is_gat(std::span<const std::uint8_t> data);
bool is_gnd(std::span<const std::uint8_t> data);
bool is_rsw(std::span<const std::uint8_t> data);

// Tightly packed RGBA, top row first, ready for the preview's bitmap path.
struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;

    bool empty() const noexcept { return rgba.empty(); }
};

// Both grid formats are one record per map square, so they draw directly as
// top-down images at one pixel per cell. Rows are emitted north-first, since
// both store the southern edge at index 0.
//
// .gat colours each cell by its type and shades it by height, which makes the
// walkable/blocked split and the terrain relief legible at a glance. .gnd
// hillshades the surface heights and leaves cells with no top face
// transparent, so the map's actual footprint shows.
bool gat_image(std::span<const std::uint8_t> data, Image& out);
bool gnd_image(std::span<const std::uint8_t> data, Image& out);

} // namespace inspect
