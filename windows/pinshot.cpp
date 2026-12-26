// Native Windows frontend. All image coordinates are physical pixels.
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <vector>

using namespace Gdiplus;

namespace {
const Color mint(156, 217, 204), ink(20, 47, 55), text(225, 236, 235);
const Color panel(38, 52, 59), border(65, 85, 92);

int width(RECT r) { return r.right - r.left; }
int height(RECT r) { return r.bottom - r.top; }

struct Surface {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    BYTE *pixels = nullptr;
    int w, h;

    Surface(int w, int h) : w(w), h(h) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h; // top down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&pixels),
                                  nullptr, 0);
        if (dc && bitmap)
            previous = SelectObject(dc, bitmap);
    }
    Surface(const Surface &) = delete;
    Surface &operator=(const Surface &) = delete;
    ~Surface() {
        if (previous)
            SelectObject(dc, previous);
        if (bitmap)
            DeleteObject(bitmap);
        if (dc)
            DeleteDC(dc);
    }

    bool capture(RECT monitor) {
        HDC desktop = GetDC(nullptr);
        bool ok = desktop &&
                  BitBlt(dc, 0, 0, w, h, desktop, monitor.left, monitor.top, SRCCOPY | CAPTUREBLT);
        if (desktop)
            ReleaseDC(nullptr, desktop);
        return ok;
    }
};

void badge(Graphics &g, PointF center, float r, int number) {
    auto circle = [&](float radius, Color color) {
        SolidBrush fill(color);
        g.FillEllipse(&fill, center.X - radius, center.Y - radius, 2 * radius, 2 * radius);
    };
    circle(r, Color(235, 250, 245));
    circle(r * 16 / 17, Color(23, 54, 59));
    circle(r * 14 / 17, mint);

    wchar_t digits[16];
    swprintf(digits, 16, L"%d", number);
    FontFamily family(L"Arial");
    FontFamily fallback(L"Tahoma");
    GraphicsPath path;
    path.AddString(digits, -1, family.IsAvailable() ? &family : &fallback, FontStyleBold, 64,
                   PointF(0, 0), StringFormat::GenericTypographic());
    RectF bounds;
    path.GetBounds(&bounds);
    if (bounds.Width <= 0 || bounds.Height <= 0)
        return;
    float scale = r / 17 * std::min((number < 10 ? 13.f : 12.f) / bounds.Height, 21 / bounds.Width);
    Matrix transform(scale, 0, 0, scale, center.X - scale * (bounds.X + bounds.Width / 2),
                     center.Y - scale * (bounds.Y + bounds.Height / 2));
    path.Transform(&transform);
    SolidBrush brush(ink);
    g.FillPath(&brush, &path);
}

void rounded(Graphics &g, RectF rect, float radius, Color color, bool outline = false) {
    GraphicsPath path;
    float d = 2 * radius;
    path.AddArc(rect.X, rect.Y, d, d, 180, 90);
    path.AddArc(rect.GetRight() - d, rect.Y, d, d, 270, 90);
    path.AddArc(rect.GetRight() - d, rect.GetBottom() - d, d, d, 0, 90);
    path.AddArc(rect.X, rect.GetBottom() - d, d, d, 90, 90);
    path.CloseFigure();
    SolidBrush brush(color);
    g.FillPath(&brush, &path);
    if (outline) {
        Pen pen(border);
        g.DrawPath(&pen, &path);
    }
}

void label(Graphics &g, RectF rect, const wchar_t *value, Color color) {
    FontFamily family(L"Segoe UI");
    FontFamily fallback(L"Tahoma");
    Font font(family.IsAvailable() ? &family : &fallback, 14, FontStyleBold, UnitPixel);
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(StringAlignmentCenter);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    g.DrawString(value, -1, &font, rect, &format, &brush);
}

// A crop can occupy just part of a monitor-sized, top-down DIB.
struct ImageView {
    BYTE *pixels;
    int w, h, stride;
};

// Encode the clipboard image before opening the clipboard. Applications such as
// chat clients can request PNG, while desktop apps can use the native DIB.
HGLOBAL encodePng(ImageView image) {
    const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
    Bitmap bitmap(image.w, image.h, image.stride, PixelFormat32bppRGB, image.pixels);
    IStream *stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(nullptr, FALSE, &stream)))
        return nullptr;
    Status status = bitmap.Save(stream, &png, nullptr);
    HGLOBAL data = nullptr;
    GetHGlobalFromStream(stream, &data);
    stream->Release();
    if (status == Ok)
        return data;
    GlobalFree(data);
    return nullptr;
}

