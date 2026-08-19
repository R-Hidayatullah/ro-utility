#include "util/encoding.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cwchar>

namespace util {
namespace {

constexpr UINT kCodePageKorean = 949;

bool code_page_available(UINT cp) {
    static const bool korean = ::IsValidCodePage(kCodePageKorean) != FALSE;
    return cp == kCodePageKorean ? korean : true;
}

std::wstring decode(std::string_view s, UINT cp) {
    if (s.empty()) return {};
    const int len = ::MultiByteToWideChar(cp, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<std::size_t>(len), L'\0');
    ::MultiByteToWideChar(cp, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::string encode(std::wstring_view s, UINT cp) {
    if (s.empty()) return {};
    const int len = ::WideCharToMultiByte(cp, 0, s.data(), static_cast<int>(s.size()),
                                          nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<std::size_t>(len), '\0');
    ::WideCharToMultiByte(cp, 0, s.data(), static_cast<int>(s.size()),
                          out.data(), len, nullptr, nullptr);
    return out;
}

} // namespace

std::wstring from_grf_name(std::string_view name) {
    if (code_page_available(kCodePageKorean)) {
        std::wstring w = decode(name, kCodePageKorean);
        if (!w.empty()) return w;
    }
    std::wstring w = decode(name, CP_ACP);
    if (!w.empty()) return w;
    // Last resort: treat the bytes as Latin-1 so the entry is still addressable.
    return std::wstring(name.begin(), name.end());
}

std::string to_grf_name(std::wstring_view name) {
    if (code_page_available(kCodePageKorean)) {
        std::string s = encode(name, kCodePageKorean);
        if (!s.empty()) return s;
    }
    return encode(name, CP_ACP);
}

std::wstring from_utf8(std::string_view s) { return decode(s, CP_UTF8); }
std::string  to_utf8(std::wstring_view s)  { return encode(s, CP_UTF8); }

std::wstring format_size(unsigned long long bytes) {
    static constexpr std::array<const wchar_t*, 5> kUnits{L"bytes", L"KiB", L"MiB", L"GiB", L"TiB"};
    if (bytes < 1024ULL) {
        wchar_t buf[64];
        ::swprintf(buf, 64, L"%llu %s", bytes, kUnits[0]);
        return buf;
    }
    double v = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (v >= 1024.0 && unit + 1 < kUnits.size()) {
        v /= 1024.0;
        ++unit;
    }
    wchar_t buf[64];
    ::swprintf(buf, 64, v < 10.0 ? L"%.2f %s" : L"%.1f %s", v, kUnits[unit]);
    return buf;
}

std::wstring format_count(unsigned long long n) {
    std::wstring digits = std::to_wstring(n);
    std::wstring out;
    out.reserve(digits.size() + digits.size() / 3);
    const std::size_t lead = digits.size() % 3 ? digits.size() % 3 : 3;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i && (i - lead) % 3 == 0 && i >= lead) out.push_back(L',');
        out.push_back(digits[i]);
    }
    return out;
}

std::wstring to_lower(std::wstring_view s) {
    std::wstring out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](wchar_t c) {
        return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c - L'A' + L'a') : c;
    });
    return out;
}

std::wstring extension_of(std::wstring_view path) {
    const std::size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring_view::npos) return {};
    const std::size_t sep = path.find_last_of(L"\\/");
    if (sep != std::wstring_view::npos && dot < sep) return {};
    return to_lower(path.substr(dot + 1));
}

} // namespace util
