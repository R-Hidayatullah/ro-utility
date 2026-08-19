// Preview handlers for the archive's media entries: sprites and their
// animations, palettes, layer tables and sounds.

#include "app_window.h"

#include <algorithm>
#include <cwchar>

#include "formats/inspect.h"
#include "model/gnd.h"
#include "model/map_scene.h"
#include "model/rsw.h"
#include "util/audio.h"
#include "util/encoding.h"

namespace {

// Motion timing. The client advances an action every `delay` units of roughly
// 25 ms, which is what makes a 4.0-delay idle read as ten frames a second.
constexpr double kDelayUnitMs = 25.0;
constexpr UINT   kMinIntervalMs = 20;
constexpr UINT   kMaxIntervalMs = 2000;

std::string swap_extension(const std::string& path, const char* ext) {
    const std::size_t dot = path.rfind('.');
    const std::size_t slash = path.find_last_of("\\/");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
        return path + ext;
    return path.substr(0, dot) + ext;
}
} // namespace

// Builds a top-down 32-bit DIB from tightly packed RGBA, compositing over a
// checkerboard so transparent areas are legible.
HBITMAP AppWindow::make_preview_bitmap(const std::uint8_t* rgba, int w, int h)
{
    if (!rgba || w <= 0 || h <= 0)
        return nullptr;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void *bits = nullptr;
    HDC screen = ::GetDC(nullptr);
    HBITMAP bmp = ::CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ::ReleaseDC(nullptr, screen);
    if (!bmp || !bits)
    {
        if (bmp)
            ::DeleteObject(bmp);
        return nullptr;
    }

    auto *dst = static_cast<std::uint8_t *>(bits);
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            const std::uint8_t *src = rgba + (static_cast<std::size_t>(y) * w + x) * 4;
            const std::uint8_t a = src[3];
            const std::uint8_t check = (((x >> 3) ^ (y >> 3)) & 1) ? 0xC0 : 0xE8;
            const int inv = 255 - a;
            std::uint8_t *px = dst + (static_cast<std::size_t>(y) * w + x) * 4;
            px[0] = static_cast<std::uint8_t>((src[2] * a + check * inv) / 255);
            px[1] = static_cast<std::uint8_t>((src[1] * a + check * inv) / 255);
            px[2] = static_cast<std::uint8_t>((src[0] * a + check * inv) / 255);
            px[3] = 255;
        }
    }
    return bmp;
}

void AppWindow::stop_sprite()
{
    if (sprite_timer_)
    {
        ::KillTimer(preview_, sprite_timer_);
        sprite_timer_ = 0;
    }
    sprite_active_ = false;
    sprite_has_act_ = false;
    sprite_ = spr::Sprite{};
    sprite_act_ = spr::Act{};
    sprite_action_ = 0;
    sprite_motion_ = 0;
    preview_pixelated_ = false;
    audio_data_.clear();
    util::stop_audio();
}

// Restarts the frame timer at the current action's cadence.
void AppWindow::restart_sprite_timer()
{
    if (sprite_timer_)
    {
        ::KillTimer(preview_, sprite_timer_);
        sprite_timer_ = 0;
    }
    if (!sprite_active_ || !sprite_playing_ || !sprite_has_act_)
        return;
    if (sprite_action_ >= sprite_act_.actions.size())
        return;
    if (sprite_act_.actions[sprite_action_].motions.size() < 2)
        return; // a single-motion action is a still image

    double ms = sprite_act_.actions[sprite_action_].delay * kDelayUnitMs;
    if (!(ms > 0.0))
        ms = 4.0 * kDelayUnitMs;
    const UINT interval = static_cast<UINT>(
        std::clamp(ms, static_cast<double>(kMinIntervalMs), static_cast<double>(kMaxIntervalMs)));
    sprite_timer_ = ::SetTimer(preview_, kSpriteTimerId, interval, nullptr);
}

