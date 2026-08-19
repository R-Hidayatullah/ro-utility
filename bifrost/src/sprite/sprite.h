// Readers for the client's 2D sprite set: .spr frames, .pal palettes, .act
// animations and .imf layer tables.
//
// Layouts were pinned against data.grf rather than the client's loaders: every
// one of its 107,818 .spr and 120,276 .act files is consumed to the byte by the
// structures below, across every version present (SPR 2.0/2.1, ACT 2.1 through
// 2.5, IMF 1.01).
//
//   SPR   "SP", u8 minor, u8 major
//         u16 indexed_frame_count
//         u16 rgba_frame_count                       -- version >= 2.0
//         indexed frames: u16 w, u16 h, then w*h palette indices. From version
//           2.1 the run is encoded, with 0x00 acting as an escape whose next
//           byte is a repeat count for index 0.
//         rgba frames:    u16 w, u16 h, then w*h RGBA quads, bottom-up
//         u8 palette[1024]                           -- version >= 1.1
//
//   PAL   256 RGBA entries, 1024 bytes exactly. Index 0 is the transparent key.
//
//   ACT   "AC", u8 minor, u8 major
//         u16 action_count, 10 reserved bytes
//         per action:  u32 motion_count
//         per motion:  32 bytes of unused ranges, u32 layer_count, layers,
//                      i32 sound index (>= 2.0), anchor list (>= 2.3)
//         per layer:   i32 x, y, sprite, u32 mirror, then from 2.0 a tint, an
//                      x scale (y scale split off in 2.4), rotation, sprite
//                      type, and from 2.5 an explicit size
//         then:        sound file names (>= 2.1), per-action delays (>= 2.2)
//
//   IMF   f32 version, i32 checksum, i32 (layer_count - 1), then per layer a
//         per-action list of {i32 priority, i32 cx, i32 cy} frames.

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace spr {

using Palette = std::array<std::uint8_t, 1024>;   // 256 RGBA entries

struct Frame {
    int  width  = 0;
    int  height = 0;
    bool rgba   = false;                  // false: one palette index per pixel
    std::vector<std::uint8_t> pixels;
};

struct Sprite {
    int version_major = 0;
    int version_minor = 0;
    int indexed_count = 0;                // frames[0 .. indexed_count) are indexed
    std::vector<Frame> frames;
    Palette palette{};
    bool    has_palette = false;

    std::wstring version_text() const;
};

struct Layer {
    std::int32_t  x = 0, y = 0;           // offset from the sprite's centre
    std::int32_t  sprite = -1;            // frame index, per `type`
    std::uint32_t mirror = 0;
    std::uint32_t color = 0xFFFFFFFF;     // RGBA tint
    float         scale_x = 1.0f;
    float         scale_y = 1.0f;
    std::int32_t  rotation = 0;           // degrees, clockwise
    std::uint32_t type = 0;               // 0 indexed frame, 1 RGBA frame
    std::int32_t  width = 0, height = 0;  // version >= 2.5, 0 when unset
};

struct Motion {
    std::vector<Layer> layers;
    std::int32_t sound = -1;              // index into Act::sounds
};

struct Action {
    std::vector<Motion> motions;
    float delay = 4.0f;                   // playback units; ~25 ms each
};

struct Act {
    int version_major = 0;
    int version_minor = 0;
    std::vector<Action> actions;
    std::vector<std::string> sounds;      // archive-native names

    std::wstring version_text() const;
};

struct ImfFrame {
    std::int32_t priority = 0;
    std::int32_t cx = 0, cy = 0;
};

struct Imf {
    float version = 0;
    std::int32_t checksum = 0;
    // layers[layer][action][frame]
    std::vector<std::vector<std::vector<ImfFrame>>> layers;
};

bool parse_spr(std::span<const std::uint8_t> data, Sprite& out, std::wstring& error);
bool parse_pal(std::span<const std::uint8_t> data, Palette& out, std::wstring& error);
bool parse_act(std::span<const std::uint8_t> data, Act& out, std::wstring& error);
bool parse_imf(std::span<const std::uint8_t> data, Imf& out, std::wstring& error);

// A composited frame: tightly packed RGBA, plus where the sprite's origin ended
// up so successive motions can be drawn without the image jumping around.
struct Canvas {
    int width = 0, height = 0;
    int origin_x = 0, origin_y = 0;
    std::vector<std::uint8_t> pixels;

    bool empty() const noexcept { return pixels.empty(); }
};

// Bounding box, in sprite-origin space, covering every motion of `action` so a
// playing animation keeps a stable frame.
void action_bounds(const Sprite& sprite, const Act& act, std::size_t action,
                   int& min_x, int& min_y, int& max_x, int& max_y);

// Draws one motion into a canvas of the given bounds. `palette` overrides the
// sprite's own when supplied.
Canvas compose(const Sprite& sprite, const Act& act, std::size_t action, std::size_t motion,
               int min_x, int min_y, int max_x, int max_y, const Palette* palette);

// Draws a single frame on its own, for sprites with no .act beside them.
Canvas compose_frame(const Sprite& sprite, std::size_t frame, const Palette* palette);

} // namespace spr
