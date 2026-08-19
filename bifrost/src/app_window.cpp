#include "app_window.h"

#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>

static UINT GetWindowDPI(HWND hwnd)
{
    HDC dc = GetDC(hwnd);
    if (!dc)
        return 96;

    UINT dpi = static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSX));
    ReleaseDC(hwnd, dc);

    return dpi ? dpi : 96;
}

// Sent on per-monitor DPI changes; only declared when building against the
// Windows 8.1+ headers.
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>

#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"

#include "model/rsm.h"
#include "res/resource.h"
#include "util/audio.h"
#include "util/encoding.h"

namespace
{

    constexpr wchar_t kMainClass[] = L"BifrostMainWindow";
    constexpr wchar_t kPreviewClass[] = L"BifrostPreview";
    constexpr wchar_t kAppTitle[] = L"Bifrost";

    constexpr int kSplitterWidth = 6;
    constexpr int kFilterBarH = 30;

    enum Column
    {
        COL_NAME = 0,
        COL_FOLDER,
        COL_SIZE,
        COL_PACKED,
        COL_RATIO,
        COL_FLAGS,
        COL_OFFSET,
        COL_COUNT
    };

    const wchar_t *const kColumnTitles[COL_COUNT] = {
        L"Name", L"Folder", L"Size", L"Packed", L"Ratio", L"Flags", L"Offset"};
    const int kColumnWidths[COL_COUNT] = {240, 220, 100, 100, 62, 120, 120};

    // Extensions stb_image can decode. Ragnarok textures are overwhelmingly BMP.
    bool is_image_extension(const std::wstring &ext)
    {
        static const wchar_t *kImages[] = {L"bmp", L"png", L"jpg", L"jpeg", L"tga", L"gif", L"psd", L"pnm"};
        for (const wchar_t *e : kImages)
            if (ext == e)
                return true;
        return false;
    }

    bool is_text_extension(const std::wstring &ext)
    {
        static const wchar_t *kText[] = {L"txt", L"xml", L"lua", L"lub", L"json", L"ini", L"log", L"csv", L"h", L"c"};
        for (const wchar_t *e : kText)
            if (ext == e)
                return true;
        return false;
    }

    std::wstring flags_to_text(std::uint8_t f)
    {
        if (f == 0)
            return L"-";
        std::wstring s;
        auto add = [&s](const wchar_t *t)
        {
            if (!s.empty())
                s += L'|';
            s += t;
        };
        if (f & grf::kFlagCompressed)
            add(L"ZLIB");
        if (f & grf::kFlagDesMixed)
            add(L"DES-MIX");
        if (f & grf::kFlagDesHeader)
            add(L"DES-HDR");
        if (f & grf::kFlagGPakEx)
            add(L"GPAKEX");
        const std::uint8_t known = grf::kFlagCompressed | grf::kFlagDesMixed |
                                   grf::kFlagDesHeader | grf::kFlagGPakEx;
        if (f & ~known)
        {
            wchar_t buf[16];
            ::swprintf(buf, 16, L"0x%02X", static_cast<unsigned>(f & ~known));
            add(buf);
        }
        return s;
    }

    std::wstring split_dir(const std::wstring &full)
    {
        const std::size_t p = full.find_last_of(L'\\');
        return p == std::wstring::npos ? std::wstring() : full.substr(0, p);
    }

    std::wstring split_leaf(const std::wstring &full)
    {
        const std::size_t p = full.find_last_of(L'\\');
        return p == std::wstring::npos ? full : full.substr(p + 1);
    }

    // Create every directory along `path`, which must be absolute.
    bool ensure_directory(const std::wstring &path)
    {
        if (path.empty())
            return false;
        const DWORD attr = ::GetFileAttributesW(path.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES)
            return (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;

        const std::size_t sep = path.find_last_of(L"\\/");
        if (sep != std::wstring::npos && sep > 2)
        {
            if (!ensure_directory(path.substr(0, sep)))
                return false;
        }
        return ::CreateDirectoryW(path.c_str(), nullptr) || ::GetLastError() == ERROR_ALREADY_EXISTS;
    }

    bool write_whole_file(const std::wstring &path, const std::vector<std::uint8_t> &data)
    {
        HANDLE h = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return false;
        bool ok = true;
        std::size_t written = 0;
        while (written < data.size())
        {
            const DWORD chunk = static_cast<DWORD>(
                std::min<std::size_t>(data.size() - written, 0x08000000u));
            DWORD got = 0;
            if (!::WriteFile(h, data.data() + written, chunk, &got, nullptr) || got == 0)
            {
                ok = false;
                break;
            }
            written += got;
        }
        ::CloseHandle(h);
        return ok;
    }

    std::wstring pick_folder(HWND owner, const wchar_t *title)
    {
        wchar_t buffer[MAX_PATH] = {};
        BROWSEINFOW bi{};
        bi.hwndOwner = owner;
        bi.pszDisplayName = buffer;
        bi.lpszTitle = title;
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;

        LPITEMIDLIST idl = ::SHBrowseForFolderW(&bi);
        if (!idl)
            return {};

        wchar_t path[MAX_PATH] = {};
        const bool ok = ::SHGetPathFromIDListW(idl, path) != FALSE;
        ::CoTaskMemFree(idl);
        return ok ? std::wstring(path) : std::wstring();
    }

    // Keeps the window responsive during long extraction loops.
    bool pump_messages_and_check_cancel()
    {
        MSG msg;
        while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        return (::GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
    }

} // namespace

// ---------------------------------------------------------------------------
// Registration and creation
// ---------------------------------------------------------------------------

bool AppWindow::register_classes(HINSTANCE instance)
{
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &AppWindow::wnd_proc;
    wc.hInstance = instance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kMainClass;
    wc.lpszMenuName = MAKEINTRESOURCEW(IDR_MAINMENU);
    wc.hIcon = ::LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = ::LoadIconW(nullptr, IDI_APPLICATION);
    if (!::RegisterClassExW(&wc))
        return false;

    WNDCLASSEXW pc{};
    pc.cbSize = sizeof pc;
    pc.style = CS_HREDRAW | CS_VREDRAW;
    pc.lpfnWndProc = &AppWindow::preview_proc;
    pc.hInstance = instance;
    pc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    pc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    pc.lpszClassName = kPreviewClass;
    if (!::RegisterClassExW(&pc))
        return false;

    return render::ModelView::register_class(instance);
}

bool AppWindow::create(HINSTANCE instance, int show_cmd)
{
    instance_ = instance;
    accel_ = ::LoadAcceleratorsW(instance, MAKEINTRESOURCEW(IDR_ACCEL));

    hwnd_ = ::CreateWindowExW(
        WS_EX_ACCEPTFILES, kMainClass, kAppTitle, WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1180, 760,
        nullptr, nullptr, instance, this);
    if (!hwnd_)
        return false;

    ::ShowWindow(hwnd_, show_cmd);
    ::UpdateWindow(hwnd_);
    return true;
}

LRESULT CALLBACK AppWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    AppWindow *self = reinterpret_cast<AppWindow *>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE)
    {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        self = static_cast<AppWindow *>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self)
        return ::DefWindowProcW(hwnd, msg, wp, lp);
    return self->handle_message(msg, wp, lp);
}