// Composes the current motion into preview_bitmap_ and refreshes the pane.
void AppWindow::update_sprite_frame()
{
    if (!sprite_active_)
        return;

    spr::Canvas canvas;
    const spr::Palette *pal = palette_override_ ? &palette_ : nullptr;
    if (sprite_has_act_)
        canvas = spr::compose(sprite_, sprite_act_, sprite_action_, sprite_motion_,
                              sprite_box_[0], sprite_box_[1], sprite_box_[2], sprite_box_[3],
                              pal);
    else
        canvas = spr::compose_frame(sprite_, sprite_motion_, pal);

    if (preview_bitmap_)
    {
        ::DeleteObject(preview_bitmap_);
        preview_bitmap_ = nullptr;
    }
    if (canvas.empty())
        return;

    preview_bitmap_ = make_preview_bitmap(canvas.pixels.data(), canvas.width, canvas.height);
    preview_bmp_w_ = canvas.width;
    preview_bmp_h_ = canvas.height;

    // Status line: where we are in the animation.
    wchar_t buf[160];
    if (sprite_has_act_)
    {
        ::swprintf(buf, 160, L"Action %u/%u   frame %u/%u   %s",
                   static_cast<unsigned>(sprite_action_ + 1),
                   static_cast<unsigned>(sprite_act_.actions.size()),
                   static_cast<unsigned>(sprite_motion_ + 1),
                   static_cast<unsigned>(sprite_act_.actions[sprite_action_].motions.size()),
                   sprite_playing_ ? L"playing" : L"paused");
    }
    else
    {
        ::swprintf(buf, 160, L"Frame %u/%u", static_cast<unsigned>(sprite_motion_ + 1),
                   static_cast<unsigned>(sprite_.frames.size()));
    }
    preview_text_ = buf;
    ::InvalidateRect(preview_, nullptr, FALSE);
}

void AppWindow::advance_sprite_frame()
{
    if (!sprite_active_)
        return;
    if (sprite_has_act_)
    {
        const auto &motions = sprite_act_.actions[sprite_action_].motions;
        if (motions.empty())
            return;
        sprite_motion_ = (sprite_motion_ + 1) % motions.size();
    }
    else
    {
        sprite_motion_ = (sprite_motion_ + 1) % sprite_.frames.size();
    }
    update_sprite_frame();
}

void AppWindow::toggle_sprite_playback()
{
    if (!sprite_active_)
        return;
    sprite_playing_ = !sprite_playing_;
    restart_sprite_timer();
    update_sprite_frame();
}

// Right-click steps to the next action, which is how the eight facings and the
// idle/walk/attack sets are reached.
void AppWindow::next_sprite_action(int delta)
{
    if (!sprite_active_)
        return;
    const std::size_t count = sprite_has_act_ ? sprite_act_.actions.size() : sprite_.frames.size();
    if (count == 0)
        return;

    // Step within [0, count), wrapping in both directions.
    const auto step = [count](std::size_t current, int by) {
        const long long n = static_cast<long long>(count);
        long long next = (static_cast<long long>(current) + by) % n;
        if (next < 0)
            next += n;
        return static_cast<std::size_t>(next);
    };

    if (sprite_has_act_)
    {
        sprite_action_ = step(sprite_action_, delta);
        sprite_motion_ = 0;
        spr::action_bounds(sprite_, sprite_act_, sprite_action_, sprite_box_[0], sprite_box_[1],
                           sprite_box_[2], sprite_box_[3]);
        restart_sprite_timer();
    }
    else
    {
        sprite_motion_ = step(sprite_motion_, delta);
    }
    update_sprite_frame();
}

// ---------------------------------------------------------------------------
// Entry handlers
// ---------------------------------------------------------------------------

