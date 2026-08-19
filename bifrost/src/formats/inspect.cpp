#include "formats/inspect.h"

#include <algorithm>
#include <cstdarg>
#include <cstring>
#include <cmath>
#include <cwchar>
#include <vector>

#include "util/encoding.h"

namespace inspect {
namespace {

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
    float f32() {
        const std::uint8_t* p = take(4);
        float v = 0;
        if (p) std::memcpy(&v, p, 4);
        return v;
    }
    double f64() {
        const std::uint8_t* p = take(8);
        double v = 0;
        if (p) std::memcpy(&v, p, 8);
        return v;
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    bool failed_ = false;
};

void line(std::wstring& out, const wchar_t* fmt, ...) {
    wchar_t buf[512];
    va_list args;
    va_start(args, fmt);
    ::vswprintf(buf, 512, fmt, args);
    va_end(args);
    out += buf;
    out += L'\n';
}

// --- Lua -------------------------------------------------------------------

constexpr std::uint8_t kLua50 = 0x50;
constexpr std::uint8_t kLua51 = 0x51;

// Keeps a runaway prototype tree from producing megabytes of report.
constexpr int kMaxFunctions = 200;
constexpr int kMaxStringsPerFunction = 12;

// Lua strings are a size followed by the bytes, including the terminator.
std::wstring lua_string(Reader& r, std::size_t size_bytes) {
    std::uint32_t n = 0;
    if (size_bytes == 8) {
        const std::uint8_t* p = r.take(8);
        std::uint64_t wide = 0;
        if (p) std::memcpy(&wide, p, 8);
        n = static_cast<std::uint32_t>(wide);
    } else {
        n = r.u32();
    }
    if (n == 0) return std::wstring();
    if (n > r.remaining()) {
        r.take(r.remaining() + 1);  // latch failure
        return std::wstring();
    }
    const std::uint8_t* p = r.take(n);
    if (!p) return std::wstring();
    // The stored length includes the trailing NUL.
    return util::from_grf_name(
        std::string_view(reinterpret_cast<const char*>(p), n > 0 ? n - 1 : 0));
}

std::wstring escape_one_line(std::wstring s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c == L'\n') out += L"\\n";
        else if (c == L'\r') continue;
        else if (c == L'\t') out += L"\\t";
        else out += c;
        if (out.size() > 90) {
            out += L"...";
            break;
        }
    }
    return out;
}

struct LuaSizes {
    std::size_t size_t_bytes = 4;
    std::size_t number_bytes = 8;
};

// Walks one 5.1 function prototype, recursing into nested ones.
void lua51_function(Reader& r, const LuaSizes& sizes, std::wstring& report, int depth,
                    int& budget) {
    if (r.failed() || budget <= 0) return;
    --budget;

    const std::wstring source = lua_string(r, sizes.size_t_bytes);
    const std::int32_t line_defined = r.i32();
    const std::int32_t last_line = r.i32();
    const std::uint8_t upvalues = r.u8();
    const std::uint8_t params = r.u8();
    const std::uint8_t is_vararg = r.u8();
    const std::uint8_t max_stack = r.u8();

    const std::int32_t code_count = r.i32();
    if (code_count < 0 || static_cast<std::size_t>(code_count) * 4 > r.remaining()) return;
    r.take(static_cast<std::size_t>(code_count) * 4);

    const std::wstring indent(static_cast<std::size_t>(depth) * 2, L' ');
    std::wstring head = indent;
    if (depth == 0)
        head += L"chunk";
    else
        head += L"function";
    if (!source.empty()) head += L" \"" + escape_one_line(source) + L"\"";
    line(report, L"%ls  lines %d-%d, %u params%ls, %u upvalues, stack %u, %d instructions",
         head.c_str(), line_defined, last_line, params, is_vararg ? L" (vararg)" : L"",
         upvalues, max_stack, code_count);

    // Constants: the string pool is what makes these files readable at a glance.
    const std::int32_t const_count = r.i32();
    if (const_count < 0 || static_cast<std::size_t>(const_count) > r.remaining()) return;
    int shown = 0;
    int strings = 0;
    for (std::int32_t i = 0; i < const_count && !r.failed(); ++i) {
        switch (r.u8()) {
            case 0: break;                       // nil
            case 1: r.u8(); break;               // boolean
            case 3: r.f64(); break;              // number
            case 4: {                            // string
                const std::wstring s = lua_string(r, sizes.size_t_bytes);
                ++strings;
                if (shown < kMaxStringsPerFunction && !s.empty()) {
                    line(report, L"%ls    \"%ls\"", indent.c_str(), escape_one_line(s).c_str());
                    ++shown;
                }
                break;
            }
            default:
                return;  // unknown constant tag; stop rather than desync
        }
    }
    if (strings > shown)
        line(report, L"%ls    ... %d more strings", indent.c_str(), strings - shown);

    const std::int32_t proto_count = r.i32();
    if (proto_count < 0 || static_cast<std::size_t>(proto_count) > r.remaining()) return;
    for (std::int32_t i = 0; i < proto_count && !r.failed() && budget > 0; ++i)
        lua51_function(r, sizes, report, depth + 1, budget);

    // Debug blocks: line info, locals, upvalue names.
    const std::int32_t lineinfo = r.i32();
    if (lineinfo < 0 || static_cast<std::size_t>(lineinfo) * 4 > r.remaining()) return;
    r.take(static_cast<std::size_t>(lineinfo) * 4);

    const std::int32_t locals = r.i32();
    if (locals < 0) return;
    for (std::int32_t i = 0; i < locals && !r.failed(); ++i) {
        lua_string(r, sizes.size_t_bytes);
        r.i32();
        r.i32();
    }
    const std::int32_t upvalue_names = r.i32();
    if (upvalue_names < 0) return;
    for (std::int32_t i = 0; i < upvalue_names && !r.failed(); ++i)
        lua_string(r, sizes.size_t_bytes);
}

