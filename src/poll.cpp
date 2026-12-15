#include "app.h"

#include <cstring>
#include <cwctype>

namespace poll {

int Iface(const std::wstring& path) {
    std::wstring low = path;
    for (auto& c : low) c = towlower(c);
    auto at = low.find(L"mi_");
    if (at == std::wstring::npos || at + 3 >= low.size()) return 0;
    int n = 0;
    for (size_t i = at + 3; i < low.size() && iswdigit(low[i]); i++) n = n * 10 + (low[i] - L'0');
    return n;
}

bool Taken(const ClaimSet& claimed, uint16_t vid, uint16_t pid) { return claimed.count(ClaimId(vid, pid)) != 0; }
void Claim(ClaimSet& claimed, uint16_t vid, uint16_t pid) { claimed.insert(ClaimId(vid, pid)); }

void Add(std::vector<Device>& found, ClaimSet& claimed, uint16_t vid, uint16_t pid,
    const std::wstring& key, const std::wstring& name, const std::wstring& kind,
    int percent, bool charging, const std::wstring& via, bool full, bool live) {
    if (percent < 0 || percent > 100 || name.empty()) return;
    for (auto& other : found)
        if (other.key == key) { claimed.insert(ClaimId(vid, pid)); return; }
    Device device;
    device.key = key;
    device.name = name;
    device.kind = kind;
    device.percent = percent;
    device.charging = charging;
    device.full = full;
    device.live = live;
    device.via = via;
    found.push_back(std::move(device));
    claimed.insert(ClaimId(vid, pid));
}

HANDLE Open(const HidInfo& col, bool overlapped) { return hiddev::Open(col.path, overlapped); }
void Close(HANDLE handle) { hiddev::Close(handle); }

bool Write(HANDLE handle, const uint8_t* req, int reqLen, int outputLength) {
    hiddev::Flush(handle);
    if (outputLength > reqLen) {
        std::vector<uint8_t> buffer(outputLength);
        memcpy(buffer.data(), req, reqLen);
        return hiddev::WriteReport(handle, buffer.data(), outputLength);
    }
    return hiddev::WriteReport(handle, req, reqLen);
}

bool ReadBody(HANDLE handle, int timeoutMs, std::vector<uint8_t>& body) {
    body.clear();
    uint8_t buf[128];
    int read = 0;
    if (!hiddev::ReadReport(handle, buf, 128, timeoutMs, read) || read <= 0) return false;
    int start = read > 1 && buf[0] == 0 ? 1 : 0;
    body.assign(buf + start, buf + read);
    return !body.empty();
}

bool Ask(HANDLE handle, const uint8_t* req, int reqLen, int outputLength, int timeoutMs,
    const std::function<bool(const std::vector<uint8_t>&)>& match, std::vector<uint8_t>& body) {
    body.clear();
    if (!Write(handle, req, reqLen, outputLength)) return false;
    int64_t end = NowMs() + timeoutMs;
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        if (left <= 0) break;
        std::vector<uint8_t> got;
        if (!ReadBody(handle, left < 200 ? left : 200, got)) continue;
        if (!match(got)) continue;
        body = std::move(got);
        return true;
    }
    return false;
}

bool SetFeature(HANDLE handle, const uint8_t* data, int len) { return hiddev::SetFeature(handle, data, len); }

bool GetFeature(HANDLE handle, uint8_t id, int length, std::vector<uint8_t>& data) {
    data.assign(length < 2 ? 2 : length, 0);
    data[0] = id;
    return hiddev::GetFeature(handle, data.data(), (int)data.size());
}

bool GetInput(HANDLE handle, uint8_t id, int length, std::vector<uint8_t>& data) {
    data.assign(length < 2 ? 2 : length, 0);
    data[0] = id;
    return hiddev::GetInputReport(handle, data.data(), (int)data.size());
}

}  // namespace poll

bool Live(int64_t deadline) { return NowMs() < deadline; }

int Budget(int64_t deadline, int want) {
    int left = (int)(deadline - NowMs());
    if (left <= 0) return 0;
    return left < want ? left : want;
}
