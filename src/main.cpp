#include "app.h"
#include "version.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <thread>
#include <unordered_map>
#include <winhttp.h>

namespace {

NOTIFYICONDATAW g_nid{};
HICON g_icon = nullptr;
int64_t g_nextPoll = 0;
int64_t g_kicks[3] = {};
int64_t g_lastKick = 0;
int64_t g_tipAt = -1;
std::atomic<bool> g_polling{false};
std::atomic<bool> g_again{false};

void PollOnce(bool force = false) {
    if (g_polling.exchange(true)) {
        if (force) g_again = true;
        return;
    }
    std::thread([] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        do {
            auto devices = CollectDevices();
            SetSnapshot(devices);
            HistoryObserve(devices);
            if (HWND hwnd = StripHwnd()) PostMessageW(hwnd, kSnapshotMsg, 0, 0);
        } while (g_again.exchange(false));
        CoUninitialize();
        g_polling = false;
        if (g_again.exchange(false)) PollOnce(true);
    }).detach();
}

void Kick() {
    int64_t now = NowMs();
    if (!g_kicks[0]) g_kicks[0] = now + 1500;
    g_kicks[1] = now + 5000;
    g_kicks[2] = now + 12000;
}

int64_t NextDeadline() {
    int64_t next = g_nextPoll;
    for (int64_t at : g_kicks)
        if (at) next = std::min(next, std::max(at, g_lastKick + 3000));
    return next;
}

void RunDeadlines() {
    int64_t now = NowMs();
    bool due = false;
    for (int64_t& at : g_kicks)
        if (at && now >= at && now >= g_lastKick + 3000) {
            at = 0;
            due = true;
        }
    if (due) {
        LogLine(L"device change: poll");
        g_lastKick = now;
        g_nextPoll = now + Cfg().pollSeconds * 1000LL;
        PollOnce(true);
    } else if (now >= g_nextPoll) {
        g_nextPoll = now + Cfg().pollSeconds * 1000LL;
        PollOnce();
    }
}

}  // namespace

void PollNow() { PollOnce(true); }
bool PollBusy() { return g_polling; }