// --- Granny ----------------------------------------------------------------

constexpr std::size_t kMagicBytes = 32;   // grn_file_magic_value
constexpr std::size_t kSectionBytes = 44; // grn_section, 11 uint32s

struct MagicVariant {
    const char* name;
    std::uint8_t bytes[16];
};

// From granny_file_format.h: one magic per pointer size / endianness pairing.
const MagicVariant kMagics[] = {
    {"32-bit little-endian",
     {0xB8, 0x67, 0xB0, 0xCA, 0xF8, 0x6D, 0xB1, 0x0F, 0x84, 0x72, 0x8C, 0x7E, 0x5E, 0x19, 0x00,
      0x1E}},
    {"32-bit big-endian",
     {0x0E, 0x11, 0x95, 0xB5, 0x6A, 0xA5, 0xB5, 0x4B, 0xEB, 0x28, 0x28, 0x50, 0x25, 0x78, 0xB3,
      0x04}},
    {"64-bit little-endian",
     {0xE5, 0x9B, 0x49, 0x5E, 0x6F, 0x63, 0x1F, 0x14, 0x1E, 0x13, 0xEB, 0xA9, 0x90, 0xBE, 0xED,
      0xC4}},
    {"64-bit big-endian",
     {0x31, 0x95, 0xD4, 0xE9, 0x9C, 0x5C, 0x4E, 0x60, 0x3D, 0xEE, 0x76, 0x0B, 0x0B, 0x0C, 0x7D,
      0x2B}},
};

const wchar_t* compression_name(std::uint32_t format) {
    switch (format) {
        case 0: return L"none";
        case 1: return L"Oodle0";
        case 2: return L"Oodle1";
        default: return L"unknown";
    }
}

// --- .str effect animations ------------------------------------------------

// CEZeffectRes::Load reads the header as magic, fps, duration and layer count,
// then skips 16 bytes that are zero in every retail file. It rejects anything
// whose version is not 148 ("LoadAniClip: Version is incorrect") but never
// looks at the magic at all -- the string "STRM" appears nowhere in the client.
constexpr std::size_t kStrHeaderBytes  = 36;
constexpr std::size_t kStrNameBytes    = 128;
constexpr std::size_t kStrKeyBytes     = 124;
constexpr std::uint32_t kStrVersion    = 148;

// The client's own ceilings, from the resource object it allocates up front:
// 60 layers of 896 bytes each, and room in a layer for 110 texture names. Names
// past the count are pointed at the literal "1.bmp", so a file that overran
// either limit would be silently truncated rather than rejected. None do.
constexpr std::uint32_t kStrMaxLayers   = 60;
constexpr std::uint32_t kStrMaxTextures = 110;

// Keyframes are handed straight to Direct3D, so the two blend fields are
// D3DBLEND values. Type-1 keyframes leave both zero.
const wchar_t* blend_name(std::uint32_t v) {
    switch (v) {
        case 0:  return L"none";
        case 1:  return L"ZERO";
        case 2:  return L"ONE";
        case 3:  return L"SRCCOLOR";
        case 4:  return L"INVSRCCOLOR";
        case 5:  return L"SRCALPHA";
        case 6:  return L"INVSRCALPHA";
        case 7:  return L"DESTALPHA";
        case 8:  return L"INVDESTALPHA";
        case 9:  return L"DESTCOLOR";
        case 10: return L"INVDESTCOLOR";
        case 11: return L"SRCALPHASAT";
        case 12: return L"BOTHSRCALPHA";
        case 13: return L"BOTHINVSRCALPHA";
        default: return L"?";
    }
}

// A keyframe as the file stores it. Only the fields the report names are
// pulled out; the rest are stepped over by the fixed record size.
struct StrKey {
    std::int32_t  frame     = 0;
    std::int32_t  type      = 0;   // 0 = full key, 1 = interpolation target
    float         x         = 0;
    float         y         = 0;
    float         anim_frame = 0;  // -1 when the layer holds a still texture
    std::int32_t  anim_type = 0;
    float         delay     = 0;   // +inf where no texture animation runs
    float         angle     = 0;
    float         color[4]{};      // 0..255 per component
    std::uint32_t src_blend = 0;
    std::uint32_t dst_blend = 0;
};

// --- map trio --------------------------------------------------------------

// Every one of the three carries its version as two separate bytes, major
// first, and the client compares them as a single 16-bit value. These match
// its accepted ranges: C3dAttr takes 1.0-1.3, C3dGround demands 1.7 or later,
// and CWorld refuses anything past 2.6.
constexpr std::size_t kGatCellBytes  = 20;
constexpr std::size_t kGndLightmapBytes = 256;
constexpr std::size_t kGndTileBytes  = 40;
constexpr std::size_t kGndCellBytes  = 28;

// CWorld's trailing tree: sub_A330F0 reads 12 floats per node and recurses
// four ways until depth 5, so 1 + 4 + 16 + 64 + 256 + 1024 nodes of 48 bytes.
constexpr std::size_t kRswTreeNodes  = 1365;
constexpr std::size_t kRswTreeBytes  = kRswTreeNodes * 48;

// Placed-object records. The sizes are fixed per type, and a model's is
// preceded by its animation fields on any version the retail data uses.
constexpr std::size_t kRswModelBytes  = 196;  // name[80], node[80], pos, rot, scale
constexpr std::size_t kRswLightBytes  = 108;  // name[80], pos, colour, range
constexpr std::size_t kRswSoundBytes  = 192;  // name[80], wave[80], pos, ... cycle
constexpr std::size_t kRswSoundV1Bytes = 188; // major 1 has no cycle
constexpr std::size_t kRswEffectBytes = 116;  // name[80], pos, id, delay, params

