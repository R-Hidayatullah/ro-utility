// The preview notebook: a tab strip over three views of the selected entry.
//
//   View    the rendered result -- image, sprite animation, 3D model, or the
//           transport buttons for a sound
//   Parsed  the header block plus whatever the format reader made of the file
//   Hex     the raw bytes
//
// Only one child is visible at a time; `layout_preview` gives whichever it is
// the whole area under the tab strip.

#include "app_window.h"

#include <algorithm>
#include <cwchar>

#include "res/resource.h"
#include "util/audio.h"
#include "util/encoding.h"

namespace {

constexpr int  kTabStripH   = 24;
constexpr int  kButtonH     = 24;
constexpr int  kButtonW     = 72;
// Enough to skim; a full dump of a 60 MB entry would only stall the UI.
constexpr std::size_t kMaxHexBytes = 512u * 1024;

} // namespace

void AppWindow::create_preview_children()
{
    preview_tabs_ = ::CreateWindowExW(0, WC_TABCONTROLW, L"",
                                      WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TCS_FIXEDWIDTH,
                                      0, 0, 0, 0, hwnd_,
                                      reinterpret_cast<HMENU>(IDC_PREVIEW_TABS), instance_, nullptr);

    const wchar_t *labels[] = {L"View", L"Parsed", L"Hex"};
    for (int i = 0; i < 3; ++i)
    {
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = const_cast<LPWSTR>(labels[i]);
        ::SendMessageW(preview_tabs_, TCM_INSERTITEMW, i, reinterpret_cast<LPARAM>(&item));
    }

    preview_edit_ = ::CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                      WS_CHILD | WS_CLIPSIBLINGS | WS_VSCROLL | WS_HSCROLL |
                                          ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                                          ES_AUTOHSCROLL,
                                      0, 0, 0, 0, hwnd_,
                                      reinterpret_cast<HMENU>(IDC_PREVIEW_EDIT), instance_, nullptr);

    preview_play_ = ::CreateWindowExW(0, L"BUTTON", L"Play",
                                      WS_CHILD | WS_CLIPSIBLINGS | BS_PUSHBUTTON,
                                      0, 0, 0, 0, hwnd_,
                                      reinterpret_cast<HMENU>(IDC_PREVIEW_PLAY), instance_, nullptr);
    preview_stop_ = ::CreateWindowExW(0, L"BUTTON", L"Stop",
                                      WS_CHILD | WS_CLIPSIBLINGS | BS_PUSHBUTTON,
                                      0, 0, 0, 0, hwnd_,
                                      reinterpret_cast<HMENU>(IDC_PREVIEW_STOP), instance_, nullptr);

    ::SendMessageW(preview_tabs_, TCM_SETCURSEL, preview_tab_, 0);
}

void AppWindow::layout_preview(const RECT &area)
{
    if (!preview_tabs_)
        return;

    const int strip_h = scaled(kTabStripH);
    ::MoveWindow(preview_tabs_, area.left, area.top, area.right - area.left, strip_h, TRUE);

    RECT body = area;
    body.top += strip_h;
    const int w = std::max(0, static_cast<int>(body.right - body.left));
    const int h = std::max(0, static_cast<int>(body.bottom - body.top));

    ::MoveWindow(preview_, body.left, body.top, w, h, TRUE);
    ::MoveWindow(preview_edit_, body.left, body.top, w, h, TRUE);
    if (model_view_.handle())
        ::MoveWindow(model_view_.handle(), body.left, body.top, w, h, TRUE);

    // Transport buttons sit along the bottom of the View tab.
    const int pad = scaled(8);
    const int bw = scaled(kButtonW);
    const int bh = scaled(kButtonH);
    const int by = body.bottom - bh - pad;
    ::MoveWindow(preview_play_, body.left + pad, by, bw, bh, TRUE);
    ::MoveWindow(preview_stop_, body.left + pad * 2 + bw, by, bw, bh, TRUE);

    refresh_preview_tab();
}

