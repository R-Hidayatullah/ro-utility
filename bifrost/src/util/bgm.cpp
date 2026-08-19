#include "util/bgm.h"

#include <cctype>

namespace util {
namespace {

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return r;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
        s.remove_suffix(1);
    return s;
}

// Retail lines carry doubled separators ("bgm\\08.mp3"); collapse them so the
// result can be appended to a directory as-is.
std::string collapse_slashes(std::string_view s) {
    std::string r;
    r.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if ((c == '\\' || c == '/') && !r.empty() && r.back() == '\\') continue;
        r.push_back((c == '/') ? '\\' : c);
    }
    return r;
}

} // namespace

std::string bgm_for_map(std::span<const std::uint8_t> table, std::string_view map) {
    std::string want = lower(map);
    if (want.size() < 4 || want.compare(want.size() - 4, 4, ".rsw") != 0) want += ".rsw";

    const char* data = reinterpret_cast<const char*>(table.data());
    const std::size_t size = table.size();

    std::size_t at = 0;
    while (at < size) {
        std::size_t end = at;
        while (end < size && data[end] != '\n') ++end;
        std::string_view line(data + at, end - at);
        at = end + 1;

        line = trim(line);
        if (line.size() < 2 || (line[0] == '/' && line[1] == '/')) continue;

        const std::size_t hash = line.find('#');
        if (hash == std::string_view::npos) continue;
        if (lower(trim(line.substr(0, hash))) != want) continue;

        std::string_view rest = line.substr(hash + 1);
        const std::size_t close = rest.find('#');
        if (close != std::string_view::npos) rest = rest.substr(0, close);
        rest = trim(rest);
        if (rest.empty()) continue;
        return collapse_slashes(rest);
    }
    return std::string();
}

} // namespace util
