// Midgard -- a standalone world explorer.
//
// Opens a GRF, assembles one map from its .rsw and .gnd, and hands the result
// to the same Direct3D viewport the browser uses. This is the first milestone
// of the client target: no server, no protocol, no UI chrome, just the world
// itself, so that the asset layer can be exercised on its own.
//
//   Midgard.exe [map] [path\to\data.grf]
//
// `map` takes either "prontera" or "prontera.rsw". With no arguments it looks
// for data.grf beside the executable, then in the retail Steam location, and
// opens Prontera.

#include <windows.h>
#include <shellapi.h>   // CommandLineToArgvW, which WIN32_LEAN_AND_MEAN drops
#include <shlwapi.h>
#include <mmsystem.h>   // mciSendStringW, likewise

#include <string>
#include <vector>

#include "grf/grf_archive.h"
#include "model/gnd.h"
#include "model/map_scene.h"
#include "model/rsw.h"
#include "render/model_view.h"
#include "sprite/sprite.h"
#include "util/bgm.h"
#include "util/encoding.h"
#include "world/rathena.h"

#include <map>
#include <unordered_map>

#include "stb_image_write.h"

namespace {

constexpr wchar_t kClassName[] = L"MidgardWorldWindow";

struct App {
    grf::Archive archive;
    render::ModelView view;
    std::wstring title;
    std::wstring game_dir;    // where BGM\ lives, alongside the archive
    std::wstring npc_dir;     // rAthena's npc\ tree, when one was given
    bool music_playing = false;
    std::size_t actors = 0;
};

// The tracks are loose .mp3 files, so MCI can take them straight off disk --
// no decoder needed, and it loops without a streaming thread.
bool play_music(const std::wstring& file) {
    ::mciSendStringW(L"close bgm", nullptr, 0, nullptr);
    const std::wstring open = L"open \"" + file + L"\" type mpegvideo alias bgm";
    if (::mciSendStringW(open.c_str(), nullptr, 0, nullptr) != 0) return false;
    if (::mciSendStringW(L"play bgm repeat", nullptr, 0, nullptr) != 0) {
        // Not every codec honours `repeat`; a single pass is better than none.
        if (::mciSendStringW(L"play bgm", nullptr, 0, nullptr) != 0) {
            ::mciSendStringW(L"close bgm", nullptr, 0, nullptr);
            return false;
        }
    }
    return true;
}

void stop_music() { ::mciSendStringW(L"close bgm", nullptr, 0, nullptr); }

bool file_exists(const std::wstring& path) {
    const DWORD attrs = ::GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring executable_directory() {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = ::GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring path(buf, n);
    const std::size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1);
}

// Beside the executable first, so a copied-out install wins over the retail one.
std::wstring find_archive() {
    const std::wstring beside = executable_directory() + L"data.grf";
    if (file_exists(beside)) return beside;
    const wchar_t* retail =
        L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Ragnarok\\data.grf";
    if (file_exists(retail)) return retail;
    return std::wstring();
}

std::string strip_extension(std::string name) {
    const std::size_t dot = name.find_last_of('.');
    if (dot != std::string::npos) name.erase(dot);
    return name;
}

// The RSW names its own ground, but a few do not; the retail layout puts it
// beside the world under the same stem, which is the fallback the browser uses.
std::string ground_path(const rsw::World& world, const std::string& map_stem) {
    if (!world.gnd_file.empty()) return "data\\" + world.gnd_file;
    return "data\\" + map_stem + ".gnd";
}

std::size_t build_actors(App& app, const gnd::Ground& ground,
                         const std::vector<rathena::Placement>& places,
                         std::vector<render::ModelView::ActorDef>& defs,
                         std::vector<render::ModelView::ActorInstance>& instances);

bool load_map(App& app, const std::string& map_stem, std::wstring& error) {
    auto loader = [&app](const std::string& path, std::vector<std::uint8_t>& out) {
        const grf::Entry* e = app.archive.find(path);
        if (!e) return false;
        std::wstring ignored;
        return app.archive.read_entry(*e, out, ignored);
    };

    const std::string rsw_path = "data\\" + map_stem + ".rsw";
    std::vector<std::uint8_t> rsw_bytes;
    if (!loader(rsw_path, rsw_bytes)) {
        error = L"The archive has no " + util::from_grf_name(rsw_path) + L".";
        return false;
    }

    rsw::World world;
    if (!rsw::parse(rsw_bytes, world, error)) return false;

    std::vector<std::uint8_t> gnd_bytes;
    gnd::Ground ground;
    const std::string gnd = ground_path(world, map_stem);
    if (!loader(gnd, gnd_bytes) || !gnd::parse(gnd_bytes, ground, error)) {
        error = L"The world reads, but its ground mesh (" + util::from_grf_name(gnd) +
                L") could not be loaded.\n" + error;
        return false;
    }

    mapscene::Scene scene;
    if (!mapscene::build(ground, world, loader, scene, error)) return false;
    if (!app.view.show_scene(scene, loader, error)) return false;

    // NPCs, from the server's scripts: the archive knows what they look like,
    // never where they stand.
    if (!app.npc_dir.empty()) {
        std::vector<rathena::Placement> places;
        std::wstring perr;
        if (rathena::load_placements(app.npc_dir, map_stem, places, perr)) {
            std::vector<render::ModelView::ActorDef> defs;
            std::vector<render::ModelView::ActorInstance> instances;
            app.actors = build_actors(app, ground, places, defs, instances);
            std::wstring aerr;
            app.view.set_actors(defs, instances, aerr);
        }
    }

    // Music: the archive names the track, the game directory holds it.
    std::vector<std::uint8_t> table;
    if (loader("data\\mp3nametable.txt", table)) {
        const std::string track = util::bgm_for_map(table, map_stem);
        if (!track.empty()) {
            const std::wstring path = app.game_dir + util::from_grf_name(track);
            app.music_playing = file_exists(path) && play_music(path);
        }
    }

    wchar_t extra[96] = L"";
    ::swprintf(extra, 96, L"%s%zu animated%s%zu npcs",
               scene.animated_triangles ? L", " : L"", scene.animated_triangles,
               app.actors ? L", " : L"", app.actors);

    app.title = L"Midgard -- " + util::from_grf_name(map_stem) + L"  (" +
                app.view.summary() + extra +
                (app.music_playing ? L", music" : L"") + L")";
    return true;
}

std::string lower_ascii(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

// NPC sprites live under a few different trees depending on what they are.
const char* const kSpriteFolders[] = {
    "data\\sprite\\npc\\",
    "data\\sprite\\\xC0\xCE\xB0\xA3\xC1\xB7\\",   // 인간족, the player races
    "data\\sprite\\\xB8\xF3\xBD\xBA\xC5\xCD\\",   // 몬스터, monsters
};

// Builds the actors for one map: resolve each placement to a sprite, compose
// the frames of the action matching its facing, and put it on the ground.
std::size_t build_actors(App& app, const gnd::Ground& ground,
                         const std::vector<rathena::Placement>& places,
                         std::vector<render::ModelView::ActorDef>& defs,
                         std::vector<render::ModelView::ActorInstance>& instances) {
    auto loader = [&app](const std::string& path, std::vector<std::uint8_t>& out) {
        const grf::Entry* e = app.archive.find(path);
        if (!e) return false;
        std::wstring ignored;
        return app.archive.read_entry(*e, out, ignored);
    };

    // One def per (sprite, action); many NPCs share both.
    std::map<std::pair<std::string, int>, int> cache;
    const float zoom = (ground.zoom > 0.01f) ? ground.zoom : 10.0f;

    std::size_t placed = 0;
    for (const rathena::Placement& p : places) {
        if (p.kind != rathena::Kind::Npc) continue;
        if (rathena::is_invisible(p.sprite_id, p.sprite_name)) continue;

        std::string name = p.sprite_name.empty() ? rathena::job_sprite_name(p.sprite_id)
                                                 : p.sprite_name;
        if (name.empty()) continue;
        name = lower_ascii(name);

        // Idle animation, one action per facing.
        const int facing = ((p.facing % 8) + 8) % 8;
        const auto key = std::make_pair(name, facing);

        int def_index = -1;
        auto cached = cache.find(key);
        if (cached != cache.end()) {
            def_index = cached->second;
        } else {
            std::string spr_path, act_path;
            for (const char* folder : kSpriteFolders) {
                const std::string candidate = std::string(folder) + name + ".spr";
                if (app.archive.find(candidate)) {
                    spr_path = candidate;
                    act_path = candidate.substr(0, candidate.size() - 4) + ".act";
                    break;
                }
            }
            std::vector<std::uint8_t> sb, ab;
            spr::Sprite sprite;
            spr::Act act;
            std::wstring perr;
            if (spr_path.empty() || !loader(spr_path, sb) || !spr::parse_spr(sb, sprite, perr) ||
                !loader(act_path, ab) || !spr::parse_act(ab, act, perr) || act.actions.empty()) {
                cache.emplace(key, -1);
                continue;
            }

            const std::size_t action =
                static_cast<std::size_t>(facing) % act.actions.size();
            int min_x = 0, min_y = 0, max_x = 0, max_y = 0;
            spr::action_bounds(sprite, act, action, min_x, min_y, max_x, max_y);

            render::ModelView::ActorDef def;
            def.frame_ms = act.actions[action].delay * 25.0f;   // delay units are ~25 ms
            for (std::size_t m = 0; m < act.actions[action].motions.size(); ++m) {
                spr::Canvas c = spr::compose(sprite, act, action, m, min_x, min_y, max_x, max_y,
                                             sprite.has_palette ? nullptr : nullptr);
                if (c.empty()) continue;
                render::ModelView::ActorFrame frame;
                frame.width = c.width;
                frame.height = c.height;
                frame.origin_x = c.origin_x;
                frame.origin_y = c.origin_y;
                frame.rgba = std::move(c.pixels);
                def.frames.push_back(std::move(frame));
            }
            if (def.frames.empty()) {
                cache.emplace(key, -1);
                continue;
            }
            def_index = static_cast<int>(defs.size());
            defs.push_back(std::move(def));
            cache.emplace(key, def_index);
        }
        if (def_index < 0) continue;

        // GAT cells are half a ground cell, and the ground stores heights
        // growing downward, exactly as the map scene builds them.
        const int gx = p.x / 2, gy = p.y / 2;
        const gnd::Cell* cell = ground.at(gx, gy);
        float height = 0.0f;
        if (cell)
            height = (cell->height[0] + cell->height[1] + cell->height[2] + cell->height[3]) * 0.25f;

        render::ModelView::ActorInstance inst;
        inst.def = static_cast<std::size_t>(def_index);
        inst.pos[0] = p.x * rathena::kUnitsPerCell;
        inst.pos[1] = -height;
        inst.pos[2] = p.y * rathena::kUnitsPerCell;
        (void)zoom;
        instances.push_back(inst);
        ++placed;
    }
    return placed;
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App* app = reinterpret_cast<App*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_SIZE:
        if (app && app->view.handle()) {
            ::MoveWindow(app->view.handle(), 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
        }
        return 0;

    case WM_SETFOCUS:
        // The viewport owns the camera, so give it the keyboard and mouse.
        if (app && app->view.handle()) ::SetFocus(app->view.handle());
        return 0;

    case WM_DESTROY:
        ::PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show) {
    // Arguments are order-independent: whichever one looks like a path to an
    // existing file is the archive, the other is the map.
    std::wstring archive_path;
    std::string map_stem = "prontera";
    std::string shot_path;   // --shot <file.png>: save one frame and exit
    int shot_delay_ms = 0;   // --delay <ms>: let the animation run first
    std::wstring npc_dir;    // --rathena <dir>: where the placement scripts are

    int argc = 0;
    if (LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) {
            const std::wstring arg = argv[i];
            if (arg == L"--shot" && i + 1 < argc) {
                shot_path = util::to_grf_name(argv[++i]);
            } else if (arg == L"--rathena" && i + 1 < argc) {
                // Point at either the rAthena root or its npc\ directory.
                std::wstring dir = argv[++i];
                if (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
                const DWORD npc_attrs = ::GetFileAttributesW((dir + L"\\npc").c_str());
                npc_dir = (npc_attrs != INVALID_FILE_ATTRIBUTES) ? dir + L"\\npc" : dir;
            } else if (arg == L"--delay" && i + 1 < argc) {
                // Lets a capture be taken after the animation clock has run,
                // so two shots of the same map can be compared.
                shot_delay_ms = ::_wtoi(argv[++i]);
            } else if (file_exists(arg)) {
                archive_path = arg;
            } else {
                map_stem = strip_extension(util::to_grf_name(arg));
            }
        }
        ::LocalFree(argv);
    }

    if (archive_path.empty()) archive_path = find_archive();
    if (archive_path.empty()) {
        ::MessageBoxW(nullptr,
                      L"No data.grf found beside Midgard.exe or in the retail Steam "
                      L"folder.\n\nPass one:  Midgard.exe prontera D:\\RO\\data.grf",
                      L"Midgard", MB_ICONERROR);
        return 1;
    }

    App app;
    // BGM\ sits beside the archive in a retail install.
    const std::size_t slash = archive_path.find_last_of(L'\\');
    app.game_dir = (slash == std::wstring::npos) ? std::wstring()
                                                 : archive_path.substr(0, slash + 1);
    app.npc_dir = npc_dir;

    std::wstring error;
    if (!app.archive.open(archive_path, error)) {
        ::MessageBoxW(nullptr, (L"Cannot open the archive:\n" + error).c_str(),
                      L"Midgard", MB_ICONERROR);
        return 1;
    }

    if (!render::ModelView::register_class(instance)) {
        ::MessageBoxW(nullptr, L"Cannot register the viewport window class.",
                      L"Midgard", MB_ICONERROR);
        return 1;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = instance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kClassName;
    if (!::RegisterClassExW(&wc)) return 1;

    HWND hwnd = ::CreateWindowExW(0, kClassName, L"Midgard",
                                  WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  1280, 800, nullptr, nullptr, instance, nullptr);
    if (!hwnd) return 1;
    ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&app));

    if (!app.view.create(instance, hwnd)) {
        ::MessageBoxW(hwnd, L"Cannot create the viewport.", L"Midgard", MB_ICONERROR);
        return 1;
    }

    RECT rc{};
    ::GetClientRect(hwnd, &rc);
    ::MoveWindow(app.view.handle(), 0, 0, rc.right - rc.left, rc.bottom - rc.top, TRUE);
    // ModelView::create leaves the child hidden -- the browser keeps it that way
    // until a model is picked. Here the viewport is the whole point, so show it.
    ::ShowWindow(app.view.handle(), SW_SHOW);

    // Assembling a large map takes a moment, so show the window first.
    ::ShowWindow(hwnd, show);
    ::UpdateWindow(hwnd);

    if (!load_map(app, map_stem, error)) {
        ::MessageBoxW(hwnd, (L"Cannot load the map:\n" + error).c_str(),
                      L"Midgard", MB_ICONERROR);
        return 1;
    }
    ::SetWindowTextW(hwnd, app.title.c_str());
    ::SetFocus(app.view.handle());
    ::InvalidateRect(app.view.handle(), nullptr, FALSE);

    // Headless check: render one frame, write it out, and quit. Lets a build be
    // verified by looking at pixels instead of trusting the title bar.
    if (!shot_path.empty()) {
        if (shot_delay_ms > 0) ::Sleep(static_cast<DWORD>(shot_delay_ms));
        std::vector<std::uint8_t> rgba;
        int w = 0, h = 0;
        if (!app.view.capture(rgba, w, h)) {
            ::MessageBoxW(hwnd, L"Cannot capture a frame.", L"Midgard", MB_ICONERROR);
            return 1;
        }
        const int ok = ::stbi_write_png(shot_path.c_str(), w, h, 4, rgba.data(), w * 4);
        stop_music();
        return ok ? 0 : 1;
    }

    MSG msg{};
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
    stop_music();
    return static_cast<int>(msg.wParam);
}
