#include "app.h"

#include <atomic>
#include <cstdio>
#include <objbase.h>
#include <shellapi.h>
#include <thread>

namespace {

NOTIFYICONDATAW g_nid{};
HICON g_icon = nullptr;
int64_t g_nextPoll = 0;
std::atomic<bool> g_polling{false};

void PollOnce() {
    if (g_polling.exchange(true)) return;
    std::thread([] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto devices = CollectDevices();
        SetSnapshot(devices);
        HistoryObserve(devices);
        CoUninitialize();
        g_polling = false;
    }).detach();
}

}  // namespace

void PollNow() { PollOnce(); }
bool PollBusy() { return g_polling; }

namespace {

void DpiAware() {
    using SetCtx = BOOL(WINAPI*)(HANDLE);
    auto set = (SetCtx)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (set) set((HANDLE)-4);
}

void TrayTip() {
    std::wstring tip = L"任务栏电量";
    std::wstring line;
    for (auto& d : StripDevices()) {
        if (!line.empty()) line += L"  ";
        line += NameOf(d) + L" ";
        line += d.percent < 0 ? L"—" : std::to_wstring(d.percent) + L"%";
    }
    if (!line.empty()) tip = line.size() > 120 ? line.substr(0, 120) : line;
    wcsncpy(g_nid.szTip, tip.c_str(), 127);
    g_nid.szTip[127] = 0;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

void PrintJson(const std::vector<Device>& devices) {
    AttachConsole(ATTACH_PARENT_PROCESS);
    FILE* out = freopen("CONOUT$", "w", stdout);
    if (!out) out = stdout;
    std::wstring json = L"[\n";
    for (size_t i = 0; i < devices.size(); i++) {
        auto& d = devices[i];
        json += L"  {\"key\":\"" + d.key + L"\",\"name\":\"" + d.name + L"\",\"kind\":\"" + d.kind +
            L"\",\"percent\":" + std::to_wstring(d.percent) +
            L",\"charging\":" + (d.charging ? L"true" : L"false") +
            L",\"live\":" + (d.live ? L"true" : L"false") +
            L",\"via\":\"" + d.via + L"\"}" + (i + 1 == devices.size() ? L"" : L",") + L"\n";
    }
    json += L"]\n";
    int bytes = WideCharToMultiByte(CP_UTF8, 0, json.c_str(), (int)json.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8(bytes, '\0');
    WideCharToMultiByte(CP_UTF8, 0, json.c_str(), (int)json.size(), utf8.data(), bytes, nullptr, nullptr);
    fwrite(utf8.data(), 1, utf8.size(), out);
    fflush(out);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    DpiAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    LoadSettings();
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool once = false;
    for (int i = 1; i < argc; i++)
        if (_wcsicmp(argv[i], L"--once") == 0) once = true;
    LocalFree(argv);
    if (once) {
        auto devices = CollectDevices();
        PrintJson(devices);
        CoUninitialize();
        return 0;
    }
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\TaskbarBattery.Single");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    if (!StartupEnabled()) StartupSet(true);
    CO_MTA_USAGE_COOKIE mta = nullptr;
    CoIncrementMTAUsage(&mta);

    g_icon = (HICON)LoadImageW(inst, L"APPICON", IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    if (!g_icon) g_icon = LoadIconW(nullptr, IDI_APPLICATION);
    g_nid.cbSize = sizeof(g_nid);
    StripOpen();
    g_nid.hWnd = StripHwnd();
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    g_nid.uCallbackMessage = WM_APP + 1;
    g_nid.hIcon = g_icon;
    wcscpy(g_nid.szTip, L"任务栏电量");
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    PollOnce();
    g_nextPoll = NowMs() + Cfg().pollSeconds * 1000LL;

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (NowMs() >= g_nextPoll) {
            PollOnce();
            TrayTip();
            g_nextPoll = NowMs() + Cfg().pollSeconds * 1000LL;
        }
    }
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    StripClose();
    if (g_icon) DestroyIcon(g_icon);
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    CoUninitialize();
    return 0;
}
