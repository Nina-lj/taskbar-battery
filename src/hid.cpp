#include "app.h"

#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>

#include <cstring>

namespace {

constexpr uint32_t kPresent = 0x2;
constexpr uint32_t kIface = 0x10;
constexpr uint32_t kRead = 0x80000000;
constexpr uint32_t kWrite = 0x40000000;
constexpr uint32_t kShareR = 1;
constexpr uint32_t kShareW = 2;
constexpr uint32_t kOpen = 3;
constexpr uint32_t kOverlapped = 0x40000000;
constexpr int kHidOk = 0x00110000;

bool ContainsI(const std::wstring& s, const wchar_t* token) {
    return s.find(token) != std::wstring::npos || [&] {
        std::wstring a = s, b = token;
        for (auto& c : a) c = towlower(c);
        for (auto& c : b) c = towlower(c);
        return a.find(b) != std::wstring::npos;
    }();
}

std::wstring DetailPath(HDEVINFO set, SP_DEVICE_INTERFACE_DATA& data) {
    DWORD need = 0;
    SetupDiGetDeviceInterfaceDetailW(set, &data, nullptr, 0, &need, nullptr);
    if (need < 8) return L"";
    std::vector<uint8_t> buf(need);
    auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
    detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
    if (!SetupDiGetDeviceInterfaceDetailW(set, &data, detail, need, nullptr, nullptr)) return L"";
    return detail->DevicePath;
}

bool MatchesVid(const std::wstring& path, uint16_t vid) {
    wchar_t hex[8];
    swprintf(hex, 8, L"%04x", vid);
    std::wstring under = L"vid_";
    under += hex;
    std::wstring amp = L"vid&0002";
    amp += hex;
    std::wstring low = path;
    for (auto& c : low) c = towlower(c);
    return low.find(under) != std::wstring::npos || low.find(amp) != std::wstring::npos;
}

std::wstring ProductName(HANDLE handle) {
    wchar_t buf[128] = {};
    if (!HidD_GetProductString(handle, buf, sizeof(buf))) return L"";
    return buf;
}

bool BatteryUsage(uint16_t page, uint16_t usage) {
    return (page == 0x06 && usage == 0x20) || (page == 0x85 && usage == 0x65);
}

int UsageBattery(HANDLE handle, PHIDP_PREPARSED_DATA preparsed, HIDP_REPORT_TYPE type, uint16_t count, uint16_t length, uint16_t vid) {
    if (!count || !length) return -1;
    std::vector<HIDP_VALUE_CAPS> caps(count);
    USHORT n = count;
    if (HidP_GetValueCaps(type, caps.data(), &n, preparsed) != kHidOk) return -1;
    for (USHORT i = 0; i < n; i++) {
        auto& cap = caps[i];
        USHORT usage = cap.IsRange ? cap.Range.UsageMin : cap.NotRange.Usage;
        if (!BatteryUsage(cap.UsagePage, usage)) continue;
        std::vector<uint8_t> buf(length);
        buf[0] = cap.ReportID;
        bool got = type == HidP_Feature
            ? HidD_GetFeature(handle, buf.data(), (ULONG)buf.size())
            : HidD_GetInputReport(handle, buf.data(), (ULONG)buf.size());
        if (!got) continue;
        ULONG val = 0;
        if (HidP_GetUsageValue(type, cap.UsagePage, cap.LinkCollection, usage, &val, preparsed, (PCHAR)buf.data(), (ULONG)buf.size()) != kHidOk)
            continue;
        if (vid == 0x05AC && val <= 100) return (int)val;
        if (cap.LogicalMax > cap.LogicalMin) {
            int pct = (int)(((long)val - cap.LogicalMin) * 100 / (cap.LogicalMax - cap.LogicalMin));
            if (pct > 0 && pct <= 100) return pct;
        } else if (val > 0 && val <= 100) {
            return (int)val;
        }
    }
    return -1;
}

std::vector<HidInfo> EnumerateFilter(bool useVid, uint16_t vid) {
    std::vector<HidInfo> found;
    GUID guid{};
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, kPresent | kIface);
    if (set == INVALID_HANDLE_VALUE) return found;
    SP_DEVICE_INTERFACE_DATA data{};
    data.cbSize = sizeof(data);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &data); i++) {
        std::wstring path = DetailPath(set, data);
        if (path.empty()) continue;
        if (useVid && !MatchesVid(path, vid)) continue;
        HANDLE handle = hiddev::Open(path, false);
        if (handle == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES attr{};
        attr.Size = sizeof(attr);
        PHIDP_PREPARSED_DATA preparsed = nullptr;
        bool ok = HidD_GetAttributes(handle, &attr) && HidD_GetPreparsedData(handle, &preparsed);
        HIDP_CAPS caps{};
        if (ok) ok = HidP_GetCaps(preparsed, &caps) == kHidOk;
        if (ok && (!useVid || attr.VendorID == vid)) {
            HidInfo info;
            info.path = path;
            info.vid = attr.VendorID;
            info.pid = attr.ProductID;
            info.usagePage = caps.UsagePage;
            info.usage = caps.Usage;
            info.inputLength = caps.InputReportByteLength;
            info.outputLength = caps.OutputReportByteLength;
            info.featureLength = caps.FeatureReportByteLength;
            info.featureValueCaps = caps.NumberFeatureValueCaps;
            info.inputValueCaps = caps.NumberInputValueCaps;
            info.product = ProductName(handle);
            std::wstring low = path;
            for (auto& c : low) c = towlower(c);
            info.bluetooth = low.find(L"bth") != std::wstring::npos || low.find(L"{00001124") != std::wstring::npos;
            found.push_back(std::move(info));
        }
        if (preparsed) HidD_FreePreparsedData(preparsed);
        hiddev::Close(handle);
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

}  // namespace

namespace hiddev {

std::vector<HidInfo> Enumerate() { return EnumerateFilter(false, 0); }
std::vector<HidInfo> EnumerateVid(uint16_t vid) { return EnumerateFilter(true, vid); }

std::vector<std::wstring> PathsContaining(const wchar_t* token) {
    std::vector<std::wstring> found;
    GUID guid{};
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, kPresent | kIface);
    if (set == INVALID_HANDLE_VALUE) return found;
    SP_DEVICE_INTERFACE_DATA data{};
    data.cbSize = sizeof(data);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &data); i++) {
        std::wstring path = DetailPath(set, data);
        if (!path.empty() && ContainsI(path, token)) found.push_back(path);
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

HANDLE Open(const std::wstring& path, bool overlapped) {
    DWORD flags = overlapped ? kOverlapped : 0;
    HANDLE handle = CreateFileW(path.c_str(), kRead | kWrite, kShareR | kShareW, nullptr, kOpen, flags, nullptr);
    if (handle != INVALID_HANDLE_VALUE) return handle;
    handle = CreateFileW(path.c_str(), kRead, kShareR | kShareW, nullptr, kOpen, flags, nullptr);
    if (handle != INVALID_HANDLE_VALUE) return handle;
    return CreateFileW(path.c_str(), 0, kShareR | kShareW, nullptr, kOpen, flags, nullptr);
}

void Close(HANDLE handle) {
    if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
}

bool ReadReport(HANDLE handle, uint8_t* buf, int cap, int timeoutMs, int& read) {
    read = 0;
    memset(buf, 0, cap);
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) return false;
    OVERLAPPED ov{};
    ov.hEvent = ev;
    DWORD got = 0;
    BOOL ok = ReadFile(handle, buf, cap, &got, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ev, (DWORD)timeoutMs) != WAIT_OBJECT_0) {
            CancelIoEx(handle, nullptr);
            WaitForSingleObject(ev, 1000);
            CloseHandle(ev);
            return false;
        }
        ok = GetOverlappedResult(handle, &ov, &got, FALSE);
    }
    CloseHandle(ev);
    read = (int)got;
    return ok && read > 0;
}

