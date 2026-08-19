#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include "app_window.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show_cmd) {
    // SHBrowseForFolder and the shell dialogs want an initialised apartment.
    const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool com_ready = SUCCEEDED(hr);

    if (!AppWindow::register_classes(instance)) {
        ::MessageBoxW(nullptr, L"Failed to register the window classes.", L"Bifrost",
                      MB_ICONERROR | MB_OK);
        if (com_ready) ::CoUninitialize();
        return 1;
    }

    AppWindow window;
    if (!window.create(instance, show_cmd)) {
        ::MessageBoxW(nullptr, L"Failed to create the main window.", L"Bifrost",
                      MB_ICONERROR | MB_OK);
        if (com_ready) ::CoUninitialize();
        return 1;
    }

    // A path on the command line opens straight away.
    int argc = 0;
    if (LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc)) {
        if (argc > 1) window.open_path(argv[1]);
        ::LocalFree(argv);
    }

    const HACCEL accel = window.accelerators();
    MSG msg;
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (accel && ::TranslateAcceleratorW(window.handle(), accel, &msg)) continue;
        if (::IsDialogMessageW(window.handle(), &msg)) continue;
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }

    if (com_ready) ::CoUninitialize();
    return static_cast<int>(msg.wParam);
}
