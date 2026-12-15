#include "gfx.h"

#include <dwmapi.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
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
HWND g_edit = nullptr;
HFONT g_editFont = nullptr;
HBRUSH g_editBrush = nullptr;
COLORREF g_editInk = RGB(0, 0, 0);
COLORREF g_editPaper = RGB(255, 255, 255);
std::wstring g_editKey;
WNDPROC g_editProc = nullptr;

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
    if (!(g_edit && d.key == g_editKey)) {
        auto nameFont = FontFor(name, S(14));
        Draw(g, name, *nameFont, Fade(pal.text, fade), RectF(textX, row.Y + S(9), textW, S(22)),
            StringAlignmentNear, StringAlignmentCenter, true);
    }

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

void CloseEdit() {
    if (g_edit) DestroyWindow(g_edit);
    g_edit = nullptr;
    g_editKey.clear();
    if (g_editFont) DeleteObject(g_editFont);
    g_editFont = nullptr;
    if (g_editBrush) DeleteObject(g_editBrush);
    g_editBrush = nullptr;
}

void Hide() {
    CloseEdit();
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

int TextWidth(HDC hdc, const wchar_t* text, int n) {
    if (n <= 0) return 0;
    SIZE sz{};
    GetTextExtentPoint32W(hdc, text, n, &sz);
    return sz.cx;
}

void MoveCaret(HWND hwnd) {
    if (GetFocus() != hwnd) return;
    DWORD a = 0, b = 0;
    SendMessageW(hwnd, EM_GETSEL, (WPARAM)&a, (LPARAM)&b);
    if (a != b) {
        HideCaret(hwnd);
        return;
    }
    wchar_t text[128]{};
    int n = GetWindowTextW(hwnd, text, 128);
    if ((int)a > n) a = n;
    HDC hdc = GetDC(hwnd);
    HFONT old = g_editFont ? (HFONT)SelectObject(hdc, g_editFont) : nullptr;
    LRESULT origin = SendMessageW(hwnd, EM_POSFROMCHAR, 0, 0);
    int x = n == 0 ? 4 : (short)LOWORD(origin) + TextWidth(hdc, text, (int)a);
    if (old) SelectObject(hdc, old);
    ReleaseDC(hwnd, hdc);
    RECT rc;
    GetClientRect(hwnd, &rc);
    ShowCaret(hwnd);
    SetCaretPos(x, (rc.bottom - (int)S(16)) / 2);
}

void PaintEdit(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    Graphics g(hdc);
    g.SetCompositingMode(CompositingModeSourceCopy);
    Color paper = g_dark ? Color(255, 32, 32, 32) : Color(255, 255, 255, 255);
    Color ink = g_dark ? Color(255, 244, 244, 244) : Color(255, 20, 20, 20);
    Color mark = g_dark ? Color(255, 58, 64, 72) : Color(255, 206, 214, 222);
    SolidBrush bg(paper);
    g.FillRectangle(&bg, 0, 0, rc.right, rc.bottom);
    Pen edge(g_dark ? Color(255, 120, 120, 120) : Color(255, 120, 120, 120), 1.f);
    g.DrawRectangle(&edge, 0.f, 0.f, (REAL)rc.right - 1.f, (REAL)rc.bottom - 1.f);

    wchar_t text[128]{};
    int n = GetWindowTextW(hwnd, text, 128);
    DWORD selA = 0, selB = 0;
    SendMessageW(hwnd, EM_GETSEL, (WPARAM)&selA, (LPARAM)&selB);
    if (selA > selB) std::swap(selA, selB);
    if ((int)selA > n) selA = n;
    if ((int)selB > n) selB = n;
    HFONT old = g_editFont ? (HFONT)SelectObject(hdc, g_editFont) : nullptr;
    LRESULT origin = SendMessageW(hwnd, EM_POSFROMCHAR, 0, 0);
    int x = n == 0 ? 4 : (short)LOWORD(origin);
    TEXTMETRICW tm{};
    GetTextMetricsW(hdc, &tm);
    int top = (rc.bottom - (int)tm.tmHeight) / 2;
    if (top < 1) top = 1;
    auto span = [&](int from, int to) { return TextWidth(hdc, text + from, to - from); };
    if (selB > selA) {
        int left = x + span(0, (int)selA);
        int width = span((int)selA, (int)selB);
        SolidBrush band(mark);
        g.FillRectangle(&band, left, top - 1, width, (int)tm.tmHeight + 2);
    }
    if (old) SelectObject(hdc, old);
    g.SetCompositingMode(CompositingModeSourceOver);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    Font font(L"Microsoft YaHei UI", S(13), FontStyleRegular, UnitPixel);
    SolidBrush brush(ink);
    RectF layout((REAL)x, 0, (REAL)rc.right - x, (REAL)rc.bottom);
    StringFormat fmt(StringFormat::GenericTypographic());
    fmt.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsNoClip);
    fmt.SetLineAlignment(StringAlignmentCenter);
    g.DrawString(text, n, &font, layout, &fmt, &brush);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND && g_editBrush) {
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect((HDC)wp, &rc, g_editBrush);
        return 1;
    }
    if (msg == WM_PAINT) {
        PaintEdit(hwnd);
        return 0;
    }
    if (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE)) {
        if (wp == VK_RETURN) {
            wchar_t buf[128]{};
            GetWindowTextW(hwnd, buf, 128);
            AliasPut(g_editKey, buf);
        }
        PostMessageW(GetParent(hwnd), WM_APP + 4, 0, 0);
        return 0;
    }
    LRESULT result = CallWindowProcW(g_editProc, hwnd, msg, wp, lp);
    bool choosing = msg == WM_MOUSEMOVE && (wp & MK_LBUTTON);
    if (msg == WM_CHAR || msg == WM_KEYDOWN || msg == WM_LBUTTONUP || msg == WM_SETFOCUS || choosing) {
        InvalidateRect(hwnd, nullptr, FALSE);
        MoveCaret(hwnd);
    }
    return result;
}

