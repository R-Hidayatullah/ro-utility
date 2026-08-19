#include "sprite/sprite.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace spr {
namespace {

// Sequential reader; the first overrun latches so callers test once at the end.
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
    std::uint16_t u16() {
        const std::uint8_t* p = take(2);
        std::uint16_t v = 0;
        if (p) std::memcpy(&v, p, 2);
        return v;
    }
    std::uint32_t u32() {
        const std::uint8_t* p = take(4);
        std::uint32_t v = 0;
        if (p) std::memcpy(&v, p, 4);
        return v;
    }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    float f32() {
        const std::uint32_t bits = u32();
        float v;
        std::memcpy(&v, &bits, 4);
        return v;
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    bool failed_ = false;
};

// Guards against a corrupt count asking for a huge allocation.
bool plausible(const Reader& r, std::int64_t count, std::size_t stride) {
    return count >= 0 && static_cast<std::uint64_t>(count) <=
                             r.remaining() / (stride ? stride : 1);
}

constexpr int kMaxCanvas = 4096;

struct Rgba {
    std::uint8_t r, g, b, a;
};

Rgba sample(const Sprite& sprite, const Frame& f, const Palette& pal, int x, int y) {
    const std::size_t i = static_cast<std::size_t>(y) * f.width + x;
    if (f.rgba) {
        // RGBA frames are stored bottom-up, and each quad arrives as ABGR.
        const std::size_t flipped =
            static_cast<std::size_t>(f.height - 1 - y) * f.width + x;
        const std::uint8_t* p = f.pixels.data() + flipped * 4;
        return Rgba{p[3], p[2], p[1], p[0]};
    }
    (void)sprite;
    const std::uint8_t index = f.pixels[i];
    const std::uint8_t* e = pal.data() + static_cast<std::size_t>(index) * 4;
    // Palette slot 0 is the transparency key; the stored alpha byte is unused.
    return Rgba{e[0], e[1], e[2], static_cast<std::uint8_t>(index == 0 ? 0 : 255)};
}

// Resolves a layer to a frame, honouring the indexed/RGBA split.
const Frame* frame_for(const Sprite& sprite, const Layer& layer) {
    if (layer.sprite < 0) return nullptr;
    std::size_t index = static_cast<std::size_t>(layer.sprite);
    if (layer.type == 1) index += static_cast<std::size_t>(sprite.indexed_count);
    if (index >= sprite.frames.size()) return nullptr;
    const Frame& f = sprite.frames[index];
    return (f.width > 0 && f.height > 0 && !f.pixels.empty()) ? &f : nullptr;
}

// Half-extents of a layer once scaled and rotated, about its own centre.
void layer_extent(const Frame& f, const Layer& layer, float& half_w, float& half_h) {
    const float w = f.width * std::fabs(layer.scale_x) * 0.5f;
    const float h = f.height * std::fabs(layer.scale_y) * 0.5f;
    const float a = static_cast<float>(layer.rotation) * 3.14159265f / 180.0f;
    const float c = std::fabs(std::cos(a)), s = std::fabs(std::sin(a));
    half_w = w * c + h * s;
    half_h = w * s + h * c;
}

void blend(std::uint8_t* dst, const Rgba& src, std::uint32_t tint) {
    const std::uint32_t ta = (tint >> 24) & 0xFF;
    const std::uint32_t tb = (tint >> 16) & 0xFF;
    const std::uint32_t tg = (tint >> 8) & 0xFF;
    const std::uint32_t tr = tint & 0xFF;

    unsigned a = src.a * (ta ? ta : 255) / 255;
    if (a == 0) return;
    const unsigned r = src.r * tr / 255;
    const unsigned g = src.g * tg / 255;
    const unsigned b = src.b * tb / 255;

    const unsigned inv = 255 - a;
    dst[0] = static_cast<std::uint8_t>((r * a + dst[0] * inv) / 255);
    dst[1] = static_cast<std::uint8_t>((g * a + dst[1] * inv) / 255);
    dst[2] = static_cast<std::uint8_t>((b * a + dst[2] * inv) / 255);
    dst[3] = static_cast<std::uint8_t>(a + dst[3] * inv / 255);
}

void draw_layer(Canvas& canvas, const Sprite& sprite, const Layer& layer,
                const Palette& pal) {
    const Frame* f = frame_for(sprite, layer);
    if (!f) return;

    float half_w = 0, half_h = 0;
    layer_extent(*f, layer, half_w, half_h);

    // Destination window, in canvas pixels.
    const int cx = layer.x + canvas.origin_x;
    const int cy = layer.y + canvas.origin_y;
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - half_w)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - half_h)));
    const int x1 = std::min(canvas.width - 1, static_cast<int>(std::ceil(cx + half_w)));
    const int y1 = std::min(canvas.height - 1, static_cast<int>(std::ceil(cy + half_h)));
    if (x1 < x0 || y1 < y0) return;

    const float a = static_cast<float>(layer.rotation) * 3.14159265f / 180.0f;
    const float ca = std::cos(a), sa = std::sin(a);
    const float sx = (std::fabs(layer.scale_x) < 1e-4f) ? 1e-4f : layer.scale_x;
    const float sy = (std::fabs(layer.scale_y) < 1e-4f) ? 1e-4f : layer.scale_y;

    // Walk the destination and pull from the source, which keeps rotation,
    // scaling and mirroring in one inverse transform.
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const float dx = static_cast<float>(x - cx) + 0.5f;
            const float dy = static_cast<float>(y - cy) + 0.5f;

            float u = dx * ca - dy * sa;
            float v = dx * sa + dy * ca;
            u /= sx;
            v /= sy;
            if (layer.mirror) u = -u;

            const int sxi = static_cast<int>(std::floor(u + f->width * 0.5f));
            const int syi = static_cast<int>(std::floor(v + f->height * 0.5f));
            if (sxi < 0 || syi < 0 || sxi >= f->width || syi >= f->height) continue;

            const Rgba c = sample(sprite, *f, pal, sxi, syi);
            blend(&canvas.pixels[(static_cast<std::size_t>(y) * canvas.width + x) * 4], c,
                  layer.color);
        }
    }
}

