#include "grf/grf_archive.h"

#include <windows.h>
#include <zlib.h>

#include <cstring>

#include "util/encoding.h"

namespace grf {
namespace {

constexpr std::size_t kHeaderSize    = 46;
constexpr char        kMagicMoM[]    = "Master of Magic";
constexpr char        kMagicEH[]     = "Event Horizon";
constexpr std::size_t kRecordFixedV2 = 17;
constexpr std::size_t kRecordFixedV3 = 21;

// A single archive should not be able to make us allocate unbounded memory if
// its header is damaged.
constexpr std::uint64_t kMaxTableSize = 512ull * 1024 * 1024;
constexpr std::uint64_t kMaxEntrySize = 2ull  * 1024 * 1024 * 1024;

std::wstring last_error_text() {
    const DWORD code = ::GetLastError();
    LPWSTR buf = nullptr;
    const DWORD n = ::FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    std::wstring out = n && buf ? std::wstring(buf, n) : L"unknown error";
    if (buf) ::LocalFree(buf);
    while (!out.empty() && (out.back() == L'\r' || out.back() == L'\n')) out.pop_back();
    return out + L" (code " + std::to_wstring(code) + L")";
}

// The cipher mode to fall back on when the flagged one fails to inflate; 0 when
// the entry is not DES-encrypted and there is nothing to swap to.
std::uint8_t alternate_cipher(std::uint8_t flags) noexcept {
    if (flags & kFlagDesMixed)  return kFlagDesHeader;
    if (flags & kFlagDesHeader) return kFlagDesMixed;
    return 0;
}

// Archive paths are matched case-insensitively, and models reference their
// textures with either separator, so both are folded before comparing.
std::string normalise_path(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    for (char c : path) {
        if (c == '/') c = '\\';
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        out.push_back(c);
    }
    return out;
}

std::uint32_t rd_u32(const std::uint8_t* p) noexcept {
    std::uint32_t v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

// Inflate a zlib stream whose uncompressed size is known up front.
bool inflate_fixed(const std::uint8_t* src, std::size_t src_len,
                   std::vector<std::uint8_t>& dst, std::size_t expected,
                   std::wstring& error) {
    dst.assign(expected, 0);
    if (expected == 0) return true;

    z_stream zs{};
    if (::inflateInit(&zs) != Z_OK) {
        error = L"inflateInit failed";
        return false;
    }
    zs.next_in   = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(src));
    zs.avail_in  = static_cast<uInt>(src_len);
    zs.next_out  = reinterpret_cast<Bytef*>(dst.data());
    zs.avail_out = static_cast<uInt>(dst.size());

    const int rc = ::inflate(&zs, Z_FINISH);
    const uLong produced = zs.total_out;
    ::inflateEnd(&zs);

    if (rc != Z_STREAM_END && rc != Z_OK && rc != Z_BUF_ERROR) {
        error = L"zlib error ";
        error += std::to_wstring(rc);
        if (zs.msg) error += L": " + util::from_utf8(zs.msg);
        return false;
    }
    dst.resize(produced);
    return true;
}

} // namespace

Archive::~Archive() { close(); }

const wchar_t* Archive::format_name(TableFormat f) noexcept {
    switch (f) {
        case TableFormat::Plain_v1xx:  return L"0x1xx plain";
        case TableFormat::Zlib_v2xx:   return L"0x2xx zlib";
        case TableFormat::Zlib64_v3xx: return L"0x3xx zlib/64-bit";
        default:                       return L"unknown";
    }
}

void Archive::close() {
    if (handle_) {
        ::CloseHandle(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
    entries_.clear();
    entries_.shrink_to_fit();
    lookup_.clear();
    path_.clear();
    version_ = 0;
    declared_count_ = 0;
    archive_size_ = 0;
    format_ = TableFormat::Unknown;
    sixty_four_bit_ = false;
}

bool Archive::read_at(std::uint64_t offset, void* dst, std::size_t size,
                      std::wstring& error) const {
    if (size == 0) return true;
    if (!handle_) {
        error = L"archive is not open";
        return false;
    }
    if (offset > archive_size_ || size > archive_size_ - offset) {
        error = L"read past end of archive (offset " + std::to_wstring(offset) +
                L", size " + std::to_wstring(size) + L", file " +
                std::to_wstring(archive_size_) + L")";
        return false;
    }

    auto* p = static_cast<std::uint8_t*>(dst);
    std::size_t remaining = size;
    std::uint64_t pos = offset;
    while (remaining > 0) {
        OVERLAPPED ov{};
        ov.Offset     = static_cast<DWORD>(pos & 0xFFFFFFFFull);
        ov.OffsetHigh = static_cast<DWORD>(pos >> 32);
        const DWORD chunk = static_cast<DWORD>(remaining > 0x10000000u ? 0x10000000u : remaining);
        DWORD got = 0;
        if (!::ReadFile(static_cast<HANDLE>(handle_), p, chunk, &got, &ov) || got == 0) {
            error = L"ReadFile failed: " + last_error_text();
            return false;
        }
        p += got;
        pos += got;
        remaining -= got;
    }
    return true;
}

bool Archive::open(const std::wstring& path, std::wstring& error) {
    close();

    HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = L"Cannot open file: " + last_error_text();
        return false;
    }
    handle_ = h;
    path_ = path;

    LARGE_INTEGER size{};
    if (!::GetFileSizeEx(h, &size)) {
        error = L"GetFileSizeEx failed: " + last_error_text();
        close();
        return false;
    }
    archive_size_ = static_cast<std::uint64_t>(size.QuadPart);
    if (archive_size_ < kHeaderSize) {
        error = L"File is too small to be a GRF archive.";
        close();
        return false;
    }

    std::uint8_t header[kHeaderSize];
    if (!read_at(0, header, kHeaderSize, error)) {
        close();
        return false;
    }

    const std::uint32_t table_offset_lo = rd_u32(header + 30);
    const std::uint32_t seed            = rd_u32(header + 34);
    const std::uint32_t count_plus7     = rd_u32(header + 38);
    version_                            = rd_u32(header + 42);

    std::uint64_t table_offset = 0;
    if (std::memcmp(header, kMagicEH, sizeof(kMagicEH)) == 0) {
        // 64-bit variant: `seed` carries the high dword of the table offset.
        sixty_four_bit_ = true;
        declared_count_ = count_plus7;
        table_offset = ((static_cast<std::uint64_t>(seed) << 32) | table_offset_lo) + kHeaderSize;
    } else if (std::memcmp(header, kMagicMoM, sizeof(kMagicMoM)) == 0) {
        sixty_four_bit_ = false;
        if (count_plus7 < seed + 7) {
            error = L"Corrupt header: file count underflows.";
            close();
            return false;
        }
        declared_count_ = count_plus7 - seed - 7;
        table_offset = static_cast<std::uint64_t>(table_offset_lo) + kHeaderSize;
    } else {
        error = L"Not a GRF archive (magic is neither \"Master of Magic\" nor \"Event Horizon\").";
        close();
        return false;
    }

    if (table_offset >= archive_size_) {
        error = L"Corrupt header: file table lies past the end of the archive.";
        close();
        return false;
    }

    bool ok = false;
    switch (version_ & 0xFF00u) {
        case 0x0100: format_ = TableFormat::Plain_v1xx;  ok = parse_table_v1xx(table_offset, error); break;
        case 0x0200: format_ = TableFormat::Zlib_v2xx;   ok = parse_table_v2xx(table_offset, error); break;
        case 0x0300: format_ = TableFormat::Zlib64_v3xx; ok = parse_table_v3xx(table_offset, error); break;
        default:
            error = L"Unsupported GRF version 0x" + std::to_wstring(version_) + L".";
            break;
    }
    if (!ok) {
        close();
        return false;
    }
    return true;
}

bool Archive::parse_table_v1xx(std::uint64_t table_offset, std::wstring& error) {
    // The 0x1xx table is stored verbatim and runs to the end of the file. Its
    // per-record name is itself obfuscated; no official archive still ships this
    // format, so it is reported rather than guessed at.
    (void)table_offset;
    error = L"GRF version 0x1xx (uncompressed file table) is not supported.";
    return false;
}

bool Archive::parse_table_v2xx(std::uint64_t table_offset, std::wstring& error) {
    std::uint8_t head[8];
    if (!read_at(table_offset, head, sizeof head, error)) return false;

    const std::uint32_t compressed = rd_u32(head);
    const std::uint32_t real       = rd_u32(head + 4);
    if (compressed == 0 || real == 0 || real > kMaxTableSize) {
        error = L"Corrupt 0x2xx file table header.";
        return false;
    }

    std::vector<std::uint8_t> packed(compressed);
    if (!read_at(table_offset + sizeof head, packed.data(), packed.size(), error)) return false;

    std::vector<std::uint8_t> table;
    if (!inflate_fixed(packed.data(), packed.size(), table, real, error)) {
        error = L"Failed to inflate the file table: " + error;
        return false;
    }
    return parse_records(table.data(), table.size(), /*wide_offsets=*/false, error);
}

bool Archive::parse_table_v3xx(std::uint64_t table_offset, std::wstring& error) {
    std::uint8_t head[12];
    if (!read_at(table_offset, head, sizeof head, error)) return false;

    // Note the field order: the compressed size is the *second* dword.
    const std::uint32_t compressed = rd_u32(head + 4);
    const std::uint32_t real       = rd_u32(head + 8);
    if (compressed == 0 || real == 0 || real > kMaxTableSize) {
        error = L"Corrupt 0x3xx file table header.";
        return false;
    }

    std::vector<std::uint8_t> packed(compressed);
    if (!read_at(table_offset + sizeof head, packed.data(), packed.size(), error)) return false;

    std::vector<std::uint8_t> table;
    if (!inflate_fixed(packed.data(), packed.size(), table, real, error)) {
        error = L"Failed to inflate the file table: " + error;
        return false;
    }
    return parse_records(table.data(), table.size(), /*wide_offsets=*/true, error);
}

bool Archive::parse_records(const std::uint8_t* data, std::size_t size, bool wide_offsets,
                            std::wstring& error) {
    const std::size_t fixed = wide_offsets ? kRecordFixedV3 : kRecordFixedV2;

    entries_.clear();
    entries_.reserve(declared_count_);

    std::size_t p = 0;
    while (entries_.size() < declared_count_) {
        const void* nul = std::memchr(data + p, 0, size - p);
        if (!nul) break;
        const std::size_t name_len = static_cast<const std::uint8_t*>(nul) - (data + p);

        const std::size_t fields = p + name_len + 1;
        if (fields + fixed > size) break;

        Entry e;
        e.name.assign(reinterpret_cast<const char*>(data + p), name_len);
        e.display_name = util::from_grf_name(e.name);

        const std::uint8_t* f = data + fields;
        e.size_compressed = rd_u32(f);
        e.size_aligned    = rd_u32(f + 4);
        e.size_real       = rd_u32(f + 8);
        e.flags           = f[12];
        if (wide_offsets) {
            const std::uint64_t lo = rd_u32(f + 13);
            const std::uint64_t hi = rd_u32(f + 17);
            e.offset = ((hi << 32) | lo) + kHeaderSize;
        } else {
            e.offset = static_cast<std::uint64_t>(rd_u32(f + 13)) + kHeaderSize;
        }

        p = fields + fixed;
        entries_.push_back(std::move(e));
    }

    if (entries_.empty()) {
        error = L"The file table decoded but contained no usable records.";
        return false;
    }
    return true;
}

const Entry* Archive::find(std::string_view path) const {
    if (entries_.empty()) return nullptr;
    if (lookup_.empty()) {
        lookup_.reserve(entries_.size());
        for (std::size_t i = 0; i < entries_.size(); ++i)
            lookup_.emplace(normalise_path(entries_[i].name), static_cast<std::uint32_t>(i));
    }
    const auto it = lookup_.find(normalise_path(path));
    return it == lookup_.end() ? nullptr : &entries_[it->second];
}

bool Archive::read_entry(const Entry& e, std::vector<std::uint8_t>& out,
                         std::wstring& error) const {
    out.clear();

    if (e.is_unsupported()) {
        error = L"Entry uses the GPakEx cipher, which this build does not implement.";
        return false;
    }
    if (!e.is_file() || e.size_real == 0) {
        return true;  // directory placeholder or genuinely empty
    }
    if (e.size_real > kMaxEntrySize || e.size_aligned > kMaxEntrySize) {
        error = L"Entry size is implausibly large; the table is probably corrupt.";
        return false;
    }

    std::vector<std::uint8_t> raw(e.size_aligned);
    if (!read_at(e.offset, raw.data(), raw.size(), error)) return false;

    // Undo the content cipher before anything else; it is applied over the
    // stored bytes, underneath the compression.
    decode_entry(raw, e.flags, e.size_compressed);

    if (!e.is_compressed()) {
        const std::size_t n = e.size_real < raw.size() ? e.size_real : raw.size();
        out.assign(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(n));
        return true;
    }

    // Inflate `src` and confirm it produced exactly the size the table promises.
    const auto try_inflate = [&](const std::vector<std::uint8_t>& src, std::wstring& err) {
        const std::size_t packed = e.size_compressed < src.size() ? e.size_compressed : src.size();
        if (!inflate_fixed(src.data(), packed, out, e.size_real, err)) return false;
        if (out.size() != e.size_real) {
            err = L"Decompressed " + util::format_count(out.size()) + L" bytes but the table says " +
                  util::format_count(e.size_real) + L".";
            return false;
        }
        return true;
    };

    if (try_inflate(raw, error)) return true;

    // A few entries carry the wrong cipher flag -- event.grf's data\Thumbs.db is
    // marked 0x04 but its payload is mixed-mode -- so re-read the stored bytes
    // and retry with the other mode. `decode_entry` works in place, hence the
    // second read rather than a copy kept around for every encrypted entry. The
    // retail client has no such fallback and simply fails on those entries.
    if (const std::uint8_t alt = alternate_cipher(e.flags); alt != 0) {
        std::wstring retry_error;
        if (read_at(e.offset, raw.data(), raw.size(), retry_error)) {
            decode_entry(raw, alt, e.size_compressed);
            if (try_inflate(raw, retry_error)) {
                error.clear();
                return true;
            }
        }
    }

    out.clear();
    return false;
}

} // namespace grf
