#include "gfx.h"

#include <dwmapi.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <cmath>
#include <cstring>

using namespace gfx;

namespace {

constexpr DWORD kDarkMode = 20;
constexpr DWORD kCorners = 33;
constexpr DWORD kBackdrop = 38;
constexpr REAL kWidth = 360;

enum class Zone { Row, Refresh, Settings };
struct Target {
    RectF box;
    Zone zone;
    std::wstring key;
};

HWND g_fly = nullptr;
int g_dpi = 96;
bool g_dark = false;
bool g_backdrop = false;
bool g_tracking = false;
bool g_fromBottom = true;
int g_edge = 0;
int g_hover = -1;
int g_press = -1;
bool g_mouseWasDown = false;
int64_t g_hiddenAt = 0;
std::wstring g_open;
std::wstring g_closed;
std::vector<Target> g_targets;

REAL S(REAL v) { return v * g_dpi / 96.f; }

std::wstring Ago() {
    if (PollBusy()) return L"正在刷新…";
    int64_t at = SnapshotAt();
    if (!at) return L"正在读取…";
    int64_t sec = (NowMs() - at) / 1000;
    if (sec < 5) return L"刚刚更新";
    if (sec < 60) return std::to_wstring(sec) + L" 秒前更新";
    return std::to_wstring(sec / 60) + L" 分钟前更新";
}

int StateOf(size_t index) {
    if ((int)index == g_press) return 2;
    if ((int)index == g_hover) return 1;
    return 0;
}

void DrawButton(Graphics& g, const RectF& box, wchar_t glyph, const std::wstring& text, const Palette& pal, int state) {
    if (state) FillRound(g, state == 2 ? pal.pressed : pal.hover, box, S(4));
    Icon(g, glyph, S(14), pal.text, PointF(box.X + S(18), box.Y + box.Height / 2));
    auto font = FontFor(text, S(13));
    Draw(g, text, *font, pal.text, RectF(box.X + S(32), box.Y, box.Width - S(36), box.Height));
}

void DrawRow(Graphics& g, const Device& d, const RectF& row, const Palette& pal, int state) {
    bool open = g_open == d.key;
    if (state == 2) FillRound(g, pal.pressed, row, S(6));
    else if (state == 1 || open) FillRound(g, pal.hover, row, S(6));

    REAL fade = d.offline || !d.live ? 0.6f : 1.f;
    RectF tile(row.X + S(10), row.Y + S(12), S(36), S(36));
    FillRound(g, pal.tile, tile, S(6));
    Icon(g, Glyph(d), S(18), Fade(GlyphColor(d, pal), fade), PointF(tile.X + tile.Width / 2, tile.Y + tile.Height / 2));

    REAL right = row.GetRight() - S(12);
    REAL cy = row.Y + row.Height / 2;
    std::wstring pct = PercentText(d);
    Font big(FaceNumber(), S(16), FontStyleRegular, UnitPixel);
    REAL pctW = Measure(g, pct, big).Width;
    Draw(g, pct, big, Fade(Low(d) ? pal.critical : pal.text, fade),
        RectF(right - pctW - S(2), row.Y, pctW + S(4), row.Height), StringAlignmentFar);
    RectF battery(right - pctW - S(10) - S(24), cy - S(6), S(24), S(12));
    if (d.percent >= 0 && !d.offline) {
        Color level = d.charging || Low(d) ? LevelColor(pal, d) : pal.secondary;
        Battery(g, battery, d.percent, Fade(pal.tertiary, fade), Fade(level, fade), S(1.2f));
    }

    REAL textX = tile.GetRight() + S(12);
    REAL textW = battery.X - S(12) - textX;
    std::wstring name = NameOf(d);
    auto nameFont = FontFor(name, S(14));
    Draw(g, name, *nameFont, Fade(pal.text, fade), RectF(textX, row.Y + S(9), textW, S(22)),
        StringAlignmentNear, StringAlignmentCenter, true);

    std::wstring via = ViaText(d.via);
    std::wstring status = StatusText(d);
    auto small = FontFor(via + status, S(12));
    RectF line(textX, row.Y + S(31), textW, S(18));
    if (!via.empty()) {
        Draw(g, via, *small, pal.secondary, line, StringAlignmentNear, StringAlignmentCenter, true);
        REAL used = Measure(g, via, *small).Width;
        line.X += used;
        line.Width -= used;
    }
    if (!status.empty() && line.Width > S(20)) {
        std::wstring text = (via.empty() ? L"" : L" · ") + status;
        Draw(g, text, *small, StatusColor(d, pal), line, StringAlignmentNear, StringAlignmentCenter, true);
    }
}

void DrawChart(Graphics& g, const Device& d, const RectF& card, const Palette& pal) {
    FillRound(g, pal.tile, card, S(8));
    int64_t now = UnixNow();
    auto points = HistoryPoints(d.key, now - 48 * 3600);
    if (d.percent >= 0 && d.live && !d.offline) points.push_back({ now, d.percent, d.charging });
    int hours = 6;
    if (!points.empty())
        while (hours < 48 && now - points.front().at > hours * 3600) hours *= 2;
    const int64_t span = hours * 3600;

    RectF plot(card.X + S(36), card.Y + S(14), card.Width - S(50), card.Height - S(42));
    auto tiny = FontFor(L"0", S(10));
    Pen grid(pal.divider, 1);
    for (int v : { 0, 50, 100 }) {
        REAL y = std::round(plot.GetBottom() - plot.Height * v / 100.f) + 0.5f;
        g.DrawLine(&grid, plot.X, y, plot.GetRight(), y);
        Draw(g, std::to_wstring(v), *tiny, pal.tertiary, RectF(card.X + S(4), y - S(8), S(24), S(16)), StringAlignmentFar);
    }
    auto label = FontFor(L"小时", S(10));
    REAL ly = plot.GetBottom() + S(8);
    Draw(g, std::to_wstring(hours) + L" 小时前", *label, pal.tertiary, RectF(plot.X, ly, S(90), S(14)),
        StringAlignmentNear, StringAlignmentNear);
    Draw(g, std::to_wstring(hours / 2) + L" 小时前", *label, pal.tertiary,
        RectF(plot.X + plot.Width / 2 - S(45), ly, S(90), S(14)), StringAlignmentCenter, StringAlignmentNear);
    Draw(g, L"现在", *label, pal.tertiary, RectF(plot.GetRight() - S(90), ly, S(90), S(14)), StringAlignmentFar, StringAlignmentNear);

    if (points.size() < 2) {
        auto font = FontFor(L"记录", S(12));
        Draw(g, L"还没有足够的记录，过一会儿再来看", *font, pal.secondary, plot, StringAlignmentCenter);
        return;
    }
    auto X = [&](int64_t t) { return plot.X + plot.Width * (REAL)(t - (now - span)) / (REAL)span; };
    auto Y = [&](int p) { return plot.GetBottom() - plot.Height * std::clamp(p, 0, 100) / 100.f; };
    std::vector<std::vector<PointF>> runs(1);
    std::vector<PointF> all;
    for (size_t i = 0; i < points.size(); i++) {
        if (i && points[i].at - points[i - 1].at > 3 * 3600 && !runs.back().empty()) runs.emplace_back();
        PointF p(X(points[i].at), Y(points[i].percent));
        runs.back().push_back(p);
        all.push_back(p);
    }
    Color line = pal.accent;
    Region clip(card);
    g.SetClip(&clip);
    if (all.back().X - all.front().X >= S(6)) {
        GraphicsPath area;
        area.AddLine(PointF(all.front().X, plot.GetBottom()), all.front());
        area.AddLines(all.data(), (INT)all.size());
        area.AddLine(all.back(), PointF(all.back().X, plot.GetBottom()));
        area.CloseFigure();
        LinearGradientBrush fill(PointF(0, plot.Y - 1), PointF(0, plot.GetBottom() + 1),
            Color(56, line.GetR(), line.GetG(), line.GetB()), Color(0, line.GetR(), line.GetG(), line.GetB()));
        g.FillPath(&fill, &area);
    }
    Pen gap(Fade(line, 0.55f), S(1.2f));
    gap.SetDashStyle(DashStyleDash);
    for (size_t i = 1; i < runs.size(); i++)
        if (!runs[i - 1].empty() && !runs[i].empty()) g.DrawLine(&gap, runs[i - 1].back(), runs[i].front());
    for (auto& run : runs) {
        if (run.empty()) continue;
        if (run.size() == 1 || run.back().X - run.front().X < S(6)) {
            run.erase(run.begin(), run.end() - 1);
            SolidBrush dot(line);
            g.FillEllipse(&dot, run[0].X - S(2.5f), run[0].Y - S(2.5f), S(5), S(5));
            continue;
        }
        Pen pen(line, S(2));
        pen.SetLineJoin(LineJoinRound);
        pen.SetStartCap(LineCapRound);
        pen.SetEndCap(LineCapRound);
        g.DrawLines(&pen, run.data(), (INT)run.size());
    }
    auto& last = runs.back().back();
    SolidBrush ring(pal.surface);
    SolidBrush dot(line);
    g.FillEllipse(&ring, last.X - S(4.5f), last.Y - S(4.5f), S(9), S(9));
    g.FillEllipse(&dot, last.X - S(3), last.Y - S(3), S(6), S(6));
    g.ResetClip();
}

REAL Render(Graphics* g, REAL w, REAL h, const std::vector<Device>& devices, const Palette& pal) {
    g_targets.clear();
    if (g) {
        auto title = FontFor(L"设备电量", S(14), true);
        Draw(*g, L"设备电量", *title, pal.text, RectF(S(16), S(12), w / 2, S(28)));
        std::wstring sub = Ago();
        auto small = FontFor(sub, S(12));
        Draw(*g, sub, *small, pal.secondary, RectF(w / 2, S(12), w / 2 - S(16), S(28)), StringAlignmentFar);
    }
    REAL y = S(48);
    if (devices.empty()) {
        if (g) {
            Icon(*g, kBluetooth, S(28), pal.tertiary, PointF(w / 2, y + S(28)));
            auto head = FontFor(L"还没有读到设备", S(14));
            Draw(*g, L"还没有读到设备", *head, pal.text, RectF(0, y + S(52), w, S(22)), StringAlignmentCenter);
            std::wstring tip = L"打开设备电源；手柄按一下 PS 或 Xbox 键";
            auto small = FontFor(tip, S(12));
            Draw(*g, tip, *small, pal.secondary, RectF(S(16), y + S(76), w - S(32), S(20)), StringAlignmentCenter);
        }
        y += S(112);
    }
    for (auto& d : devices) {
        RectF row(S(6), y, w - S(12), S(60));
        size_t index = g_targets.size();
        g_targets.push_back({ row, Zone::Row, d.key });
        if (g) DrawRow(*g, d, row, pal, StateOf(index));
        y += S(60);
        if (g_open == d.key) {
            if (g) DrawChart(*g, d, RectF(S(16), y + S(4), w - S(32), S(128)), pal);
            y += S(140);
        }
    }
    y += S(6);
    REAL footerTop = y;
    y += S(52);
    if (g) {
        SolidBrush footer(pal.footer);
        g->FillRectangle(&footer, RectF(0, footerTop, w, std::max(h, y) - footerTop));
        Pen divider(pal.divider, 1);
        g->DrawLine(&divider, 0.f, footerTop + 0.5f, w, footerTop + 0.5f);
    }
    RectF refresh(S(8), footerTop + S(10), S(112), S(32));
    RectF settings(w - S(8) - S(80), footerTop + S(10), S(80), S(32));
    size_t refreshIndex = g_targets.size();
    g_targets.push_back({ refresh, Zone::Refresh, L"" });
    size_t settingsIndex = g_targets.size();
    g_targets.push_back({ settings, Zone::Settings, L"" });
    if (g) {
        DrawButton(*g, refresh, kRefresh, PollBusy() ? L"正在刷新" : L"立即刷新", pal, StateOf(refreshIndex));
        DrawButton(*g, settings, kSettings, L"设置", pal, StateOf(settingsIndex));
    }
    return y;
}

void Blit(HDC hdc, Bitmap& bmp, const RECT& rc) {
    HDC mem = nullptr;
    BP_PAINTPARAMS params{ sizeof(params), BPPF_ERASE, nullptr, nullptr };
    HPAINTBUFFER buffer = BeginBufferedPaint(hdc, &rc, BPBF_TOPDOWNDIB, &params, &mem);
    if (!buffer) return;
    RGBQUAD* bits = nullptr;
    int stride = 0;
    BitmapData data{};
    Rect all(0, 0, rc.right, rc.bottom);
    if (SUCCEEDED(GetBufferedPaintBits(buffer, &bits, &stride)) &&
        bmp.LockBits(&all, ImageLockModeRead, PixelFormat32bppPARGB, &data) == Ok) {
        for (int y = 0; y < rc.bottom; y++)
            memcpy(bits + y * stride, (uint8_t*)data.Scan0 + y * data.Stride, rc.right * 4);
        bmp.UnlockBits(&data);
    }
    EndBufferedPaint(buffer, TRUE);
}

void Paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    if (rc.right > 0 && rc.bottom > 0) {
        Palette pal = Colors(g_dark);
        Bitmap bmp(rc.right, rc.bottom, PixelFormat32bppPARGB);
        {
            Graphics g(&bmp);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            g.Clear(g_backdrop ? pal.tint : pal.surface);
            Render(&g, (REAL)rc.right, (REAL)rc.bottom, StripDevices(), pal);
            if (!g_backdrop && OsBuild() < 22000) {
                Pen border(pal.border, 1);
                g.DrawRectangle(&border, 0.5f, 0.5f, rc.right - 1.f, rc.bottom - 1.f);
            }
        }
        Blit(hdc, bmp, rc);
    }
    EndPaint(hwnd, &ps);
}

