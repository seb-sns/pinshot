// Opt-in end-to-end test. Run on an isolated desktop because this changes the clipboard.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

void check(bool ok, const char *message) {
    if (!ok) {
        std::fprintf(stderr, "Failed: %s\n", message);
        std::exit(1);
    }
}

void drag(HWND window, int x, int y, int x2, int y2) {
    SendMessage(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    SendMessage(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x2, y2));
    SendMessage(window, WM_LBUTTONUP, 0, MAKELPARAM(x2, y2));
}

enum class Test { Annotated, Plain, Cancel };

void test(HWND background, Test mode) {
    RedrawWindow(background, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    Sleep(150);
    DWORD sequence = GetClipboardSequenceNumber();
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    check(CreateProcessW(L".\\Pinshot.exe", nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                         &startup, &process),
          "launch Pinshot");
    CloseHandle(process.hThread);
    HWND window = nullptr;
    for (int i = 0; i < 200; ++i) {
        window = FindWindowW(L"Pinshot", L"Pinshot");
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (pid == process.dwProcessId && IsWindowVisible(window))
            break;
        window = nullptr;
        Sleep(25);
    }
    check(window != nullptr, "overlay appeared");
    RECT r{};
    GetClientRect(window, &r);
    check(r.right >= 800 && r.bottom >= 600, "display at least 800x600");
    if (mode == Test::Cancel) {
        SendMessage(window, WM_KEYDOWN, VK_RETURN, 0);
        SendMessage(window, WM_KEYDOWN, VK_ESCAPE, 0);
    } else {
        drag(window, 500, 400, 100, 100);
        if (mode == Test::Annotated) {
            int x = r.right / 2, y = (r.bottom - GetDpiForWindow(window)) / 2;
            drag(window, x - 100, y, x - 100, y);
            drag(window, x - 100, y, x, y);
            drag(window, x + 100, y, x + 100, y);
            SendMessage(window, WM_RBUTTONDOWN, 0, MAKELPARAM(x, y));
        }
        SendMessage(window, WM_KEYDOWN, VK_RETURN, 0);
    }
    check(WaitForSingleObject(process.hProcess, 5000) == WAIT_OBJECT_0, "app closed");
    CloseHandle(process.hProcess);
    if (mode == Test::Cancel) {
        check(sequence == GetClipboardSequenceNumber(), "Esc preserved the clipboard");
        return;
    }
    check(OpenClipboard(nullptr), "open clipboard after Pinshot exits");
    HANDLE png = GetClipboardData(RegisterClipboardFormatW(L"PNG"));
    void *bytes = GlobalLock(png);
    check(bytes && GlobalSize(png) > 24 && !std::memcmp(bytes, "\x89PNG\r\n\x1a\n", 8),
          "PNG image");
    GlobalUnlock(png);
    HANDLE dib = GetClipboardData(CF_DIB);
    auto header = static_cast<BITMAPINFOHEADER *>(GlobalLock(dib));
    check(header && header->biWidth == 400 && header->biHeight == 300 && header->biBitCount == 32,
          "native bitmap dimensions");
    auto pixels = reinterpret_cast<DWORD *>(header + 1);
    auto pixel = [pixels](int x, int y) { return pixels[(299 - y) * 400 + x]; };
    // A contrasting square on white catches the wrong crop origin or row stride.
    check(pixel(20, 30) != 0xffffffff && pixel(20, 50) == 0xffffffff, "crop coordinates");
    if (mode == Test::Plain) {
        check(pixel(210, 150) == 0xffffffff, "plain crop");
    } else {
        check(pixel(100, 150) == 0xffffffff && pixel(300, 150) == 0xffffffff, "drag and undo");
        check(pixel(210, 150) == 0xff9cd9cc, "mint badge");
        bool ink = false;
        for (int x = 194; x < 206; ++x)
            if (pixel(x, 150) == 0xff142f37)
                ink = true;
        check(ink, "visible number");
    }
    GlobalUnlock(dib);
    CloseClipboard();
}

int main(int argc, char **argv) {
    check(argc == 2 && !std::strcmp(argv[1], "--isolated-desktop"),
          "use --isolated-desktop on a test display with a disposable clipboard");
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    POINT cursor;
    GetCursorPos(&cursor);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    GetMonitorInfo(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor);
    RECT r = monitor.rcMonitor;
    HWND background = CreateWindowW(L"STATIC", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, r.left,
                                    r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
                                    GetModuleHandle(nullptr), nullptr);
    check(background, "create test background");
    check(CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_BLACKRECT, 115, 125, 10, 10,
                        background, nullptr, GetModuleHandle(nullptr), nullptr),
          "create crop marker");
    test(background, Test::Annotated);
    test(background, Test::Plain);
    test(background, Test::Cancel);
    DestroyWindow(background);
    puts("Pinshot Windows smoke test passed");
}
