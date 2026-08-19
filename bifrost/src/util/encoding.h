#pragma once

#include <string>
#include <string_view>

namespace util {

// GRF stores paths in the client's ANSI code page -- Korean (CP949) for every
// official archive -- with backslash separators. Decode to UTF-16 for the UI,
// falling back to the system ANSI code page if CP949 is unavailable.
std::wstring from_grf_name(std::string_view name);

// Reverse direction, used when writing extracted files to disk.
std::string to_grf_name(std::wstring_view name);

std::wstring from_utf8(std::string_view s);
std::string to_utf8(std::wstring_view s);

// "1.4 MiB", "812 bytes"
std::wstring format_size(unsigned long long bytes);

// 1234567 -> "1,234,567"
std::wstring format_count(unsigned long long n);

// Lowercase ASCII, for case-insensitive matching.
std::wstring to_lower(std::wstring_view s);

// Extension without the dot, lowercased. Empty when there is none.
std::wstring extension_of(std::wstring_view path);

} // namespace util