HGLOBAL encodeDib(ImageView image) {
    const size_t stride = image.w * 4;
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + stride * image.h);
    auto header = static_cast<BITMAPINFOHEADER *>(GlobalLock(data));
    if (!header) {
        GlobalFree(data);
        return nullptr;
    }
    *header = {};
    header->biSize = sizeof(*header);
    header->biWidth = image.w;
    header->biHeight = image.h;
    header->biPlanes = 1;
    header->biBitCount = 32;
    // Some paste targets interpret the unused byte of BI_RGB as alpha.
    auto row = reinterpret_cast<DWORD *>(header + 1);
    for (int y = image.h - 1; y >= 0; --y, row += image.w) {
        auto source = reinterpret_cast<const DWORD *>(image.pixels + size_t(y) * image.stride);
        for (int x = 0; x < image.w; ++x)
            row[x] = source[x] | 0xff000000;
    }
    GlobalUnlock(data);
    return data;
}

bool copyImage(HWND window, ImageView image) {
    GdiFlush();
    UINT format = RegisterClipboardFormatW(L"PNG");
    HGLOBAL png = encodePng(image), dib = encodeDib(image);
    bool copied = false;
    if (png || dib) {
        for (int attempt = 0; attempt < 10; ++attempt) {
            if (OpenClipboard(window)) {
                if (EmptyClipboard()) {
                    // Windows owns the allocation after each successful transfer.
                    if (png && format && SetClipboardData(format, png)) {
                        png = nullptr;
                        copied = true;
                    }
                    if (dib && SetClipboardData(CF_DIB, dib)) {
                        dib = nullptr;
                        copied = true;
                    }
                }
                CloseClipboard();
                break;
            }
            Sleep(10);
        }
    }
    if (png)
        GlobalFree(png);
    if (dib)
        GlobalFree(dib);
    return copied;
}

enum class Action { None, Panel, Undo, Copy, Close };

class Editor {
    HWND window = nullptr;
    // Original pixels, cached dimmed/preview background, and paint buffer.
    Surface screen, base, frame;
    RECT crop{}, view{};
    POINT start{}, end{};
    bool editing = false, selecting = false, copyFailed = false;
    float ui = 1, radius = 17, scale = 1;
    std::vector<PointF> points;
    int drag = -1;
    PointF offset;
    Action pressed = Action::None, hover = Action::None;

    float barX() const { return (screen.w - 364 * ui) / 2; }
    float barY() const { return screen.h - 76 * ui; }

    Action hit(POINT p) const {
        if (!editing)
            return Action::None;
        float x = (p.x - barX()) / ui, y = (p.y - barY()) / ui;
        if (x < 0 || x >= 364 || y < 0 || y >= 54)
            return Action::None;
        if (y >= 8 && y < 46) {
            if (x >= 164 && x < 228 && !points.empty())
                return Action::Undo;
            if (x >= 232 && x < 310)
                return Action::Copy;
            if (x >= 314 && x < 356)
                return Action::Close;
        }
        return Action::Panel;
    }

    void toolbar(Graphics &g) const {
        g.TranslateTransform(barX(), barY());
        g.ScaleTransform(ui, ui);
        rounded(g, {0, 0, 364, 54}, 16, panel, true);
        badge(g, {25, 27}, 13, int(points.size()) + 1);
        label(g, {42, 0, 118, 54}, copyFailed ? L"Retry copy" : L"Click to add", text);
        Pen divider(border);
        g.DrawLine(&divider, 161, 15, 161, 39);
        if (hover == Action::Undo)
            rounded(g, {164, 8, 64, 38}, 9, border);
        label(g, {164, 8, 64, 38}, L"Undo", points.empty() ? Color(128, 150, 155) : text);
        rounded(g, {232, 8, 78, 38}, 9, hover == Action::Copy ? Color(180, 232, 217) : mint);
        label(g, {232, 8, 78, 38}, L"Copy", ink);
        if (hover == Action::Close)
            rounded(g, {314, 8, 42, 38}, 9, border);
        Pen cross(text, 2);
        g.DrawLine(&cross, 330, 22, 340, 32);
        g.DrawLine(&cross, 340, 22, 330, 32);
    }