bool WriteReport(HANDLE handle, const uint8_t* buf, int len) {
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) return false;
    OVERLAPPED ov{};
    ov.hEvent = ev;
    DWORD wrote = 0;
    BOOL ok = WriteFile(handle, buf, len, &wrote, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ev, 500) != WAIT_OBJECT_0) {
            CancelIoEx(handle, nullptr);
            WaitForSingleObject(ev, 1000);
            CloseHandle(ev);
            return HidD_SetOutputReport(handle, (PVOID)buf, len) == TRUE;
        }
        ok = GetOverlappedResult(handle, &ov, &wrote, FALSE);
    }
    CloseHandle(ev);
    if (ok) return true;
    return HidD_SetOutputReport(handle, (PVOID)buf, len) == TRUE;
}

void Flush(HANDLE handle) {
    uint8_t scratch[64];
    int read = 0;
    for (int i = 0; i < 4; i++)
        if (!ReadReport(handle, scratch, 64, 1, read)) break;
}

bool SetFeature(HANDLE handle, const uint8_t* buf, int len) { return HidD_SetFeature(handle, (PVOID)buf, len) == TRUE; }
bool GetFeature(HANDLE handle, uint8_t* buf, int len) { return HidD_GetFeature(handle, buf, len) == TRUE; }
bool GetInputReport(HANDLE handle, uint8_t* buf, int len) { return HidD_GetInputReport(handle, buf, len) == TRUE; }
void SetInputBuffers(HANDLE handle, uint32_t n) { HidD_SetNumInputBuffers(handle, n); }

int StandardBattery(const HidInfo& info) {
    if (!info.featureValueCaps && !info.inputValueCaps) return -1;
    HANDLE handle = Open(info.path, false);
    if (handle == INVALID_HANDLE_VALUE) return -1;
    PHIDP_PREPARSED_DATA preparsed = nullptr;
    int result = -1;
    if (HidD_GetPreparsedData(handle, &preparsed)) {
        result = UsageBattery(handle, preparsed, HidP_Feature, info.featureValueCaps, info.featureLength, info.vid);
        if (result < 0)
            result = UsageBattery(handle, preparsed, HidP_Input, info.inputValueCaps, info.inputLength, info.vid);
        HidD_FreePreparsedData(preparsed);
    }
    Close(handle);
    return result;
}

}  // namespace hiddev
