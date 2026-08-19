// Reader for RSM 2.x models (the .rsm2 entries under data\model\).
//
// The client keeps these on a separate class from RSM 1.x -- C3dModelRes2::Load
// at 0x789290 dispatches on the minor version to 0x790EB0 (2.1), 0x791B00 (2.2)
// and 0x7928C0 (2.3), all building C3dNodeResV2 nodes. Layout, after the shared
// "GRSM" magic and the two version bytes:
//
//   i32 animation_length, i32 shade_type, u8 alpha, i32 frames_per_second
//   i32 count; length-prefixed texture names
//   2.2 only: a second length-prefixed string list
//   i32 node_count, then per node:
//     length-prefixed name and parent name
//     i32 count; 2.2 takes texture indices, 2.3 takes texture names
//     f32 offset[12]
//     i32 vertex_count;   f32 xyz[3] each
//     i32 texcoord_count; u32 colour + f32 uv each
//     i32 face_count; each face is a length-prefixed record whose first 20
//       bytes match RSM1's, followed by (length - 20) / 4 smoothing groups
//     three keyframe streams, each i32 count + 20 bytes per key: position
//       (sub_60E840), rotation (sub_60E740) and scale (sub_60E650), in that
//       order in all three of the 2.1/2.2/2.3 loaders
//     2.3 only: a track map -- i32 count of {u32 key, i32 count of
//       {u32 key, i32 count, count * 8 bytes}} (sub_60E8C0)
//   optional trailing volume boxes
//
// Verified against data.grf: all 2,045 .rsm2 entries -- 1,682 at 2.3 and 363 at
// 2.2 -- are consumed to the byte.
//
// Unlike RSM1 the client does not transform the vertices at load, so the offset
// matrix carries the node's placement; it is baked in here to keep the geometry
// path downstream identical for both formats.

#include <cmath>
#include <cstring>
#include <unordered_map>

#include "model/rsm.h"
#include "util/encoding.h"

namespace rsm {
namespace {

class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> data) : data_(data) {}

    bool failed() const noexcept { return failed_; }
    std::size_t remaining() const noexcept { return failed_ ? 0 : data_.size() - pos_; }

    const std::uint8_t* take(std::size_t n) {
        if (failed_ || n > data_.size() - pos_) {
            failed_ = true;
            return nullptr;
        }
        const std::uint8_t* p = data_.data() + pos_;
        pos_ += n;
        return p;
    }

    std::uint8_t u8() {
        const std::uint8_t* p = take(1);
        return p ? *p : 0;
    }
    std::uint32_t u32() {
        const std::uint8_t* p = take(4);
        std::uint32_t v = 0;
        if (p) std::memcpy(&v, p, 4);
        return v;
    }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    void floats(float* dst, std::size_t n) {
        const std::uint8_t* p = take(4 * n);
        if (p) std::memcpy(dst, p, 4 * n);
        else   std::memset(dst, 0, 4 * n);
    }

    // Every string in this format is a byte count followed by the bytes.
    std::string string() {
        const std::uint32_t n = u32();
        if (n > remaining()) {
            failed_ = true;
            return {};
        }
        const std::uint8_t* p = take(n);
        if (!p) return {};
        std::size_t len = 0;
        while (len < n && p[len] != 0) ++len;
        return std::string(reinterpret_cast<const char*>(p), len);
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    bool failed_ = false;
};

bool plausible(const Reader& r, std::int64_t count, std::size_t stride) {
    return count >= 0 && static_cast<std::uint64_t>(count) <=
                             r.remaining() / (stride ? stride : 1);
}

// The three streams share a shape: a count, then 20 bytes per key.
bool skip_keys(Reader& r) {
    const std::int64_t n = r.i32();
    if (!plausible(r, n, 20)) return false;
    r.take(static_cast<std::size_t>(n) * 20);
    return !r.failed();
}

// The middle of the three streams is rotation: the client seeds each record
// with (0,0,0,1) before reading it (sub_60E740, default at 0xED5220), which the
// position and scale readers either side of it do not do.
bool read_rot_keys(Reader& r, std::vector<RotKey>& out) {
    const std::int64_t n = r.i32();
    if (!plausible(r, n, 20)) return false;
    out.resize(static_cast<std::size_t>(n));
    for (RotKey& k : out) {
        k.frame = r.i32();
        r.floats(k.quat, 4);
    }
    return !r.failed();
}

// Whether the offset's 3x3 is a plain axis-aligned scale. RSM2 has no
// rot_angle/rot_axis pair, so a node's orientation lives in either the offset
// or the rotation stream -- never meaningfully in both.
bool offset_is_pure_scale(const float offset[12]) {
    const float off_diagonal[6] = {offset[1], offset[2], offset[3],
                                   offset[5], offset[6], offset[7]};
    for (const float v : off_diagonal)
        if (std::fabs(v) > 1e-4f) return false;
    return true;
}

} // namespace

