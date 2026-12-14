#include "app.h"

#include <unordered_set>

namespace {

std::unordered_set<std::wstring> g_enhanced;
bool g_logged = false;

bool Parse(const uint8_t* report, int length, bool bluetooth, int& percent, bool& charging, bool& full) {
    percent = 0;
    charging = false;
    full = false;
    if (length < 10) return false;
    int at = report[0] == 0x01 ? 53 : report[0] == 0x31 ? 54 : -1;
    if (at < 0 || length <= at || (bluetooth && report[0] == 0x01)) return false;
    int level = report[at] & 0x0F;
    int state = report[at] >> 4;
    if (level > 10) return false;
    percent = level * 10 + 5;
    if (percent > 100) percent = 100;
    charging = state == 0x1 || state == 0x2;
    full = state == 0x2;
    if (full) percent = 100;
    return true;
}

void NoteInput(const uint8_t* buf, int n) {
    int o = buf[0] == 0x31 ? 2 : 0;
    if (n < o + 10) return;
    bool stick = false;
    for (int i = 0; i < 4; i++)
        if (abs(buf[o + 1 + i] - 128) > 24) stick = true;
    int face = buf[o + 8];
    bool buttons = (face & 0x0F) != 8 || (face & 0xF0) != 0 || buf[o + 9] != 0;
    bool triggers = buf[o + 5] > 10 || buf[o + 6] > 10;
    if (stick || buttons || triggers) ActivityTouch(L"dualsense");
}

Device Make(int percent, bool charging, bool full, bool live, const wchar_t* via) {
    Device d;
    d.key = L"dualsense";
    d.name = L"DualSense";
    d.kind = L"dualsense";
    d.percent = percent;
    d.charging = charging;
    d.full = full;
    d.live = live;
    d.via = via;
    return d;
}

}  // namespace

std::vector<Device> ReadDualSense() {
    auto cols = hiddev::EnumerateVid(0x054C);
    std::vector<HidInfo> pads;
    for (auto& d : cols)
        if (d.pid == 0x0CE6 && d.usagePage == 0x01 && d.usage == 0x05) pads.push_back(d);
    std::sort(pads.begin(), pads.end(), [](const HidInfo& a, const HidInfo& b) { return a.inputLength > b.inputLength; });
    if (pads.empty()) {
        if (!g_logged) {
            g_logged = true;
            auto seen = hiddev::EnumerateVid(0x054C);
            wchar_t line[64];
            swprintf(line, 64, L"dualsense: no gamepad collection, hid=%d", (int)seen.size());
            LogLine(line);
        }
        return {};
    }
    g_logged = false;
    auto& col = pads[0];
    bool bluetooth = col.bluetooth || col.inputLength > 64;
    const wchar_t* via = bluetooth ? L"Bluetooth" : L"USB";
    HANDLE handle = hiddev::Open(col.path, true);
    if (handle == INVALID_HANDLE_VALUE) {
        LogLine(L"dualsense open failed");
        return { Make(-1, false, false, false, via) };
    }
    hiddev::SetInputBuffers(handle, 32);
    uint8_t buf[128];
    int percent = 0;
    bool charging = false, full = false, got = false;
    for (int i = 0; i < 6 && !got; i++) {
        int n = 0;
        if (!hiddev::ReadReport(handle, buf, 128, 80, n)) continue;
        if (!Parse(buf, n, bluetooth, percent, charging, full)) continue;
        NoteInput(buf, n);
        ActivitySee(L"dualsense");
        wchar_t line[96];
        swprintf(line, 96, L"dualsense %d%% charging=%ls full=%ls", percent, charging ? L"True" : L"False", full ? L"True" : L"False");
        LogLine(line);
        got = true;
    }
    if (!got && bluetooth && Cfg().dualsenseBluetoothBattery && g_enhanced.insert(col.path).second) {
        for (int size : {64, 48, 41}) {
            std::vector<uint8_t> feature(size);
            feature[0] = 0x05;
            if (hiddev::GetFeature(handle, feature.data(), size)) {
                LogLine(L"dualsense switched to full reports");
                break;
            }
        }
    }
    hiddev::Close(handle);
    if (!got) return { Make(-1, false, false, false, via) };
    return { Make(percent, charging, full, true, via) };
}