void Hide() {
    if (!g_fly || !IsWindowVisible(g_fly)) return;
    ShowWindow(g_fly, SW_HIDE);
    KillTimer(g_fly, 1);
    KillTimer(g_fly, 2);
    g_hiddenAt = NowMs();
    g_closed = g_open;
    g_hover = g_press = -1;
}

void Place() {
    int height = (int)std::ceil(Render(nullptr, S(kWidth), 0, StripDevices(), Colors(g_dark)));
    RECT now;
    GetWindowRect(g_fly, &now);
    int width = (int)std::ceil(S(kWidth));
    int top = g_fromBottom ? g_edge - height : g_edge;
    if (IsWindowVisible(g_fly) && now.top == top && now.bottom - now.top == height) {
        InvalidateRect(g_fly, nullptr, FALSE);
        return;
    }
    SetWindowPos(g_fly, HWND_TOPMOST, now.left, top, width, height, SWP_NOACTIVATE);
    InvalidateRect(g_fly, nullptr, FALSE);
}

void Act(int index) {
    if (index < 0 || index >= (int)g_targets.size()) return;
    Target target = g_targets[index];
    if (target.zone == Zone::Row) {
        g_open = g_open == target.key ? L"" : target.key;
        Place();
    } else if (target.zone == Zone::Refresh) {
        PollNow();
        InvalidateRect(g_fly, nullptr, FALSE);
    } else {
        RECT win;
        GetWindowRect(g_fly, &win);
        POINT at{ win.left + (LONG)target.box.X, win.top + (LONG)target.box.Y };
        Hide();
        ShowMenu(g_fly, at);
    }
}