LRESULT CALLBACK AppWindow::preview_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto *self = reinterpret_cast<AppWindow *>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg)
    {
    case WM_NCCREATE:
    {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                            reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        break;
    }
    case WM_ERASEBKGND:
        return 1; // painted fully in WM_PAINT
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = ::BeginPaint(hwnd, &ps);
        RECT rc;
        ::GetClientRect(hwnd, &rc);
        if (self)
            self->paint_preview(dc, rc);
        ::EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (self && wp == AppWindow::kSpriteTimerId)
        {
            self->advance_sprite_frame();
            self->play_motion_sound();
        }
        return 0;
    case WM_LBUTTONDOWN:
        // One click covers both media kinds: play/pause a sprite, replay a clip.
        if (self)
        {
            self->toggle_sprite_playback();
            self->play_preview_audio();
        }
        return 0;
    case WM_RBUTTONDOWN:
        if (self)
            self->next_sprite_action(1);
        return 0;
    case WM_MBUTTONDOWN:
        if (self)
            self->next_sprite_action(-1);
        return 0;
    default:
        break;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Message handling
// ---------------------------------------------------------------------------

LRESULT AppWindow::handle_message(UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
        on_create();
        return 0;

    case WM_SIZE:
        ::SendMessageW(status_, WM_SIZE, 0, 0);
        layout();
        return 0;

    case WM_GETMINMAXINFO:
    {
        auto *mmi = reinterpret_cast<MINMAXINFO *>(lp);
        mmi->ptMinTrackSize.x = 720;
        mmi->ptMinTrackSize.y = 420;
        return 0;
    }

    case WM_DPICHANGED:
    {
        dpi_ = LOWORD(wp);
        const RECT *target = reinterpret_cast<const RECT *>(lp);
        ::SetWindowPos(hwnd_, nullptr, target->left, target->top,
                       target->right - target->left, target->bottom - target->top,
                       SWP_NOZORDER | SWP_NOACTIVATE);
        layout();
        return 0;
    }

    case WM_SETFOCUS:
        if (list_)
            ::SetFocus(list_);
        return 0;

    case WM_DROPFILES:
    {
        auto drop = reinterpret_cast<HDROP>(wp);
        wchar_t path[MAX_PATH] = {};
        if (::DragQueryFileW(drop, 0, path, MAX_PATH))
            open_archive(path);
        ::DragFinish(drop);
        return 0;
    }

    case WM_LBUTTONDOWN:
    {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (begin_splitter_drag(pt))
            return 0;
        break;
    }
    case WM_MOUSEMOVE:
        if (dragging_)
        {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            update_splitter_drag(pt);
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (dragging_)
        {
            dragging_ = 0;
            ::ReleaseCapture();
            return 0;
        }
        break;

    case WM_SETCURSOR:
    {
        if (reinterpret_cast<HWND>(wp) == hwnd_)
        {
            POINT pt;
            ::GetCursorPos(&pt);
            ::ScreenToClient(hwnd_, &pt);
            RECT rc;
            ::GetClientRect(hwnd_, &rc);
            const int tree_edge = tree_width_;
            const int prev_edge = rc.right - preview_width_ - kSplitterWidth;
            if ((pt.x >= tree_edge && pt.x < tree_edge + kSplitterWidth) ||
                (preview_visible_ && pt.x >= prev_edge && pt.x < prev_edge + kSplitterWidth))
            {
                ::SetCursor(::LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
        }
        break;
    }

    case WM_COMMAND:
    {
        const int id = LOWORD(wp);
        // The filter is applied on Enter rather than on every keystroke: it
        // rescans the whole archive, which is far too much work to redo per
        // character on a 300k-entry table. The message loop runs each message
        // through IsDialogMessageW, which turns Enter in an edit control into
        // WM_COMMAND/IDOK, so that is where the keypress arrives.
        if (id == IDOK && ::GetFocus() == filter_)
        {
            wchar_t buf[256] = {};
            ::GetWindowTextW(filter_, buf, 256);
            std::wstring text = util::to_lower(buf);
            if (text != filter_text_)
            {
                filter_text_ = std::move(text);
                refresh_view();
            }
            return 0;
        }
        if (id == IDC_PREVIEW_PLAY || id == IDC_PREVIEW_STOP)
        {
            on_preview_command(id);
            return 0;
        }
        switch (id)
        {
        case IDM_FILE_OPEN:
            prompt_open();
            return 0;
        case IDM_FILE_CLOSE:
            close_archive();
            return 0;
        case IDM_FILE_EXIT:
            ::DestroyWindow(hwnd_);
            return 0;
        case IDM_EXTRACT_SEL:
            extract_selected();
            return 0;
        case IDM_EXTRACT_DIR:
            extract_current_folder();
            return 0;
        case IDM_EXTRACT_ALL:
            extract_all();
            return 0;
        case IDM_EDIT_COPYNAME:
            copy_selected_paths();
            return 0;
        case IDM_EDIT_SELECTALL:
            select_all();
            return 0;
        case IDM_EDIT_FOCUSFIND:
            ::SetFocus(filter_);
            return 0;
        case IDM_VIEW_PREVIEW:
            toggle_preview();
            return 0;
        case IDM_VIEW_RECURSIVE:
            toggle_recursive();
            return 0;
        case IDM_VIEW_SPRSOUND:
            // Off by default: motion sounds fire while an animation loops, and
            // clicking through a sprite folder should stay quiet.
            sprite_sound_ = !sprite_sound_;
            ::CheckMenuItem(menu_, IDM_VIEW_SPRSOUND,
                            MF_BYCOMMAND | (sprite_sound_ ? MF_CHECKED : MF_UNCHECKED));
            if (!sprite_sound_)
                util::stop_audio();
            return 0;
        case IDM_HELP_ABOUT:
            show_about();
            return 0;
        default:
            break;
        }
        break;
    }

    case WM_NOTIFY:
    {
        auto *nh = reinterpret_cast<NMHDR *>(lp);
        if (nh->hwndFrom == preview_tabs_ && nh->code == TCN_SELCHANGE)
        {
            select_preview_tab(
                static_cast<int>(::SendMessageW(preview_tabs_, TCM_GETCURSEL, 0, 0)));
            return 0;
        }
        if (nh->hwndFrom == tree_ && nh->code == TVN_SELCHANGEDW)
        {
            auto *tv = reinterpret_cast<NMTREEVIEWW *>(lp);
            current_dir_ = static_cast<int>(tv->itemNew.lParam);
            refresh_view();
            return 0;
        }
        if (nh->hwndFrom == list_)
        {
            switch (nh->code)
            {
            case LVN_GETDISPINFOW:
            {
                auto *di = reinterpret_cast<NMLVDISPINFOW *>(lp);
                if (di->item.mask & LVIF_TEXT)
                {
                    const grf::Entry *e = entry_at_view(di->item.iItem);
                    static std::wstring scratch;
                    scratch = e ? column_text(*e, di->item.iSubItem) : std::wstring();
                    di->item.pszText = const_cast<LPWSTR>(scratch.c_str());
                }
                return 0;
            }
            case LVN_ITEMCHANGED:
                on_selection_changed();
                return 0;
            case LVN_COLUMNCLICK:
            {
                auto *lv = reinterpret_cast<NMLISTVIEW *>(lp);
                sort_view(lv->iSubItem);
                return 0;
            }
            case NM_DBLCLK:
                extract_selected();
                return 0;
            default:
                break;
            }
        }
        break;
    }

    case WM_DESTROY:
        clear_preview();
        if (font_)
            ::DeleteObject(font_);
        if (mono_font_)
            ::DeleteObject(mono_font_);
        ::PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return ::DefWindowProcW(hwnd_, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------

void AppWindow::on_create()
{
    // dpi_ = static_cast<int>(::GetDpiForWindow(hwnd_));
    dpi_ = static_cast<int>(GetWindowDPI(hwnd_));
    if (dpi_ <= 0)
        dpi_ = 96;
    tree_width_ = scaled(260);
    preview_width_ = scaled(320);

    menu_ = ::GetMenu(hwnd_);

    INITCOMMONCONTROLSEX icc{sizeof(INITCOMMONCONTROLSEX),
                             ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES};
    ::InitCommonControlsEx(&icc);

    // NONCLIENTMETRICSW ncm{};
    // ncm.cbSize = sizeof ncm;
    // if (::SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0,
    //                                  static_cast<UINT>(dpi_)))
    // {
    //     font_ = ::CreateFontIndirectW(&ncm.lfMessageFont);
    // }

    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);

    if (::SystemParametersInfoW(
            SPI_GETNONCLIENTMETRICS,
            sizeof(ncm),
            &ncm,
            0))
    {
        font_ = ::CreateFontIndirectW(&ncm.lfMessageFont);
    }
    mono_font_ = ::CreateFontW(-scaled(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

    filter_label_ = ::CreateWindowExW(0, L"STATIC", L"Filter:",
                                      WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE,
                                      0, 0, 0, 0, hwnd_,
                                      reinterpret_cast<HMENU>(IDC_FILTER_LABEL), instance_, nullptr);

    filter_ = ::CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                0, 0, 0, 0, hwnd_,
                                reinterpret_cast<HMENU>(IDC_FILTER), instance_, nullptr);
    ::SendMessageW(filter_, EM_SETCUEBANNER, TRUE,
                   reinterpret_cast<LPARAM>(
                       L"substring of the path, e.g. \"prontera\" or \".spr\" -- press Enter"));

    tree_ = ::CreateWindowExW(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"",
                              WS_CHILD | WS_VISIBLE | TVS_HASBUTTONS | TVS_HASLINES |
                                  TVS_LINESATROOT | TVS_SHOWSELALWAYS,
                              0, 0, 0, 0, hwnd_,
                              reinterpret_cast<HMENU>(IDC_TREE), instance_, nullptr);

    list_ = ::CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                              WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_OWNERDATA |
                                  LVS_SHOWSELALWAYS,
                              0, 0, 0, 0, hwnd_,
                              reinterpret_cast<HMENU>(IDC_LIST), instance_, nullptr);
    ::SendMessageW(list_, LVM_SETEXTENDEDLISTVIEWSTYLE,
                   LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP,
                   LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);

    for (int i = 0; i < COL_COUNT; ++i)
    {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM | LVCF_FMT;
        col.pszText = const_cast<LPWSTR>(kColumnTitles[i]);
        col.cx = scaled(kColumnWidths[i]);
        col.iSubItem = i;
        col.fmt = (i == COL_SIZE || i == COL_PACKED || i == COL_RATIO) ? LVCFMT_RIGHT : LVCFMT_LEFT;
        ::SendMessageW(list_, LVM_INSERTCOLUMNW, i, reinterpret_cast<LPARAM>(&col));
    }

    preview_ = ::CreateWindowExW(WS_EX_CLIENTEDGE, kPreviewClass, L"",
                                 WS_CHILD | WS_VISIBLE,
                                 0, 0, 0, 0, hwnd_,
                                 reinterpret_cast<HMENU>(IDC_PREVIEW), instance_, this);

    model_view_.create(instance_, hwnd_);
    create_preview_children();

    status_ = ::CreateWindowExW(0, STATUSCLASSNAMEW, L"",
                                WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                                0, 0, 0, 0, hwnd_,
                                reinterpret_cast<HMENU>(IDC_STATUS), instance_, nullptr);
    int parts[4] = {scaled(300), scaled(520), scaled(760), -1};
    ::SendMessageW(status_, SB_SETPARTS, 4, reinterpret_cast<LPARAM>(parts));

    apply_font_to_children();
    ::CheckMenuItem(menu_, IDM_VIEW_PREVIEW, MF_BYCOMMAND | MF_CHECKED);
    set_status(0, L"Ready — File > Open GRF, or drop a .grf onto the window");
    layout();
}

void AppWindow::apply_font_to_children()
{
    if (!font_)
        return;
    for (HWND h : {tree_, list_, status_, filter_, filter_label_, preview_tabs_,
                   preview_play_, preview_stop_})
        if (h)
            ::SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    if (preview_edit_)
        ::SendMessageW(preview_edit_, WM_SETFONT,
                       reinterpret_cast<WPARAM>(mono_font_ ? mono_font_ : font_), TRUE);
}

void AppWindow::layout()
{
    if (!hwnd_ || !status_)
        return;

    RECT rc;
    ::GetClientRect(hwnd_, &rc);
    const int client_w = static_cast<int>(rc.right);
    const int client_h = static_cast<int>(rc.bottom);

    RECT sb;
    ::GetWindowRect(status_, &sb);
    const int status_h = static_cast<int>(sb.bottom - sb.top);

    const int bar_h = scaled(kFilterBarH);
    const int pad = scaled(6);
    const int label_w = scaled(44);

    ::MoveWindow(filter_label_, pad, pad, label_w, bar_h - pad, TRUE);
    ::MoveWindow(filter_, pad + label_w, pad / 2, client_w - label_w - pad * 3, bar_h - pad, TRUE);

    const int top = bar_h + pad / 2;
    const int bottom = client_h - status_h;
    const int height = bottom - top;
    if (height <= 0)
        return;

    const int min_pane = scaled(120);
    tree_width_ = std::clamp(tree_width_, min_pane, std::max(min_pane, client_w - min_pane * 2));

    const int prev_w = preview_visible_ ? preview_width_ : 0;
    const int list_x = tree_width_ + kSplitterWidth;
    int list_w = client_w - list_x - (prev_w ? prev_w + kSplitterWidth : 0);
    if (list_w < min_pane)
        list_w = min_pane;

    ::MoveWindow(tree_, 0, top, tree_width_, height, TRUE);
    ::MoveWindow(list_, list_x, top, list_w, height, TRUE);

    if (preview_visible_)
    {
        const int px = list_x + list_w + kSplitterWidth;
        const RECT area{px, top, static_cast<LONG>(client_w), static_cast<LONG>(bottom)};
        layout_preview(area);
    }
    else
    {
        ::ShowWindow(preview_, SW_HIDE);
        if (model_view_.handle())
            ::ShowWindow(model_view_.handle(), SW_HIDE);
        refresh_preview_tab();
    }
}

bool AppWindow::begin_splitter_drag(POINT pt)
{
    RECT rc;
    ::GetClientRect(hwnd_, &rc);
    const int tree_edge = tree_width_;
    const int prev_edge = static_cast<int>(rc.right) - preview_width_ - kSplitterWidth;

    if (pt.x >= tree_edge && pt.x < tree_edge + kSplitterWidth)
    {
        dragging_ = 1;
        drag_origin_ = pt.x;
        drag_start_size_ = tree_width_;
    }
    else if (preview_visible_ && pt.x >= prev_edge && pt.x < prev_edge + kSplitterWidth)
    {
        dragging_ = 2;
        drag_origin_ = pt.x;
        drag_start_size_ = preview_width_;
    }
    else
    {
        return false;
    }
    ::SetCapture(hwnd_);
    return true;
}

void AppWindow::update_splitter_drag(POINT pt)
{
    const int delta = pt.x - drag_origin_;
    if (dragging_ == 1)
        tree_width_ = drag_start_size_ + delta;
    else if (dragging_ == 2)
        preview_width_ = drag_start_size_ - delta;

    const int min_pane = scaled(120);
    RECT rc;
    ::GetClientRect(hwnd_, &rc);
    const int half = static_cast<int>(rc.right) / 2;
    tree_width_ = std::clamp(tree_width_, min_pane, std::max(min_pane, half));
    preview_width_ = std::clamp(preview_width_, min_pane, std::max(min_pane, half));
    layout();
}

// ---------------------------------------------------------------------------
// Archive lifecycle
// ---------------------------------------------------------------------------

void AppWindow::open_path(const std::wstring &path)
{
    open_archive(path);
}

void AppWindow::prompt_open()
{
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"GRF archives (*.grf;*.gpf)\0*.grf;*.gpf\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Open a Ragnarok GRF archive";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (::GetOpenFileNameW(&ofn))
        open_archive(file);
}

void AppWindow::open_archive(const std::wstring &path)
{
    HCURSOR prev = ::SetCursor(::LoadCursorW(nullptr, IDC_WAIT));
    set_status(0, L"Reading file table...");
    ::UpdateWindow(status_);

    close_archive();

    std::wstring error;
    if (!archive_.open(path, error))
    {
        ::SetCursor(prev);
        ::MessageBoxW(hwnd_, error.c_str(), L"Cannot open archive", MB_ICONERROR | MB_OK);
        set_status(0, L"Ready");
        return;
    }

    build_tree();

    // Select the root so the list is populated immediately.
    if (!dirs_.empty() && dirs_[0].item)
    {
        ::SendMessageW(tree_, TVM_SELECTITEM, TVGN_CARET,
                       reinterpret_cast<LPARAM>(dirs_[0].item));
        ::SendMessageW(tree_, TVM_EXPAND, TVE_EXPAND,
                       reinterpret_cast<LPARAM>(dirs_[0].item));
    }
    current_dir_ = 0;
    refresh_view();

    std::wstring title = std::wstring(kAppTitle) + L" — " + split_leaf(path);
    ::SetWindowTextW(hwnd_, title.c_str());

    wchar_t buf[160];
    ::swprintf(buf, 160, L"GRF 0x%03X  (%s%s)", archive_.version(),
               grf::Archive::format_name(archive_.table_format()),
               archive_.is_64bit() ? L", 64-bit offsets" : L"");
    set_status(1, buf);
    set_status(2, L"Archive: " + util::format_size(archive_.archive_size()));
    update_status_counts();

    ::SetCursor(prev);
}

void AppWindow::close_archive()
{
    ::SendMessageW(tree_, TVM_DELETEITEM, 0, reinterpret_cast<LPARAM>(TVI_ROOT));
    ::SendMessageW(list_, LVM_SETITEMCOUNT, 0, 0);
    archive_.close();
    dirs_.clear();
    dir_lookup_.clear();
    view_.clear();
    current_dir_ = -1;
    clear_preview();
    ::InvalidateRect(preview_, nullptr, TRUE);
    ::SetWindowTextW(hwnd_, kAppTitle);
    for (int i = 0; i < 4; ++i)
        set_status(i, L"");
    set_status(0, L"Ready");
}

void AppWindow::build_tree()
{
    dirs_.clear();
    dir_lookup_.clear();

    DirNode root;
    root.name = L"(archive root)";
    dirs_.push_back(std::move(root));
    dir_lookup_[L""] = 0;

    const auto &entries = archive_.entries();
    for (std::uint32_t i = 0; i < entries.size(); ++i)
    {
        const grf::Entry &e = entries[i];
        if (!e.is_file())
            continue;

        const std::wstring dir = split_dir(e.display_name);

        // Walk the path, creating nodes as needed.
        int node = 0;
        if (!dir.empty())
        {
            const std::wstring key = util::to_lower(dir);
            auto it = dir_lookup_.find(key);
            if (it != dir_lookup_.end())
            {
                node = it->second;
            }
            else
            {
                std::size_t start = 0;
                std::wstring accum;
                while (start <= dir.size())
                {
                    const std::size_t sep = dir.find(L'\\', start);
                    const std::wstring part =
                        dir.substr(start, sep == std::wstring::npos ? std::wstring::npos : sep - start);
                    if (!part.empty())
                    {
                        if (!accum.empty())
                            accum += L'\\';
                        accum += part;
                        const std::wstring akey = util::to_lower(accum);
                        auto found = dir_lookup_.find(akey);
                        if (found != dir_lookup_.end())
                        {
                            node = found->second;
                        }
                        else
                        {
                            DirNode child;
                            child.name = part;
                            child.full_path = accum;
                            child.parent = node;
                            dirs_.push_back(std::move(child));
                            const int idx = static_cast<int>(dirs_.size()) - 1;
                            dirs_[node].children.push_back(idx);
                            dir_lookup_[akey] = idx;
                            node = idx;
                        }
                    }
                    if (sep == std::wstring::npos)
                        break;
                    start = sep + 1;
                }
            }
        }
        dirs_[node].files.push_back(i);
    }

    // Alphabetical child order, so the tree reads predictably.
    for (DirNode &d : dirs_)
    {
        std::sort(d.children.begin(), d.children.end(), [this](int a, int b)
                  { return ::CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE,
                                            dirs_[a].name.c_str(), -1,
                                            dirs_[b].name.c_str(), -1) == CSTR_LESS_THAN; });
    }

    ::SendMessageW(tree_, WM_SETREDRAW, FALSE, 0);
    ::SendMessageW(tree_, TVM_DELETEITEM, 0, reinterpret_cast<LPARAM>(TVI_ROOT));
    populate_tree_recursive(0, TVI_ROOT);
    ::SendMessageW(tree_, WM_SETREDRAW, TRUE, 0);
}

void AppWindow::populate_tree_recursive(int node, HTREEITEM parent)
{
    TVINSERTSTRUCTW tvi{};
    tvi.hParent = parent;
    tvi.hInsertAfter = TVI_LAST;
    tvi.item.mask = TVIF_TEXT | TVIF_PARAM;
    tvi.item.pszText = const_cast<LPWSTR>(dirs_[node].name.c_str());
    tvi.item.lParam = node;

    HTREEITEM item = reinterpret_cast<HTREEITEM>(
        ::SendMessageW(tree_, TVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&tvi)));
    dirs_[node].item = item;

    for (int child : dirs_[node].children)
        populate_tree_recursive(child, item);
}

// ---------------------------------------------------------------------------
// List view
// ---------------------------------------------------------------------------

void AppWindow::collect_files(int node, bool recursive, std::vector<std::uint32_t> &out) const
{
    if (node < 0 || node >= static_cast<int>(dirs_.size()))
        return;
    const DirNode &d = dirs_[node];
    out.insert(out.end(), d.files.begin(), d.files.end());
    if (recursive)
        for (int c : d.children)
            collect_files(c, true, out);
}

void AppWindow::apply_filter(std::vector<std::uint32_t> &indices) const
{
    if (filter_text_.empty())
        return;
    const auto &entries = archive_.entries();
    std::vector<std::uint32_t> kept;
    kept.reserve(indices.size() / 4 + 8);
    for (std::uint32_t i : indices)
    {
        if (util::to_lower(entries[i].display_name).find(filter_text_) != std::wstring::npos)
            kept.push_back(i);
    }
    indices.swap(kept);
}

void AppWindow::refresh_view()
{
    view_.clear();
    if (archive_.is_open())
    {
        if (!filter_text_.empty())
        {
            // A filter searches the whole archive, not just the selected folder.
            const auto &entries = archive_.entries();
            view_.reserve(1024);
            for (std::uint32_t i = 0; i < entries.size(); ++i)
                if (entries[i].is_file())
                    view_.push_back(i);
        }
        else
        {
            collect_files(current_dir_, recursive_, view_);
        }
        apply_filter(view_);
    }

    ::SendMessageW(list_, LVM_SETITEMCOUNT, static_cast<WPARAM>(view_.size()),
                   LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    sort_view(sort_column_);
    ::InvalidateRect(list_, nullptr, TRUE);
    update_status_counts();
    on_selection_changed();
}

void AppWindow::sort_view(int column)
{
    if (column < 0 || column >= COL_COUNT)
        return;
    if (column == sort_column_)
    {
        sort_ascending_ = !sort_ascending_;
    }
    else
    {
        sort_column_ = column;
        sort_ascending_ = true;
    }

    const auto &entries = archive_.entries();
    const bool asc = sort_ascending_;
    std::sort(view_.begin(), view_.end(), [&](std::uint32_t a, std::uint32_t b)
              {
        const grf::Entry& x = entries[a];
        const grf::Entry& y = entries[b];
        int cmp = 0;
        switch (column) {
            case COL_SIZE:
                cmp = (x.size_real < y.size_real) ? -1 : (x.size_real > y.size_real);
                break;
            case COL_PACKED:
                cmp = (x.size_compressed < y.size_compressed) ? -1 : (x.size_compressed > y.size_compressed);
                break;
            case COL_RATIO: {
                const double rx = x.size_real ? double(x.size_compressed) / double(x.size_real) : 0.0;
                const double ry = y.size_real ? double(y.size_compressed) / double(y.size_real) : 0.0;
                cmp = (rx < ry) ? -1 : (rx > ry);
                break;
            }
            case COL_FLAGS:
                cmp = (x.flags < y.flags) ? -1 : (x.flags > y.flags);
                break;
            case COL_OFFSET:
                cmp = (x.offset < y.offset) ? -1 : (x.offset > y.offset);
                break;
            case COL_FOLDER: {
                const std::wstring dx = split_dir(x.display_name);
                const std::wstring dy = split_dir(y.display_name);
                cmp = ::CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE,
                                       dx.c_str(), -1, dy.c_str(), -1) - CSTR_EQUAL;
                break;
            }
            case COL_NAME:
            default:
                cmp = ::CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE,
                                       x.display_name.c_str(), -1,
                                       y.display_name.c_str(), -1) - CSTR_EQUAL;
                break;
        }
        if (cmp == 0) return a < b;
        return asc ? cmp < 0 : cmp > 0; });
    ::InvalidateRect(list_, nullptr, FALSE);
}

const grf::Entry *AppWindow::entry_at_view(int index) const
{
    if (index < 0 || index >= static_cast<int>(view_.size()))
        return nullptr;
    const auto &entries = archive_.entries();
    const std::uint32_t i = view_[static_cast<std::size_t>(index)];
    return i < entries.size() ? &entries[i] : nullptr;
}

std::wstring AppWindow::column_text(const grf::Entry &e, int column) const
{
    switch (column)
    {
    case COL_NAME:
        return split_leaf(e.display_name);
    case COL_FOLDER:
        return split_dir(e.display_name);
    case COL_SIZE:
        return util::format_count(e.size_real);
    case COL_PACKED:
        return util::format_count(e.size_compressed);
    case COL_RATIO:
    {
        if (!e.size_real)
            return L"-";
        wchar_t buf[32];
        ::swprintf(buf, 32, L"%.0f%%",
                   100.0 * double(e.size_compressed) / double(e.size_real));
        return buf;
    }
    case COL_FLAGS:
        return flags_to_text(e.flags);
    case COL_OFFSET:
    {
        wchar_t buf[32];
        ::swprintf(buf, 32, L"0x%llX", static_cast<unsigned long long>(e.offset));
        return buf;
    }
    default:
        return {};
    }
}

// ---------------------------------------------------------------------------
// Selection and preview
// ---------------------------------------------------------------------------

std::vector<std::uint32_t> AppWindow::selected_indices() const
{
    std::vector<std::uint32_t> out;
    int i = -1;
    while ((i = static_cast<int>(::SendMessageW(list_, LVM_GETNEXTITEM, static_cast<WPARAM>(i),
                                                LVNI_SELECTED))) != -1)
    {
        if (i < static_cast<int>(view_.size()))
            out.push_back(view_[static_cast<std::size_t>(i)]);
    }
    return out;
}

void AppWindow::on_selection_changed()
{
    const int count = static_cast<int>(::SendMessageW(list_, LVM_GETSELECTEDCOUNT, 0, 0));
    if (count <= 0)
    {
        set_status(3, L"");
    }
    else if (count == 1)
    {
        const int i = static_cast<int>(::SendMessageW(list_, LVM_GETNEXTITEM,
                                                      static_cast<WPARAM>(-1), LVNI_SELECTED));
        if (const grf::Entry *e = entry_at_view(i))
            set_status(3, e->display_name);
    }
    else
    {
        set_status(3, util::format_count(static_cast<unsigned>(count)) + L" selected");
    }
    update_preview();
}

void AppWindow::hide_model_view()
{
    if (!model_shown_)
        return;
    model_shown_ = false;
    model_view_.clear();
    if (model_view_.handle())
        ::ShowWindow(model_view_.handle(), SW_HIDE);
    if (preview_visible_)
        ::ShowWindow(preview_, SW_SHOW);
}

// Parses an RSM payload and hands it to the Direct3D view. Returning false
// leaves the caller to fall back on the ordinary text pane, with the reason
// already written into preview_text_.
bool AppWindow::show_model_preview(const std::vector<std::uint8_t> &data)
{
    rsm::Model model;
    std::wstring error;
    if (!rsm::parse(data, model, error))
    {
        preview_text_ = L"Cannot read model:\n" + error;
        return false;
    }

    auto loader = [this](const std::string &path, std::vector<std::uint8_t> &out) {
        const grf::Entry *tex = archive_.find(path);
        if (!tex)
            return false;
        std::wstring ignored;
        return archive_.read_entry(*tex, out, ignored);
    };

    if (!model_view_.show(model, loader, error))
    {
        preview_text_ = L"Model reads correctly but cannot be drawn:\n" + error;
        return false;
    }

    model_shown_ = true;
    preview_has_view_ = true;

    // Parsed tab: the model's own table of contents.
    preview_info_ += L"Model " + model.version_text() + L", shade type " +
                     std::to_wstring(model.shade_type) + L", alpha " +
                     std::to_wstring(model.alpha) + L"\n";
    {
        std::wstring dump = L"textures (" + util::format_count(model.textures.size()) + L")\n";
        for (std::size_t i = 0; i < model.textures.size(); ++i)
            dump += L"  [" + std::to_wstring(i) + L"] " +
                    util::from_grf_name(model.textures[i]) + L"\n";
        dump += L"\nnodes (" + util::format_count(model.nodes.size()) + L")\n";
        for (std::size_t i = 0; i < model.nodes.size(); ++i)
        {
            const rsm::Node &n = model.nodes[i];
            wchar_t line[256];
            ::swprintf(line, 256,
                       L"  [%u] %ls  parent %d, %u verts, %u faces, %u keys\n",
                       static_cast<unsigned>(i), util::from_grf_name(n.name).c_str(), n.parent,
                       static_cast<unsigned>(n.vertices.size()),
                       static_cast<unsigned>(n.faces.size()),
                       static_cast<unsigned>(n.rot_keys.size()));
            dump += line;
        }
        preview_parsed_ = dump;
    }
    layout();
    set_status(3, model_view_.summary());
    ::InvalidateRect(model_view_.handle(), nullptr, FALSE);
    return true;
}

void AppWindow::clear_preview()
{
    hide_model_view();
    stop_sprite();
    if (preview_bitmap_)
    {
        ::DeleteObject(preview_bitmap_);
        preview_bitmap_ = nullptr;
    }
    preview_bmp_w_ = preview_bmp_h_ = 0;
    preview_pixelated_ = false;
    preview_has_view_ = false;
    preview_entry_ = -1;
    preview_info_.clear();
    preview_text_.clear();
    preview_parsed_.clear();
    preview_hex_.clear();
    preview_raw_.clear();
}

void AppWindow::update_preview()
{
    if (!preview_visible_)
        return;

    const int selected = static_cast<int>(::SendMessageW(list_, LVM_GETSELECTEDCOUNT, 0, 0));
    const int i = static_cast<int>(::SendMessageW(list_, LVM_GETNEXTITEM,
                                                  static_cast<WPARAM>(-1), LVNI_SELECTED));
    const grf::Entry *e = (selected == 1) ? entry_at_view(i) : nullptr;
    if (!e)
    {
        clear_preview();
        ::InvalidateRect(preview_, nullptr, TRUE);
        return;
    }

    const std::uint32_t idx = view_[static_cast<std::size_t>(i)];
    if (static_cast<int>(idx) == preview_entry_)
        return; // already showing it
    clear_preview();
    preview_entry_ = static_cast<int>(idx);

    // Metadata is always available, even when the payload cannot be decoded.
    preview_info_ = split_leaf(e->display_name) + L"\n";
    preview_info_ += L"Size: " + util::format_size(e->size_real) + L"\n";
    preview_info_ += L"Packed: " + util::format_size(e->size_compressed) + L"\n";
    preview_info_ += L"Flags: " + flags_to_text(e->flags) + L"\n";

    // Don't decode very large payloads just to preview them.
    constexpr std::uint32_t kPreviewLimit = 64u * 1024 * 1024;
    if (e->size_real > kPreviewLimit)
    {
        preview_parsed_ = L"(too large to preview)";
        finish_preview();
        return;
    }

    std::vector<std::uint8_t> data;
    std::wstring error;
    if (!archive_.read_entry(*e, data, error))
    {
        preview_parsed_ = L"Cannot decode:\n" + error;
        finish_preview();
        return;
    }

    keep_raw_for_hex(data);
    const std::wstring ext = util::extension_of(e->display_name);

    if ((ext == L"rsm" || ext == L"rsm2") && !data.empty() && show_model_preview(data))
    {
        finish_preview();
        return;
    }

    // Media types own their pane outright: when one of these handlers fails it
    // has already written the reason, which beats falling through to a hex dump.
    if (ext == L"spr" || ext == L"act")
    {
        show_sprite_preview(*e, data);
        finish_preview();
        return;
    }
    if (ext == L"pal")
    {
        show_palette_preview(data);
        finish_preview();
        return;
    }
    if (ext == L"imf")
    {
        show_imf_preview(data);
        finish_preview();
        return;
    }
    if (ext == L"gr2")
    {
        show_granny_preview(data);
        finish_preview();
        return;
    }
    // A .str that fails the signature check is worth showing as a hex dump
    // rather than an empty pane, so this one falls through on failure.
    if (ext == L"str" && show_str_preview(data))
    {
        finish_preview();
        return;
    }
    // A world draws as an actual map in the 3D view; the field report goes on
    // the Parsed tab either way, so a map whose ground is missing still reads.
    if (ext == L"rsw" && !data.empty())
    {
        show_map_preview(data, ext);
        show_world_preview(*e, data);
        finish_preview();
        return;
    }
    if ((ext == L"gat" || ext == L"gnd") && show_map_preview(data, ext))
    {
        finish_preview();
        return;
    }
    // A .lub may be compiled or plain source, so only take it over when the
    // bytecode signature is really there.
    if ((ext == L"lub" || ext == L"lua") && show_lua_preview(data))
    {
        finish_preview();
        return;
    }
    if (ext == L"wav" && show_audio_preview(data))
    {
        finish_preview();
        return;
    }

    if (is_image_extension(ext) && !data.empty())
    {
        int w = 0, h = 0, channels = 0;
        stbi_uc *pixels = ::stbi_load_from_memory(data.data(), static_cast<int>(data.size()),
                                                  &w, &h, &channels, 4);
        if (pixels && w > 0 && h > 0)
        {
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h; // top-down
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;

            void *bits = nullptr;
            HDC screen = ::GetDC(nullptr);
            HBITMAP bmp = ::CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            ::ReleaseDC(nullptr, screen);

            if (bmp && bits)
            {
                auto *dst = static_cast<std::uint8_t *>(bits);
                for (int y = 0; y < h; ++y)
                {
                    for (int x = 0; x < w; ++x)
                    {
                        const stbi_uc *src = pixels + (static_cast<std::size_t>(y) * w + x) * 4;
                        std::uint8_t r = src[0], g = src[1], b = src[2];
                        std::uint8_t a = src[3];
                        // Ragnarok sprites use pure magenta as the transparent key.
                        if (r == 255 && g == 0 && b == 255)
                            a = 0;
                        // Composite onto a checkerboard so transparency is visible.
                        const std::uint8_t check =
                            (((x >> 3) ^ (y >> 3)) & 1) ? 0xC0 : 0xE8;
                        const int inv = 255 - a;
                        std::uint8_t *px = dst + (static_cast<std::size_t>(y) * w + x) * 4;
                        px[0] = static_cast<std::uint8_t>((b * a + check * inv) / 255);
                        px[1] = static_cast<std::uint8_t>((g * a + check * inv) / 255);
                        px[2] = static_cast<std::uint8_t>((r * a + check * inv) / 255);
                        px[3] = 255;
                    }
                }
                preview_bitmap_ = bmp;
                preview_bmp_w_ = w;
                preview_bmp_h_ = h;
                wchar_t buf[64];
                ::swprintf(buf, 64, L"Image: %d x %d\n", w, h);
                preview_info_ += buf;
                preview_has_view_ = true;
                preview_pixelated_ = (w <= 64 && h <= 64);
            }
            else if (bmp)
            {
                ::DeleteObject(bmp);
            }
            ::stbi_image_free(pixels);
        }
    }

    if (!preview_bitmap_)
    {
        // Text if it looks like text, hex otherwise.
        const std::size_t sample = std::min<std::size_t>(data.size(), 4096);
        std::size_t printable = 0;
        for (std::size_t k = 0; k < sample; ++k)
        {
            const std::uint8_t c = data[k];
            if (c == '\t' || c == '\r' || c == '\n' || (c >= 0x20 && c < 0x7F) || c >= 0x80)
                ++printable;
        }
        const bool looks_text = sample > 0 && (printable * 100 / sample) >= 92;

        if (looks_text || is_text_extension(ext))
        {
            const std::size_t take = std::min<std::size_t>(data.size(), 256u * 1024);
            preview_parsed_ = util::from_grf_name(
                std::string_view(reinterpret_cast<const char *>(data.data()), take));
            if (take < data.size())
                preview_parsed_ += L"\n\n... (truncated)";
        }
    }

    finish_preview();
}

void AppWindow::paint_preview(HDC dc, const RECT &client)
{
    ::FillRect(dc, &client, ::GetSysColorBrush(COLOR_WINDOW));
    ::SetBkMode(dc, TRANSPARENT);
    ::SetTextColor(dc, ::GetSysColor(COLOR_WINDOWTEXT));

    const int pad = scaled(8);
    RECT rc = client;
    ::InflateRect(&rc, -pad, -pad);

    if (!archive_.is_open())
    {
        HFONT old = static_cast<HFONT>(::SelectObject(dc, font_));
        ::DrawTextW(dc, L"No archive open.\n\nFile ▸ Open GRF...", -1, &rc,
                    DT_WORDBREAK | DT_NOPREFIX);
        ::SelectObject(dc, old);
        return;
    }

    HFONT old = static_cast<HFONT>(::SelectObject(dc, font_));

    // Header block: metadata.
    RECT info = rc;
    const int info_h = ::DrawTextW(dc, preview_info_.c_str(), -1, &info,
                                   DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
    info = rc;
    info.bottom = info.top + info_h;
    ::DrawTextW(dc, preview_info_.c_str(), -1, &info, DT_WORDBREAK | DT_NOPREFIX);

    RECT body = rc;
    body.top = info.bottom + pad;
    if (body.top >= body.bottom)
    {
        ::SelectObject(dc, old);
        return;
    }

    if (preview_bitmap_)
    {
        // Fit within the pane, never upscaling past 1:1.
        const int avail_w = body.right - body.left;
        const int avail_h = body.bottom - body.top;
        double scale = std::min(double(avail_w) / preview_bmp_w_,
                                double(avail_h) / preview_bmp_h_);
        if (preview_pixelated_)
        {
            // Sprites are tiny; blow them up by a whole number of pixels so the
            // art stays crisp instead of being smeared by the halftone filter.
            scale = std::max(1.0, std::floor(scale));
        }
        else if (scale > 1.0)
        {
            scale = 1.0;
        }
        const int dw = std::max(1, static_cast<int>(preview_bmp_w_ * scale));
        const int dh = std::max(1, static_cast<int>(preview_bmp_h_ * scale));
        const int dx = body.left + (avail_w - dw) / 2;
        const int dy = body.top;

        HDC mem = ::CreateCompatibleDC(dc);
        HGDIOBJ oldbmp = ::SelectObject(mem, preview_bitmap_);
        ::SetStretchBltMode(dc, preview_pixelated_ ? COLORONCOLOR : HALFTONE);
        ::SetBrushOrgEx(dc, 0, 0, nullptr);
        ::StretchBlt(dc, dx, dy, dw, dh, mem, 0, 0, preview_bmp_w_, preview_bmp_h_, SRCCOPY);
        ::SelectObject(mem, oldbmp);
        ::DeleteDC(mem);

        // An animation reports its position underneath the frame, so leave room
        // for the caption rather than choosing between image and text.
        body.top = dy + dh + pad;
    }
    if (!preview_text_.empty() && body.top < body.bottom)
    {
        ::SelectObject(dc, mono_font_ ? mono_font_ : font_);
        ::DrawTextW(dc, preview_text_.c_str(), -1, &body,
                    DT_NOPREFIX | DT_EDITCONTROL | DT_WORDBREAK);
    }

    ::SelectObject(dc, old);
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

void AppWindow::extract_indices(const std::vector<std::uint32_t> &indices,
                                const std::wstring &title)
{
    if (!archive_.is_open() || indices.empty())
    {
        ::MessageBoxW(hwnd_, L"Nothing to extract.", kAppTitle, MB_ICONINFORMATION | MB_OK);
        return;
    }

    const std::wstring root = pick_folder(hwnd_, title.c_str());
    if (root.empty())
        return;

    const auto &entries = archive_.entries();
    HCURSOR prev = ::SetCursor(::LoadCursorW(nullptr, IDC_WAIT));

    std::size_t written = 0, failed = 0;
    std::wstring first_error;
    std::vector<std::uint8_t> buffer;
    bool cancelled = false;

    for (std::size_t n = 0; n < indices.size(); ++n)
    {
        const grf::Entry &e = entries[indices[n]];

        if ((n % 32) == 0)
        {
            wchar_t msg[160];
            ::swprintf(msg, 160, L"Extracting %zu / %zu  (Esc to cancel)", n + 1, indices.size());
            set_status(0, msg);
            if (pump_messages_and_check_cancel())
            {
                cancelled = true;
                break;
            }
        }

        std::wstring error;
        if (!archive_.read_entry(e, buffer, error))
        {
            ++failed;
            if (first_error.empty())
                first_error = e.display_name + L"\n" + error;
            continue;
        }

        std::wstring out_path = root;
        if (out_path.back() != L'\\')
            out_path += L'\\';
        out_path += e.display_name; // already backslash-separated

        if (!ensure_directory(split_dir(out_path)) || !write_whole_file(out_path, buffer))
        {
            ++failed;
            if (first_error.empty())
                first_error = out_path + L"\nCould not write the file.";
            continue;
        }
        ++written;
    }

    ::SetCursor(prev);

    wchar_t summary[256];
    ::swprintf(summary, 256, L"%s%zu file%s written, %zu failed.",
               cancelled ? L"Cancelled. " : L"", written, written == 1 ? L"" : L"s", failed);
    set_status(0, summary);

    std::wstring body = summary;
    if (!first_error.empty())
        body += L"\n\nFirst failure:\n" + first_error;
    ::MessageBoxW(hwnd_, body.c_str(), L"Extract",
                  failed ? (MB_ICONWARNING | MB_OK) : (MB_ICONINFORMATION | MB_OK));
}

void AppWindow::extract_selected()
{
    extract_indices(selected_indices(), L"Choose a destination folder for the selected files");
}

void AppWindow::extract_current_folder()
{
    std::vector<std::uint32_t> files;
    collect_files(current_dir_, true, files);
    extract_indices(files, L"Choose a destination folder for this folder's contents");
}

void AppWindow::extract_all()
{
    if (!archive_.is_open())
        return;
    const auto &entries = archive_.entries();
    std::vector<std::uint32_t> all;
    all.reserve(entries.size());
    for (std::uint32_t i = 0; i < entries.size(); ++i)
        if (entries[i].is_file())
            all.push_back(i);

    wchar_t question[256];
    ::swprintf(question, 256,
               L"Extract all %s files from this archive?\n\nThis can take a while and needs "
               L"a lot of disk space.",
               util::format_count(all.size()).c_str());
    if (::MessageBoxW(hwnd_, question, L"Extract Everything",
                      MB_ICONQUESTION | MB_YESNO) != IDYES)
        return;

    extract_indices(all, L"Choose a destination folder for the whole archive");
}

void AppWindow::copy_selected_paths()
{
    const auto indices = selected_indices();
    if (indices.empty())
        return;

    const auto &entries = archive_.entries();
    std::wstring text;
    for (std::uint32_t i : indices)
    {
        text += entries[i].display_name;
        text += L"\r\n";
    }
    if (!::OpenClipboard(hwnd_))
        return;
    ::EmptyClipboard();
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE, bytes))
    {
        if (void *p = ::GlobalLock(mem))
        {
            std::memcpy(p, text.c_str(), bytes);
            ::GlobalUnlock(mem);
            ::SetClipboardData(CF_UNICODETEXT, mem);
        }
        else
        {
            ::GlobalFree(mem);
        }
    }
    ::CloseClipboard();
    set_status(0, util::format_count(indices.size()) + L" path(s) copied to the clipboard");
}

void AppWindow::select_all()
{
    LVITEMW item{};
    item.mask = LVIF_STATE;
    item.state = LVIS_SELECTED;
    item.stateMask = LVIS_SELECTED;
    ::SendMessageW(list_, LVM_SETITEMSTATE, static_cast<WPARAM>(-1),
                   reinterpret_cast<LPARAM>(&item));
    ::SetFocus(list_);
}

void AppWindow::toggle_preview()
{
    preview_visible_ = !preview_visible_;
    ::CheckMenuItem(menu_, IDM_VIEW_PREVIEW,
                    MF_BYCOMMAND | (preview_visible_ ? MF_CHECKED : MF_UNCHECKED));
    layout();
    if (preview_visible_)
    {
        preview_entry_ = -1;
        update_preview();
    }
}

void AppWindow::toggle_recursive()
{
    recursive_ = !recursive_;
    ::CheckMenuItem(menu_, IDM_VIEW_RECURSIVE,
                    MF_BYCOMMAND | (recursive_ ? MF_CHECKED : MF_UNCHECKED));
    refresh_view();
}

void AppWindow::show_about()
{
    ::MessageBoxW(
        hwnd_,
        L"Bifrost 1.0\n"
        L"A browser for Ragnarok Online GRF archives.\n\n"
        L"Supports the 0x2xx and 0x3xx file tables, zlib payloads and the legacy\n"
        L"DES content cipher (header-only and mixed modes).\n\n"
        L"Built with the Win32 API, zlib and stb_image.",
        L"About Bifrost", MB_ICONINFORMATION | MB_OK);
}

// ---------------------------------------------------------------------------
// Status bar
// ---------------------------------------------------------------------------

void AppWindow::set_status(int part, const std::wstring &text)
{
    if (status_)
        ::SendMessageW(status_, SB_SETTEXTW, static_cast<WPARAM>(part),
                       reinterpret_cast<LPARAM>(text.c_str()));
}

void AppWindow::update_status_counts()
{
    if (!archive_.is_open())
        return;
    std::wstring s = util::format_count(view_.size()) + L" shown of " +
                     util::format_count(archive_.entries().size());
    set_status(0, s);
}