    void drawLabels(Graphics &g, float zoom, int x, int y, RECT dirty) const {
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        float r = radius * zoom;
        int n = 0;
        for (auto p : points) {
            ++n;
            PointF center(x + p.X * zoom, y + p.Y * zoom);
            if (center.X + r >= dirty.left && center.X - r <= dirty.right &&
                center.Y + r >= dirty.top && center.Y - r <= dirty.bottom)
                badge(g, center, r, n);
        }
    }

    void paint() {
        // rcPaint alone spans the whole selection when two edges move.
        // Preserve the individual strips for the offscreen blits as well.
        struct {
            RGNDATAHEADER header;
            RECT rects[16];
        } damage{};
        HRGN region = CreateRectRgn(0, 0, 0, 0);
        bool split = region && GetUpdateRgn(window, region, FALSE) == COMPLEXREGION &&
                     GetRegionData(region, sizeof(damage), reinterpret_cast<RGNDATA *>(&damage)) &&
                     damage.header.nCount <= ARRAYSIZE(damage.rects);
        if (region)
            DeleteObject(region);
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        if (split) {
            for (DWORD i = 0; i < damage.header.nCount; ++i)
                paintArea(dc, damage.rects[i]);
        } else if (!IsRectEmpty(&ps.rcPaint)) {
            paintArea(dc, ps.rcPaint);
        }
        EndPaint(window, &ps);
    }

    void paintArea(HDC dc, RECT d) {
        BitBlt(frame.dc, d.left, d.top, width(d), height(d), base.dc, d.left, d.top, SRCCOPY);
        if (selecting) {
            RECT area;
            if (IntersectRect(&area, &crop, &d))
                BitBlt(frame.dc, area.left, area.top, width(area), height(area), screen.dc,
                       area.left, area.top, SRCCOPY);
        }
        {
            Graphics g(frame.dc);
            g.SetClip(Rect(d.left, d.top, width(d), height(d)));
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            if (editing) {
                drawLabels(g, scale, view.left, view.top, d);
                if (d.bottom >= barY() - 2)
                    toolbar(g);
            } else if (selecting) {
                Pen pen(mint, 2 * ui);
                g.DrawRectangle(&pen, int(crop.left), int(crop.top), width(crop), height(crop));
            } else {
                g.TranslateTransform((screen.w - 486 * ui) / 2, 22 * ui);
                g.ScaleTransform(ui, ui);
                rounded(g, {0, 0, 486, 46}, 15, panel, true);
                label(g, {0, 0, 486, 46},
                      L"Drag to capture    \u00b7    Enter for full screen    \u00b7    Esc to "
                      L"cancel",
                      text);
            }
        }
        BitBlt(dc, d.left, d.top, width(d), height(d), frame.dc, d.left, d.top, SRCCOPY);
    }

    void edit(RECT selection) {
        crop = selection;
        editing = true;
        selecting = false;
        radius =
            std::min({width(crop) / 2.f, height(crop) / 2.f, std::max(17.f, width(crop) / 100.f)});
        float h = screen.h - 96 * ui;
        scale = std::min({1.f, (screen.w - 48 * ui) / width(crop), (h - 48 * ui) / height(crop)});
        int previewW = std::lround(scale * width(crop)),
            previewH = std::lround(scale * height(crop));
        int x = (screen.w - previewW) / 2, y = int(h - previewH) / 2;
        view = {x, y, x + previewW, y + previewH};
        {
            Graphics g(base.dc);
            g.Clear(Color(23, 33, 41));
        }
        SetStretchBltMode(base.dc, HALFTONE);
        SetBrushOrgEx(base.dc, 0, 0, nullptr);
        StretchBlt(base.dc, x, y, previewW, previewH, screen.dc, crop.left, crop.top, width(crop),
                   height(crop), SRCCOPY);
        InvalidateRect(window, nullptr, FALSE);
    }