// Shows exactly the children the active tab needs.
void AppWindow::refresh_preview_tab()
{
    if (!preview_tabs_)
        return;

    const bool pane_on = preview_visible_;
    const bool view_tab = pane_on && preview_tab_ == TAB_VIEW;
    const bool text_tab = pane_on && preview_tab_ != TAB_VIEW;
    const bool audio = view_tab && !audio_data_.empty();

    ::ShowWindow(preview_tabs_, pane_on ? SW_SHOW : SW_HIDE);
    ::ShowWindow(preview_edit_, text_tab ? SW_SHOW : SW_HIDE);
    ::ShowWindow(preview_play_, audio ? SW_SHOW : SW_HIDE);
    ::ShowWindow(preview_stop_, audio ? SW_SHOW : SW_HIDE);

    // The 3D view and the painted surface share the View tab; the model takes
    // over whenever one is loaded.
    const bool model = view_tab && model_shown_;
    ::ShowWindow(preview_, (view_tab && !model) ? SW_SHOW : SW_HIDE);
    if (model_view_.handle())
        ::ShowWindow(model_view_.handle(), model ? SW_SHOW : SW_HIDE);
}

void AppWindow::select_preview_tab(int tab)
{
    preview_tab_ = std::clamp(tab, 0, 2);
    ::SendMessageW(preview_tabs_, TCM_SETCURSEL, preview_tab_, 0);

    if (preview_tab_ == TAB_HEX && preview_hex_.empty())
        build_hex_dump();

    if (preview_tab_ != TAB_VIEW)
    {
        const std::wstring &body = (preview_tab_ == TAB_HEX) ? preview_hex_ : preview_parsed_;
        std::wstring text = preview_info_;
        if (!text.empty() && text.back() != L'\n')
            text += L"\r\n";
        // EDIT controls need CRLF; everything upstream produces bare newlines.
        std::wstring joined = text + body;
        std::wstring crlf;
        crlf.reserve(joined.size() + joined.size() / 8);
        for (wchar_t c : joined)
        {
            if (c == L'\n')
                crlf += L"\r\n";
            else if (c != L'\r')
                crlf += c;
        }
        ::SetWindowTextW(preview_edit_, crlf.c_str());
        ::SendMessageW(preview_edit_, EM_SETSEL, 0, 0);
    }

    refresh_preview_tab();
    if (preview_tab_ == TAB_VIEW)
        ::InvalidateRect(preview_, nullptr, TRUE);
}

void AppWindow::build_hex_dump()
{
    if (preview_raw_.empty())
    {
        preview_hex_ = L"(no bytes to show)";
        return;
    }

    const std::size_t take = std::min(preview_raw_.size(), kMaxHexBytes);
    std::wstring hex;
    hex.reserve(take / 16 * 78 + 64);

    wchar_t line[128];
    for (std::size_t off = 0; off < take; off += 16)
    {
        ::swprintf(line, 128, L"%08X  ", static_cast<unsigned>(off));
        hex += line;
        std::wstring ascii;
        for (std::size_t k = 0; k < 16; ++k)
        {
            if (off + k < take)
            {
                ::swprintf(line, 128, L"%02X ", preview_raw_[off + k]);
                hex += line;
                const std::uint8_t c = preview_raw_[off + k];
                ascii += (c >= 0x20 && c < 0x7F) ? static_cast<wchar_t>(c) : L'.';
            }
            else
            {
                hex += L"   ";
            }
            if (k == 7)
                hex += L' ';
        }
        hex += L' ';
        hex += ascii;
        hex += L'\n';
    }
    if (take < preview_raw_.size())
        hex += L"\n... " + util::format_count(preview_raw_.size() - take) + L" more bytes\n";
    preview_hex_ = hex;
}

// Keeps a bounded copy of the entry so the Hex tab can be built on demand.
void AppWindow::keep_raw_for_hex(const std::vector<std::uint8_t> &data)
{
    const std::size_t take = std::min(data.size(), kMaxHexBytes);
    preview_raw_.assign(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(take));
    preview_hex_.clear();
}

// Opens the tab that actually has something on it: the rendered view when one
// was produced, the parsed fields when the reader understood the file, and the
// raw bytes as the fallback that always works.
void AppWindow::finish_preview()
{
    const int tab = preview_has_view_        ? TAB_VIEW
                    : !preview_parsed_.empty() ? TAB_PARSED
                                               : TAB_HEX;
    select_preview_tab(tab);
    ::InvalidateRect(preview_, nullptr, TRUE);
}

void AppWindow::on_preview_command(int id)
{
    switch (id)
    {
    case IDC_PREVIEW_PLAY:
        play_preview_audio();
        break;
    case IDC_PREVIEW_STOP:
        util::stop_audio();
        break;
    default:
        break;
    }
}
