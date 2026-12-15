#include "gfx.h"

#include <windowsx.h>

#include <cmath>

using namespace gfx;

namespace {

HWND g_hwnd = nullptr;
int g_dpi = 96;
bool g_screen = false;
bool g_down = false;
bool g_drag = false;
bool g_tracking = false;
bool g_vertical = false;
POINT g_press{};
int g_origin = 0;
int g_dragAlong = -2;
int g_hover = -1;
int g_pressed = -1;
ULONG_PTR g_token = 0;

struct Hit {
    RECT box;
    std::wstring key;
};
std::vector<Hit> g_hits;

REAL S(REAL v) { return v * g_dpi / 96.f; }

HWND ExplorerTaskbar() {
    HWND found = nullptr;
    for (HWND t = nullptr;;) {
        t = FindWindowExW(nullptr, t, L"Shell_TrayWnd", nullptr);
        if (!t) break;
        if (FindWindowExW(t, nullptr, L"TrayNotifyWnd", nullptr)) return t;
        found = t;
    }
    return found;
}

int HitIndex(POINT pt) {
    for (size_t i = 0; i < g_hits.size(); i++)
        if (PtInRect(&g_hits[i].box, pt)) return (int)i;
    return -1;
}

void Present(Bitmap& bmp) {
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BitmapData data{};
    Rect rect(0, 0, bmp.GetWidth(), bmp.GetHeight());
    bmp.LockBits(&rect, ImageLockModeRead, PixelFormat32bppPARGB, &data);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = data.Width;
    bi.bmiHeader.biHeight = -(int)data.Height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    for (UINT row = 0; row < data.Height; row++) {
        auto* src = (uint8_t*)data.Scan0 + row * data.Stride;
        auto* dst = (uint8_t*)bits + row * data.Width * 4;
        memcpy(dst, src, data.Width * 4);
        // Fully transparent pixels would let clicks fall through to the taskbar.
        for (UINT col = 0; col < data.Width; col++)
            if (dst[col * 4 + 3] == 0) dst[col * 4 + 3] = 1;
    }
    bmp.UnlockBits(&data);
    HGDIOBJ old = SelectObject(mem, dib);
    SIZE size{ (int)data.Width, (int)data.Height };
    POINT src{ 0, 0 };
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_hwnd, screen, nullptr, &size, mem, &src, 0, &blend, ULW_ALPHA);
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

void Badge(Graphics& g, const Device& d, PointF at, REAL r, const Palette& pal, const Color& under, REAL fade) {
    // Punch a disc out of the glyph so the badge stays legible on any taskbar colour.
    g.SetCompositingMode(CompositingModeSourceCopy);
    SolidBrush hole(under);
    g.FillEllipse(&hole, at.X - r, at.Y - r, r * 2, r * 2);
    g.SetCompositingMode(CompositingModeSourceOver);
    Icon(g, d.full ? kCheck : kBolt, r * 1.55f, Fade(d.full ? pal.success : pal.accent, fade), at);
}

void DrawChip(Graphics& g, const Device& d, const std::wstring& label, REAL textW, const RectF& chip,
    const Palette& pal, int state, const std::wstring& style, const Font& font) {
    Color under(0, 0, 0, 0);
    if (state == 2) under = pal.pressed;
    else if (state == 1) under = pal.hover;
    else if (Cfg().textBackdrop) under = pal.hover;
    FillRound(g, under, chip, S(4));

    REAL fade = d.offline || (!d.live && Cfg().dimSleeping) ? 0.5f : 1.f;
    Color glyph = Fade(GlyphColor(d, pal), fade);
    Color ink = Fade(Low(d) ? pal.critical : pal.text, fade);
    REAL cy = chip.Y + chip.Height / 2;

    if (style == L"ring") {
        PointF c(chip.X + chip.Width / 2, cy);
        REAL r = S(11.5f);
        Pen track(Fade(pal.text, fade * 0.2f), S(2));
        g.DrawEllipse(&track, c.X - r, c.Y - r, r * 2, r * 2);
        if (d.percent > 0) {
            Pen arc(Fade(LevelColor(pal, d), fade), S(2));
            arc.SetStartCap(LineCapRound);
            arc.SetEndCap(LineCapRound);
            g.DrawArc(&arc, c.X - r, c.Y - r, r * 2, r * 2, -90.f, 3.6f * std::min(d.percent, 100));
        }
        Icon(g, Glyph(d), S(12), glyph, c);
        return;
    }
    if (style == L"compact") {
        PointF c(chip.X + chip.Width / 2, chip.Y + chip.Height * 0.36f);
        Icon(g, Glyph(d), S(15), glyph, c);
        if (d.charging) Badge(g, d, PointF(c.X + S(7), c.Y + S(5)), S(4.5f), pal, under, fade);
        Draw(g, label, font, ink, RectF(chip.X, chip.Y + chip.Height * 0.6f, chip.Width, chip.Height * 0.34f),
            StringAlignmentCenter, StringAlignmentCenter);
        return;
    }

    REAL x = chip.X + S(8);
    PointF gc(x + S(8), cy);
    Icon(g, Glyph(d), S(16), glyph, gc);
    if (d.charging) Badge(g, d, PointF(gc.X + S(7), gc.Y + S(6)), S(5), pal, under, fade);
    x += S(16) + S(6);
    if (style == L"bar") {
        if (d.percent >= 0)
            Battery(g, RectF(x, cy - S(5), S(22), S(10)), d.percent, Fade(pal.text, fade * 0.65f),
                Fade(LevelColor(pal, d), fade), S(1.2f));
        x += S(22) + S(5);
    }
    Draw(g, label, font, ink, RectF(x, chip.Y, textW + S(4), chip.Height), StringAlignmentNear, StringAlignmentCenter);
}

void Paint() {
    if (!g_hwnd) return;
    HWND taskbar = ExplorerTaskbar();
    if (taskbar) {
        UINT dpi = GetDpiForWindow(taskbar);
        if (dpi) g_dpi = (int)dpi;
    }
    auto devices = StripDevices();
    if (!taskbar || devices.empty()) {
        g_hits.clear();
        ShowWindow(g_hwnd, SW_HIDE);
        return;
    }
    Palette pal = Colors(SystemDark());
    RECT bar{};
    GetWindowRect(taskbar, &bar);
    g_vertical = (bar.bottom - bar.top) > (bar.right - bar.left);
    std::wstring style = g_vertical ? L"compact" : Cfg().style;
    if (style != L"bar" && style != L"ring" && style != L"compact") style = L"icon";
    int thick = g_vertical ? bar.right - bar.left : bar.bottom - bar.top;
    if (thick < 16) thick = (int)S(48);

    bool compact = style == L"compact";
    Font font(compact ? FaceStrong() : FaceText(), compact ? S(10.5f) : S(12), FontStyleRegular, UnitPixel);
    Bitmap probe(1, 1, PixelFormat32bppPARGB);
    Graphics measure(&probe);

    struct Cell {
        Device device;
        std::wstring label;
        REAL textW;
        REAL size;
    };
    std::vector<Cell> cells;
    REAL pad = S(8), gap = S(2), edge = S(2);
    for (auto& d : devices) {
        Cell cell{ d, PercentText(d, Cfg().showPercentSign), 0, 0 };
        if (style != L"ring") cell.textW = Measure(measure, cell.label, font).Width;
        REAL content = style == L"ring" ? S(26)
            : compact ? std::max(S(18), cell.textW)
            : style == L"bar" ? S(16) + S(6) + S(22) + S(5) + cell.textW
            : S(16) + S(6) + cell.textW;
        cell.size = g_vertical ? S(44) : std::ceil(content + pad * 2);
        cells.push_back(cell);
    }
    REAL length = edge * 2 + gap * (cells.size() - 1);
    for (auto& cell : cells) length += cell.size;
    int width = g_vertical ? thick : (int)std::ceil(length);
    int height = g_vertical ? (int)std::ceil(length) : thick;

    Bitmap bmp(width, height, PixelFormat32bppPARGB);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.Clear(Color(0, 0, 0, 0));
    g_hits.clear();
    REAL cursor = edge;
    for (size_t i = 0; i < cells.size(); i++) {
        auto& cell = cells[i];
        RectF chip = g_vertical ? RectF(S(4), cursor, width - S(8), cell.size)
                                : RectF(cursor, S(4), cell.size, height - S(8));
        int state = (int)i == g_pressed ? 2 : (int)i == g_hover ? 1 : 0;
        DrawChip(g, cell.device, cell.label, cell.textW, chip, pal, state, style, font);
        RECT box = g_vertical ? RECT{ 0, (LONG)chip.Y, width, (LONG)chip.GetBottom() }
                              : RECT{ (LONG)chip.X, 0, (LONG)chip.GetRight(), height };
        g_hits.push_back({ box, cell.device.key });
        cursor += cell.size + gap;
    }

    HWND notify = FindWindowExW(taskbar, nullptr, L"TrayNotifyWnd", nullptr);
    RECT tray{};
    if (notify) GetWindowRect(notify, &tray);
    int size = g_vertical ? height : width;
    int limit = g_vertical ? (notify ? tray.top - bar.top : bar.bottom - bar.top - (int)S(160))
                           : (notify ? tray.left - bar.left : bar.right - bar.left - (int)S(160));
    int autoPos = std::max(0, limit - size - (int)S(2));
    int pos = g_dragAlong >= -1 ? g_dragAlong : Cfg().along;
    if (pos < 0 || pos > autoPos) pos = autoPos;
    g_origin = pos;
    int left = g_vertical ? bar.left : bar.left + pos;
    int top = g_vertical ? bar.top + pos : bar.top;
    if (!g_screen) {
        POINT origin{ left, top };
        ScreenToClient(taskbar, &origin);
        SetWindowPos(g_hwnd, HWND_TOP, origin.x, origin.y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else {
        SetWindowPos(g_hwnd, HWND_TOPMOST, left, top, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    Present(bmp);
}

LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_APP + 1) {
        UINT event = LOWORD(lp);
        POINT pt;
        GetCursorPos(&pt);
        if (event == WM_LBUTTONUP) ToggleFlyout(L"", RECT{ pt.x, pt.y, pt.x, pt.y });
        else if (event == WM_RBUTTONUP) ShowMenu(hwnd, pt);
        return 0;
    }
    if (msg == WM_RBUTTONUP) {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ClientToScreen(hwnd, &pt);
        ShowMenu(hwnd, pt);
        return 0;
    }
    if (msg == WM_MOUSEWHEEL) {
        MasterBump(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 0.02f : -0.02f);
        return 0;
    }
    if (msg == WM_LBUTTONDOWN) {
        g_down = true;
        g_drag = false;
        g_press = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        g_pressed = HitIndex(g_press);
        SetCapture(hwnd);
        Paint();
        return 0;
    }
    if (msg == WM_MOUSEMOVE) {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (!g_tracking) {
            TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&track);
            g_tracking = true;
        }
        if (g_down) {
            int delta = g_vertical ? pt.y - g_press.y : pt.x - g_press.x;
            if (g_drag || abs(delta) > (int)S(5)) {
                g_drag = true;
                g_pressed = -1;
                g_dragAlong = std::max(0, g_origin + delta);
                Paint();
            }
            return 0;
        }
        int hover = HitIndex(pt);
        if (hover != g_hover) {
            g_hover = hover;
            Paint();
        }
        return 0;
    }
    if (msg == WM_MOUSELEAVE) {
        g_tracking = false;
        if (g_hover != -1 && !g_down) {
            g_hover = -1;
            Paint();
        }
        return 0;
    }
    if (msg == WM_LBUTTONUP) {
        ReleaseCapture();
        if (g_drag && g_dragAlong >= 0) {
            Cfg().along = g_dragAlong;
            SaveSettings();
        } else if (g_down) {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int hit = HitIndex(pt);
            RECT anchor;
            GetWindowRect(hwnd, &anchor);
            ToggleFlyout(hit >= 0 ? g_hits[hit].key : L"", anchor);
        }
        g_down = false;
        g_drag = false;
        g_pressed = -1;
        g_dragAlong = -2;
        Paint();
        return 0;
    }
    if (msg == WM_HOTKEY) {
        HotkeyHandle(wp);
        return 0;
    }
    if (msg == kSnapshotMsg) {
        AlertsOnSnapshot();
        return 0;
    }
    if (msg == kUpdateMsg) {
        UpdatePump();
        return 0;
    }
    if (msg == WM_TIMER) {
        Paint();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

void StripOpen() {
    GdiplusStartupInput input;
    GdiplusStartup(&g_token, &input, nullptr);
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"TaskbarBatteryStrip";
    RegisterClassExW(&wc);
    HWND taskbar = ExplorerTaskbar();
    g_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        L"TaskbarBatteryStrip", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, nullptr);
    if (g_hwnd && taskbar && SetParent(g_hwnd, taskbar)) {
        LONG_PTR style = GetWindowLongPtrW(g_hwnd, GWL_STYLE);
        style = (style & ~WS_POPUP) | WS_CHILD | WS_CLIPSIBLINGS;
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, style);
    } else g_screen = g_hwnd != nullptr;
    g_dpi = taskbar ? (int)GetDpiForWindow(taskbar) : 0;
    if (!g_dpi) g_dpi = (int)GetDpiForSystem();
    HotkeyAttach(g_hwnd);
    SetTimer(g_hwnd, 1, 400, nullptr);
    Paint();
}

void StripClose() {
    if (g_hwnd) DestroyWindow(g_hwnd);
    g_hwnd = nullptr;
    if (g_token) GdiplusShutdown(g_token);
}

HWND StripHwnd() { return g_hwnd; }
void StripRepaint() { Paint(); }