    void copy() {
        int w = width(crop), h = height(crop);
        int stride = screen.w * 4;
        ImageView image{screen.pixels + size_t(crop.top) * stride + crop.left * 4, w, h, stride};
        if (!points.empty()) {
            // Paint always rebuilds dirty pixels from base. Borrow its scratch
            // buffer for annotations, keeping the original intact for retries.
            if (!BitBlt(frame.dc, 0, 0, w, h, screen.dc, crop.left, crop.top, SRCCOPY)) {
                copyFailed = true;
                redrawBar();
                return;
            }
            Graphics g(frame.dc);
            drawLabels(g, 1, 0, 0, {0, 0, w, h});
            image.pixels = frame.pixels;
        }
        if (copyImage(window, image)) {
            DestroyWindow(window);
            return;
        }
        copyFailed = true;
        redrawBar();
    }

    void redrawBar() {
        RECT area{LONG(barX()) - 2, LONG(barY()) - 2, LONG(barX() + 364 * ui) + 3,
                  LONG(barY() + 54 * ui) + 3};
        InvalidateRect(window, &area, FALSE);
    }

    void redrawBadge(PointF point) {
        int x = int(view.left + point.X * scale), y = int(view.top + point.Y * scale);
        int r = int(radius * scale) + 3;
        RECT area{x - r, y - r, x + r, y + r};
        InvalidateRect(window, &area, FALSE);
    }

    void undo() {
        if (points.empty())
            return;
        drag = -1;
        redrawBadge(points.back());
        points.pop_back();
        redrawBar();
    }

    PointF coords(POINT p) const { return {(p.x - view.left) / scale, (p.y - view.top) / scale}; }

    PointF clamp(PointF p) const {
        return {std::clamp(p.X, radius, width(crop) - radius),
                std::clamp(p.Y, radius, height(crop) - radius)};
    }

    void down(POINT p) {
        SetCapture(window);
        if (!editing) {
            start = end = p;
            crop = {p.x, p.y, p.x, p.y};
            selecting = true;
            InvalidateRect(window, nullptr, FALSE);
            return;
        }
        pressed = hit(p);
        if (pressed != Action::None || !PtInRect(&view, p))
            return;
        auto pos = coords(p);
        for (int i = int(points.size()) - 1; i >= 0; --i) {
            PointF delta = points[i] - pos;
            if (delta.X * delta.X + delta.Y * delta.Y <= radius * radius) {
                drag = i;
                offset = delta;
                return;
            }
        }
        points.push_back(clamp(pos));
        drag = int(points.size()) - 1;
        offset = points.back() - pos;
        redrawBadge(points.back());
        redrawBar();
    }

    void move(POINT p) {
        if (selecting) {
            p.x = std::clamp<LONG>(p.x, 0, screen.w);
            p.y = std::clamp<LONG>(p.y, 0, screen.h);
            // Sweep the vertical edge first, then the horizontal edge. This
            // also covers drags that cross the anchor or collapse to a line.
            auto sweep = [&](POINT a, POINT b) {
                RECT area{std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x),
                          std::max(a.y, b.y)};
                int pad = int(std::ceil(ui)) + 2;
                InflateRect(&area, pad, pad);
                InvalidateRect(window, &area, FALSE);
            };
            if (p.x != end.x)
                sweep({end.x, start.y}, {p.x, end.y});
            if (p.y != end.y)
                sweep({start.x, end.y}, p);
            end = p;
            crop = {std::min(p.x, start.x), std::min(p.y, start.y), std::max(p.x, start.x),
                    std::max(p.y, start.y)};
        } else if (drag >= 0) {
            auto next = clamp(coords(p) + offset);
            if (next.X == points[drag].X && next.Y == points[drag].Y)
                return;
            redrawBadge(points[drag]);
            points[drag] = next;
            redrawBadge(points[drag]);
        } else if (hover != hit(p)) {
            hover = hit(p);
            redrawBar();
        }
    }

    void up(POINT p) {
        if (GetCapture() != window)
            return;
        move(p);
        bool finish = selecting;
        Action action = pressed;
        ReleaseCapture();
        if (finish) {
            if (width(crop) >= 8 && height(crop) >= 8)
                edit(crop);
            else
                InvalidateRect(window, nullptr, FALSE);
        } else if (action == hit(p)) {
            if (action == Action::Undo)
                undo();
            if (action == Action::Copy)
                copy();
            if (action == Action::Close)
                DestroyWindow(window);
        }
    }