bool parse_rsm2(std::span<const std::uint8_t> data, Model& model, std::wstring& error) {
    model = Model{};
    Reader r(data);

    const std::uint8_t* magic = r.take(4);
    if (!magic || std::memcmp(magic, "GRSM", 4) != 0) {
        error = L"Not an RSM model (magic is not \"GRSM\").";
        return false;
    }
    model.version_major = r.u8();
    model.version_minor = r.u8();
    if (model.version_major != 2 || model.version_minor < 1 || model.version_minor > 3) {
        error = L"RSM version " + model.version_text() +
                L" is not supported (this reader handles 2.1 through 2.3).";
        return false;
    }
    const bool textures_by_name = model.version_minor >= 3;
    const bool has_track_map = model.version_minor >= 3;
    const bool has_second_list = model.version_minor < 3;

    model.animation_length = r.i32();
    model.shade_type = r.i32();
    model.alpha = r.u8();
    r.i32();  // frames per second

    const std::int64_t texture_count = r.i32();
    if (!plausible(r, texture_count, 4)) {
        error = L"Corrupt model: implausible texture count.";
        return false;
    }
    for (std::int64_t i = 0; i < texture_count; ++i) model.textures.push_back(r.string());

    if (has_second_list) {
        // 2.1 and 2.2 carry a second name list before the nodes.
        const std::int64_t extra = r.i32();
        if (!plausible(r, extra, 4)) {
            error = L"Corrupt model: implausible name list.";
            return false;
        }
        for (std::int64_t i = 0; i < extra; ++i) {
            const std::string name = r.string();
            if (model.root_name.empty()) model.root_name = name;
        }
    }

    const std::int64_t node_count = r.i32();
    if (!plausible(r, node_count, 24)) {
        error = L"Corrupt model: implausible node count.";
        return false;
    }

    model.nodes.resize(static_cast<std::size_t>(node_count));
    for (Node& n : model.nodes) {
        n.name = r.string();
        n.parent_name = r.string();

        const std::int64_t node_textures = r.i32();
        if (!plausible(r, node_textures, 4)) {
            error = L"Corrupt model: implausible per-node texture count.";
            return false;
        }
        for (std::int64_t i = 0; i < node_textures; ++i) {
            if (textures_by_name) {
                // 2.3 names its textures inline; map them back onto the model's
                // list, appending any the header did not mention.
                const std::string name = r.string();
                std::uint32_t index = 0;
                bool found = false;
                for (std::size_t t = 0; t < model.textures.size(); ++t) {
                    if (model.textures[t] == name) {
                        index = static_cast<std::uint32_t>(t);
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    index = static_cast<std::uint32_t>(model.textures.size());
                    model.textures.push_back(name);
                }
                n.textures.push_back(index);
            } else {
                n.textures.push_back(static_cast<std::uint32_t>(r.i32()));
            }
        }

        r.floats(n.offset, 12);

        const std::int64_t vertex_count = r.i32();
        if (!plausible(r, vertex_count, 12)) {
            error = L"Corrupt model: implausible vertex count.";
            return false;
        }
        n.vertices.resize(static_cast<std::size_t>(vertex_count));
        for (Vec3& v : n.vertices) {
            r.floats(&v.x, 3);
            // RSM2 leaves the offset matrix on the node; folding it in here
            // matches what the RSM1 loader does and keeps the renderer common.
            // Only the 3x3 is baked -- the translation goes on `pos` so that the
            // transform walk still applies it after any rotation. Baking it here
            // would make a rotated node swing around the model origin instead of
            // its own pivot. With no rotation the two are identical.
            const float x = v.x, y = v.y, z = v.z;
            v.x = n.offset[0] * x + n.offset[3] * y + n.offset[6] * z;
            v.y = n.offset[1] * x + n.offset[4] * y + n.offset[7] * z;
            v.z = n.offset[2] * x + n.offset[5] * y + n.offset[8] * z;
            // RSM1 puts +Y downwards and the renderer flips the whole scene once
            // to suit it. RSM2 authors +Y upwards instead -- 1255 of the corpus
            // sit above y=0 against 75 below -- so that single flip stands RSM1
            // up and turns every RSM2 model on its head. Negating Y here cancels
            // it, leaving both formats in one convention downstream.
            v.y = -v.y;
        }
        n.pos = Vec3{n.offset[9], -n.offset[10], n.offset[11]};

        const std::int64_t texcoord_count = r.i32();
        if (!plausible(r, texcoord_count, 12)) {
            error = L"Corrupt model: implausible texture coordinate count.";
            return false;
        }
        n.texcoords.resize(static_cast<std::size_t>(texcoord_count));
        for (TexCoord& t : n.texcoords) {
            t.color = r.u32();
            r.floats(&t.u, 1);
            r.floats(&t.v, 1);
        }

        const std::int64_t face_count = r.i32();
        if (!plausible(r, face_count, 24)) {
            error = L"Corrupt model: implausible face count.";
            return false;
        }
        n.faces.resize(static_cast<std::size_t>(face_count));
        for (Face& f : n.faces) {
            const std::uint32_t length = r.u32();
            if (length < 20 || length > r.remaining()) {
                error = L"Corrupt model: bad face record length.";
                return false;
            }
            const std::uint8_t* p = r.take(length);
            if (!p) break;
            std::memcpy(f.vertex,   p,      6);
            std::memcpy(f.texcoord, p + 6,  6);
            std::memcpy(&f.texture, p + 12, 2);
            std::memcpy(&f.padding, p + 14, 2);
            std::memcpy(&f.two_sided, p + 16, 4);
            // The tail is a list of smoothing groups; the first is enough to
            // drive shading the way the single RSM1 field does.
            if (length >= 24) std::memcpy(&f.smooth_group, p + 20, 4);
        }

        // Position, rotation, scale. RSM2 nodes carry no rot_angle/rot_axis, so
        // the rotation stream is the only place a node's orientation can live
        // apart from the offset -- skipping it left 235 nodes across the corpus
        // drawn unrotated. The position and scale streams are pure animation on
        // top of the offset and are still skipped.
        if (!skip_keys(r) || !read_rot_keys(r, n.rot_keys) || !skip_keys(r)) {
            error = L"Corrupt model: implausible keyframe count.";
            return false;
        }
        // Where the offset already orients the node, that orientation is the
        // rest pose and the stream only animates around it; taking the first key
        // as well would rotate the node twice. 79 of the 235 are in that case.
        if (!offset_is_pure_scale(n.offset)) n.rot_keys.clear();

        // The keys describe a rotation in the file's +Y-up basis, so they have
        // to be carried into the flipped one: conjugating by diag(1,-1,1)
        // reflects the axis and reverses the angle, which for a quaternion is
        // (x, y, z, w) -> (-x, y, -z, w). Skipping this would leave the rotated
        // nodes turning the wrong way about the wrong axis.
        for (RotKey& k : n.rot_keys) {
            k.quat[0] = -k.quat[0];
            k.quat[2] = -k.quat[2];
        }

        if (has_track_map) {
            const std::int64_t outer = r.i32();
            if (!plausible(r, outer, 8)) {
                error = L"Corrupt model: implausible track map.";
                return false;
            }
            for (std::int64_t i = 0; i < outer && !r.failed(); ++i) {
                r.u32();  // track key
                const std::int64_t inner = r.i32();
                if (!plausible(r, inner, 8)) {
                    error = L"Corrupt model: implausible track map.";
                    return false;
                }
                for (std::int64_t k = 0; k < inner && !r.failed(); ++k) {
                    r.u32();
                    const std::int64_t samples = r.i32();
                    if (!plausible(r, samples, 8)) {
                        error = L"Corrupt model: implausible track map.";
                        return false;
                    }
                    r.take(static_cast<std::size_t>(samples) * 8);
                }
            }
        }

        if (r.failed()) {
            error = L"Model ends in the middle of node \"" + util::from_grf_name(n.name) + L"\".";
            return false;
        }
    }

    if (model.nodes.empty()) {
        error = L"Model contains no nodes.";
        return false;
    }
    if (model.root_name.empty()) model.root_name = model.nodes.front().name;

    // Parent links by name, exactly as the 1.x reader resolves them.
    std::unordered_map<std::string, int> by_name;
    by_name.reserve(model.nodes.size());
    for (std::size_t i = 0; i < model.nodes.size(); ++i)
        by_name.emplace(model.nodes[i].name, static_cast<int>(i));
    for (std::size_t i = 0; i < model.nodes.size(); ++i) {
        Node& n = model.nodes[i];
        if (n.parent_name.empty() || n.parent_name == n.name) continue;
        const auto it = by_name.find(n.parent_name);
        if (it != by_name.end() && it->second != static_cast<int>(i)) n.parent = it->second;
    }

    // The offset matrix is absolute, so the hierarchy must not compound it.
    for (Node& n : model.nodes) n.parent = -1;

    return true;
}

} // namespace rsm
