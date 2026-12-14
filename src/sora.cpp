#include "app.h"

#include <cstdio>

namespace {

constexpr uint16_t kVid = 0x093A;
constexpr uint16_t kReceiver = 0xEB02;
constexpr uint16_t kCable = 0xE010;
int g_last = -1;
bool g_charge = false;
int64_t g_at = 0;
std::wstring g_via;
bool g_loaded = false;

std::wstring CachePath() { return DataDir() + L"\\sora.json"; }

void SaveCache() {
    if (g_last < 0) return;
    FILE* file = _wfopen(CachePath().c_str(), L"wb");
    if (!file) return;
    fprintf(file, "{\"percent\":%d,\"charging\":%s,\"via\":\"%ls\"}\n", g_last, g_charge ? "true" : "false", g_via.c_str());
    fclose(file);
}

void LoadCache() {
    if (g_loaded) return;
    g_loaded = true;
    FILE* file = _wfopen(CachePath().c_str(), L"rb");
    if (!file) return;
    char buf[256] = {};
    fread(buf, 1, sizeof(buf) - 1, file);
    fclose(file);
    int percent = -1;
    char charging[8] = {};
    char via[64] = {};
    if (sscanf(buf, "{\"percent\":%d,\"charging\":%7[^,],\"via\":\"%63[^\"]", &percent, charging, via) >= 1 && percent >= 0) {
        g_last = percent;
        g_charge = strncmp(charging, "true", 4) == 0;
        wchar_t wide[64];
        MultiByteToWideChar(CP_UTF8, 0, via, -1, wide, 64);
        g_via = wide;
        g_at = NowMs();
    }
}

Device View(int percent, bool charging, bool live, const std::wstring& via) {
    Device d;
    d.key = L"sora-v3";
    d.name = L"Sora V3";
    d.kind = L"mouse";
    d.percent = percent;
    d.charging = charging;
    d.full = charging && percent == 100;
    d.live = live;
    d.via = via;
    return d;
}

int Query(HANDLE handle, int featureLength, uint8_t command) {
    int size = featureLength >= 16 && featureLength <= 64 ? featureLength : 16;
    std::vector<uint8_t> packet(size);
    packet[0] = 0x06;
    packet[1] = command;
    packet[4] = 0x01;
    for (int attempt = 0; attempt < 4; attempt++) {
        if (!hiddev::SetFeature(handle, packet.data(), size)) return -1;
        Sleep(attempt == 0 ? 30 : 60);
        std::vector<uint8_t> reply(size);
        reply[0] = 0x06;
        if (!hiddev::GetFeature(handle, reply.data(), size)) continue;
        if (reply.size() >= 9 && reply[0] == 0x06 && reply[1] == command) return reply[8];
    }
    return -1;
}

bool TryRead(const HidInfo& col, int& percent, bool& charging) {
    HANDLE handle = hiddev::Open(col.path, false);
    if (handle == INVALID_HANDLE_VALUE) {
        LogLine(L"sora open failed");
        return false;
    }
    int level = Query(handle, col.featureLength, 0x12);
    if (level < 0 || level > 100) {
        hiddev::Close(handle);
        return false;
    }
    percent = level;
    int flag = Query(handle, col.featureLength, 0x11);
    charging = flag > 0;
    hiddev::Close(handle);
    return true;
}

}  // namespace

std::vector<Device> ReadSora() {
    LoadCache();
    auto cols = hiddev::EnumerateVid(kVid);
    std::vector<HidInfo> use;
    for (auto& d : cols)
        if (d.usagePage == 0xFF01 && d.usage == 0x0001 && (d.pid == kCable || d.pid == kReceiver)) use.push_back(d);
    std::sort(use.begin(), use.end(), [](const HidInfo& a, const HidInfo& b) { return (a.pid == kCable) > (b.pid == kCable); });
    if (use.empty()) return {};
    for (auto& col : use) {
        int percent = 0;
        bool charging = false;
        if (!TryRead(col, percent, charging)) continue;
        g_last = percent;
        g_charge = charging;
        g_at = NowMs();
        g_via = col.pid == kCable ? L"USB" : L"2.4 GHz";
        SaveCache();
        wchar_t line[128];
        swprintf(line, 128, L"sora %d%% charging=%ls via=%ls", percent, charging ? L"True" : L"False", g_via.c_str());
        LogLine(line);
        return { View(percent, charging, true, g_via) };
    }
    if (g_last >= 0 && NowMs() - g_at < 1800 * 1000)
        return { View(g_last, false, false, g_via) };
    std::wstring via = use[0].pid == kCable ? L"USB" : L"2.4 GHz";
    return { View(-1, false, false, via) };
}
