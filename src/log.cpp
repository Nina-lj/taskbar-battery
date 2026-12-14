#include "app.h"

#include <cstdio>
#include <mutex>

namespace {
std::mutex g_log;
}

int64_t NowMs() { return (int64_t)GetTickCount64(); }

std::wstring DataDir() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    std::wstring dir = n ? buf : L".";
    dir += L"\\TaskbarBattery";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring ExePath() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

static void WriteRaw(const std::wstring& line) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t stamp[16];
    swprintf(stamp, 16, L"%02u:%02u:%02u ", st.wHour, st.wMinute, st.wSecond);
    std::wstring path = DataDir() + L"\\taskbar-battery.log";
    std::lock_guard<std::mutex> lock(g_log);
    FILE* file = _wfopen(path.c_str(), L"ab");
    if (!file) return;
    std::wstring text = stamp + line + L"\r\n";
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8(bytes, 0);
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), utf8.data(), bytes, nullptr, nullptr);
    fwrite(utf8.data(), 1, utf8.size(), file);
    fclose(file);
}

void LogLine(const std::wstring& line) { WriteRaw(line); }

void LogLine(const std::string& line) {
    std::wstring wide(line.begin(), line.end());
    WriteRaw(wide);
}
