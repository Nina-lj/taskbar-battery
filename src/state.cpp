#include "app.h"

#include <ctime>
#include <mutex>
#include <unordered_map>

namespace {
std::string Utf8(const std::wstring& text) {
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out(bytes, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), bytes, nullptr, nullptr);
    return out;
}

std::mutex g_snapLock;
std::vector<Device> g_snap;
int64_t g_snapAt = 0;
std::mutex g_act;
std::unordered_map<std::wstring, int64_t> g_actAt;
}

void ActivitySee(const std::wstring& key) {
    std::lock_guard<std::mutex> lock(g_act);
    if (!g_actAt.count(key)) g_actAt[key] = NowMs();
}

void ActivityTouch(const std::wstring& key) {
    std::lock_guard<std::mutex> lock(g_act);
    g_actAt[key] = NowMs();
}

int ActivityIdleSec(const std::wstring& key) {
    std::lock_guard<std::mutex> lock(g_act);
    auto it = g_actAt.find(key);
    if (it == g_actAt.end()) return 0;
    return (int)((NowMs() - it->second) / 1000);
}

void SetSnapshot(const std::vector<Device>& devices) {
    std::lock_guard<std::mutex> lock(g_snapLock);
    g_snap = devices;
    g_snapAt = NowMs();
}

int64_t SnapshotAt() {
    std::lock_guard<std::mutex> lock(g_snapLock);
    return g_snapAt;
}

std::vector<Device> CopySnapshot() {
    std::lock_guard<std::mutex> lock(g_snapLock);
    return g_snap;
}

static bool Hidden(const Device& d) {
    for (auto& h : Cfg().hidden)
        if (h == d.key) return true;
    return false;
}

std::vector<Device> StripDevices() {
    std::vector<Device> out;
    for (auto& d : CopySnapshot()) {
        if (d.name.empty() || Hidden(d)) continue;
        if (!d.live && !Cfg().showDisconnected && d.percent < 0) continue;
        out.push_back(d);
    }
    return out;
}

namespace {
bool NamesOverlap(const std::wstring& a, const std::wstring& b) {
    if (a.size() < 3 || b.size() < 3) return false;
    std::wstring la = a, lb = b;
    for (auto& c : la) c = towlower(c);
    for (auto& c : lb) c = towlower(c);
    return la.find(lb) != std::wstring::npos || lb.find(la) != std::wstring::npos;
}
}

std::vector<Device> CollectDevices() {
    std::vector<Device> merged;
    auto take = [&](const std::vector<Device>& group) {
        for (auto& device : group) {
            if (device.name.empty()) continue;
            bool dup = false;
            for (auto& have : merged)
                if (have.key == device.key || NamesOverlap(have.name, device.name)) dup = true;
            if (!dup) merged.push_back(device);
        }
    };
    take(ReadSora());
    take(ReadDualSense());
    auto all = hiddev::Enumerate();
    std::vector<Device> vendors;
    ClaimSet claimed;
    int64_t deadline = NowMs() + 12000;
    try { VendorsRead(all, vendors, claimed, deadline); }
    catch (...) { LogLine(L"vendors failed"); }
    take(vendors);
    std::vector<Device> more;
    try { MoreRead(more, deadline); }
    catch (...) { LogLine(L"more failed"); }
    take(more);
    take(ReadXbox());
    try { take(ReadBleBattery(deadline)); }
    catch (...) { LogLine(L"ble failed"); }
    take(ReadBluetoothDevices());
    return merged;
}

