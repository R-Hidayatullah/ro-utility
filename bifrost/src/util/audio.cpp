#include "util/audio.h"

#include <windows.h>
#include <mmsystem.h>

#include <cstring>
#include <vector>

#include "util/encoding.h"

namespace util {
namespace {

// PlaySound reads from this buffer for as long as the sound is playing, so it
// outlives the call that started it.
std::vector<std::uint8_t> g_playing;

struct WaveFormat {
    std::uint16_t tag = 0;
    std::uint16_t channels = 0;
    std::uint32_t sample_rate = 0;
    std::uint32_t byte_rate = 0;
    std::uint16_t block_align = 0;
    std::uint16_t bits = 0;
    std::uint32_t data_bytes = 0;
    bool valid = false;
};

std::uint32_t rd_u32(const std::uint8_t* p) {
    std::uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}
std::uint16_t rd_u16(const std::uint8_t* p) {
    std::uint16_t v = 0;
    std::memcpy(&v, p, 2);
    return v;
}

WaveFormat read_format(std::span<const std::uint8_t> d) {
    WaveFormat fmt;
    if (!is_wav(d)) return fmt;

    // Walk the chunk list; `fmt ` and `data` can appear in either order and are
    // often separated by LIST or fact chunks.
    std::size_t p = 12;
    while (p + 8 <= d.size()) {
        const std::uint8_t* id = d.data() + p;
        const std::uint32_t size = rd_u32(d.data() + p + 4);
        const std::size_t body = p + 8;
        if (size > d.size() - body) break;

        if (std::memcmp(id, "fmt ", 4) == 0 && size >= 16) {
            fmt.tag = rd_u16(d.data() + body);
            fmt.channels = rd_u16(d.data() + body + 2);
            fmt.sample_rate = rd_u32(d.data() + body + 4);
            fmt.byte_rate = rd_u32(d.data() + body + 8);
            fmt.block_align = rd_u16(d.data() + body + 12);
            fmt.bits = rd_u16(d.data() + body + 14);
            fmt.valid = true;
        } else if (std::memcmp(id, "data", 4) == 0) {
            fmt.data_bytes = size;
        }
        p = body + size + (size & 1);   // chunks are word-aligned
    }
    return fmt;
}

const wchar_t* tag_name(std::uint16_t tag) {
    switch (tag) {
        case 1:  return L"PCM";
        case 2:  return L"MS ADPCM";
        case 17: return L"IMA ADPCM";
        case 85: return L"MP3";
        case 0xFFFE: return L"extensible";
        default: return L"compressed";
    }
}

} // namespace

bool is_wav(std::span<const std::uint8_t> d) {
    return d.size() >= 12 && std::memcmp(d.data(), "RIFF", 4) == 0 &&
           std::memcmp(d.data() + 8, "WAVE", 4) == 0;
}

std::wstring describe_wav(std::span<const std::uint8_t> d) {
    if (!is_wav(d)) return L"Not a RIFF/WAVE file.";
    const WaveFormat fmt = read_format(d);
    if (!fmt.valid) return L"WAVE file with no readable format chunk.";

    std::wstring out = tag_name(fmt.tag);
    if (fmt.bits) out += L" " + std::to_wstring(fmt.bits) + L"-bit";
    out += fmt.channels == 1   ? L" mono"
           : fmt.channels == 2 ? L" stereo"
                               : L" " + std::to_wstring(fmt.channels) + L" channels";
    out += L", " + format_count(fmt.sample_rate) + L" Hz";

    if (fmt.byte_rate > 0 && fmt.data_bytes > 0) {
        const double seconds = static_cast<double>(fmt.data_bytes) / fmt.byte_rate;
        wchar_t buf[32];
        ::swprintf(buf, 32, L", %.2f s", seconds);
        out += buf;
    }
    if (fmt.tag != 1)
        out += L"\n(Windows may refuse to play this encoding from memory.)";
    return out;
}

bool play_wav(std::span<const std::uint8_t> d) {
    stop_audio();
    if (!is_wav(d)) return false;

    g_playing.assign(d.begin(), d.end());
    if (::PlaySoundW(reinterpret_cast<LPCWSTR>(g_playing.data()), nullptr,
                     SND_MEMORY | SND_ASYNC | SND_NODEFAULT))
        return true;

    g_playing.clear();
    return false;
}

void stop_audio() {
    ::PlaySoundW(nullptr, nullptr, SND_PURGE);
    g_playing.clear();
}

} // namespace util
