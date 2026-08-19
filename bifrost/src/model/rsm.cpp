#include "model/rsm.h"

#include <cstring>
#include <unordered_map>

#include "util/encoding.h"

namespace rsm {
namespace {

// Sequential reader over the decoded entry. Every read is bounds-checked; the
// first overrun latches `failed` so the caller only has to test once.
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> data) : data_(data) {}

    bool failed() const noexcept { return failed_; }
    std::size_t position() const noexcept { return pos_; }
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

    std::int32_t i32() {
        const std::uint8_t* p = take(4);
        std::int32_t v = 0;
        if (p) std::memcpy(&v, p, 4);
        return v;
    }

    float f32() {
        const std::uint8_t* p = take(4);
        float v = 0;
        if (p) std::memcpy(&v, p, 4);
        return v;
    }

    std::uint8_t u8() {
        const std::uint8_t* p = take(1);
        return p ? *p : 0;
    }

    void floats(float* dst, std::size_t n) {
        const std::uint8_t* p = take(4 * n);
        if (p) std::memcpy(dst, p, 4 * n);
        else   std::memset(dst, 0, 4 * n);
    }

    // Fixed-width, NUL-padded name field.
    std::string name(std::size_t width) {
        const std::uint8_t* p = take(width);
        if (!p) return {};
        std::size_t len = 0;
        while (len < width && p[len] != 0) ++len;
        return std::string(reinterpret_cast<const char*>(p), len);
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    bool failed_ = false;
};

// A count field is the first thing a corrupt file gets wrong, so refuse any
// that cannot fit in what is left even at one byte per element.
bool plausible(const Reader& r, std::int32_t count, std::size_t stride) {
    return count >= 0 && static_cast<std::size_t>(count) <= r.remaining() / (stride ? stride : 1);
}

} // namespace

std::wstring Model::version_text() const {
    return std::to_wstring(version_major) + L"." + std::to_wstring(version_minor);
}