Canvas make_canvas(int min_x, int min_y, int max_x, int max_y) {
    Canvas canvas;
    canvas.width = std::clamp(max_x - min_x + 1, 1, kMaxCanvas);
    canvas.height = std::clamp(max_y - min_y + 1, 1, kMaxCanvas);
    canvas.origin_x = -min_x;
    canvas.origin_y = -min_y;
    canvas.pixels.assign(static_cast<std::size_t>(canvas.width) * canvas.height * 4, 0);
    return canvas;
}

} // namespace

std::wstring Sprite::version_text() const {
    return std::to_wstring(version_major) + L"." + std::to_wstring(version_minor);
}

std::wstring Act::version_text() const {
    return std::to_wstring(version_major) + L"." + std::to_wstring(version_minor);
}

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------

bool parse_spr(std::span<const std::uint8_t> data, Sprite& out, std::wstring& error) {
    out = Sprite{};
    Reader r(data);

    const std::uint8_t* magic = r.take(2);
    if (!magic || magic[0] != 'S' || magic[1] != 'P') {
        error = L"Not a sprite (magic is not \"SP\").";
        return false;
    }
    out.version_minor = r.u8();
    out.version_major = r.u8();
    const int version = out.version_major * 10 + out.version_minor;
    if (out.version_major != 1 && out.version_major != 2) {
        error = L"Sprite version " + out.version_text() + L" is not supported.";
        return false;
    }

    const int indexed = r.u16();
    const int rgba = (version >= 20) ? r.u16() : 0;
    if (!plausible(r, indexed, 4) || !plausible(r, rgba, 4)) {
        error = L"Corrupt sprite: implausible frame count.";
        return false;
    }
    out.indexed_count = indexed;
    out.frames.reserve(static_cast<std::size_t>(indexed) + rgba);

    for (int i = 0; i < indexed; ++i) {
        Frame f;
        f.width = r.u16();
        f.height = r.u16();
        const std::size_t pixels = static_cast<std::size_t>(f.width) * f.height;

        if (version >= 21) {
            const std::size_t encoded = r.u16();
            const std::uint8_t* src = r.take(encoded);
            if (!src) break;
            f.pixels.reserve(pixels);
            // 0x00 escapes a run of transparent pixels; its length is the next
            // byte. Everything else is a literal palette index.
            for (std::size_t p = 0; p < encoded; ++p) {
                if (src[p] != 0) {
                    f.pixels.push_back(src[p]);
                    continue;
                }
                const std::size_t run = (p + 1 < encoded) ? src[++p] : 0;
                f.pixels.insert(f.pixels.end(), run, 0);
            }
            if (f.pixels.size() != pixels) {
                error = L"Corrupt sprite: frame " + std::to_wstring(i) +
                        L" decodes to the wrong size.";
                return false;
            }
        } else {
            const std::uint8_t* src = r.take(pixels);
            if (!src) break;
            f.pixels.assign(src, src + pixels);
        }
        out.frames.push_back(std::move(f));
    }

    for (int i = 0; i < rgba; ++i) {
        Frame f;
        f.rgba = true;
        f.width = r.u16();
        f.height = r.u16();
        const std::size_t bytes = static_cast<std::size_t>(f.width) * f.height * 4;
        const std::uint8_t* src = r.take(bytes);
        if (!src) break;
        f.pixels.assign(src, src + bytes);
        out.frames.push_back(std::move(f));
    }

    if (version >= 11) {
        if (const std::uint8_t* p = r.take(1024)) {
            std::memcpy(out.palette.data(), p, 1024);
            out.has_palette = true;
        }
    }
    if (!out.has_palette) {
        // Grey ramp, so an index-only sprite still shows something.
        for (int i = 0; i < 256; ++i) {
            out.palette[i * 4 + 0] = static_cast<std::uint8_t>(i);
            out.palette[i * 4 + 1] = static_cast<std::uint8_t>(i);
            out.palette[i * 4 + 2] = static_cast<std::uint8_t>(i);
        }
    }

    if (r.failed()) {
        error = L"Sprite data ends early.";
        return false;
    }
    if (out.frames.empty()) {
        error = L"Sprite contains no frames.";
        return false;
    }
    return true;
}