namespace {

struct Arm {
    bool alerted = false;
    bool full = false;
    bool seen = false;
};

std::unordered_map<std::wstring, Arm> g_arm;
std::mutex g_upMu;
bool g_upManual = false;
bool g_upReady = false;
bool g_upBusy = false;
int g_upNote = 0;
int64_t g_upStamp = 0;
std::wstring g_upVer, g_upUrl;

void Balloon(const std::wstring& text) {
    g_nid.uFlags = NIF_INFO | NIF_ICON | NIF_TIP | NIF_MESSAGE;
    wcsncpy(g_nid.szInfoTitle, L"任务栏电量", 63);
    g_nid.szInfoTitle[63] = 0;
    wcsncpy(g_nid.szInfo, text.c_str(), 255);
    g_nid.szInfo[255] = 0;
    g_nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
}

std::string HttpGet(const wchar_t* host, const wchar_t* path, size_t cap = 1024 * 1024) {
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
    HINTERNET ses = WinHttpOpen(L"TaskbarBattery", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) ses = WinHttpOpen(L"TaskbarBattery", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return {};
    WinHttpSetTimeouts(ses, 8000, 8000, 8000, 8000);
    HINTERNET con = WinHttpConnect(ses, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    std::string body;
    const wchar_t* headers = L"Accept: application/vnd.github+json\r\nUser-Agent: TaskbarBattery\r\n";
    if (req && WinHttpSendRequest(req, headers, (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(req, &avail) && avail) {
            std::string chunk(avail, 0);
            DWORD read = 0;
            if (!WinHttpReadData(req, chunk.data(), avail, &read) || !read) break;
            chunk.resize(read);
            body += chunk;
            if (body.size() > cap) break;
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    return body;
}

std::string JsonString(const std::string& json, size_t from, const char* key) {
    auto at = json.find(std::string("\"") + key + "\"", from);
    if (at == std::string::npos) return {};
    at = json.find(':', at);
    if (at == std::string::npos) return {};
    at = json.find('"', at + 1);
    if (at == std::string::npos) return {};
    std::string out;
    for (size_t i = at + 1; i < json.size(); i++) {
        if (json[i] == '\\' && i + 1 < json.size()) {
            out.push_back(json[++i]);
            continue;
        }
        if (json[i] == '"') break;
        out.push_back(json[i]);
    }
    return out;
}

bool SetupName(const std::string& url) {
    auto slash = url.rfind('/');
    std::string name = slash == std::string::npos ? url : url.substr(slash + 1);
    const std::string head = "TaskbarBattery-";
    const std::string tail = "-Setup.exe";
    return name.size() > head.size() + tail.size() && name.compare(0, head.size(), head) == 0 &&
        name.compare(name.size() - tail.size(), tail.size(), tail) == 0;
}

bool ParseVer(std::string tag, int& major, int& minor, int& patch) {
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.erase(tag.begin());
    major = minor = patch = 0;
    return sscanf(tag.c_str(), "%d.%d.%d", &major, &minor, &patch) == 3;
}

bool Newer(int major, int minor, int patch) {
    if (major != TB_VERSION_MAJOR) return major > TB_VERSION_MAJOR;
    if (minor != TB_VERSION_MINOR) return minor > TB_VERSION_MINOR;
    return patch > TB_VERSION_PATCH;
}

std::wstring WidenUtf(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
    return out;
}

bool Download(const std::wstring& url, const std::wstring& path) {
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    wchar_t host[256]{}, file[1024]{};
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = file;
    parts.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return false;
    std::string bytes = HttpGet(host, file, 32 * 1024 * 1024);
    if (bytes.size() < 1024) return false;
    FILE* out = _wfopen(path.c_str(), L"wb");
    if (!out) return false;
    size_t n = fwrite(bytes.data(), 1, bytes.size(), out);
    fclose(out);
    return n == bytes.size();
}

}  // namespace

void AlertsOnSnapshot() {
    for (auto& d : CopySnapshot()) {
        auto& arm = g_arm[d.key];
        if (!d.live || d.offline || d.percent < 0) continue;
        int line = AlertFor(d.key);
        if (d.percent <= line && !d.charging && !arm.alerted) {
            Balloon(NameOf(d) + L" 电量 " + std::to_wstring(d.percent) + L"%");
            arm.alerted = true;
        }
        if (d.percent > line) arm.alerted = false;
        if (Cfg().notifyFull && d.full && arm.seen && !arm.full) Balloon(NameOf(d) + L" 已充满");
        arm.full = d.full;
        arm.seen = true;
    }
}

void UpdateCheck(bool manual) {
    {
        std::lock_guard<std::mutex> lock(g_upMu);
        if (g_upBusy) return;
        g_upBusy = true;
        g_upManual = manual;
    }
    std::thread([] {
        int note = 1;
        bool ready = false;
        std::wstring ver, url;
        std::string json = HttpGet(L"api.github.com", L"/repos/Nina-lj/taskbar-battery/releases/latest");
        std::string tag = JsonString(json, 0, "tag_name");
        int major = 0, minor = 0, patch = 0;
        if (json.empty()) note = 1;
        else if (tag.empty() || !ParseVer(tag, major, minor, patch)) note = 2;
        else if (!Newer(major, minor, patch)) note = 3;
        else {
            const std::string prefix = "https://github.com/Nina-lj/taskbar-battery/releases/download/";
            size_t at = 0;
            std::string asset;
            while ((at = json.find("\"browser_download_url\"", at)) != std::string::npos) {
                std::string candidate = JsonString(json, at, "browser_download_url");
                at += 20;
                if (candidate.compare(0, prefix.size(), prefix) == 0 && SetupName(candidate)) {
                    asset = candidate;
                    break;
                }
            }
            if (asset.empty()) note = 2;
            else {
                note = 4;
                ready = true;
                ver = WidenUtf(tag);
                if (!ver.empty() && (ver[0] == L'v' || ver[0] == L'V')) ver.erase(ver.begin());
                url = WidenUtf(asset);
            }
        }
        {
            std::lock_guard<std::mutex> lock(g_upMu);
            g_upNote = note;
            g_upStamp = UnixNow();
            g_upReady = ready;
            if (ready) {
                g_upVer = ver;
                g_upUrl = url;
            }
            g_upBusy = false;
        }
        if (HWND hwnd = StripHwnd()) PostMessageW(hwnd, kUpdateMsg, 0, 0);
    }).detach();
}

void UpdateInstall() {
    std::wstring url, ver;
    {
        std::lock_guard<std::mutex> lock(g_upMu);
        if (!g_upReady || g_upBusy || g_upUrl.empty()) return;
        g_upBusy = true;
        url = g_upUrl;
        ver = g_upVer;
    }
    std::thread([url, ver] {
        wchar_t temp[MAX_PATH];
        DWORD n = GetTempPathW(MAX_PATH, temp);
        std::wstring path = n ? std::wstring(temp, n) : L".\\";
        path += L"TaskbarBattery-" + ver + L"-Setup.exe";
        bool ok = Download(url, path);
        if (ok) ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        {
            std::lock_guard<std::mutex> lock(g_upMu);
            g_upBusy = false;
            if (!ok) g_upNote = 5;
        }
        if (!ok)
            if (HWND hwnd = StripHwnd()) PostMessageW(hwnd, kUpdateMsg, 0, 0);
    }).detach();
}

void UpdatePump() {
    int note = 0;
    bool manual = false;
    std::wstring ver;
    int64_t stamp = 0;
    {
        std::lock_guard<std::mutex> lock(g_upMu);
        note = g_upNote;
        g_upNote = 0;
        manual = g_upManual;
        ver = g_upVer;
        stamp = g_upStamp;
        g_upStamp = 0;
    }
    if (stamp) UpdateSeenSet(stamp);
    if (note == 4) Balloon(L"发现新版本 " + ver);
    else if (note == 5) Balloon(L"下载更新失败");
    else if (manual && note == 1) Balloon(L"检查更新失败");
    else if (manual && note == 2) Balloon(L"没有已发布的版本");
    else if (manual && note == 3) Balloon(L"已是最新版本");
}

bool UpdateReady() {
    std::lock_guard<std::mutex> lock(g_upMu);
    return g_upReady && !g_upVer.empty();
}

std::wstring UpdateOffer() {
    std::lock_guard<std::mutex> lock(g_upMu);
    return g_upVer;
}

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
    SetCurrentProcessExplicitAppUserModelID(L"TaskbarBattery");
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
    if (UnixNow() - UpdateSeen() >= 6 * 3600) UpdateCheck(false);
    WatchDevices(GetCurrentThreadId());

    MSG msg{};
    for (bool running = true; running;) {
        int64_t wait = std::max<int64_t>(0, NextDeadline() - NowMs());
        MsgWaitForMultipleObjects(0, nullptr, FALSE, (DWORD)std::min<int64_t>(wait, 60000), QS_ALLINPUT);
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = false;
                break;
            }
            if (!msg.hwnd && msg.message == kDeviceChanged) {
                Kick();
                WatchRadio();
                continue;
            }
            if (!msg.hwnd && msg.message == kRadioChanged) {
                WatchRadio();
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        RunDeadlines();
        if (SnapshotAt() != g_tipAt) {
            g_tipAt = SnapshotAt();
            TrayTip();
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