const wchar_t* gat_cell_name(std::uint32_t type) {
    switch (type) {
        case 0: return L"walkable";
        case 1: return L"blocked";
        case 2: return L"water";
        case 3: return L"water, walkable";
        case 4: return L"snipeable";
        case 5: return L"cliff, snipeable";
        case 6: return L"cliff";
        default: return L"";
    }
}

// A fixed-width NUL-padded name as the map files store them.
std::wstring fixed_name(const std::uint8_t* p, std::size_t width) {
    if (!p) return std::wstring();
    const char* s = reinterpret_cast<const char*>(p);
    return util::from_grf_name(std::string_view(s, ::strnlen(s, width)));
}

// The standard section assignment; files may use fewer.
const wchar_t* section_name(std::uint32_t index) {
    switch (index) {
        case 0: return L"main";
        case 1: return L"rigid vertices";
        case 2: return L"rigid indices";
        case 3: return L"deformable vertices";
        case 4: return L"deformable indices";
        case 5: return L"textures";
        case 6: return L"discardable";
        case 7: return L"unloaded";
        default: return L"";
    }
}

} // namespace

// ---------------------------------------------------------------------------

bool is_lua_chunk(std::span<const std::uint8_t> data) {
    return data.size() >= 5 && data[0] == 0x1B && data[1] == 'L' && data[2] == 'u' &&
           data[3] == 'a' && (data[4] == kLua50 || data[4] == kLua51);
}

bool lua_chunk(std::span<const std::uint8_t> data, std::wstring& summary,
               std::wstring& report) {
    if (!is_lua_chunk(data)) return false;

    Reader r(data);
    r.take(4);
    const std::uint8_t version = r.u8();

    report.clear();
    if (version == kLua51) {
        const std::uint8_t format = r.u8();
        const std::uint8_t big_endian = r.u8() == 0;
        LuaSizes sizes;
        const std::uint8_t int_bytes = r.u8();
        sizes.size_t_bytes = r.u8();
        const std::uint8_t instr_bytes = r.u8();
        sizes.number_bytes = r.u8();
        const std::uint8_t integral = r.u8();

        summary = L"Lua 5.1 bytecode";
        line(report, L"Lua 5.1 bytecode, format %u, %ls", format,
             big_endian ? L"big-endian" : L"little-endian");
        line(report, L"int %u, size_t %u, instruction %u, number %u (%ls)", int_bytes,
             static_cast<unsigned>(sizes.size_t_bytes), instr_bytes,
             static_cast<unsigned>(sizes.number_bytes),
             integral ? L"integer" : L"floating point");
        report += L'\n';

        if (format != 0 || big_endian || int_bytes != 4 || instr_bytes != 4) {
            line(report, L"Non-standard header; a stock 5.1 decompiler may refuse this file.");
            report += L'\n';
        }

        int budget = kMaxFunctions;
        lua51_function(r, sizes, report, 0, budget);
        if (budget <= 0) line(report, L"... prototype tree truncated");
        if (r.failed()) line(report, L"(chunk ends earlier than its header implies)");
    } else {
        // Lua 5.0: header, then a lua_Number test value, then the top function,
        // whose layout differs enough that only the chunk name is reported.
        const std::uint8_t big_endian = r.u8() == 0;
        const std::uint8_t int_bytes = r.u8();
        const std::uint8_t size_t_bytes = r.u8();
        const std::uint8_t instr_bytes = r.u8();
        r.take(4);  // SIZE_OP, SIZE_A, SIZE_B, SIZE_C
        const std::uint8_t number_bytes = r.u8();
        r.take(number_bytes);  // the test number

        summary = L"Lua 5.0 bytecode";
        line(report, L"Lua 5.0 bytecode, %ls", big_endian ? L"big-endian" : L"little-endian");
        line(report, L"int %u, size_t %u, instruction %u, number %u", int_bytes, size_t_bytes,
             instr_bytes, number_bytes);
        const std::wstring source = lua_string(r, size_t_bytes);
        if (!source.empty()) line(report, L"chunk \"%ls\"", escape_one_line(source).c_str());
        report += L'\n';
        line(report, L"Only the header is decoded for 5.0; its prototype layout differs from");
        line(report, L"5.1. Use luadec for 5.0 to recover the source.");
    }
    return true;
}

bool is_granny(std::span<const std::uint8_t> data) {
    if (data.size() < kMagicBytes) return false;
    for (const MagicVariant& m : kMagics)
        if (std::memcmp(data.data(), m.bytes, 16) == 0) return true;
    return false;
}