bool AppWindow::show_sprite_preview(const grf::Entry &entry,
                                    const std::vector<std::uint8_t> &data)
{
    const std::wstring ext = util::extension_of(entry.display_name);
    std::vector<std::uint8_t> spr_bytes;
    std::vector<std::uint8_t> act_bytes;
    std::wstring error;

    // Either half of a .spr/.act pair pulls in the other.
    if (ext == L"spr")
    {
        spr_bytes = data;
        if (const grf::Entry *a = archive_.find(swap_extension(entry.name, ".act")))
            archive_.read_entry(*a, act_bytes, error);
    }
    else
    {
        act_bytes = data;
        const grf::Entry *s = archive_.find(swap_extension(entry.name, ".spr"));
        if (!s)
        {
            preview_text_ = L"No matching .spr beside this animation.";
            return false;
        }
        if (!archive_.read_entry(*s, spr_bytes, error))
        {
            preview_text_ = L"Cannot read the matching sprite:\n" + error;
            return false;
        }
    }

    if (!spr::parse_spr(spr_bytes, sprite_, error))
    {
        preview_text_ = L"Cannot read sprite:\n" + error;
        sprite_ = spr::Sprite{};
        return false;
    }

    sprite_has_act_ = !act_bytes.empty() && spr::parse_act(act_bytes, sprite_act_, error);
    sprite_active_ = true;
    sprite_playing_ = true;
    sprite_action_ = 0;
    sprite_motion_ = 0;
    preview_pixelated_ = true;

    int indexed = 0, rgba = 0;
    for (const spr::Frame &f : sprite_.frames)
        (f.rgba ? rgba : indexed)++;

    preview_info_ += L"Sprite " + sprite_.version_text() + L": " +
                     util::format_count(static_cast<unsigned>(indexed)) + L" indexed";
    if (rgba)
        preview_info_ += L" + " + util::format_count(static_cast<unsigned>(rgba)) + L" RGBA";
    preview_info_ += L" frames\n";

    if (sprite_has_act_)
    {
        std::size_t motions = 0;
        for (const spr::Action &a : sprite_act_.actions)
            motions += a.motions.size();
        preview_info_ += L"Animation " + sprite_act_.version_text() + L": " +
                         util::format_count(sprite_act_.actions.size()) + L" actions, " +
                         util::format_count(motions) + L" frames\n";
        spr::action_bounds(sprite_, sprite_act_, 0, sprite_box_[0], sprite_box_[1],
                           sprite_box_[2], sprite_box_[3]);
    }
    preview_info_ += L"Click to play or pause, right-click for the next action.\n";
    preview_has_view_ = true;

    // Parsed tab: frame sizes, then every action's motion count and delay.
    {
        std::wstring dump = L"frames\n";
        for (std::size_t i = 0; i < sprite_.frames.size(); ++i)
        {
            const spr::Frame &f = sprite_.frames[i];
            wchar_t line[96];
            ::swprintf(line, 96, L"  [%u] %d x %d %ls\n", static_cast<unsigned>(i), f.width,
                       f.height, f.rgba ? L"RGBA" : L"indexed");
            dump += line;
        }
        if (sprite_has_act_)
        {
            if (!sprite_act_.sounds.empty())
            {
                dump += L"\nsounds\n";
                for (std::size_t i = 0; i < sprite_act_.sounds.size(); ++i)
                    dump += L"  [" + std::to_wstring(i) + L"] " +
                            util::from_grf_name(sprite_act_.sounds[i]) + L"\n";
            }
            dump += L"\nactions\n";
            for (std::size_t i = 0; i < sprite_act_.actions.size(); ++i)
            {
                const spr::Action &a = sprite_act_.actions[i];
                wchar_t line[96];
                ::swprintf(line, 96, L"  [%u] %u frames, delay %.2f\n",
                           static_cast<unsigned>(i), static_cast<unsigned>(a.motions.size()),
                           a.delay);
                dump += line;
            }
        }
        preview_parsed_ = dump;
    }

    restart_sprite_timer();
    update_sprite_frame();
    return true;
}

bool AppWindow::show_palette_preview(const std::vector<std::uint8_t> &data)
{
    spr::Palette pal{};
    std::wstring error;
    if (!spr::parse_pal(data, pal, error))
    {
        preview_text_ = L"Cannot read palette:\n" + error;
        return false;
    }

    // 16 x 16 swatches, one cell per palette slot.
    constexpr int kCell = 12;
    constexpr int kSize = kCell * 16;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(kSize) * kSize * 4, 0);
    for (int y = 0; y < kSize; ++y)
    {
        for (int x = 0; x < kSize; ++x)
        {
            const int index = (y / kCell) * 16 + (x / kCell);
            const std::uint8_t *e = pal.data() + static_cast<std::size_t>(index) * 4;
            std::uint8_t *px = &rgba[(static_cast<std::size_t>(y) * kSize + x) * 4];
            const bool grid = (x % kCell == 0) || (y % kCell == 0);
            px[0] = e[0];
            px[1] = e[1];
            px[2] = e[2];
            // Slot 0 is the transparency key, so show it as a hole in the grid.
            px[3] = (index == 0) ? 0 : (grid ? 90 : 255);
        }
    }

    preview_bitmap_ = make_preview_bitmap(rgba.data(), kSize, kSize);
    preview_bmp_w_ = preview_bmp_h_ = kSize;
    preview_pixelated_ = true;
    preview_info_ += L"Palette: 256 entries, slot 0 transparent\n";
    preview_has_view_ = true;

    std::wstring dump;
    for (int i = 0; i < 256; ++i)
    {
        const std::uint8_t *e = pal.data() + static_cast<std::size_t>(i) * 4;
        wchar_t line[64];
        ::swprintf(line, 64, L"%3d  #%02X%02X%02X%ls\n", i, e[0], e[1], e[2],
                   i == 0 ? L"  (transparent)" : L"");
        dump += line;
    }
    preview_parsed_ = dump;
    return preview_bitmap_ != nullptr;
}

