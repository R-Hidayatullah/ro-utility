#include "world/rathena.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <unordered_map>

namespace rathena {
namespace {

struct JobName {
    int id;
    const char* name;
};

constexpr JobName kJobNames[] = {
#include "world/job_names.inc"
};

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (true) {
        const std::size_t tab = line.find('\t', at);
        if (tab == std::string::npos) {
            out.push_back(line.substr(at));
            break;
        }
        out.push_back(line.substr(at, tab - at));
        at = tab + 1;
    }
    return out;
}

// "prontera,101,288,3" -> map plus up to three numbers.
bool split_head(const std::string& head, std::string& map, std::vector<int>& nums) {
    const std::size_t comma = head.find(',');
    if (comma == std::string::npos) return false;
    map = lower(head.substr(0, comma));
    if (map.empty()) return false;
    for (char c : map)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '@')) return false;

    std::size_t at = comma + 1;
    while (at <= head.size()) {
        const std::size_t next = head.find(',', at);
        const std::string field = trim(head.substr(at, next == std::string::npos
                                                          ? std::string::npos
                                                          : next - at));
        if (field.empty()) return false;
        char* end = nullptr;
        const long v = std::strtol(field.c_str(), &end, 10);
        if (!end || *end != '\0') return false;
        nums.push_back(static_cast<int>(v));
        if (next == std::string::npos) break;
        at = next + 1;
    }
    return !nums.empty();
}

// The display name is everything before the '#' tag or a "::" export label.
std::string display_name(const std::string& raw) {
    std::string s = raw;
    const std::size_t hash = s.find('#');
    if (hash != std::string::npos) s.erase(hash);
    const std::size_t colon = s.find("::");
    if (colon != std::string::npos) s.erase(colon);
    return trim(s);
}

// The trailing field is "98,{" or "4_F_KAFRA1,{" or, for monsters,
// "1012,169,5000". Take what precedes the first comma or brace.
std::string first_field(const std::string& raw) {
    std::string s = trim(raw);
    const std::size_t cut = s.find_first_of(",{");
    if (cut != std::string::npos) s.erase(cut);
    return trim(s);
}

// MinGW's ifstream has no wide-path constructor, and these paths come from a
// user-supplied directory, so read the whole file through the Win32 API.
bool read_file(const std::wstring& path, std::string& out) {
    HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!::GetFileSizeEx(h, &size) || size.QuadPart > (64 << 20)) {
        ::CloseHandle(h);
        return false;
    }
    out.resize(static_cast<std::size_t>(size.QuadPart));
    DWORD read = 0;
    const bool ok = out.empty() ||
                    (::ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &read, nullptr) &&
                     read == out.size());
    ::CloseHandle(h);
    return ok;
}

void scan_file(const std::wstring& path, const std::string& want_map,
               std::vector<Placement>& out) {
    std::string text;
    if (!read_file(path, text)) return;

    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() < 8) continue;
        if (line[0] == '/' && line[1] == '/') continue;
        if (line.find('\t') == std::string::npos) continue;

        const std::vector<std::string> f = split_tabs(line);
        if (f.size() < 3) continue;

        std::string map;
        std::vector<int> nums;
        if (!split_head(f[0], map, nums)) continue;
        if (!want_map.empty() && map != want_map) continue;

        const std::string kind = trim(f[1]);
        Placement p;
        p.map = map;

        if (kind == "script" || kind.compare(0, 10, "duplicate(") == 0 || kind == "shop" ||
            kind == "cashshop" || kind == "marketshop") {
            if (nums.size() < 3) continue;         // map,x,y,facing
            p.kind = Kind::Npc;
            p.x = nums[0];
            p.y = nums[1];
            p.facing = nums[2];
            p.name = display_name(f[2]);
            if (f.size() >= 4) {
                const std::string sprite = first_field(f[3]);
                char* end = nullptr;
                const long v = std::strtol(sprite.c_str(), &end, 10);
                if (end && *end == '\0' && !sprite.empty())
                    p.sprite_id = static_cast<int>(v);
                else
                    p.sprite_name = sprite;
            }
        } else if (kind == "warp" || kind == "warp2") {
            if (nums.size() < 3) continue;
            p.kind = Kind::Warp;
            p.x = nums[0];
            p.y = nums[1];
            p.facing = nums[2];
            p.name = display_name(f[2]);
        } else if (kind == "monster" || kind == "boss_monster") {
            if (nums.size() < 2) continue;         // map,x,y  -- only two here
            p.kind = Kind::Monster;
            p.x = nums[0];
            p.y = nums[1];
            p.name = display_name(f[2]);
            if (f.size() >= 4) {
                // "<mob id>,<amount>,..."
                const std::string rest = trim(f[3]);
                char* end = nullptr;
                const long id = std::strtol(rest.c_str(), &end, 10);
                p.sprite_id = static_cast<int>(id);
                if (end && *end == ',') p.amount = std::atoi(end + 1);
            }
        } else {
            continue;
        }
        out.push_back(std::move(p));
    }
}

void walk(const std::wstring& dir, const std::string& want_map, std::vector<Placement>& out) {
    WIN32_FIND_DATAW fd{};
    const std::wstring pattern = dir + L"\\*";
    HANDLE h = ::FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        const std::wstring full = dir + L"\\" + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            walk(full, want_map, out);
        } else if (name.size() > 4 &&
                   _wcsicmp(name.c_str() + name.size() - 4, L".txt") == 0) {
            scan_file(full, want_map, out);
        }
    } while (::FindNextFileW(h, &fd));
    ::FindClose(h);
}

} // namespace

std::string job_sprite_name(int sprite_id) {
    static const std::unordered_map<int, const char*> table = [] {
        std::unordered_map<int, const char*> m;
        for (const JobName& j : kJobNames) m.emplace(j.id, j.name);
        return m;
    }();
    const auto it = table.find(sprite_id);
    return it == table.end() ? std::string() : std::string(it->second);
}

bool is_invisible(int sprite_id, const std::string& sprite_name) {
    if (sprite_id == -1) return true;
    static const char* kHidden[] = {"HIDDEN_NPC",      "HIDDEN_WARP_NPC", "WARPNPC",
                                    "CLEAR_NPC",       "PORTAL",          "INVISIBLE",
                                    "FAKE_NPC"};
    std::string name = sprite_name.empty() ? job_sprite_name(sprite_id) : sprite_name;
    for (char& c : name)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    for (const char* h : kHidden)
        if (name == h) return true;
    return false;
}

bool load_placements(const std::wstring& npc_dir, const std::string& map,
                     std::vector<Placement>& out, std::wstring& error) {
    const DWORD attrs = ::GetFileAttributesW(npc_dir.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        error = L"No such directory: " + npc_dir;
        return false;
    }
    walk(npc_dir, lower(map), out);
    return true;
}

} // namespace rathena