int TargetAt(LPARAM lp) {
    PointF pt((REAL)GET_X_LPARAM(lp), (REAL)GET_Y_LPARAM(lp));
    for (size_t i = 0; i < g_targets.size(); i++)
        if (g_targets[i].box.Contains(pt)) return (int)i;
    return -1;
}

LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) Hide();
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) Hide();
        return 0;
    case WM_TIMER:
        if (wp == 1) Place();
        else {
            bool down = (GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000;
            if (down && !g_mouseWasDown) {
                POINT pt;
                RECT win;
                GetCursorPos(&pt);
                GetWindowRect(hwnd, &win);
                if (!PtInRect(&win, pt)) Hide();
            }
            g_mouseWasDown = down;
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (!g_tracking) {
            TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&track);
            g_tracking = true;
        }
        int hover = TargetAt(lp);
        if (hover != g_hover) {
            g_hover = hover;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_tracking = false;
        g_hover = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        g_press = TargetAt(lp);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        int hit = TargetAt(lp);
        int pressed = g_press;
        g_press = -1;
        if (hit >= 0 && hit == pressed) Act(hit);
        else InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_PAINT:
        Paint(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void Create() {
    BufferedPaintInit();
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"TaskbarBatteryFlyout";
    if (OsBuild() < 22000) wc.style = CS_DROPSHADOW;
    RegisterClassExW(&wc);
    g_fly = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"设备电量", WS_POPUP,
        0, 0, 10, 10, nullptr, nullptr, wc.hInstance, nullptr);
}

void Style() {
    BOOL dark = g_dark;
    DwmSetWindowAttribute(g_fly, kDarkMode, &dark, sizeof(dark));
    int corners = 2;
    DwmSetWindowAttribute(g_fly, kCorners, &corners, sizeof(corners));
    g_backdrop = false;
    if (OsBuild() >= 22621) {
        int acrylic = 3;
        if (SUCCEEDED(DwmSetWindowAttribute(g_fly, kBackdrop, &acrylic, sizeof(acrylic)))) {
            MARGINS margins{ -1, -1, -1, -1 };
            g_backdrop = SUCCEEDED(DwmExtendFrameIntoClientArea(g_fly, &margins));
        }
    }
}

}  // namespace

void HideFlyout() { Hide(); }

void ToggleFlyout(const std::wstring& key, RECT anchor) {
    if (g_fly && IsWindowVisible(g_fly)) {
        if (!key.empty() && key != g_open) {
            g_open = key;
            Place();
        } else Hide();
        return;
    }
    if (NowMs() - g_hiddenAt < 300 && (key.empty() || key == g_closed)) return;
    if (!g_fly) Create();
    g_open = key;
    HMONITOR monitor = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    UINT dpiX = 96, dpiY = 96;
    using DpiFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static auto forMonitor = (DpiFn)GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor");
    g_dpi = forMonitor && SUCCEEDED(forMonitor(monitor, 0, &dpiX, &dpiY)) ? (int)dpiX : (int)GetDpiForSystem();
    g_dark = SystemDark();
    Style();

    MONITORINFO info{ sizeof(info) };
    GetMonitorInfoW(monitor, &info);
    RECT work = info.rcWork;
    int margin = (int)S(12);
    int width = (int)std::ceil(S(kWidth));
    int height = (int)std::ceil(Render(nullptr, S(kWidth), 0, StripDevices(), Colors(g_dark)));
    height = std::min(height, (int)(work.bottom - work.top) - margin * 2);
    int x = anchor.right == anchor.left ? anchor.left - width / 2 : anchor.right - width;
    x = std::clamp(x, (int)work.left + margin, (int)work.right - margin - width);
    g_fromBottom = work.top <= info.rcMonitor.top || work.bottom < info.rcMonitor.bottom;
    g_edge = g_fromBottom ? work.bottom - margin : work.top + margin;
    int y = g_fromBottom ? g_edge - height : g_edge;

    g_hover = g_press = -1;
    g_mouseWasDown = true;
    SetWindowPos(g_fly, HWND_TOPMOST, x, y, width, height, SWP_SHOWWINDOW);
    SetForegroundWindow(g_fly);
    SetTimer(g_fly, 1, 1000, nullptr);
    SetTimer(g_fly, 2, 50, nullptr);
    InvalidateRect(g_fly, nullptr, FALSE);
}