bool AppWindow::show_imf_preview(const std::vector<std::uint8_t> &data)
{
    spr::Imf imf;
    std::wstring error;
    if (!spr::parse_imf(data, imf, error))
    {
        preview_text_ = L"Cannot read layer table:\n" + error;
        return false;
    }

    std::size_t actions = 0, frames = 0;
    for (const auto &layer : imf.layers)
    {
        actions += layer.size();
        for (const auto &action : layer)
            frames += action.size();
    }

    wchar_t head[96];
    ::swprintf(head, 96, L"Layer table %.2f, checksum %d\n", imf.version, imf.checksum);
    preview_info_ += head;
    preview_info_ += util::format_count(imf.layers.size()) + L" layers, " +
                     util::format_count(actions) + L" actions, " +
                     util::format_count(frames) + L" frames\n";

    // Per-layer detail: the priority and attach point of each layer's first frame
    // is what actually decides how a character's parts stack.
    std::wstring body;
    for (std::size_t i = 0; i < imf.layers.size(); ++i)
    {
        wchar_t line[128];
        const auto &layer = imf.layers[i];
        if (layer.empty() || layer[0].empty())
        {
            ::swprintf(line, 128, L"layer %2u: (empty)\n", static_cast<unsigned>(i));
        }
        else
        {
            const spr::ImfFrame &f = layer[0][0];
            ::swprintf(line, 128, L"layer %2u: %u actions, priority %d, attach (%d, %d)\n",
                       static_cast<unsigned>(i), static_cast<unsigned>(layer.size()),
                       f.priority, f.cx, f.cy);
        }
        body += line;
    }
    // The whole point of the table is the frames where the two layers swap
    // order, so call those out rather than making the reader diff 456 rows.
    if (imf.layers.size() == 2)
    {
        std::wstring flips;
        std::size_t total = 0, swapped = 0;
        for (std::size_t a = 0; a < imf.layers[0].size() && a < imf.layers[1].size(); ++a)
        {
            const auto &top = imf.layers[0][a];
            const auto &bottom = imf.layers[1][a];
            for (std::size_t f = 0; f < top.size() && f < bottom.size(); ++f)
            {
                ++total;
                if (top[f].priority >= bottom[f].priority)
                    continue;
                ++swapped;
                wchar_t line[64];
                ::swprintf(line, 64, L"  action %u frame %u\n", static_cast<unsigned>(a),
                           static_cast<unsigned>(f));
                flips += line;
            }
        }
        wchar_t head[128];
        ::swprintf(head, 128, L"\nlayer order swaps on %u of %u frames\n",
                   static_cast<unsigned>(swapped), static_cast<unsigned>(total));
        body += head;
        body += flips.empty() ? L"  (none)\n" : flips;
    }

    preview_parsed_ = body;
    return true;
}

bool AppWindow::show_lua_preview(const std::vector<std::uint8_t> &data)
{
    std::wstring summary, report;
    if (!inspect::lua_chunk(data, summary, report))
        return false;   // plain source; the text path handles it
    preview_info_ += summary + L"\n";
    preview_parsed_ = report;
    return true;
}

bool AppWindow::show_granny_preview(const std::vector<std::uint8_t> &data)
{
    std::wstring summary, report;
    if (!inspect::granny_container(data, summary, report))
        return false;
    preview_info_ += summary + L"\n";
    preview_parsed_ = report;
    return true;
}