bool granny_container(std::span<const std::uint8_t> data, std::wstring& summary,
                      std::wstring& report) {
    if (!is_granny(data)) return false;

    const char* variant = "unknown";
    for (const MagicVariant& m : kMagics)
        if (std::memcmp(data.data(), m.bytes, 16) == 0) variant = m.name;

    Reader r(data);
    r.take(16);
    const std::uint32_t header_size = r.u32();
    const std::uint32_t header_format = r.u32();
    r.take(8);  // reserved

    const std::uint32_t version = r.u32();
    const std::uint32_t total_size = r.u32();
    const std::uint32_t crc = r.u32();
    const std::uint32_t section_offset = r.u32();
    const std::uint32_t section_count = r.u32();
    r.take(16);  // root object type definition and root object references
    const std::uint32_t type_tag = r.u32();

    report.clear();
    summary = L"Granny file version " + std::to_wstring(version);
    line(report, L"Granny .gr2, %hs", variant);
    line(report, L"file version %u, header %u bytes, format %u", version, header_size,
         header_format);
    line(report, L"total size %ls bytes, CRC 0x%08X", util::format_count(total_size).c_str(), crc);
    line(report, L"type tag 0x%08X%ls", type_tag,
         type_tag == 0x80000037u ? L" (current)" : L" (older than this SDK's 0x80000037)");
    if (total_size != data.size())
        line(report, L"warning: header says %u bytes but the entry holds %ls", total_size,
             util::format_count(data.size()).c_str());
    report += L'\n';

    line(report, L"%u sections", section_count);
    if (section_count > 64) {
        line(report, L"(implausible section count; the header is probably damaged)");
        return true;
    }

    // The section array offset is measured from the start of the header, which
    // sits immediately after the 32-byte magic block.
    const std::size_t base = kMagicBytes + section_offset;
    std::uint64_t compressed = 0, expanded = 0;
    for (std::uint32_t i = 0; i < section_count; ++i) {
        const std::size_t at = base + static_cast<std::size_t>(i) * kSectionBytes;
        if (at + kSectionBytes > data.size()) {
            line(report, L"  section %u lies past the end of the entry", i);
            break;
        }
        std::uint32_t f[11];
        std::memcpy(f, data.data() + at, sizeof f);
        compressed += f[2];
        expanded += f[3];

        const wchar_t* named = section_name(i);
        line(report, L"  [%u] %-20ls %ls, %ls bytes -> %ls, align %u, %u fixups", i, named,
             compression_name(f[0]), util::format_count(f[2]).c_str(),
             util::format_count(f[3]).c_str(), f[4], f[8]);
    }
    report += L'\n';
    line(report, L"%ls bytes stored, %ls expanded", util::format_count(compressed).c_str(),
         util::format_count(expanded).c_str());
    report += L'\n';
    line(report, L"Section payloads are Oodle-compressed by Granny's own codec, so the meshes");
    line(report, L"cannot be read without the Granny runtime. The SDK's gr2_viewer.exe opens");
    line(report, L"these files directly if you extract one.");
    return true;
}

bool is_str_effect(std::span<const std::uint8_t> data) {
    if (data.size() < kStrHeaderBytes) return false;
    if (std::memcmp(data.data(), "STRM", 4) != 0) return false;
    std::uint32_t version = 0;
    std::memcpy(&version, data.data() + 4, 4);
    return version == kStrVersion;
}

bool str_effect(std::span<const std::uint8_t> data, std::wstring& summary,
                std::wstring& report) {
    if (!is_str_effect(data)) return false;

    Reader r(data);
    r.take(4);  // the signature, which the client reads and discards
    const std::uint32_t version = r.u32();
    const std::uint32_t fps     = r.u32();
    const std::uint32_t frames  = r.u32();
    const std::uint32_t layers  = r.u32();
    r.take(16);  // reserved, zero throughout the retail archive

    report.clear();
    summary = L"Effect animation, " + std::to_wstring(layers) +
              (layers == 1 ? L" layer" : L" layers");
    line(report, L"Effect animation .str, version %u", version);
    if (fps)
        line(report, L"%u fps, %u frames (%.2f s), %u layers", fps, frames,
             static_cast<double>(frames) / fps, layers);
    else
        line(report, L"%u frames, %u layers (header reports no frame rate)", frames, layers);
    if (layers > kStrMaxLayers)
        line(report, L"warning: %u layers, past the %u the client allocates; it would read "
                     L"only the first %u", layers, kStrMaxLayers, kStrMaxLayers);
    report += L'\n';

    std::uint32_t total_textures = 0, total_keys = 0;
    bool truncated = false;

    for (std::uint32_t li = 0; li < layers; ++li) {
        const std::uint32_t tex_count = r.u32();
        if (r.failed()) { truncated = true; break; }

        // Names are fixed-width and NUL-padded, so the stored string stops at
        // the first NUL rather than running to the full 128 bytes.
        std::wstring names;
        std::uint32_t listed = 0;
        for (std::uint32_t t = 0; t < tex_count; ++t) {
            const std::uint8_t* p = r.take(kStrNameBytes);
            if (!p) { truncated = true; break; }
            if (listed >= 8 || names.size() > 300) continue;
            const char* s = reinterpret_cast<const char*>(p);
            const std::size_t n = ::strnlen(s, kStrNameBytes);
            if (n == 0) continue;
            if (!names.empty()) names += L", ";
            names += util::from_grf_name(std::string_view(s, n));
            ++listed;
        }
        if (truncated) break;
        if (listed < tex_count)
            names += L", +" + std::to_wstring(tex_count - listed) + L" more";

        const std::uint32_t key_count = r.u32();
        if (r.failed()) { truncated = true; break; }

        // Walk the keyframes for the layer's frame span, its blend setup and
        // whether its texture actually animates.
        std::int32_t first_frame = -1, last_frame = -1;
        std::uint32_t src = 0, dst = 0;
        bool mixed_blend = false, animates = false;
        for (std::uint32_t k = 0; k < key_count; ++k) {
            const std::uint8_t* p = r.take(kStrKeyBytes);
            if (!p) { truncated = true; break; }
            StrKey key;
            std::memcpy(&key.frame, p + 0, 4);
            std::memcpy(&key.type, p + 4, 4);
            std::memcpy(&key.delay, p + 88, 4);
            std::memcpy(&key.src_blend, p + 112, 4);
            std::memcpy(&key.dst_blend, p + 116, 4);

            if (first_frame < 0 || key.frame < first_frame) first_frame = key.frame;
            if (key.frame > last_frame) last_frame = key.frame;
            if (std::isfinite(key.delay) && key.delay > 0) animates = true;

            // Only full keys carry render state; type-1 records leave it zero.
            if (key.type == 0 && key.src_blend) {
                if (src && (src != key.src_blend || dst != key.dst_blend)) mixed_blend = true;
                src = key.src_blend;
                dst = key.dst_blend;
            }
        }
        if (truncated) break;

        total_textures += tex_count;
        total_keys += key_count;

        std::wstring detail;
        if (src)
            detail = std::wstring(L", ") + blend_name(src) + L" -> " + blend_name(dst) +
                     (mixed_blend ? L" (varies)" : L"");
        if (animates) detail += L", animated";

        // An empty layer has no span to report; several files carry one as a
        // placeholder so the layer indices line up with the effect's script.
        std::wstring span;
        if (key_count) {
            wchar_t buf[64];
            ::swprintf(buf, 64, L", frames %d-%d", first_frame, last_frame);
            span = buf;
        }
        line(report, L"  [%2u] %u texture%ls, %u key%ls%ls%ls", li, tex_count,
             tex_count == 1 ? L"" : L"s", key_count, key_count == 1 ? L"" : L"s",
             span.c_str(), detail.c_str());
        if (tex_count > kStrMaxTextures)
            line(report, L"       warning: %u names, past the %u a layer holds", tex_count,
                 kStrMaxTextures);
        if (!names.empty()) line(report, L"       %ls", names.c_str());
    }

    report += L'\n';
    if (truncated) {
        line(report, L"The file ends inside layer data; the remaining layers are unreadable.");
        return true;
    }

    line(report, L"%ls texture reference%ls, %ls keyframe%ls across %u layer%ls",
         util::format_count(total_textures).c_str(), total_textures == 1 ? L"" : L"s",
         util::format_count(total_keys).c_str(), total_keys == 1 ? L"" : L"s", layers,
         layers == 1 ? L"" : L"s");
    if (r.remaining())
        line(report, L"warning: %ls bytes past the last layer",
             util::format_count(r.remaining()).c_str());
    report += L'\n';
    line(report, L"Textures name files under data\\texture\\effect\\, which is where the");
    line(report, L"client's effect resource looks them up.");
    return true;
}