public:
    Editor(int w, int h) : screen(w, h), base(w, h), frame(w, h) {}

    bool prepare(RECT monitor) {
        if (!screen.previous || !frame.previous || !base.previous || !screen.capture(monitor))
            return false;
        BitBlt(base.dc, 0, 0, screen.w, screen.h, screen.dc, 0, 0, SRCCOPY);
        Graphics g(base.dc);
        SolidBrush dim(Color(117, 15, 28, 33));
        g.FillRectangle(&dim, 0, 0, screen.w, screen.h);
        return true;
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM key, LPARAM arg) {
        if (msg == WM_NCCREATE) {
            auto editor =
                static_cast<Editor *>(reinterpret_cast<CREATESTRUCT *>(arg)->lpCreateParams);
            editor->window = hwnd;
            editor->ui = std::min(
                {GetDpiForWindow(hwnd) / 96.f, editor->screen.w / 500.f, editor->screen.h / 240.f});
            SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(editor));
        }
        auto editor = reinterpret_cast<Editor *>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
        if (editor)
            return editor->handle(msg, key, arg);
        return DefWindowProc(hwnd, msg, key, arg);
    }

    LRESULT handle(UINT msg, WPARAM key, LPARAM arg) {
        POINT p{GET_X_LPARAM(arg), GET_Y_LPARAM(arg)};
        switch (msg) {
        case WM_PAINT:
            paint();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN:
            down(p);
            return 0;
        case WM_MOUSEMOVE:
            move(p);
            return 0;
        case WM_LBUTTONUP:
            up(p);
            return 0;
        case WM_CAPTURECHANGED:
            if (selecting)
                InvalidateRect(window, nullptr, FALSE);
            selecting = false;
            drag = -1;
            pressed = Action::None;
            return 0;
        case WM_RBUTTONDOWN:
            if (editing)
                undo();
            else
                DestroyWindow(window);
            return 0;
        case WM_SETCURSOR: {
            GetCursorPos(&p);
            ScreenToClient(window, &p);
            auto action = hit(p);
            SetCursor(LoadCursor(nullptr, action == Action::None    ? IDC_CROSS
                                          : action == Action::Panel ? IDC_ARROW
                                                                    : IDC_HAND));
            return TRUE;
        }
        case WM_KEYDOWN: {
            bool ctrl = GetKeyState(VK_CONTROL) & 0x8000;
            if (key == VK_ESCAPE)
                DestroyWindow(window);
            else if (key == VK_RETURN && !(arg & (1L << 30))) {
                if (editing)
                    copy();
                else {
                    if (GetCapture() == window)
                        ReleaseCapture();
                    edit({0, 0, screen.w, screen.h});
                }
            } else if (editing && ctrl && key == 'C')
                copy();
            else if (editing && ctrl && key == 'Z')
                undo();
            return 0;
        }
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProc(window, msg, key, arg);
    }
};

int run(HINSTANCE instance) {
    POINT cursor;
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetCursorPos(&cursor) ||
        !GetMonitorInfo(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &info))
        return 1;
    RECT r = info.rcMonitor;
    Editor editor(width(r), height(r));
    if (!editor.prepare(r))
        return 1;
    WNDCLASS cls{};
    cls.lpfnWndProc = Editor::proc;
    cls.hInstance = instance;
    cls.hIcon = LoadIcon(instance, MAKEINTRESOURCE(1));
    cls.lpszClassName = L"Pinshot";
    if (!RegisterClass(&cls))
        return 1;
    HWND window = CreateWindowEx(WS_EX_TOPMOST, cls.lpszClassName, L"Pinshot", WS_POPUP, r.left,
                                 r.top, width(r), height(r), nullptr, nullptr, instance, &editor);
    if (!window)
        return 1;
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
    UpdateWindow(window);
    MSG msg;
    while (GetMessage(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return 0;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    GdiplusStartupInput input;
    ULONG_PTR token;
    if (GdiplusStartup(&token, &input, nullptr) != Ok)
        return 1;
    int result = run(instance);
    GdiplusShutdown(token);
    if (result)
        MessageBox(nullptr, L"Could not capture the screen.", L"Pinshot", MB_ICONERROR);
    return result;
}