// A world file names its ground mesh, and the two together are the map: the
// terrain plus every model the RSW places on it, drawn in the 3D view.
bool AppWindow::show_world_preview(const grf::Entry &entry,
                                   const std::vector<std::uint8_t> &data)
{
    rsw::World world;
    std::wstring error;
    if (!rsw::parse(data, world, error))
    {
        preview_text_ = L"Cannot read world:\n" + error;
        return false;
    }

    auto loader = [this](const std::string &path, std::vector<std::uint8_t> &out) {
        const grf::Entry *e = archive_.find(path);
        if (!e)
            return false;
        std::wstring ignored;
        return archive_.read_entry(*e, out, ignored);
    };

    // The RSW names its ground; fall back to the map's own stem when it does
    // not, which is how the retail files are laid out anyway.
    std::string gnd_name = world.gnd_file;
    if (gnd_name.empty())
    {
        gnd_name = swap_extension(entry.name, ".gnd");
        const std::size_t slash = gnd_name.find_last_of('\\');
        if (slash != std::string::npos)
            gnd_name = gnd_name.substr(slash + 1);
    }

    std::vector<std::uint8_t> gnd_bytes;
    gnd::Ground ground;
    if (!loader("data\\" + gnd_name, gnd_bytes) || !gnd::parse(gnd_bytes, ground, error))
    {
        preview_text_ = L"The world reads correctly, but its ground mesh (" +
                        util::from_grf_name(gnd_name) + L") could not be loaded.";
        return false;
    }

    mapscene::Scene scene;
    if (!mapscene::build(ground, world, loader, scene, error))
    {
        preview_text_ = L"Cannot assemble the map:\n" + error;
        return false;
    }
    if (!model_view_.show_scene(scene, loader, error))
    {
        preview_text_ = L"The map assembles but cannot be drawn:\n" + error;
        return false;
    }

    model_shown_ = true;
    preview_has_view_ = true;
    return true;
}

bool AppWindow::show_str_preview(const std::vector<std::uint8_t> &data)
{
    std::wstring summary, report;
    if (!inspect::str_effect(data, summary, report))
        return false;
    preview_info_ += summary + L"\n";
    preview_parsed_ = report;
    return true;
}

bool AppWindow::show_map_preview(const std::vector<std::uint8_t> &data,
                                 const std::wstring &ext)
{
    std::wstring summary, report;
    bool ok = false;
    if (ext == L"gat")      ok = inspect::gat_altitude(data, summary, report);
    else if (ext == L"gnd") ok = inspect::gnd_ground(data, summary, report);
    else if (ext == L"rsw") ok = inspect::rsw_world(data, summary, report);
    if (!ok)
        return false;
    preview_info_ += summary + L"\n";
    preview_parsed_ = report;

    // Both grids draw as a top-down image, one pixel per map square. The world
    // file has nothing to draw on its own -- its contents are 3D placements.
    inspect::Image image;
    const bool drew = (ext == L"gat")   ? inspect::gat_image(data, image)
                      : (ext == L"gnd") ? inspect::gnd_image(data, image)
                                        : false;
    if (drew && !image.empty())
    {
        preview_bitmap_ = make_preview_bitmap(image.rgba.data(), image.width, image.height);
        if (preview_bitmap_)
        {
            preview_bmp_w_ = image.width;
            preview_bmp_h_ = image.height;
            // Cell boundaries carry meaning here, so scale without smoothing.
            preview_pixelated_ = true;
            preview_has_view_ = true;
            wchar_t caption[96];
            ::swprintf(caption, 96, L"%d x %d, one pixel per cell", image.width, image.height);
            preview_text_ = caption;
        }
    }
    return true;
}

bool AppWindow::show_audio_preview(const std::vector<std::uint8_t> &data)
{
    if (!util::is_wav(data))
        return false;

    audio_data_ = data;
    preview_has_view_ = true;
    preview_info_ += util::describe_wav(data) + L"\n";
    preview_parsed_ = util::describe_wav(data);
    preview_text_ = L"Press Play to hear this clip.";
    return true;
}

void AppWindow::play_preview_audio()
{
    if (audio_data_.empty())
        return;
    if (!util::play_wav(audio_data_))
    {
        preview_text_ = L"Windows refused to play this clip.";
        ::InvalidateRect(preview_, nullptr, FALSE);
    }
}

// Plays whatever sound the current motion names, used while an animation runs.
void AppWindow::play_motion_sound()
{
    if (!sprite_active_ || !sprite_has_act_ || !sprite_sound_)
        return;
    if (sprite_action_ >= sprite_act_.actions.size())
        return;
    const auto &motions = sprite_act_.actions[sprite_action_].motions;
    if (sprite_motion_ >= motions.size())
        return;

    const std::int32_t id = motions[sprite_motion_].sound;
    if (id < 0 || static_cast<std::size_t>(id) >= sprite_act_.sounds.size())
        return;
    const std::string &name = sprite_act_.sounds[static_cast<std::size_t>(id)];
    if (name.empty() || name == "atk")
        return; // placeholder used throughout the retail data

    const grf::Entry *e = archive_.find("data\\wav\\" + name);
    if (!e)
        return;
    std::vector<std::uint8_t> bytes;
    std::wstring error;
    if (archive_.read_entry(*e, bytes, error))
        util::play_wav(bytes);
}
