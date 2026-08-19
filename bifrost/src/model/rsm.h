// Reader for Gravity's RSM models (the .rsm files under data\model\).
//
// Layout follows C3dModelRes::Load in the client (Ragexe.exe 0x787F60, the
// `Load` slot of the C3dModelRes vtable at 0xEF9124):
//
//   char  magic[4] = "GRSM"
//   u8    major, minor        -- major must be 1, minor 1..5
//   i32   animation_length
//   i32   shade_type
//   u8    alpha               -- only when minor >= 4, otherwise 255
//   u8    reserved[16]
//   i32   texture_count;  char texture_name[40][texture_count]
//   char  root_node_name[40]
//   i32   node_count;     Node[node_count]
//   i32   volume_box_count;  VolumeBox[...]   -- shadow/collision volumes
//
// and per node:
//
//   char  name[40], parent_name[40]
//   i32   texture_count;  i32 texture_index[texture_count]
//   f32   offset[12]      -- 3x3 basis (column-major) plus a translation
//   f32   pos[3], rot_angle, rot_axis[3], scale[3]
//   i32   vertex_count;    f32 xyz[3][vertex_count]
//   i32   texcoord_count;  minor == 1 ? {f32 u,v} : {u32 color, f32 u,v}
//   i32   face_count;      minor == 1 ? 20 bytes : 24 bytes (adds smooth_group)
//   i32   rot_key_count;   {i32 frame, f32 quat[4]}[rot_key_count]
//
// The client bakes `offset` into the vertex positions as it reads them, so
// `Node::vertices` here are already in the node's own space and `offset` is
// kept only for reference. Major version 2 and 3 archives exist (the client
// dispatches them from C3dModelRes2::Load at 0x789290) but use a different,
// length-prefixed encoding and are reported as unsupported.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rsm {

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

struct TexCoord {
    std::uint32_t color = 0xFFFFFFFF;
    float u = 0, v = 0;
};

struct Face {
    std::uint16_t vertex[3]{};
    std::uint16_t texcoord[3]{};
    std::uint16_t texture = 0;
    std::uint16_t padding = 0;
    std::int32_t  two_sided = 0;
    std::int32_t  smooth_group = 0;
};

struct RotKey {
    std::int32_t frame = 0;
    float quat[4]{0, 0, 0, 1};
};

struct Node {
    std::string name;
    std::string parent_name;
    std::vector<std::uint32_t> textures;   // indices into Model::textures
    float offset[12]{};                    // already applied to `vertices`
    Vec3  pos;
    Vec3  rot_axis;
    Vec3  scale{1, 1, 1};
    float rot_angle = 0;                   // radians, about rot_axis
    std::vector<Vec3>     vertices;
    std::vector<TexCoord> texcoords;
    std::vector<Face>     faces;
    std::vector<RotKey>   rot_keys;
    int parent = -1;                       // index into Model::nodes, -1 for root
};

struct Model {
    int  version_major = 0;
    int  version_minor = 0;
    std::int32_t animation_length = 0;
    std::int32_t shade_type = 0;
    std::uint8_t alpha = 255;
    std::vector<std::string> textures;     // paths under data\texture
    std::string root_name;
    std::vector<Node> nodes;

    bool empty() const noexcept { return nodes.empty(); }
    std::wstring version_text() const;
};

// Parses `data` into `model`. Returns false and fills `error` when the payload
// is not an RSM this reader understands. Trailing bytes past the node table are
// tolerated: a handful of retail models carry keyframe data there that the
// client itself does not read.
bool parse(std::span<const std::uint8_t> data, Model& model, std::wstring& error);

// RSM 2.x (.rsm2). `parse` dispatches here on the major version; it is exposed
// so callers can reach it directly. Implemented in rsm2.cpp.
bool parse_rsm2(std::span<const std::uint8_t> data, Model& model, std::wstring& error);

} // namespace rsm