void BeginRename(const Target& row) {
    CloseEdit();
    Device device{};
    for (auto& d : StripDevices())
        if (d.key == row.key) device = d;
    g_editKey = row.key;
    int x = (int)(row.box.X + S(58));
    int y = (int)(row.box.Y + S(8));
    int w = (int)(row.box.Width - S(150));
    int h = (int)S(24);
    if (w < (int)S(80)) w = (int)S(80);
    g_editInk = g_dark ? RGB(255, 255, 255) : RGB(0, 0, 0);
    g_editPaper = g_dark ? RGB(32, 32, 32) : RGB(255, 255, 255);
    if (g_editBrush) DeleteObject(g_editBrush);
    g_editBrush = CreateSolidBrush(g_editPaper);
    g_edit = CreateWindowExW(0, L"EDIT", NameOf(device).c_str(),
        WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, x, y, w, h, g_fly, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_edit) return;
    SetWindowTheme(g_edit, L"", L"");
    SendMessageW(g_edit, EM_SETLIMITTEXT, 64, 0);
    g_editFont = CreateFontW(-(int)S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)g_editFont, TRUE);
    g_editProc = (WNDPROC)SetWindowLongPtrW(g_edit, GWLP_WNDPROC, (LONG_PTR)EditProc);
    int length = GetWindowTextLengthW(g_edit);
    SendMessageW(g_edit, EM_SETSEL, length, length);
    SetFocus(g_edit);
}

void FollowMenu() {
    using SetMode = int(WINAPI*)(int);
    using Flush = void(WINAPI*)();
    static HMODULE uxtheme = LoadLibraryW(L"uxtheme.dll");
    if (!uxtheme) return;
    static auto setMode = (SetMode)GetProcAddress(uxtheme, MAKEINTRESOURCEA(135));
    static auto flush = (Flush)GetProcAddress(uxtheme, MAKEINTRESOURCEA(136));
    if (setMode) setMode(SystemDark() ? 2 : 3);
    if (flush) flush();
}