// --- map trio --------------------------------------------------------------

namespace {

// All three share the "four-byte tag, then major and minor as single bytes"
// opening, so the check is the same shape each time.
bool map_header(std::span<const std::uint8_t> data, const char (&tag)[5],
                std::uint8_t& major, std::uint8_t& minor) {
    if (data.size() < 6) return false;
    if (std::memcmp(data.data(), tag, 4) != 0) return false;
    major = data[4];
    minor = data[5];
    return true;
}

} // namespace

bool is_gat(std::span<const std::uint8_t> data) {
    std::uint8_t major = 0, minor = 0;
    return map_header(data, "GRAT", major, minor) && major == 1 && minor <= 3;
}

bool is_gnd(std::span<const std::uint8_t> data) {
    std::uint8_t major = 0, minor = 0;
    return map_header(data, "GRGN", major, minor) && major == 1 && minor > 6;
}

bool is_rsw(std::span<const std::uint8_t> data) {
    std::uint8_t major = 0, minor = 0;
    if (!map_header(data, "GRSW", major, minor)) return false;
    return (static_cast<unsigned>(major) << 8 | minor) <= 0x206u;
}

bool gat_altitude(std::span<const std::uint8_t> data, std::wstring& summary,
                  std::wstring& report) {
    std::uint8_t major = 0, minor = 0;
    if (!map_header(data, "GRAT", major, minor)) return false;

    Reader r(data);
    r.take(6);
    const std::uint32_t width = r.u32();
    const std::uint32_t height = r.u32();

    report.clear();
    summary = L"Altitude map " + std::to_wstring(width) + L"x" + std::to_wstring(height);
    line(report, L"Altitude map .gat, version %u.%u", major, minor);
    if (!(major == 1 && minor <= 3))
        line(report, L"warning: the client accepts 1.0 to 1.3 and would refuse this file");

    const std::uint64_t cells = static_cast<std::uint64_t>(width) * height;
    line(report, L"%u x %u cells, %ls total", width, height,
         util::format_count(cells).c_str());
    const std::uint64_t want = 14 + cells * kGatCellBytes;
    if (want != data.size())
        line(report, L"warning: %ls bytes of cells expected, entry holds %ls",
             util::format_count(want).c_str(), util::format_count(data.size()).c_str());
    report += L'\n';

    // Each cell is four corner heights and a type word. Version 1.3 keeps a
    // flag in the type's top bit that the client masks off as it loads.
    std::uint64_t counts[8] = {};
    std::uint64_t other = 0, flagged = 0;
    float lo = 0, hi = 0;
    bool first = true;
    for (std::uint64_t i = 0; i < cells; ++i) {
        const std::uint8_t* p = r.take(kGatCellBytes);
        if (!p) break;
        for (int c = 0; c < 4; ++c) {
            float h = 0;
            std::memcpy(&h, p + c * 4, 4);
            if (!std::isfinite(h)) continue;
            if (first) { lo = hi = h; first = false; }
            else if (h < lo) lo = h;
            else if (h > hi) hi = h;
        }
        std::uint32_t type = 0;
        std::memcpy(&type, p + 16, 4);
        if (type & 0x80000000u) ++flagged;
        type &= 0x7FFFFFFFu;
        if (type < 8) ++counts[type];
        else ++other;
    }

    if (!first) line(report, L"corner heights %.2f to %.2f", lo, hi);
    for (std::uint32_t t = 0; t < 8; ++t) {
        if (!counts[t]) continue;
        const wchar_t* named = gat_cell_name(t);
        line(report, L"  type %u  %-18ls %ls cells", t, named,
             util::format_count(counts[t]).c_str());
    }
    if (other) line(report, L"  %ls cells carry an unrecognised type",
                    util::format_count(other).c_str());
    if (flagged)
        line(report, L"  %ls cells set the high bit the 1.3 loader strips",
             util::format_count(flagged).c_str());
    return true;
}

