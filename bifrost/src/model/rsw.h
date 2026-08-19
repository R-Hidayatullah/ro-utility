// Reader for Gravity's RSW world files -- the map's top-level description.
//
// Layout follows CWorld's loader, sub_798A90, which refuses anything past
// version 2.6. Almost every field is gated on a version, and when one is
// absent the client substitutes a default rather than failing:
//
//   char  magic[4] = "GRSW"
//   u8    major, minor
//   i32   build                        -- 2.5 and later
//   u8    unnamed                      -- 2.2 and later
//   char  ini_file[40]                 -- read and thrown away
//   char  gnd_file[40]
//   char  gat_file[40]                 -- 1.4 and later
//   char  source_file[40]
//   f32   water_level                  -- 1.3 and later, and absent from 2.6
//   i32   water_type; f32 wave_height, wave_speed, wave_pitch   -- 1.8+, not 2.6
//   i32   water_anim_speed             -- 1.9+, not 2.6
//   i32   longitude, latitude          -- 1.5 and later
//   f32   diffuse[3], ambient[3]       -- 1.5 and later
//   u32   unnamed                      -- 1.7 and later
//   i32   unnamed[4]                   -- 1.6 and later
//   i32   object_count
//   ...objects, each a type word then a fixed body...
//   Node  tree[1365]                   -- major 2 with a non-zero minor
//
// Version 2.6 drops the water block from the header entirely rather than
// zeroing it, and from build 186 on it adds one byte to every model record.
// Both are easy to miss and both desync the rest of the file.
//
// The four words gated on 1.6 default to -500, 500, -500, 500 when absent,
// which reads like a bounding box, but retail values do not have that shape
// (prontera stores 9, 34004, 512, 0), so they are left unnamed.
//
// All 1,012 .rsw in data.grf are consumed to the last byte by this layout.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rsw {

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

// A placed model: which .rsm to draw, and where. Positions are relative to the
// centre of the map; rotations are degrees applied Z, then X, then Y.
struct ModelPlacement {
    std::string name;          // the placement's own name, not the file
    std::string model_file;    // path under data\model
    std::string node_name;
    std::int32_t animation_type = 0;
    float animation_speed = 1.0f;
    std::int32_t block_type = 0;
    Vec3 position;
    Vec3 rotation;
    Vec3 scale{1, 1, 1};
};

struct LightSource {
    std::string name;
    Vec3 position;
    Vec3 color{1, 1, 1};
    float range = 0;
};

struct SoundSource {
    std::string name;
    std::string wave_file;
    Vec3 position;
    float volume = 1.0f;
    float range = 0;
    float cycle = 0;
};

struct EffectSource {
    std::string name;
    Vec3 position;
    std::int32_t id = 0;
    float delay = 0;
};

struct World {
    int version_major = 0;
    int version_minor = 0;
    std::int32_t build = 0;

    std::string gnd_file;
    std::string gat_file;
    std::string source_file;

    bool  has_water = false;
    float water_level = 0;
    std::int32_t water_type = 0;
    float wave_height = 1.0f, wave_speed = 2.0f, wave_pitch = 50.0f;

    std::int32_t longitude = 45, latitude = 45;
    float diffuse[3]{1, 1, 1};
    float ambient[3]{1, 1, 1};

    std::vector<ModelPlacement> models;
    std::vector<LightSource>    lights;
    std::vector<SoundSource>    sounds;
    std::vector<EffectSource>   effects;

    std::size_t trailing = 0;

    bool empty() const noexcept { return models.empty(); }
};

bool parse(std::span<const std::uint8_t> data, World& world, std::wstring& error);

} // namespace rsw