void RowMenu(const std::wstring& key) {
    Device device{};
    bool found = false;
    for (auto& d : StripDevices())
        if (d.key == key) { device = d; found = true; }
    if (!found) return;
    FollowMenu();
    enum { kRename = 1, kMouse = 10, kKeyboard, kHeadset, kGamepad, kBluetooth, kDevice, kA10 = 20, kA15, kA20, kA30, kFollow, kReset = 30 };
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kRename, L"重命名");
    HMENU icons = CreatePopupMenu();
    AppendMenuW(icons, MF_STRING, kMouse, L"鼠标");
    AppendMenuW(icons, MF_STRING, kKeyboard, L"键盘");
    AppendMenuW(icons, MF_STRING, kHeadset, L"耳机");
    AppendMenuW(icons, MF_STRING, kGamepad, L"手柄");
    AppendMenuW(icons, MF_STRING, kBluetooth, L"蓝牙");
    AppendMenuW(icons, MF_STRING, kDevice, L"通用设备");
    std::wstring icon = IconOf(key);
    if (icon.empty()) icon = device.kind;
    UINT iconId = icon == L"mouse" ? kMouse : icon == L"keyboard" ? kKeyboard : icon == L"headset" ? kHeadset
        : icon == L"gamepad" || icon == L"dualsense" || icon == L"xbox" || icon == L"controller" ? kGamepad
        : icon == L"bluetooth" ? kBluetooth : icon == L"device" ? kDevice : 0;
    if (iconId) CheckMenuRadioItem(icons, kMouse, kDevice, iconId, MF_BYCOMMAND);
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)icons, L"图标");
    HMENU alert = CreatePopupMenu();
    AppendMenuW(alert, MF_STRING, kA10, L"10%");
    AppendMenuW(alert, MF_STRING, kA15, L"15%");
    AppendMenuW(alert, MF_STRING, kA20, L"20%");
    AppendMenuW(alert, MF_STRING, kA30, L"30%");
    AppendMenuW(alert, MF_STRING, kFollow, L"跟随全局");
    if (!AlertCustom(key)) CheckMenuRadioItem(alert, kA10, kFollow, kFollow, MF_BYCOMMAND);
    else {
        int n = AlertFor(key);
        UINT id = n == 10 ? kA10 : n == 15 ? kA15 : n == 20 ? kA20 : n == 30 ? kA30 : 0;
        if (id) CheckMenuRadioItem(alert, kA10, kFollow, id, MF_BYCOMMAND);
    }
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)alert, L"这台的阈值");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kReset, L"恢复默认");
    POINT at;
    GetCursorPos(&at);
    SetForegroundWindow(g_fly);
    UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, at.x, at.y, g_fly, nullptr);
    PostMessageW(g_fly, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (cmd == kRename) {
        for (auto& t : g_targets)
            if (t.zone == Zone::Row && t.key == key) BeginRename(t);
    } else if (cmd == kMouse) IconPut(key, L"mouse");
    else if (cmd == kKeyboard) IconPut(key, L"keyboard");
    else if (cmd == kHeadset) IconPut(key, L"headset");
    else if (cmd == kGamepad) IconPut(key, L"gamepad");
    else if (cmd == kBluetooth) IconPut(key, L"bluetooth");
    else if (cmd == kDevice) IconPut(key, L"device");
    else if (cmd == kA10) AlertPut(key, 10);
    else if (cmd == kA15) AlertPut(key, 15);
    else if (cmd == kA20) AlertPut(key, 20);
    else if (cmd == kA30) AlertPut(key, 30);
    else if (cmd == kFollow) AlertPut(key, 0);
    else if (cmd == kReset) {
        AliasPut(key, L"");
        IconPut(key, L"");
        AlertPut(key, 0);
    }
    if (cmd && cmd != kRename && g_fly) InvalidateRect(g_fly, nullptr, FALSE);
    if (cmd && cmd != kRename) StripRepaint();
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
    case WM_APP + 4:
        CloseEdit();
        InvalidateRect(hwnd, nullptr, FALSE);
        StripRepaint();
        return 0;
    case WM_RBUTTONUP: {
        int hit = TargetAt(lp);
        if (hit >= 0 && g_targets[hit].zone == Zone::Row) RowMenu(g_targets[hit].key);
        return 0;
    }
    case WM_PAINT:
        Paint(hwnd);
        return 0;
    case WM_CTLCOLOREDIT:
        if ((HWND)lp == g_edit && g_editBrush) {
            SetTextColor((HDC)wp, g_editInk);
            SetBkColor((HDC)wp, g_editPaper);
            return (LRESULT)g_editBrush;
        }
        break;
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
    g_fly = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"设备电量", WS_POPUP | WS_CLIPCHILDREN,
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