bool parse_pal(std::span<const std::uint8_t> data, Palette& out, std::wstring& error) {
    if (data.size() < 1024) {
        error = L"Palette is shorter than the 1,024 bytes a .pal must hold.";
        return false;
    }
    std::memcpy(out.data(), data.data(), 1024);
    return true;
}

bool parse_act(std::span<const std::uint8_t> data, Act& out, std::wstring& error) {
    out = Act{};
    Reader r(data);

    const std::uint8_t* magic = r.take(2);
    if (!magic || magic[0] != 'A' || magic[1] != 'C') {
        error = L"Not an animation (magic is not \"AC\").";
        return false;
    }
    out.version_minor = r.u8();
    out.version_major = r.u8();
    const int version = out.version_major * 10 + out.version_minor;
    if (out.version_major != 2) {
        error = L"Animation version " + out.version_text() + L" is not supported.";
        return false;
    }

    const int action_count = r.u16();
    r.take(10);  // reserved
    if (!plausible(r, action_count, 4)) {
        error = L"Corrupt animation: implausible action count.";
        return false;
    }

    out.actions.resize(static_cast<std::size_t>(action_count));
    for (Action& action : out.actions) {
        const std::int64_t motions = r.u32();
        if (!plausible(r, motions, 36)) {
            error = L"Corrupt animation: implausible motion count.";
            return false;
        }
        action.motions.resize(static_cast<std::size_t>(motions));
        for (Motion& motion : action.motions) {
            r.take(32);  // two unused 4-int ranges
            const std::int64_t layers = r.u32();
            if (!plausible(r, layers, 16)) {
                error = L"Corrupt animation: implausible layer count.";
                return false;
            }
            motion.layers.resize(static_cast<std::size_t>(layers));
            for (Layer& layer : motion.layers) {
                layer.x = r.i32();
                layer.y = r.i32();
                layer.sprite = r.i32();
                layer.mirror = r.u32();
                if (version >= 20) {
                    layer.color = r.u32();
                    layer.scale_x = r.f32();
                    layer.scale_y = (version >= 24) ? r.f32() : layer.scale_x;
                    layer.rotation = r.i32();
                    layer.type = r.u32();
                    if (version >= 25) {
                        layer.width = r.i32();
                        layer.height = r.i32();
                    }
                }
            }
            if (version >= 20) motion.sound = r.i32();
            if (version >= 23) {
                const std::int64_t anchors = r.i32();
                if (!plausible(r, anchors, 16)) {
                    error = L"Corrupt animation: implausible anchor count.";
                    return false;
                }
                r.take(static_cast<std::size_t>(anchors) * 16);
            }
        }
        if (r.failed()) {
            error = L"Animation data ends early.";
            return false;
        }
    }

    if (version >= 21) {
        const std::int64_t sounds = r.i32();
        if (!plausible(r, sounds, 40)) {
            error = L"Corrupt animation: implausible sound count.";
            return false;
        }
        for (std::int64_t i = 0; i < sounds; ++i) {
            const std::uint8_t* p = r.take(40);
            if (!p) break;
            std::size_t len = 0;
            while (len < 40 && p[len] != 0) ++len;
            out.sounds.emplace_back(reinterpret_cast<const char*>(p), len);
        }
    }
    if (version >= 22) {
        for (Action& action : out.actions) action.delay = r.f32();
    }

    if (r.failed()) {
        error = L"Animation data ends early.";
        return false;
    }
    return true;
}