bool gnd_ground(std::span<const std::uint8_t> data, std::wstring& summary,
                std::wstring& report) {
    std::uint8_t major = 0, minor = 0;
    if (!map_header(data, "GRGN", major, minor)) return false;

    Reader r(data);
    r.take(6);
    const std::uint32_t width = r.u32();
    const std::uint32_t height = r.u32();
    const float zoom = r.f32();
    const std::uint32_t tex_count = r.u32();
    const std::uint32_t name_len = r.u32();

    report.clear();
    summary = L"Ground mesh " + std::to_wstring(width) + L"x" + std::to_wstring(height);
    line(report, L"Ground .gnd, version %u.%u", major, minor);
    if (!(major == 1 && minor > 6))
        line(report, L"warning: the client requires 1.7 or later and would refuse this file");
    line(report, L"%u x %u cells, zoom %.2f", width, height, zoom);
    report += L'\n';

    line(report, L"%u texture%ls, %u-byte names", tex_count, tex_count == 1 ? L"" : L"s",
         name_len);
    // A name length other than 80 would mean a layout this reader has not seen.
    if (name_len == 0 || name_len > 256) {
        line(report, L"unusable name length; the rest of the file cannot be walked");
        return true;
    }
    for (std::uint32_t i = 0; i < tex_count; ++i) {
        const std::uint8_t* p = r.take(name_len);
        if (!p) break;
        if (i < 12) line(report, L"  %ls", fixed_name(p, name_len).c_str());
        else if (i == 12) line(report, L"  ... %u more", tex_count - 12);
    }
    report += L'\n';

    const std::uint32_t lm_count = r.u32();
    const std::uint32_t lm_w = r.u32();
    const std::uint32_t lm_h = r.u32();
    const std::uint32_t lm_cells = r.u32();
    line(report, L"%ls lightmaps, %u x %u x %u", util::format_count(lm_count).c_str(), lm_w,
         lm_h, lm_cells);
    r.take(static_cast<std::size_t>(lm_count) * kGndLightmapBytes);

    const std::uint32_t tile_count = r.u32();
    line(report, L"%ls tiles", util::format_count(tile_count).c_str());
    r.take(static_cast<std::size_t>(tile_count) * kGndTileBytes);

    const std::uint64_t cells = static_cast<std::uint64_t>(width) * height;
    line(report, L"%ls surface cells", util::format_count(cells).c_str());
    r.take(static_cast<std::size_t>(cells) * kGndCellBytes);

    // 1.8 and 1.9 append a block the earlier versions do not have, and they
    // disagree on its stride.
    if (!r.failed() && minor >= 8) {
        r.take(24);
        const std::uint32_t a = r.u32();
        const std::uint32_t b = r.u32();
        const std::size_t stride = (minor == 8) ? 4u : 24u;
        line(report, L"version %u.%u tail: %u x %u entries of %ls bytes", major, minor, a, b,
             std::to_wstring(stride).c_str());
        r.take(static_cast<std::size_t>(a) * b * stride);
    }
    report += L'\n';

    if (r.failed())
        line(report, L"The file ends early; it does not hold everything its header describes.");
    else if (r.remaining())
        // One retail file, 2009rwc_03.gnd, carries trailing data. Its version
        // has no tail block, so the client stops after the cells and never
        // reads it either.
        line(report, L"%ls bytes follow the last block; this version has no tail, so the "
                     L"client does not read them either",
             util::format_count(r.remaining()).c_str());
    return true;
}

