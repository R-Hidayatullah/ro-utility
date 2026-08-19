#include "model/gnd.h"

#include <cstring>

#include "util/encoding.h"

namespace gnd {
namespace {

constexpr std::size_t kLightmapBytes = 256;
constexpr std::size_t kTileBytes = 40;
constexpr std::size_t kCellBytes = 28;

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

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    bool failed_ = false;
};

} // namespace

bool parse(std::span<const std::uint8_t> data, Ground& ground, std::wstring& error) {
    ground = Ground{};

    if (data.size() < 6 || std::memcmp(data.data(), "GRGN", 4) != 0) {
        error = L"Not a GND ground mesh.";
        return false;
    }
    ground.version_major = data[4];
    ground.version_minor = data[5];
    // The client requires 1.7 or later and refuses everything else outright.
    if (ground.version_major != 1 || ground.version_minor <= 6) {
        error = L"GND version " + std::to_wstring(ground.version_major) + L"." +
                std::to_wstring(ground.version_minor) + L" is older than the 1.7 the client takes.";
        return false;
    }

    Reader r(data);
    r.take(6);
    ground.width = r.i32();
    ground.height = r.i32();
    ground.zoom = r.f32();
    const std::int32_t texture_count = r.i32();
    const std::int32_t name_length = r.i32();

    if (ground.width <= 0 || ground.height <= 0 || ground.width > 4096 || ground.height > 4096) {
        error = L"GND dimensions are out of range.";
        return false;
    }
    if (texture_count < 0 || name_length <= 0 || name_length > 256) {
        error = L"GND texture table is unusable.";
        return false;
    }

    ground.textures.reserve(static_cast<std::size_t>(texture_count));
    for (std::int32_t i = 0; i < texture_count; ++i) {
        const std::uint8_t* p = r.take(static_cast<std::size_t>(name_length));
        if (!p) break;
        const char* s = reinterpret_cast<const char*>(p);
        ground.textures.emplace_back(s, ::strnlen(s, static_cast<std::size_t>(name_length)));
    }

    ground.lightmap_count = r.i32();
    r.take(12);  // lightmap width, height and cell count: 8, 8, 1 throughout
    if (ground.lightmap_count < 0) {
        error = L"GND lightmap count is negative.";
        return false;
    }
    // The lightmaps themselves are only needed for baked lighting, which this
    // reader does not reproduce, so they are stepped over.
    r.take(static_cast<std::size_t>(ground.lightmap_count) * kLightmapBytes);

    const std::int32_t tile_count = r.i32();
    if (tile_count < 0) {
        error = L"GND tile count is negative.";
        return false;
    }
    ground.tiles.resize(static_cast<std::size_t>(tile_count));
    for (std::int32_t i = 0; i < tile_count; ++i) {
        const std::uint8_t* p = r.take(kTileBytes);
        if (!p) break;
        Tile& t = ground.tiles[static_cast<std::size_t>(i)];
        std::memcpy(t.u, p, 16);
        std::memcpy(t.v, p + 16, 16);
        std::memcpy(&t.texture, p + 32, 2);
        std::memcpy(&t.lightmap, p + 34, 2);
        std::memcpy(t.color, p + 36, 4);
    }

    const std::size_t cells = static_cast<std::size_t>(ground.width) * ground.height;
    ground.cells.resize(cells);
    for (std::size_t i = 0; i < cells; ++i) {
        const std::uint8_t* p = r.take(kCellBytes);
        if (!p) break;
        Cell& c = ground.cells[i];
        std::memcpy(c.height, p, 16);
        std::memcpy(&c.tile_up, p + 16, 4);
        std::memcpy(&c.tile_north, p + 20, 4);
        std::memcpy(&c.tile_east, p + 24, 4);
    }

    if (r.failed()) {
        error = L"The GND ends before the geometry its header describes.";
        return false;
    }

    // 1.8 and later append a block whose stride differs between the two; none
    // of it is geometry, so it only needs stepping over to measure what is left.
    if (ground.version_minor >= 8) {
        r.take(24);
        const std::uint32_t a = r.u32();
        const std::uint32_t b = r.u32();
        const std::size_t stride = (ground.version_minor == 8) ? 4u : 24u;
        r.take(static_cast<std::size_t>(a) * b * stride);
    }
    ground.trailing = r.failed() ? 0 : r.remaining();
    return true;
}

} // namespace gnd
