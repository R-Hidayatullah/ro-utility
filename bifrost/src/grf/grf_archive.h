// Reader for Gravity's GRF archives (the CGPak container in the RO client).
//
// Layout, as implemented by CGPak::Open / CGPak::ReadFileTable_v*:
//
//   46-byte header: char magic[15]; u8 key[15]; u32 tableOffset; u32 seed;
//                   u32 fileCountPlus7; u32 version;
//
//   magic "Master of Magic" -> 32-bit offsets, fileCount = fileCountPlus7 - seed - 7
//   magic "Event Horizon"   -> 64-bit offsets, fileCount = fileCountPlus7 and the
//                              table offset's high dword is taken from `seed`
//
//   version & 0xFF00 selects the file table encoding:
//     0x100  plain, uncompressed table
//     0x200  zlib table behind {u32 compressedSize, u32 realSize};
//            records are `name\0` + 17 fixed bytes, 32-bit data offset
//     0x300  zlib table behind {u32 extra, u32 compressedSize, u32 realSize};
//            records are `name\0` + 21 fixed bytes, 64-bit data offset
//
// All data offsets are relative to the end of the header, so 46 is added once at
// parse time and `Entry::offset` is absolute.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "grf/grf_des.h"

namespace grf {

struct Entry {
    std::string   name;             // raw archive bytes, backslash-separated
    std::wstring  display_name;     // decoded for the UI
    std::uint32_t size_compressed = 0;
    std::uint32_t size_aligned    = 0;  // bytes actually stored on disk
    std::uint32_t size_real       = 0;  // uncompressed size
    std::uint64_t offset          = 0;  // absolute position in the archive
    std::uint8_t  flags           = 0;

    bool is_compressed() const noexcept { return (flags & kFlagCompressed) != 0; }
    bool is_encrypted()  const noexcept { return (flags & (kFlagDesMixed | kFlagDesHeader)) != 0; }
    bool is_unsupported() const noexcept { return (flags & kFlagGPakEx) != 0; }
    // Directory placeholders carry no payload.
    bool is_file() const noexcept { return size_real > 0 || flags != 0; }
};

enum class TableFormat { Unknown, Plain_v1xx, Zlib_v2xx, Zlib64_v3xx };

class Archive {
public:
    Archive() = default;
    ~Archive();
    Archive(const Archive&) = delete;
    Archive& operator=(const Archive&) = delete;

    // Opens the archive and parses its whole file table. Returns false and fills
    // `error` on failure.
    bool open(const std::wstring& path, std::wstring& error);
    void close();
    bool is_open() const noexcept { return handle_ != nullptr; }

    const std::wstring& path()    const noexcept { return path_; }
    const std::vector<Entry>& entries() const noexcept { return entries_; }
    std::uint32_t version()       const noexcept { return version_; }
    TableFormat   table_format()  const noexcept { return format_; }
    std::uint64_t archive_size()  const noexcept { return archive_size_; }
    bool          is_64bit()      const noexcept { return sixty_four_bit_; }

    // Reads one entry, decrypting and inflating as its flags require. Returns
    // false and fills `error` on failure.
    bool read_entry(const Entry& e, std::vector<std::uint8_t>& out, std::wstring& error) const;

    // Looks an entry up by its archive path, matching case-insensitively and
    // treating '/' and '\' alike. Returns nullptr when there is no such entry.
    const Entry* find(std::string_view path) const;

    static const wchar_t* format_name(TableFormat f) noexcept;

private:
    bool read_at(std::uint64_t offset, void* dst, std::size_t size, std::wstring& error) const;
    bool parse_table_v1xx(std::uint64_t table_offset, std::wstring& error);
    bool parse_table_v2xx(std::uint64_t table_offset, std::wstring& error);
    bool parse_table_v3xx(std::uint64_t table_offset, std::wstring& error);
    bool parse_records(const std::uint8_t* data, std::size_t size, bool wide_offsets,
                       std::wstring& error);

    void*         handle_ = nullptr;   // HANDLE, kept opaque to avoid <windows.h> here
    std::wstring  path_;
    std::vector<Entry> entries_;
    std::uint32_t version_       = 0;
    std::uint32_t declared_count_ = 0;
    std::uint64_t archive_size_  = 0;
    TableFormat   format_        = TableFormat::Unknown;
    bool          sixty_four_bit_ = false;

    // Normalised path -> index into entries_, built once after the table parses.
    mutable std::unordered_map<std::string, std::uint32_t> lookup_;
};

} // namespace grf