bool rsw_world(std::span<const std::uint8_t> data, std::wstring& summary,
               std::wstring& report) {
    std::uint8_t major = 0, minor = 0;
    if (!map_header(data, "GRSW", major, minor)) return false;

    const unsigned version = static_cast<unsigned>(major) << 8 | minor;
    // Reads the client guards on a version; `at_least` mirrors its comparisons.
    const auto at_least = [&](unsigned mj, unsigned mn) {
        return version >= ((mj << 8) | mn);
    };

    Reader r(data);
    r.take(6);

    report.clear();
    summary = L"World map, version " + std::to_wstring(major) + L"." + std::to_wstring(minor);
    line(report, L"World .rsw, version %u.%u", major, minor);
    if (version > 0x206u)
        line(report, L"warning: the client refuses anything past 2.6");

    std::uint32_t build = 0;
    if (major == 2 && minor >= 5) {
        build = r.u32();
        line(report, L"build %u", build);
    }
    if (major == 2 && minor >= 2) r.take(1);

    r.take(40);  // the ini name, which the client reads and discards
    const std::wstring gnd = fixed_name(r.take(40), 40);
    std::wstring gat;
    if (at_least(1, 4)) gat = fixed_name(r.take(40), 40);
    const std::wstring scr = fixed_name(r.take(40), 40);

    if (!gnd.empty()) line(report, L"ground   %ls", gnd.c_str());
    if (!gat.empty()) line(report, L"altitude %ls", gat.c_str());
    if (!scr.empty()) line(report, L"source   %ls", scr.c_str());
    report += L'\n';

    // 2.6 drops the water block from the header outright.
    if (!(major == 2 && minor >= 6)) {
        if (at_least(1, 3)) {
            const float level = r.f32();
            line(report, L"water level %.2f", level);
        }
        if (at_least(1, 8)) {
            const std::uint32_t type = r.u32();
            const float height = r.f32();
            const float speed = r.f32();
            const float pitch = r.f32();
            line(report, L"water type %u, wave height %.2f, speed %.2f, pitch %.2f", type,
                 height, speed, pitch);
        }
        if (at_least(1, 9)) line(report, L"water animation speed %u", r.u32());
    } else {
        line(report, L"no water block; 2.6 moved it out of the header");
    }
    report += L'\n';

    if (at_least(1, 5)) {
        const std::int32_t longitude = r.i32();
        const std::int32_t latitude = r.i32();
        float diffuse[3], ambient[3];
        for (float& f : diffuse) f = r.f32();
        for (float& f : ambient) f = r.f32();
        line(report, L"light longitude %d, latitude %d", longitude, latitude);
        line(report, L"diffuse %.2f %.2f %.2f, ambient %.2f %.2f %.2f", diffuse[0], diffuse[1],
             diffuse[2], ambient[0], ambient[1], ambient[2]);
    }
    if (at_least(1, 7)) r.take(4);
    if (at_least(1, 6)) {
        // Four words the client keeps but this reader will not name. When they
        // are absent it substitutes -500, 500, -500, 500, which reads like a
        // bounding box, but the retail values do not have that shape -- e.g.
        // prontera stores 9, 34004, 512, 0. The offsets are certain (every file
        // still ends exactly where it should); only the meaning is not.
        const std::int32_t a = r.i32();
        const std::int32_t b = r.i32();
        const std::int32_t c = r.i32();
        const std::int32_t d = r.i32();
        line(report, L"four unnamed words: %d, %d, %d, %d", a, b, c, d);
    }
    report += L'\n';

    const std::uint32_t object_count = r.u32();
    std::uint32_t models = 0, lights = 0, sounds = 0, effects = 0;
    std::wstring first_models;
    std::uint32_t named = 0;
    bool desync = false;

    for (std::uint32_t i = 0; i < object_count && !r.failed(); ++i) {
        const std::uint32_t type = r.u32();
        if (r.failed()) break;
        switch (type) {
            case 1: {
                if (at_least(1, 3)) {
                    r.take(40);            // the placement's own name
                    r.take(4);             // animation type
                    r.take(4);             // animation speed
                    r.take(4);             // block type
                    // 2.6 gained one more byte, but only from build 186 on.
                    if (version >= 0x206u && build >= 186) r.take(1);
                }
                const std::uint8_t* p = r.take(kRswModelBytes);
                if (p && named < 6) {
                    const std::wstring name = fixed_name(p, 80);
                    if (!name.empty()) {
                        if (!first_models.empty()) first_models += L", ";
                        first_models += name;
                        ++named;
                    }
                }
                ++models;
                break;
            }
            case 2: r.take(kRswLightBytes); ++lights; break;
            case 3:
                r.take(major < 2 ? kRswSoundV1Bytes : kRswSoundBytes);
                ++sounds;
                break;
            case 4: r.take(kRswEffectBytes); ++effects; break;
            default:
                // The client's switch ignores anything else, which would leave
                // it reading the next object from the wrong offset.
                line(report, L"unknown object type %u at index %u; the rest cannot be walked",
                     type, i);
                desync = true;
                break;
        }
        if (desync) break;
    }

    line(report, L"%ls objects: %ls models, %ls lights, %ls sounds, %ls effects",
         util::format_count(object_count).c_str(), util::format_count(models).c_str(),
         util::format_count(lights).c_str(), util::format_count(sounds).c_str(),
         util::format_count(effects).c_str());
    if (!first_models.empty()) line(report, L"  %ls, ...", first_models.c_str());

    if (!desync && major == 2 && minor != 0) {
        r.take(kRswTreeBytes);
        report += L'\n';
        line(report, L"%ls-node bounding tree (%ls bytes), four-way to depth 5",
             util::format_count(kRswTreeNodes).c_str(),
             util::format_count(kRswTreeBytes).c_str());
    }

    report += L'\n';
    if (r.failed())
        line(report, L"The file ends early; it does not hold everything its header describes.");
    else if (r.remaining())
        line(report, L"warning: %ls bytes past the end of the world data",
             util::format_count(r.remaining()).c_str());
    return true;
}

// --- map images ------------------------------------------------------------

namespace {

// Per-type colour for the altitude grid.
void gat_colour(std::uint32_t type, std::uint8_t rgb[3]) {
    switch (type) {
        case 0:  rgb[0] = 92;  rgb[1] = 150; rgb[2] = 72;  break;  // walkable
        case 1:  rgb[0] = 58;  rgb[1] = 60;  rgb[2] = 68;  break;  // blocked
        case 2:  rgb[0] = 48;  rgb[1] = 92;  rgb[2] = 172; break;  // water
        case 3:  rgb[0] = 80;  rgb[1] = 132; rgb[2] = 190; break;  // water, walkable
        case 4:  rgb[0] = 142; rgb[1] = 166; rgb[2] = 78;  break;  // snipeable
        case 5:  rgb[0] = 152; rgb[1] = 112; rgb[2] = 60;  break;  // cliff, snipeable
        case 6:  rgb[0] = 112; rgb[1] = 82;  rgb[2] = 56;  break;  // cliff
        default: rgb[0] = 200; rgb[1] = 60;  rgb[2] = 200; break;  // unrecognised
    }
}

std::uint8_t scale_channel(std::uint8_t v, float k) {
    const float f = static_cast<float>(v) * k;
    if (f <= 0.0f) return 0;
    if (f >= 255.0f) return 255;
    return static_cast<std::uint8_t>(f);
}

} // namespace