bool parse(std::span<const std::uint8_t> data, Model& model, std::wstring& error) {
    model = Model{};

    Reader r(data);
    const std::uint8_t* magic = r.take(4);
    if (!magic || std::memcmp(magic, "GRSM", 4) != 0) {
        error = L"Not an RSM model (magic is not \"GRSM\").";
        return false;
    }

    model.version_major = r.u8();
    model.version_minor = r.u8();
    if (model.version_major == 2) return parse_rsm2(data, model, error);
    if (model.version_major != 1 || model.version_minor < 1 || model.version_minor > 5) {
        error = L"RSM version " + model.version_text() +
                L" is not supported (this reader handles 1.1 through 1.5).";
        return false;
    }
    const int minor = model.version_minor;

    model.animation_length = r.i32();
    model.shade_type       = r.i32();
    model.alpha            = (minor >= 4) ? r.u8() : 255;
    r.take(16);  // reserved

    const std::int32_t texture_count = r.i32();
    if (!plausible(r, texture_count, 40)) {
        error = L"Corrupt model: implausible texture count.";
        return false;
    }
    model.textures.reserve(static_cast<std::size_t>(texture_count));
    for (std::int32_t i = 0; i < texture_count; ++i)
        model.textures.push_back(r.name(40));

    model.root_name = r.name(40);

    const std::int32_t node_count = r.i32();
    if (!plausible(r, node_count, 96)) {   // 80 bytes of names plus five counts
        error = L"Corrupt model: implausible node count.";
        return false;
    }

    model.nodes.resize(static_cast<std::size_t>(node_count));
    for (Node& n : model.nodes) {
        n.name        = r.name(40);
        n.parent_name = r.name(40);

        const std::int32_t node_textures = r.i32();
        if (!plausible(r, node_textures, 4)) {
            error = L"Corrupt model: implausible per-node texture count.";
            return false;
        }
        n.textures.reserve(static_cast<std::size_t>(node_textures));
        for (std::int32_t i = 0; i < node_textures; ++i)
            n.textures.push_back(static_cast<std::uint32_t>(r.i32()));

        r.floats(n.offset, 12);
        r.floats(&n.pos.x, 3);
        n.rot_angle = r.f32();
        r.floats(&n.rot_axis.x, 3);
        r.floats(&n.scale.x, 3);

        const std::int32_t vertex_count = r.i32();
        if (!plausible(r, vertex_count, 12)) {
            error = L"Corrupt model: implausible vertex count.";
            return false;
        }
        n.vertices.resize(static_cast<std::size_t>(vertex_count));
        for (Vec3& v : n.vertices) {
            r.floats(&v.x, 3);
            // The client folds the node's offset matrix into the positions as
            // it reads them, so everything downstream sees node-local space.
            const float x = v.x, y = v.y, z = v.z;
            v.x = n.offset[0] * x + n.offset[3] * y + n.offset[6] * z + n.offset[9];
            v.y = n.offset[1] * x + n.offset[4] * y + n.offset[7] * z + n.offset[10];
            v.z = n.offset[2] * x + n.offset[5] * y + n.offset[8] * z + n.offset[11];
        }

        const std::size_t tc_stride = (minor == 1) ? 8u : 12u;
        const std::int32_t texcoord_count = r.i32();
        if (!plausible(r, texcoord_count, tc_stride)) {
            error = L"Corrupt model: implausible texture coordinate count.";
            return false;
        }
        n.texcoords.resize(static_cast<std::size_t>(texcoord_count));
        for (TexCoord& t : n.texcoords) {
            if (minor != 1) t.color = static_cast<std::uint32_t>(r.i32());
            t.u = r.f32();
            t.v = r.f32();
        }

        const std::size_t face_stride = (minor == 1) ? 20u : 24u;
        const std::int32_t face_count = r.i32();
        if (!plausible(r, face_count, face_stride)) {
            error = L"Corrupt model: implausible face count.";
            return false;
        }
        n.faces.resize(static_cast<std::size_t>(face_count));
        for (Face& f : n.faces) {
            const std::uint8_t* p = r.take(face_stride);
            if (!p) break;
            std::memcpy(f.vertex,   p,      6);
            std::memcpy(f.texcoord, p + 6,  6);
            std::memcpy(&f.texture, p + 12, 2);
            std::memcpy(&f.padding, p + 14, 2);
            std::memcpy(&f.two_sided, p + 16, 4);
            if (minor != 1) std::memcpy(&f.smooth_group, p + 20, 4);
        }

        const std::int32_t rot_key_count = r.i32();
        if (!plausible(r, rot_key_count, 20)) {
            error = L"Corrupt model: implausible keyframe count.";
            return false;
        }
        n.rot_keys.resize(static_cast<std::size_t>(rot_key_count));
        for (RotKey& k : n.rot_keys) {
            k.frame = r.i32();
            r.floats(k.quat, 4);
        }

        if (r.failed()) {
            error = L"Model ends in the middle of node \"" + util::from_grf_name(n.name) + L"\".";
            return false;
        }
    }

    // Volume boxes and anything past them are not needed to draw the model, and
    // a few retail files put unrelated bytes here, so nothing below is fatal.

    if (model.nodes.empty()) {
        error = L"Model contains no nodes.";
        return false;
    }

    // Resolve the parent links by name. Names repeat in a few models, so the
    // first match wins, mirroring the client's node lookup.
    std::unordered_map<std::string, int> by_name;
    by_name.reserve(model.nodes.size());
    for (std::size_t i = 0; i < model.nodes.size(); ++i)
        by_name.emplace(model.nodes[i].name, static_cast<int>(i));

    for (std::size_t i = 0; i < model.nodes.size(); ++i) {
        Node& n = model.nodes[i];
        if (n.parent_name.empty() || n.parent_name == n.name) continue;
        auto it = by_name.find(n.parent_name);
        if (it != by_name.end() && it->second != static_cast<int>(i))
            n.parent = it->second;
    }

    // A cycle would hang the transform walk; break any that survived.
    for (std::size_t i = 0; i < model.nodes.size(); ++i) {
        int slow = static_cast<int>(i), fast = static_cast<int>(i);
        while (fast >= 0 && model.nodes[static_cast<std::size_t>(fast)].parent >= 0) {
            fast = model.nodes[static_cast<std::size_t>(fast)].parent;
            fast = (fast >= 0) ? model.nodes[static_cast<std::size_t>(fast)].parent : -1;
            slow = model.nodes[static_cast<std::size_t>(slow)].parent;
            if (fast >= 0 && fast == slow) {
                model.nodes[static_cast<std::size_t>(i)].parent = -1;
                break;
            }
        }
    }

    return true;
}

} // namespace rsm
