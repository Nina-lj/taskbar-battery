#include "gfx.h"
#include "version.h"

namespace {

enum : UINT {
    kStyleIcon = 100,
    kStyleBar,
    kStyleRing,
    kStyleCompact,
    kPercentSign = 110,
    kBrandColors,
    kDimSleeping,
    kBackplate,
    kShowDisconnected,
    kPoll15 = 120,
    kPoll30,
    kPoll60,
    kStartup = 130,
    kResetPosition,
    kMicHotkeys,
    kRecordHistory,
    kClearHistory,
    kDualSense = 150,
    kAlert10 = 160,
    kAlert15,
    kAlert20,
    kAlert30,
    kNotifyFull,
    kCheckUpdate = 170,
    kInstallUpdate,
    kQuit = 199,
};

HWND Host() {
    static HWND host = nullptr;
    if (host) return host;
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"TaskbarBatteryMenuHost";
    RegisterClassW(&wc);
    host = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0,
        nullptr, nullptr, wc.hInstance, nullptr);
    return host;
}

void FollowSystemTheme() {
    using SetMode = int(WINAPI*)(int);
    using Flush = void(WINAPI*)();
    static HMODULE uxtheme = LoadLibraryW(L"uxtheme.dll");
    if (!uxtheme) return;
    static auto setMode = (SetMode)GetProcAddress(uxtheme, MAKEINTRESOURCEA(135));
    static auto flush = (Flush)GetProcAddress(uxtheme, MAKEINTRESOURCEA(136));
    if (setMode) setMode(gfx::SystemDark() ? 2 : 3);
    if (flush) flush();
}

void Item(HMENU menu, UINT id, const wchar_t* text, bool checked = false) {
    AppendMenuW(menu, MF_STRING | (checked ? MF_CHECKED : 0), id, text);
}

void Separator(HMENU menu) { AppendMenuW(menu, MF_SEPARATOR, 0, nullptr); }

UINT StyleId() {
    auto& style = Cfg().style;
    if (style == L"bar") return kStyleBar;
    if (style == L"ring") return kStyleRing;
    if (style == L"compact") return kStyleCompact;
    return kStyleIcon;
}

void Apply(UINT id) {
    auto& s = Cfg();
    switch (id) {
    case kStyleIcon: s.style = L"icon"; break;
    case kStyleBar: s.style = L"bar"; break;
    case kStyleRing: s.style = L"ring"; break;
    case kStyleCompact: s.style = L"compact"; break;
    case kPercentSign: s.showPercentSign = !s.showPercentSign; break;
    case kBrandColors: s.brandColors = !s.brandColors; break;
    case kDimSleeping: s.dimSleeping = !s.dimSleeping; break;
    case kBackplate: s.textBackdrop = !s.textBackdrop; break;
    case kShowDisconnected: s.showDisconnected = !s.showDisconnected; break;
    case kPoll15: s.pollSeconds = 15; break;
    case kPoll30: s.pollSeconds = 30; break;
    case kPoll60: s.pollSeconds = 60; break;
    case kResetPosition: s.along = -1; break;
    case kMicHotkeys: s.micHotkeys = !s.micHotkeys; break;
    case kRecordHistory: s.recordHistory = !s.recordHistory; break;
    case kDualSense: s.dualsenseBluetoothBattery = !s.dualsenseBluetoothBattery; break;
    case kAlert10: s.defaultAlert = 10; break;
    case kAlert15: s.defaultAlert = 15; break;
    case kAlert20: s.defaultAlert = 20; break;
    case kAlert30: s.defaultAlert = 30; break;
    case kNotifyFull: s.notifyFull = !s.notifyFull; break;
    case kStartup: StartupSet(!StartupEnabled()); return;
    case kClearHistory: HistoryClear(); return;
    default: return;
    }
    SaveSettings();
    if (StripHwnd()) HotkeyAttach(StripHwnd());
    StripRepaint();
}

}  // namespace

void ShowMenu(HWND, POINT screen) {
    FollowSystemTheme();
    auto& s = Cfg();
    HMENU menu = CreatePopupMenu();

    HMENU look = CreatePopupMenu();
    Item(look, kStyleIcon, L"图标 + 百分比");
    Item(look, kStyleBar, L"图标 + 电池 + 百分比");
    Item(look, kStyleRing, L"环形进度");
    Item(look, kStyleCompact, L"上下排列");
    CheckMenuRadioItem(look, kStyleIcon, kStyleCompact, StyleId(), MF_BYCOMMAND);
    Separator(look);
    Item(look, kPercentSign, L"显示百分号", s.showPercentSign);
    Item(look, kBrandColors, L"手柄使用品牌色", s.brandColors);
    Item(look, kDimSleeping, L"休眠设备变淡", s.dimSleeping);
    Item(look, kBackplate, L"显示底板", s.textBackdrop);
    Item(look, kShowDisconnected, L"显示已断开的设备", s.showDisconnected);
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)look, L"外观");

    HMENU poll = CreatePopupMenu();
    Item(poll, kPoll15, L"每 15 秒");
    Item(poll, kPoll30, L"每 30 秒");
    Item(poll, kPoll60, L"每 60 秒");
    CheckMenuRadioItem(poll, kPoll15, kPoll60, s.pollSeconds >= 60 ? kPoll60 : s.pollSeconds >= 30 ? kPoll30 : kPoll15, MF_BYCOMMAND);
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)poll, L"刷新频率");

    HMENU alert = CreatePopupMenu();
    Item(alert, kAlert10, L"10%");
    Item(alert, kAlert15, L"15%");
    Item(alert, kAlert20, L"20%");
    Item(alert, kAlert30, L"30%");
    UINT alertId = s.defaultAlert >= 30 ? kAlert30 : s.defaultAlert >= 20 ? kAlert20 : s.defaultAlert >= 15 ? kAlert15 : kAlert10;
    CheckMenuRadioItem(alert, kAlert10, kAlert30, alertId, MF_BYCOMMAND);
    Separator(alert);
    Item(alert, kNotifyFull, L"充满时提醒", s.notifyFull);
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)alert, L"低电量提醒");

    Separator(menu);
    Item(menu, kDualSense, L"通过蓝牙读取 DualSense 电量", s.dualsenseBluetoothBattery);
    Item(menu, kMicHotkeys, L"静音快捷键\tCtrl+Alt+Shift+M / D", s.micHotkeys);
    Item(menu, kRecordHistory, L"记录电量历史", s.recordHistory);
    Item(menu, kClearHistory, L"清除电量历史");
    Separator(menu);
    Item(menu, kResetPosition, L"移回通知区旁边");
    Item(menu, kStartup, L"开机自动启动", StartupEnabled());
    Separator(menu);
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, (std::wstring(L"版本 ") + TB_VERSION_WSTR).c_str());
    if (UpdateReady()) Item(menu, kInstallUpdate, (std::wstring(L"更新到 ") + UpdateOffer()).c_str());
    else Item(menu, kCheckUpdate, L"检查更新");
    Separator(menu);
    Item(menu, kQuit, L"退出");

    HWND host = Host();
    SetForegroundWindow(host);
    UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, screen.x, screen.y, host, nullptr);
    PostMessageW(host, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (cmd == kQuit) PostQuitMessage(0);
    else if (cmd == kCheckUpdate) UpdateCheck(true);
    else if (cmd == kInstallUpdate) UpdateInstall();
    else if (cmd) Apply(cmd);
}