bool gat_image(std::span<const std::uint8_t> data, Image& out) {
    std::uint8_t major = 0, minor = 0;
    if (!map_header(data, "GRAT", major, minor)) return false;

    std::uint32_t width = 0, height = 0;
    std::memcpy(&width, data.data() + 6, 4);
    std::memcpy(&height, data.data() + 10, 4);
    if (!width || !height || width > 4096 || height > 4096) return false;

    const std::size_t cells = static_cast<std::size_t>(width) * height;
    if (data.size() < 14 + cells * kGatCellBytes) return false;

    // One pass for the height range, so the shading uses the whole scale.
    float lo = 0, hi = 0;
    bool seen = false;
    for (std::size_t i = 0; i < cells; ++i) {
        const std::uint8_t* p = data.data() + 14 + i * kGatCellBytes;
        for (int c = 0; c < 4; ++c) {
            float h = 0;
            std::memcpy(&h, p + c * 4, 4);
            if (!std::isfinite(h)) continue;
            if (!seen) { lo = hi = h; seen = true; }
            else if (h < lo) lo = h;
            else if (h > hi) hi = h;
        }
    }
    const float span = (hi - lo) > 0.001f ? (hi - lo) : 1.0f;

    out.width = static_cast<int>(width);
    out.height = static_cast<int>(height);
    out.rgba.assign(cells * 4, 0);

    for (std::uint32_t y = 0; y < height; ++y) {
        // Row 0 is the southern edge, so draw it last.
        const std::uint32_t src_row = height - 1 - y;
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint8_t* p =
                data.data() + 14 + (static_cast<std::size_t>(src_row) * width + x) * kGatCellBytes;
            float sum = 0;
            for (int c = 0; c < 4; ++c) {
                float h = 0;
                std::memcpy(&h, p + c * 4, 4);
                if (std::isfinite(h)) sum += h;
            }
            std::uint32_t type = 0;
            std::memcpy(&type, p + 16, 4);
            type &= 0x7FFFFFFFu;

            std::uint8_t rgb[3];
            gat_colour(type, rgb);
            // Higher ground reads brighter, within a range that keeps the type
            // colour recognisable.
            const float k = 0.78f + 0.44f * (((sum / 4.0f) - lo) / span);
            std::uint8_t* px = &out.rgba[(static_cast<std::size_t>(y) * width + x) * 4];
            px[0] = scale_channel(rgb[0], k);
            px[1] = scale_channel(rgb[1], k);
            px[2] = scale_channel(rgb[2], k);
            px[3] = 255;
        }
    }
    return true;
}

bool gnd_image(std::span<const std::uint8_t> data, Image& out) {
    std::uint8_t major = 0, minor = 0;
    if (!map_header(data, "GRGN", major, minor)) return false;

    Reader r(data);
    r.take(6);
    const std::uint32_t width = r.u32();
    const std::uint32_t height = r.u32();
    r.f32();  // zoom
    const std::uint32_t tex_count = r.u32();
    const std::uint32_t name_len = r.u32();
    if (!width || !height || width > 4096 || height > 4096) return false;
    if (!name_len || name_len > 256) return false;
    r.take(static_cast<std::size_t>(tex_count) * name_len);

    const std::uint32_t lm_count = r.u32();
    r.take(12);
    r.take(static_cast<std::size_t>(lm_count) * kGndLightmapBytes);
    const std::uint32_t tile_count = r.u32();
    r.take(static_cast<std::size_t>(tile_count) * kGndTileBytes);

    const std::size_t cells = static_cast<std::size_t>(width) * height;
    const std::uint8_t* base = r.take(cells * kGndCellBytes);
    if (!base) return false;

    // A cell is four corner heights then three tile indices; the first is the
    // top face, and -1 there means the square has no ground at all.
    std::vector<float> avg(cells, 0.0f);
    std::vector<std::uint8_t> solid(cells, 0);
    float lo = 0, hi = 0;
    bool seen = false;
    for (std::size_t i = 0; i < cells; ++i) {
        const std::uint8_t* p = base + i * kGndCellBytes;
        float sum = 0;
        for (int c = 0; c < 4; ++c) {
            float h = 0;
            std::memcpy(&h, p + c * 4, 4);
            if (std::isfinite(h)) sum += h;
        }
        std::int32_t top = 0;
        std::memcpy(&top, p + 16, 4);
        // Heights grow downward in the client's axes; flip so high ground is high.
        const float v = -sum / 4.0f;
        avg[i] = v;
        solid[i] = top >= 0 ? 1 : 0;
        if (solid[i]) {
            if (!seen) { lo = hi = v; seen = true; }
            else if (v < lo) lo = v;
            else if (v > hi) hi = v;
        }
    }
    const float span = (hi - lo) > 0.001f ? (hi - lo) : 1.0f;

    out.width = static_cast<int>(width);
    out.height = static_cast<int>(height);
    out.rgba.assign(cells * 4, 0);

    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint32_t src_row = height - 1 - y;
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t i = static_cast<std::size_t>(src_row) * width + x;
            std::uint8_t* px = &out.rgba[(static_cast<std::size_t>(y) * width + x) * 4];
            if (!solid[i]) {
                px[0] = px[1] = px[2] = px[3] = 0;  // a hole in the terrain
                continue;
            }
            // Central differences give a surface normal; light it from the
            // north-west, which is the convention that reads as relief.
            const std::size_t xm = x ? i - 1 : i;
            const std::size_t xp = (x + 1 < width) ? i + 1 : i;
            const std::size_t ym = (src_row + 1 < height) ? i + width : i;
            const std::size_t yp = src_row ? i - width : i;
            const float dx = avg[xp] - avg[xm];
            const float dy = avg[ym] - avg[yp];

            // A small Z keeps the normal sensitive to slope: town maps are
            // nearly flat, and with a large one every cell shades the same.
            float nx = -dx, ny = -dy, nz = 1.6f;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            nx /= len; ny /= len; nz /= len;
            float shade = 0.30f + 0.95f * (nx * -0.45f + ny * 0.45f + nz * 0.77f);
            if (shade < 0.22f) shade = 0.22f;
            if (shade > 1.45f) shade = 1.45f;

            // Tint low ground green and high ground pale, so relief and
            // elevation are both readable.
            const float t = (avg[i] - lo) / span;
            px[0] = scale_channel(static_cast<std::uint8_t>(62 + 118 * t), shade);
            px[1] = scale_channel(static_cast<std::uint8_t>(104 + 86 * t), shade);
            px[2] = scale_channel(static_cast<std::uint8_t>(52 + 104 * t), shade);
            px[3] = 255;
        }
    }
    return true;
}

} // namespace inspect
