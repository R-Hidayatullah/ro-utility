// Reader for Gravity's GND ground meshes (the .gnd files beside each map).
//
// Layout follows C3dGround's loader in the client: sub_785140 checks the tag
// and hands off to sub_785AB0, which reads
//
//   char  magic[4] = "GRGN"
//   u8    major, minor        -- major must be 1, minor 7 or later
//   i32   width, height
//   f32   zoom                -- world units per cell, 10 throughout retail data
//   i32   texture_count
//   i32   texture_name_length -- 80 in every retail file
//   char  textures[texture_count][texture_name_length]
//   i32   lightmap_count
//   i32   lightmap_w, lightmap_h, lightmap_cells    -- always 8, 8, 1
//   u8    lightmaps[lightmap_count][256]            -- 8x8 of {intensity, rgb}
//   i32   tile_count
//   Tile  tiles[tile_count]                         -- 40 bytes each
//   Cell  cells[width * height]                     -- 28 bytes each
//
// and then, for minor 8 and later only, sub_785CD0 appends a 24-byte record,
// two counts, and count*count entries of 4 bytes on 1.8 or 24 bytes on 1.9.
// Nothing in the tail is needed to draw the ground, so it is skipped.
//
// The whole of data.grf validates against this: 1,002 of 1,003 files are
// consumed to the last byte. The exception, data\2009rwc_03.gnd, carries
// 90,792 bytes past its cell array -- and since its version has no tail block,
// the client stops after the cells and never reads them either.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace gnd {

// A tile is a rectangle of one texture plus the lightmap page and vertex
// colour that go with it. Corner order matches the cell's: south-west,
// south-east, north-west, north-east.
struct Tile {
    float u[4]{};
    float v[4]{};
    std::uint16_t texture = 0;
    std::uint16_t lightmap = 0;
    std::uint8_t  color[4]{255, 255, 255, 255};  // stored blue first
};

// One map square. `height` is the four corner heights, and the three tile
// indices are the square's top face and the two walls it raises against its
// northern and eastern neighbours. -1 means that face is absent.
struct Cell {
    float height[4]{};
    std::int32_t tile_up = -1;
    std::int32_t tile_north = -1;
    std::int32_t tile_east = -1;
};

struct Ground {
    int version_major = 0;
    int version_minor = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;
    float zoom = 10.0f;
    std::vector<std::string> textures;   // paths under data\texture
    std::vector<Tile> tiles;
    std::vector<Cell> cells;             // width * height, row 0 is the south edge
    std::int32_t lightmap_count = 0;
    // Bytes past everything the client reads. Non-zero for exactly one retail
    // file; callers report it rather than treating it as damage.
    std::size_t trailing = 0;

    bool empty() const noexcept { return cells.empty(); }
    const Cell* at(std::int32_t x, std::int32_t y) const {
        if (x < 0 || y < 0 || x >= width || y >= height) return nullptr;
        return &cells[static_cast<std::size_t>(y) * width + x];
    }
};

// Parses `data` into `ground`. Returns false and fills `error` when the
// payload is not a GND this reader understands.
bool parse(std::span<const std::uint8_t> data, Ground& ground, std::wstring& error);

} // namespace gnd