bool parse_imf(std::span<const std::uint8_t> data, Imf& out, std::wstring& error) {
    out = Imf{};
    Reader r(data);

    out.version = r.f32();
    out.checksum = r.i32();
    const std::int64_t layer_count = static_cast<std::int64_t>(r.i32()) + 1;
    if (!plausible(r, layer_count, 4)) {
        error = L"Corrupt layer table: implausible layer count.";
        return false;
    }

    out.layers.resize(static_cast<std::size_t>(layer_count));
    for (auto& layer : out.layers) {
        const std::int64_t actions = r.i32();
        if (!plausible(r, actions, 4)) {
            error = L"Corrupt layer table: implausible action count.";
            return false;
        }
        layer.resize(static_cast<std::size_t>(actions));
        for (auto& action : layer) {
            const std::int64_t frames = r.i32();
            if (!plausible(r, frames, 12)) {
                error = L"Corrupt layer table: implausible frame count.";
                return false;
            }
            action.resize(static_cast<std::size_t>(frames));
            for (ImfFrame& f : action) {
                f.priority = r.i32();
                f.cx = r.i32();
                f.cy = r.i32();
            }
        }
        if (r.failed()) {
            error = L"Layer table ends early.";
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Composition
// ---------------------------------------------------------------------------

void action_bounds(const Sprite& sprite, const Act& act, std::size_t action,
                   int& min_x, int& min_y, int& max_x, int& max_y) {
    min_x = min_y = 0;
    max_x = max_y = 0;
    bool any = false;

    if (action >= act.actions.size()) return;
    for (const Motion& motion : act.actions[action].motions) {
        for (const Layer& layer : motion.layers) {
            const Frame* f = frame_for(sprite, layer);
            if (!f) continue;
            float half_w = 0, half_h = 0;
            layer_extent(*f, layer, half_w, half_h);
            const int lx0 = static_cast<int>(std::floor(layer.x - half_w));
            const int ly0 = static_cast<int>(std::floor(layer.y - half_h));
            const int lx1 = static_cast<int>(std::ceil(layer.x + half_w));
            const int ly1 = static_cast<int>(std::ceil(layer.y + half_h));
            if (!any) {
                min_x = lx0; min_y = ly0; max_x = lx1; max_y = ly1;
                any = true;
            } else {
                min_x = std::min(min_x, lx0);
                min_y = std::min(min_y, ly0);
                max_x = std::max(max_x, lx1);
                max_y = std::max(max_y, ly1);
            }
        }
    }
    if (!any) {
        min_x = min_y = -1;
        max_x = max_y = 1;
    }
    // Always keep the sprite's origin inside the frame; it is what the client
    // anchors to the ground, so it makes the animation read correctly.
    min_x = std::min(min_x, 0);
    min_y = std::min(min_y, 0);
    max_x = std::max(max_x, 0);
    max_y = std::max(max_y, 0);
}

Canvas compose(const Sprite& sprite, const Act& act, std::size_t action, std::size_t motion,
               int min_x, int min_y, int max_x, int max_y, const Palette* palette) {
    Canvas canvas = make_canvas(min_x, min_y, max_x, max_y);
    if (action >= act.actions.size()) return canvas;
    const Action& a = act.actions[action];
    if (motion >= a.motions.size()) return canvas;

    const Palette& pal = palette ? *palette : sprite.palette;
    for (const Layer& layer : a.motions[motion].layers)
        draw_layer(canvas, sprite, layer, pal);
    return canvas;
}

Canvas compose_frame(const Sprite& sprite, std::size_t frame, const Palette* palette) {
    if (frame >= sprite.frames.size()) return Canvas{};
    const Frame& f = sprite.frames[frame];
    if (f.width <= 0 || f.height <= 0) return Canvas{};

    Canvas canvas = make_canvas(0, 0, f.width - 1, f.height - 1);
    const Palette& pal = palette ? *palette : sprite.palette;
    for (int y = 0; y < std::min(f.height, canvas.height); ++y) {
        for (int x = 0; x < std::min(f.width, canvas.width); ++x) {
            const Rgba c = sample(sprite, f, pal, x, y);
            blend(&canvas.pixels[(static_cast<std::size_t>(y) * canvas.width + x) * 4], c,
                  0xFFFFFFFF);
        }
    }
    return canvas;
}

} // namespace spr
