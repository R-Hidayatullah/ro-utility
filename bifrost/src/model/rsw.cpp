#include "model/rsw.h"

#include <cstring>

namespace rsw {
namespace {

constexpr std::size_t kNameBytes  = 40;
constexpr std::size_t kModelBytes = 196;   // name[80], node[80], pos, rot, scale
constexpr std::size_t kTreeNodes  = 1365;  // four-way to depth 5
constexpr std::size_t kTreeNodeBytes = 48;

// The other three bodies are read field by field below and come to the sizes
// the client uses: light 108, sound 192 (188 on major 1, which has no cycle),
// effect 116.

class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> d) : data_(d) {}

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
    std::uint32_t u32() {
        const std::uint8_t* p = take(4);
        std::uint32_t v = 0;
        if (p) std::memcpy(&v, p, 4);
        return v;
    }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    float f32() {
        const std::uint8_t* p = take(4);
        float v = 0;
        if (p) std::memcpy(&v, p, 4);
        return v;
    }
    std::string name(std::size_t width) {
        const std::uint8_t* p = take(width);
        if (!p) return std::string();
        const char* s = reinterpret_cast<const char*>(p);
        return std::string(s, ::strnlen(s, width));
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    bool failed_ = false;
};

Vec3 read_vec3(Reader& r) {
    Vec3 v;
    v.x = r.f32();
    v.y = r.f32();
    v.z = r.f32();
    return v;
}

} // namespace

bool parse(std::span<const std::uint8_t> data, World& world, std::wstring& error) {
    world = World{};

    if (data.size() < 6 || std::memcmp(data.data(), "GRSW", 4) != 0) {
        error = L"Not an RSW world file.";
        return false;
    }
    world.version_major = data[4];
    world.version_minor = data[5];
    const unsigned version = static_cast<unsigned>(data[4]) << 8 | data[5];
    if (version > 0x206u) {
        error = L"RSW version " + std::to_wstring(data[4]) + L"." + std::to_wstring(data[5]) +
                L" is newer than the 2.6 the client accepts.";
        return false;
    }
    const auto at_least = [version](unsigned mj, unsigned mn) {
        return version >= ((mj << 8) | mn);
    };

    Reader r(data);
    r.take(6);

    if (world.version_major == 2 && world.version_minor >= 5) world.build = r.i32();
    if (world.version_major == 2 && world.version_minor >= 2) r.take(1);

    r.take(kNameBytes);  // the ini name the client reads and discards
    world.gnd_file = r.name(kNameBytes);
    if (at_least(1, 4)) world.gat_file = r.name(kNameBytes);
    world.source_file = r.name(kNameBytes);

    // 2.6 drops the whole water block rather than zeroing it.
    if (!(world.version_major == 2 && world.version_minor >= 6)) {
        if (at_least(1, 3)) {
            world.water_level = r.f32();
            world.has_water = true;
        }
        if (at_least(1, 8)) {
            world.water_type = r.i32();
            world.wave_height = r.f32();
            world.wave_speed = r.f32();
            world.wave_pitch = r.f32();
        }
        if (at_least(1, 9)) r.i32();  // animation speed
    }

    if (at_least(1, 5)) {
        world.longitude = r.i32();
        world.latitude = r.i32();
        for (float& f : world.diffuse) f = r.f32();
        for (float& f : world.ambient) f = r.f32();
    }
    if (at_least(1, 7)) r.take(4);
    if (at_least(1, 6)) r.take(16);  // four words this reader will not name

    const std::int32_t object_count = r.i32();
    if (object_count < 0) {
        error = L"RSW object count is negative.";
        return false;
    }

    for (std::int32_t i = 0; i < object_count && !r.failed(); ++i) {
        const std::uint32_t type = r.u32();
        if (r.failed()) break;
        switch (type) {
            case 1: {
                ModelPlacement m;
                if (at_least(1, 3)) {
                    m.name = r.name(kNameBytes);
                    m.animation_type = r.i32();
                    m.animation_speed = r.f32();
                    m.block_type = r.i32();
                    // 2.6 gained a byte here, but only from build 186 on.
                    if (version >= 0x206u && world.build >= 186) r.take(1);
                    // The client clamps out-of-range speeds to 1.
                    if (!(m.animation_speed > 0.0f && m.animation_speed <= 100.0f))
                        m.animation_speed = 1.0f;
                }
                const std::uint8_t* p = r.take(kModelBytes);
                if (!p) break;
                const char* s = reinterpret_cast<const char*>(p);
                m.model_file.assign(s, ::strnlen(s, 80));
                m.node_name.assign(s + 80, ::strnlen(s + 80, 80));
                std::memcpy(&m.position, p + 160, 12);
                std::memcpy(&m.rotation, p + 172, 12);
                std::memcpy(&m.scale, p + 184, 12);
                world.models.push_back(std::move(m));
                break;
            }
            case 2: {
                LightSource l;
                l.name = r.name(80);
                l.position = read_vec3(r);
                l.color.x = r.f32();
                l.color.y = r.f32();
                l.color.z = r.f32();
                l.range = r.f32();
                world.lights.push_back(std::move(l));
                break;
            }
            case 3: {
                SoundSource s;
                s.name = r.name(80);
                s.wave_file = r.name(80);
                s.position = read_vec3(r);
                s.volume = r.f32();
                r.i32();  // width
                r.i32();  // height
                s.range = r.f32();
                if (world.version_major >= 2) s.cycle = r.f32();
                world.sounds.push_back(std::move(s));
                break;
            }
            case 4: {
                EffectSource e;
                e.name = r.name(80);
                e.position = read_vec3(r);
                e.id = r.i32();
                e.delay = r.f32();
                r.take(16);  // four parameters
                world.effects.push_back(std::move(e));
                break;
            }
            default:
                // The client's switch ignores an unknown type without consuming
                // a body, so it would read every later object from the wrong
                // offset. Stopping is the honest response.
                error = L"RSW holds an object of unknown type " + std::to_wstring(type) +
                        L"; the rest of the file cannot be walked.";
                return false;
        }
    }

    if (r.failed()) {
        error = L"The RSW ends before the objects its header describes.";
        return false;
    }

    if (world.version_major == 2 && world.version_minor != 0)
        r.take(kTreeNodes * kTreeNodeBytes);

    world.trailing = r.failed() ? 0 : r.remaining();
    return true;
}

} // namespace rsw