void HistoryObserve(const std::vector<Device>& devices) {
    if (!Cfg().recordHistory) return;
    static std::unordered_map<std::wstring, int64_t> lastAt;
    static std::unordered_map<std::wstring, bool> lastCh;
    std::wstring path = DataDir() + L"\\battery_history.tsv";
    FILE* file = nullptr;
    int64_t now = NowMs();
    for (auto& d : devices) {
        if (!d.live || d.offline || d.percent < 0) continue;
        bool due = !lastAt.count(d.key) || now - lastAt[d.key] >= 30 * 60 * 1000;
        bool flip = lastAt.count(d.key) && lastCh[d.key] != d.charging && now - lastAt[d.key] >= 60000;
        if (!due && !flip) continue;
        if (!file) file = _wfopen(path.c_str(), L"ab");
        if (!file) return;
        SYSTEMTIME st;
        GetSystemTime(&st);
        wchar_t row[256];
        swprintf(row, 256, L"%04u-%02u-%02uT%02u:%02u:%02uZ\t%ls\t%d\t%d\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            d.key.c_str(), d.percent, d.charging ? 1 : 0);
        std::string utf8 = Utf8(row);
        fwrite(utf8.data(), 1, utf8.size(), file);
        lastAt[d.key] = now;
        lastCh[d.key] = d.charging;
    }
    if (file) fclose(file);
}

void HistoryClear() {
    std::wstring path = DataDir() + L"\\battery_history.tsv";
    DeleteFileW(path.c_str());
}

int64_t UnixNow() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER t{ { ft.dwLowDateTime, ft.dwHighDateTime } };
    return (int64_t)(t.QuadPart / 10000000ULL) - 11644473600LL;
}

namespace {

int64_t ParseUtc(const std::wstring& text) {
    int y, mo, d, h, mi, s;
    if (swscanf(text.c_str(), L"%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &s) != 6) return 0;
    SYSTEMTIME st{};
    st.wYear = (WORD)y;
    st.wMonth = (WORD)mo;
    st.wDay = (WORD)d;
    st.wHour = (WORD)h;
    st.wMinute = (WORD)mi;
    st.wSecond = (WORD)s;
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return 0;
    ULARGE_INTEGER t{ { ft.dwLowDateTime, ft.dwHighDateTime } };
    return (int64_t)(t.QuadPart / 10000000ULL) - 11644473600LL;
}

struct HistoryRow {
    int64_t at;
    std::wstring key;
    int percent;
    bool charging;
};

const std::vector<HistoryRow>& HistoryRows() {
    static std::vector<HistoryRow> rows;
    static ULONGLONG stamp = ~0ULL;
    std::wstring path = DataDir() + L"\\battery_history.tsv";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    ULONGLONG now = 0;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info))
        now = ((ULONGLONG)info.ftLastWriteTime.dwHighDateTime << 32 | info.ftLastWriteTime.dwLowDateTime) ^ info.nFileSizeLow;
    if (now == stamp) return rows;
    stamp = now;
    rows.clear();
    FILE* file = _wfopen(path.c_str(), L"rb");
    if (!file) return rows;
    std::string bytes;
    char chunk[4096];
    for (size_t n; (n = fread(chunk, 1, sizeof(chunk), file)) > 0;) bytes.append(chunk, n);
    fclose(file);
    int size = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    std::wstring all(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), all.data(), size);
    for (size_t at = 0; at < all.size();) {
        size_t end = all.find(L'\n', at);
        if (end == std::wstring::npos) end = all.size();
        std::wstring line = all.substr(at, end - at);
        at = end + 1;
        size_t t1 = line.find(L'\t');
        size_t t2 = t1 == std::wstring::npos ? t1 : line.find(L'\t', t1 + 1);
        size_t t3 = t2 == std::wstring::npos ? t2 : line.find(L'\t', t2 + 1);
        if (t3 == std::wstring::npos) continue;
        int64_t when = ParseUtc(line.substr(0, t1));
        if (!when) continue;
        rows.push_back({ when, line.substr(t1 + 1, t2 - t1 - 1), _wtoi(line.c_str() + t2 + 1), line[t3 + 1] == L'1' });
    }
    return rows;
}

}  // namespace

std::vector<HistoryPoint> HistoryPoints(const std::wstring& key, int64_t since) {
    std::vector<HistoryPoint> out;
    for (auto& row : HistoryRows())
        if (row.key == key && row.at >= since) out.push_back({ row.at, row.percent, row.charging });
    std::sort(out.begin(), out.end(), [](const HistoryPoint& a, const HistoryPoint& b) { return a.at < b.at; });
    return out;
}
