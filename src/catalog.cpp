#include "app.h"

#include <winioctl.h>
#include <batclass.h>
#include <setupapi.h>

namespace {

struct Guard {
    HANDLE handle;
    explicit Guard(HANDLE h) : handle(h) {}
    ~Guard() { poll::Close(handle); }
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;
};

struct Guard2 {
    HANDLE first, second;
    Guard2(HANDLE a, HANDLE b) : first(a), second(b) {}
    ~Guard2() {
        poll::Close(first);
        poll::Close(second);
    }
    Guard2(const Guard2&) = delete;
    Guard2& operator=(const Guard2&) = delete;
};

bool Opened(HANDLE handle) { return handle != INVALID_HANDLE_VALUE; }

int AtLeast(int value, int floor) { return value > floor ? value : floor; }

void Nap(int64_t deadline, int ms) {
    int wait = Budget(deadline, ms);
    if (wait > 0) Sleep((DWORD)wait);
}

bool Query(HANDLE handle, const uint8_t* req, int reqLen, int outLen, int64_t deadline, int timeout,
    const std::function<bool(const std::vector<uint8_t>&)>& match, std::vector<uint8_t>& body) {
    int wait = Budget(deadline, timeout);
    if (wait <= 0) return false;
    return poll::Ask(handle, req, reqLen, outLen, wait, match, body);
}

wchar_t Lower(wchar_t c) {
    if (c >= L'A' && c <= L'Z') return (wchar_t)(c - L'A' + L'a');
    return c;
}

size_t Len(const wchar_t* text) {
    size_t n = 0;
    while (text[n]) n++;
    return n;
}

bool EndsWithI(const std::wstring& text, const wchar_t* suffix) {
    size_t n = Len(suffix);
    if (text.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (Lower(text[text.size() - n + i]) != Lower(suffix[i])) return false;
    return true;
}

bool ContainsI(const std::wstring& text, const wchar_t* token) {
    size_t n = Len(token);
    if (n == 0 || text.size() < n) return false;
    for (size_t i = 0; i + n <= text.size(); i++) {
        bool match = true;
        for (size_t j = 0; j < n; j++)
            if (Lower(text[i + j]) != Lower(token[j])) { match = false; break; }
        if (match) return true;
    }
    return false;
}

std::wstring Hex4(uint16_t value) {
    const wchar_t* digits = L"0123456789ABCDEF";
    std::wstring text(4, L'0');
    text[0] = digits[(value >> 12) & 0xF];
    text[1] = digits[(value >> 8) & 0xF];
    text[2] = digits[(value >> 4) & 0xF];
    text[3] = digits[value & 0xF];
    return text;
}

std::wstring OrProduct(const std::wstring& product, const wchar_t* fallback) {
    return product.empty() ? std::wstring(fallback) : product;
}

template <class... Ids>
bool OneOf(uint16_t value, Ids... ids) {
    return ((value == ids) || ...);
}

constexpr uint32_t kNotCompx[] = {
    0x33E40017, 0x33E42708, 0x33E42717, 0x33E43508, 0x33E43517, 0x33E43608, 0x33E43617, 0x33E43708, 0x33E43717,
    0x33E43808, 0x33E43817, 0x33E43908, 0x33E43917, 0x33E45308, 0x33E45317, 0x33E45403, 0x33E45404, 0x33E45407,
    0x33E45408, 0x33E45417, 0x33E45608, 0x33E45617, 0x33E45703, 0x33E45704, 0x33E45707, 0x33E45708, 0x33E45717,
    0x33E45803, 0x33E45804, 0x33E45807, 0x33E45808, 0x33E45817, 0x33E45903, 0x33E45904, 0x33E45907, 0x33E45908,
    0x33E45917, 0x33E46808, 0x33E46817, 0x33E47203, 0x33E47204, 0x33E47704, 0x33E47708, 0x33E47713, 0x33E47717,
    0x33E47904, 0x33E47908, 0x33E47913, 0x33E47917, 0x33E4FFFF, 0x3554FA09, 0x35BBA009, 0x35BBA209,
    0x37102402, 0x37102403, 0x37102404, 0x37102407, 0x37102408, 0x37102502, 0x37102503, 0x37102504, 0x37102506,
    0x37102507, 0x37108601, 0x3710F003, 0x373B1028, 0x373B1029, 0x373B10D8, 0x373B10EC, 0x373B10F0, 0x373B10F1,
    0x373B112D, 0x373B1147, 0x373B1148, 0x373B1154, 0x373B1155, 0x373B1178, 0x373B1196, 0x373B11CA, 0x373B11CB,
    0x373B11DB, 0x373B11DC, 0x373B1203, 0x373B1204, 0x373B120C, 0x373B1211, 0x373B1213, 0x373B1214, 0x373B1215,
    0x373B1216, 0x373B1222, 0x373B1223, 0x373B1224, 0x373B123A, 0x373B124C, 0x373B124D, 0x373B124F, 0x373B1251,
    0x373B1261, 0x373B1262, 0x373B1263, 0x373B1264, 0x373B1268, 0x373B127B, 0x373B1287, 0x373B1288, 0x373B128F,
    0x373B1290, 0x373B1291, 0x373B1299, 0x373B129A, 0x373B129E, 0x373B129F, 0x373B12A3, 0x373B12B1, 0x373B12CD,
    0x373B12CE, 0x373B12D0, 0x373B12D1, 0x373B12D2, 0x373B12D3, 0x373B12D4, 0x373B12D5, 0x373B12D6, 0x373B12D8,
    0x373B12D9, 0x373B12DC, 0x373B12DE, 0x373B12E1, 0x373B12E3, 0x373B12EA, 0x373B12EC, 0x373B12F1, 0x373B12F5,
    0x373B1300, 0x373B1301, 0x373B1302, 0x373B1304, 0x373B1305, 0x373B1306, 0x373B1307, 0x373B1308, 0x373B130B,
    0x373B130E, 0x373B130F, 0x373B1310, 0x373B1311, 0x373B1312, 0x373B1314, 0x373B1315, 0x373B1324, 0x373B1331,
    0x373B1332, 0x373B1337, 0x373B1338, 0x373B133C, 0x373B133D, 0x373B133E, 0x373B133F, 0x373B1343, 0x373B1344,
    0x373B1345, 0x373B1346, 0x373B1347, 0x373B1348, 0x373B134B, 0x373B134C, 0x373B134D, 0x373B134E, 0x373B134F,
    0x373B1350, 0x373B1357, 0x373B135B, 0x373B135C, 0x373B135D, 0x373B135E, 0x373B1366, 0x373B1367, 0x373B1368,
    0x373B1369, 0x373B1371, 0x373B1374, 0x373B1375, 0x373B2151, 0x373B2152, 0x373B215E, 0x37700136, 0x37700194,
    0x37700300, 0x3770F101, 0x3770F301,
};

constexpr int kNotCompxCount = (int)(sizeof(kNotCompx) / sizeof(kNotCompx[0]));

constexpr bool StrictlySorted(const uint32_t* values, int count) {
    for (int i = 1; i < count; i++)
        if (values[i] <= values[i - 1]) return false;
    return true;
}

static_assert(kNotCompxCount == 191);
static_assert(StrictlySorted(kNotCompx, kNotCompxCount));

bool SkipCompx(uint16_t vid, uint16_t pid) {
    uint32_t id = ClaimId(vid, pid);
    return std::binary_search(kNotCompx, kNotCompx + kNotCompxCount, id);
}

int BitmouseCmd(HANDLE handle, int outLen, uint8_t cmd, bool zero, bool cable, int64_t deadline) {
    uint8_t req[64]{};
    req[0] = 0x08;
    req[2] = 0x72;
    req[3] = 0x02;
    req[5] = cable ? 0x00 : 0x01;
    req[6] = cmd;
    req[7] = 0x01;
    if (zero) req[1] = 0x7D;
    else {
        int sum = 0;
        for (int i = 2; i < 64; i++) sum += req[i];
        req[1] = (uint8_t)sum;
    }
    std::vector<uint8_t> reply;
    if (!Query(handle, req, 64, AtLeast(outLen, 64), deadline, zero ? 500 : 700,
            [cmd](const std::vector<uint8_t>& body) {
                return body.size() >= 8 && body[0] == 0x08 && body[1] == 0x72 && body[5] == cmd;
            }, reply))
        return -1;
    if (zero ? (reply[2] != 0x00 || reply[6] != 0x01) : reply[2] == 0xFF) return -1;
    return reply[7];
}

void Bitmouse(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x373B || col.usagePage != 0xFF05 || col.usage != 1 || col.outputLength < 64 || col.inputLength < 8)
            continue;
        if (!Live(deadline) || poll::Taken(claimed, col.vid, col.pid)) continue;
        bool zeroCable = col.pid == 0x1154;
        bool zeroRx = col.pid == 0x124F || col.pid == 0x1155;
        bool wired = col.pid == 0x1154 || col.pid == 0x124C;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        int level = BitmouseCmd(handle, col.outputLength, 0x07, zeroCable || zeroRx, zeroCable, deadline);
        if (level < 0 || level > 100) continue;
        int charge = -1;
        if (wired) charge = BitmouseCmd(handle, col.outputLength, zeroCable ? 0x08 : 0x0F, zeroCable, zeroCable, deadline);
        bool charging = zeroCable ? charge == 0x02 : charge == 1;
        std::wstring key = (zeroCable || zeroRx) ? L"atkzero-1154" : L"bitmouse-" + Hex4(col.pid);
        std::wstring name = (zeroCable || zeroRx) ? L"ATK Zero" : OrProduct(col.product, L"ATK / VXE");
        poll::Add(found, claimed, col.vid, col.pid, key, name, L"mouse", level, charging, wired ? L"USB" : L"2.4 GHz");
    }
}

void Holtek(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x373B || col.usagePage != 0xFF10 || col.usage != 1 || col.featureLength < 9 || col.inputLength < 11)
            continue;
        if (!Live(deadline) || poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        const uint8_t feature[] = {0x00, 0x82};
        if (!poll::SetFeature(handle, feature, 2)) continue;
        std::vector<uint8_t> reply;
        int64_t end = NowMs() + Budget(deadline, 700);
        bool got = false;
        while (NowMs() < end) {
            int left = (int)(end - NowMs());
            if (left <= 0 || !poll::ReadBody(handle, left, reply) || reply.size() < 10 || reply[0] != 0x82) continue;
            got = true;
            break;
        }
        if (!got) continue;
        poll::Claim(claimed, col.vid, col.pid);
        if (reply[9] == 0) continue;
        int level = reply[8] & 0x7F;
        if (level < 1 || level > 100) continue;
        std::wstring name = col.pid == 0x1178 ? L"ATK 8K Nano mouse" : OrProduct(col.product, L"ATK");
        poll::Add(found, claimed, col.vid, col.pid, L"holtek-" + Hex4(col.pid), name, L"mouse", level,
            (reply[8] & 0x80) != 0, L"2.4 GHz");
    }
}

uint8_t KysonaSum(const uint8_t* body) {
    int sum = 0;
    for (int i = 0; i < 16; i++) sum += body[i];
    return (uint8_t)(0x55 - sum);
}

bool KysonaQuery(HANDLE handle, int outLen, uint8_t cmd, int64_t deadline, std::vector<uint8_t>& reply) {
    uint8_t req[17]{};
    req[0] = 0x08;
    req[1] = cmd;
    req[16] = KysonaSum(req);
    return Query(handle, req, 17, AtLeast(outLen, 17), deadline, 500,
        [cmd](const std::vector<uint8_t>& body) {
            return body.size() >= 17 && body[0] == 0x08 && body[1] == cmd && body[16] == KysonaSum(body.data());
        }, reply);
}

bool KysonaVid(uint16_t vid) {
    return OneOf(vid, 0x3554, 0x373B, 0x3770, 0x33E4, 0x3710, 0x35BB, 0x379A);
}

bool KysonaCol(const HidInfo& col) {
    if (col.outputLength == 17 && col.inputLength == 17) return true;
    return col.usagePage >= 0xFF00 && col.outputLength >= 17 && col.inputLength >= 17;
}

bool KysonaCable(uint16_t vid, uint16_t pid) {
    if (vid == 0x35BB && OneOf(pid, 0xD3FA, 0xD3FC, 0xD3FD)) return true;
    if (vid == 0x3710 && (pid >> 12) != 5) return true;
    if (vid == 0x3554 && OneOf(pid, 0xF55E, 0xFB43, 0xF58C, 0xF58F, 0xF506)) return true;
    return vid == 0x373B && pid == 0x1272;
}

std::wstring KysonaName(const HidInfo& col) {
    if (col.vid == 0x3770) return L"Hitscan Hyperlight";
    if (col.vid == 0x35BB) return L"HECATE mouse";
    if (col.vid == 0x3554 && OneOf(col.pid, 0xF55D, 0xF5D5, 0xF55E)) return L"Redragon wireless mouse";
    if (col.vid == 0x3554 && OneOf(col.pid, 0xF58A, 0xF58C, 0xF58E, 0xF58F, 0xF505, 0xF506)) return L"VXE Dragonfly R1";
    if (col.vid == 0x373B && col.pid == 0x1272) return L"VXE Dragonfly R1";
    if (col.vid == 0x3554 && OneOf(col.pid, 0xFB43, 0xFB44)) return L"Attack Shark R11 Ultra";
    if (col.vid == 0x379A) {
        if (col.pid == 0x3328) return L"HATOR Quasar 3 PRO";
        if (col.pid == 0x0CEC) return L"HATOR Quasar 3 Ultra";
        return L"HATOR Quasar 3 Ultima";
    }
    std::wstring name = col.product;
    const wchar_t* suffixes[] = {L" Dongle", L" Receiver", L" 2.4G", L" Wireless Receiver"};
    for (const wchar_t* suffix : suffixes)
        if (EndsWithI(name, suffix)) name.resize(name.size() - Len(suffix));
    if (!name.empty()) return name;
    return col.vid == 0x373B ? L"ATK wireless mouse" : L"Wireless mouse";
}

void Kysona(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    struct Id { uint16_t vid, pid; };
    std::vector<Id> ids;
    for (const auto& col : all) {
        if (!KysonaVid(col.vid)) continue;
        bool seen = false;
        for (const auto& id : ids)
            if (id.vid == col.vid && id.pid == col.pid) seen = true;
        if (!seen) ids.push_back({col.vid, col.pid});
    }
    for (const auto& id : ids) {
        if (!Live(deadline)) return;
        if (poll::Taken(claimed, id.vid, id.pid) || SkipCompx(id.vid, id.pid)) continue;
        if (id.vid == 0x379A && !OneOf(id.pid, 0x3328, 0x0CEC, 0x3319)) continue;
        if (id.vid == 0x3554 && id.pid == 0xFA09) continue;
        if (id.vid == 0x35BB && !OneOf(id.pid, 0xD3FA, 0xD3FB, 0xD3FC, 0xD3FD)) continue;
        std::vector<const HidInfo*> cols;
        for (const auto& col : all)
            if (col.vid == id.vid && col.pid == id.pid && KysonaCol(col)) cols.push_back(&col);
        std::stable_sort(cols.begin(), cols.end(), [](const HidInfo* a, const HidInfo* b) {
            bool pa = a->usagePage == 0xFF02 && a->usage == 2;
            bool pb = b->usagePage == 0xFF02 && b->usage == 2;
            return pa && !pb;
        });
        for (const HidInfo* col : cols) {
            HANDLE handle = poll::Open(*col, true);
            if (!Opened(handle)) continue;
            Guard guard(handle);
            bool answered = false;
            bool connected = false;
            std::vector<uint8_t> link;
            if (KysonaQuery(handle, col->outputLength, 0x03, deadline, link)) {
                answered = true;
                connected = link[6] != 0;
            }
            int percent = -1;
            bool charging = false;
            std::vector<uint8_t> battery;
            if ((!answered || connected) && KysonaQuery(handle, col->outputLength, 0x04, deadline, battery)) {
                answered = true;
                connected = true;
                if (battery[6] <= 100) percent = battery[6];
                charging = battery[7] != 0;
            }
            if (!answered) continue;
            if (!connected) {
                poll::Claim(claimed, id.vid, id.pid);
                break;
            }
            poll::Add(found, claimed, id.vid, id.pid, L"kysona-" + Hex4(id.vid) + L"-" + Hex4(id.pid),
                KysonaName(*col), L"mouse", percent, charging, KysonaCable(id.vid, id.pid) ? L"USB" : L"2.4 GHz");
            break;
        }
    }
}

void Sprime(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x1915 || !OneOf(col.pid, 0xAC11, 0xAC12, 0xAC13, 0xAC1C, 0xAD8C)) continue;
        if (col.usagePage != 0xFFA0 || col.usage != 1 || col.featureLength < 32) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        bool cable = OneOf(col.pid, 0xAC11, 0xAC12, 0xAC13);
        HANDLE handle = poll::Open(col, false);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        uint8_t req[32]{};
        req[0] = 0x05;
        req[1] = 0x15;
        req[4] = 1;
        for (int attempt = 0; attempt < 4; attempt++) {
            if (attempt > 0) Nap(deadline, 90);
            if (!poll::SetFeature(handle, req, 32)) break;
            Nap(deadline, 15);
            std::vector<uint8_t> reply;
            if (!poll::GetFeature(handle, 0x05, 32, reply) || reply.size() < 13 || reply[1] != 0x15 || reply[9] > 100)
                continue;
            bool full = reply[11] != 0;
            bool online = cable || reply[12] != 0;
            if (!online) continue;
            poll::Add(found, claimed, col.vid, col.pid, L"sprime-" + Hex4(col.pid), L"Sprime PM1", L"mouse",
                full ? 100 : reply[9], reply[10] != 0 && !full, cable ? L"USB" : L"2.4 GHz", full);
            break;
        }
    }
}

bool FeatureCmd(HANDLE handle, uint8_t cmd, int64_t deadline, std::vector<uint8_t>& reply) {
    reply.clear();
    uint8_t req[8]{};
    req[0] = 5;
    req[1] = cmd;
    if (!poll::SetFeature(handle, req, 8)) return false;
    Nap(deadline, 100);
    return poll::GetFeature(handle, 5, 8, reply) && reply.size() >= 4 && reply[0] == 5 && reply[1] == cmd;
}

void Sinowealth(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x258A || col.pid != 0x002F || poll::Iface(col.path) != 1) continue;
        if (col.usagePage != 0xFF00 || col.usage != 1 || col.featureLength != 8) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, false);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        std::vector<uint8_t> link;
        std::vector<uint8_t> battery;
        if (!FeatureCmd(handle, 0x80, deadline, link) || link[2] != 1) continue;
        if (!FeatureCmd(handle, 0x90, deadline, battery) || battery[2] != 0x11 || battery[3] > 100) continue;
        poll::Add(found, claimed, col.vid, col.pid, L"sinowealth-258A-002F", L"Sinowealth wireless mouse",
            L"mouse", battery[3], false, L"2.4 GHz");
    }
}

bool NuphyOk(const std::vector<uint8_t>& body) {
    if (body.size() < 64 || body[0] != 0xAA || body[1] != 0x05 || body[2] != 0 || body[4] != 1 || body[5] != 0x20 ||
        body[6] != 0 || body[7] != 0)
        return false;
    int sum = 0;
    for (size_t i = 4; i < 64 && i < body.size(); i++) sum += body[i];
    return (sum & 0xFF) == body[3] && (body[8] & 0x7F) <= 100;
}

void Nuphy(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x19F5 || col.pid != 0xA011 || poll::Iface(col.path) != 1) continue;
        if (col.usagePage != 1 || col.usage != 0 || col.inputLength != 65 || col.outputLength != 65) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        const uint8_t req[] = {0, 0x55, 0x05, 0, 0x21, 1, 0x20, 0, 0};
        std::vector<uint8_t> reply;
        if (!Query(handle, req, (int)sizeof(req), 65, deadline, 400, NuphyOk, reply)) continue;
        poll::Add(found, claimed, col.vid, col.pid, L"nuphy-WH80", L"NuPhy WH80", L"keyboard",
            reply[8] & 0x7F, (reply[8] & 0x80) != 0, L"USB");
    }
}

bool LamzuCable(uint16_t vid, uint16_t pid) {
    if (vid == 0x373E) return pid == 0x001C;
    return OneOf(pid, 0x0005, 0x0007, 0x0009, 0x0011, 0x0017, 0x001C, 0x001F, 0x0021, 0x0025, 0x0028, 0x002C,
        0x0030, 0x003A, 0x003C, 0x003E, 0x0042, 0x0046, 0x0050, 0x0052, 0x0056);
}

const wchar_t* LamzuName(uint16_t vid, uint16_t pid) {
    if (vid == 0x373E && OneOf(pid, 0x001C, 0x001D, 0x001E)) return L"LAMZU Maya X";
    if ((vid == 0x373E && pid == 0x0016) || (vid == 0x37B0 && pid == 0x001F)) return L"LAMZU Maya X V2";
    if (vid == 0x37B0 && OneOf(pid, 0x0005, 0x000B, 0x000C)) return L"LAMZU Tachi";
    if (vid == 0x37B0 && OneOf(pid, 0x001C, 0x001E)) return L"LAMZU Tachi Lite";
    if (vid == 0x37B0 && OneOf(pid, 0x0009, 0x000F, 0x0010)) return L"LAMZU Inca";
    if (vid == 0x37B0 && OneOf(pid, 0x0011, 0x0013, 0x0015, 0x003C, 0x0050)) return L"LAMZU Maya";
    if (vid == 0x37B0 && OneOf(pid, 0x0007, 0x000D, 0x000E)) return L"LAMZU Paro";
    if (vid == 0x37B0 && OneOf(pid, 0x0017, 0x0019, 0x001B)) return L"LAMZU Thorn";
    if (vid == 0x37B0 && OneOf(pid, 0x0021, 0x0003, 0x0023, 0x0030, 0x0032, 0x0040)) return L"LAMZU Thorn V2";
    if (vid == 0x37B0 && OneOf(pid, 0x0025, 0x0027)) return L"LAMZU Atlantis OG Champion";
    if (vid == 0x37B0 && OneOf(pid, 0x0028, 0x002B, 0x002A, 0x003E, 0x003F)) return L"LAMZU Atlantis Mini";
    if (vid == 0x37B0 && OneOf(pid, 0x002C, 0x0052)) return L"LAMZU Maya M";
    if (vid == 0x37B0 && OneOf(pid, 0x003A, 0x003B, 0x0044)) return L"LAMZU Maya X";
    if (vid == 0x37B0 && OneOf(pid, 0x0042, 0x0056)) return L"LAMZU Orcus";
    if (vid == 0x37B0 && OneOf(pid, 0x0046, 0x0054)) return L"LAMZU Mini";
    return nullptr;
}

void Lamzu(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (!OneOf(col.vid, 0x373E, 0x37B0) || col.usagePage != 0xFFFF || col.usage != 0 || col.featureLength != 65)
            continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, false);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        uint8_t req[65]{};
        req[3] = 0x02;
        req[4] = 0x02;
        req[6] = 0x83;
        if (!poll::SetFeature(handle, req, 65)) continue;
        Nap(deadline, 100);
        std::vector<uint8_t> reply;
        if (!poll::GetFeature(handle, 0x00, 65, reply) || reply.size() < 10) continue;
        int charge = 0;
        int percent = 0;
        if (reply[1] == 0xA1 && reply[4] == 0x02 && reply[6] == 0x83) {
            charge = reply[7];
            percent = reply[8];
        } else if (reply[0] == 0xA1 && reply[3] == 0x02 && reply[5] == 0x83) {
            charge = reply[6];
            percent = reply[7];
        } else continue;
        if (percent < 1 || percent > 100) continue;
        const wchar_t* known = LamzuName(col.vid, col.pid);
        std::wstring name = known ? known : OrProduct(col.product, L"LAMZU");
        poll::Add(found, claimed, col.vid, col.pid, L"lamzu-" + Hex4(col.vid) + L"-" + Hex4(col.pid), name, L"mouse",
            percent, charge == 1, LamzuCable(col.vid, col.pid) ? L"USB" : L"2.4 GHz");
    }
}

void MchoseG3(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t pids[] = {0x418C, 0x4245};
    for (uint16_t pid : pids) {
        for (const auto& col : all) {
            if (col.vid != 0x3837 || col.pid != pid || col.usagePage != 0xFF01 || col.usage != 0x0010) continue;
            if (col.outputLength < 65 || col.inputLength < 65) continue;
            if (poll::Taken(claimed, col.vid, col.pid)) continue;
            HANDLE handle = poll::Open(col, true);
            if (!Opened(handle)) continue;
            Guard guard(handle);
            const uint8_t req[] = {0x00, 0x55, 0x30, 0xA5, 0x0B, 0x2E, 0x01, 0x01, 0x01};
            std::vector<uint8_t> reply;
            if (!Query(handle, req, (int)sizeof(req), col.outputLength, deadline, 1000,
                    [](const std::vector<uint8_t>& body) {
                        return body.size() >= 10 && body[0] == 0xAA && body[1] == 0x30 && body[8] >= 1 && body[8] <= 100;
                    }, reply))
                continue;
            poll::Add(found, claimed, col.vid, col.pid, L"mchose-g3v2", OrProduct(col.product, L"MCHOSE G3 V2"),
                L"mouse", reply[8], reply[9] == 1, pid == 0x418C ? L"USB" : L"2.4 GHz");
            return;
        }
    }
}

bool BlkFrame(const std::vector<uint8_t>& body) {
    return body.size() >= 4 && body[0] == 0x55 &&
        (body[1] == 0x0A || (body[1] == 0x65 && OneOf(body[3], 2, 3, 4, 26) && body[2] <= 100));
}

void Blk(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x291D || col.pid != 0x385D || col.usagePage != 0xFF90 || col.usage != 1) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        const uint8_t req[] = {0x55, 0x65, 0x01};
        for (int attempt = 0; attempt < 2; attempt++) {
            std::vector<uint8_t> reply;
            if (!Query(handle, req, (int)sizeof(req), AtLeast(col.outputLength, 64), deadline, 1000, BlkFrame, reply))
                continue;
            if (reply[1] == 0x0A || reply[3] == 26) {
                poll::Claim(claimed, col.vid, col.pid);
                return;
            }
            poll::Add(found, claimed, col.vid, col.pid, L"mchose-v9pro", OrProduct(col.product, L"MCHOSE V9 PRO"),
                L"headset", reply[2], reply[3] == 3, L"2.4 GHz", reply[3] == 4);
            return;
        }
    }
}

void Raigor(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        bool id = (col.vid == 0x1EA7 && OneOf(col.pid, 0x0066, 0x0064)) || (col.vid == 0x32C2 && col.pid == 0x0064);
        if (!id || col.usagePage != 0xFFB5 || col.usage != 1 || col.inputLength != 8 || col.outputLength != 8) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        const uint8_t req[] = {0xB5, 0x05, 0, 0, 0, 0, 0, 0};
        std::vector<uint8_t> reply;
        if (!Query(handle, req, 8, 8, deadline, 1200,
                [](const std::vector<uint8_t>& body) {
                    return body.size() >= 8 && body[0] == 0xB5 &&
                        ((body[1] == 0x05 && body[2] == 0x94 && body[3] == 0x04 && body[6] <= 100) ||
                            (body[1] == 0x67 && body[7] <= 100));
                }, reply))
            continue;
        int percent = reply[1] == 0x67 ? reply[7] : reply[6];
        poll::Add(found, claimed, col.vid, col.pid, L"raigor-" + Hex4(col.vid) + L"-" + Hex4(col.pid),
            OrProduct(col.product, L"2.4 GHz mouse"), L"mouse", percent, false, L"2.4 GHz");
    }
}

void Semico(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x1A2C || !OneOf(col.pid, 0x8FFF, 0xA034, 0xA036) || poll::Iface(col.path) != 0) continue;
        if (col.usagePage != 0xFF02 || col.usage != 2 || col.inputLength != 65 || col.outputLength != 65) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        uint8_t req[65]{};
        req[1] = 0xAA;
        req[2] = 0x55;
        req[3] = 0xCC;
        req[4] = 0x33;
        req[5] = 0x0E;
        std::vector<uint8_t> reply;
        if (!Query(handle, req, 65, 65, deadline, 600,
                [](const std::vector<uint8_t>& body) {
                    return body.size() >= 7 && body[0] == 0xAA && body[1] == 0x55 && body[2] == 0xCC &&
                        body[3] == 0x33 && body[4] == 0x0E;
                }, reply))
            continue;
        if (reply[6] == 0 || reply[6] > 3 || reply[5] > 100) {
            if (reply[6] == 0) poll::Claim(claimed, col.vid, col.pid);
            continue;
        }
        std::wstring name = col.pid == 0xA034 ? L"Attack Shark X98"
            : col.pid == 0xA036 ? L"AJAZZ AK820 Max Plus"
            : OrProduct(col.product, L"Wireless keyboard");
        poll::Add(found, claimed, col.vid, col.pid, L"semico-1A2C", name, L"keyboard", reply[5], false,
            col.pid == 0x8FFF ? L"2.4 GHz" : L"USB");
    }
}

void Telink(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x248A || !OneOf(col.pid, 0xFF4C, 0xFF4E)) continue;
        if (col.usagePage != 0x008C || col.usage != 1 || col.inputLength != 33 || col.outputLength != 33) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        bool cable = col.pid == 0xFF4E;
        if (poll::Iface(col.path) != (cable ? 2 : 1)) continue;
        HANDLE handle = poll::Open(col, false);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        uint8_t req[21]{};
        req[0] = 0x51;
        req[1] = 0x06;
        if (!poll::SetFeature(handle, req, 21)) continue;
        int64_t end = NowMs() + Budget(deadline, 200);
        bool ok = false;
        uint8_t percent = 0;
        uint8_t charge = 0;
        while (NowMs() < end) {
            Nap(deadline, 10);
            std::vector<uint8_t> reply;
            if (!poll::GetFeature(handle, 0x51, 21, reply) || reply.size() < 13) continue;
            if (reply[0] != 0x51 || reply[1] != 0x06 || reply[2] != 0x01) continue;
            if ((uint16_t)(reply[4] | (reply[5] << 8)) != 0x248A) continue;
            int mode = reply[10] & 7;
            if (mode > 1) continue;
            bool connected = mode == 0 || (reply[10] & 8) != 0;
            if (!connected || reply[11] > 100 || reply[12] > 1) continue;
            percent = reply[11];
            charge = reply[12];
            ok = true;
            break;
        }
        if (!ok) continue;
        poll::Add(found, claimed, col.vid, col.pid, L"machenike-248A", OrProduct(col.product, L"Machenike L7"),
            L"mouse", percent, charge == 1, cable ? L"USB" : L"2.4 GHz");
    }
}

void Icarus(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x7768 || col.pid != 0x6434 || col.usagePage != 0xFFB2 || col.usage != 1) continue;
        if (col.inputLength != 64 || col.outputLength != 64) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        uint8_t req[64]{};
        req[0] = 0x06;
        req[1] = 0x05;
        std::vector<uint8_t> reply;
        if (!Query(handle, req, 64, 64, deadline, 500,
                [](const std::vector<uint8_t>& body) {
                    return body.size() > 13 && body[0] == 0x06 && body[1] == 0x05 && body[2] == 0x26 && body[13] <= 100;
                }, reply))
            continue;
        poll::Add(found, claimed, col.vid, col.pid, L"icarus-6434", OrProduct(col.product, L"Press Play ICARUS V2"),
            L"mouse", reply[13], false, L"2.4 GHz");
    }
}

int RacePercent(const std::vector<uint8_t>& body) {
    if (body.size() < 9 || body[0] != 0x07) return -1;
    int i = 3;
    while (i + 6 <= (int)body.size()) {
        if (body[i] != 0x05) { i++; continue; }
        int len = body[i + 2] | (body[i + 3] << 8);
        if (len < 2 || i + 4 + len > (int)body.size()) break;
        int op = body[i + 4] | (body[i + 5] << 8);
        if (body[i + 1] == 0x5D && op == 0x0CD6 && len >= 5 && body[i + 6] == 0 && body[i + 8] <= 100) return body[i + 8];
        i += 4 + len;
    }
    return -1;
}

int RaceLevel(const HidInfo& col, int64_t deadline) {
    HANDLE handle = poll::Open(col, true);
    if (!Opened(handle)) return -1;
    Guard guard(handle);
    std::vector<uint8_t> before;
    poll::GetInput(handle, 0x07, 62, before);
    uint8_t req[62]{};
    const uint8_t ask[] = {0x06, 0x07, 0x80, 0x05, 0x5A, 0x03, 0x00, 0xD6, 0x0C, 0x00};
    for (int i = 0; i < (int)sizeof(ask); i++) req[i] = ask[i];
    if (!poll::Write(handle, req, 62, 62)) return -1;
    for (int i = 0; i < 12; i++) {
        Nap(deadline, 60);
        std::vector<uint8_t> reply;
        if (!poll::GetInput(handle, 0x07, 62, reply)) continue;
        if (i + 1 < 12 && before == reply) continue;
        int level = RacePercent(reply);
        if (level >= 0) return level;
    }
    return -1;
}

void Race(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x3738 || col.pid != 0x0072 || col.usagePage != 0xFF13 || col.usage != 1) continue;
        if (col.inputLength != 62 || col.outputLength != 62) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        int level = RaceLevel(col, deadline);
        if (level < 0) {
            poll::Claim(claimed, col.vid, col.pid);
            continue;
        }
        poll::Add(found, claimed, col.vid, col.pid, L"endorfy-viro", L"ENDORFY Viro Wireless", L"headset", level, false,
            L"2.4 GHz");
    }
}

void Evision(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x3738 || col.pid != 0x00BB || col.usagePage != 0xFF1C || col.usage != 0x0092) continue;
        if (col.outputLength < 64) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        uint16_t id = (uint16_t)NowMs();
        if (id == 0) id = 1;
        uint8_t req[64]{};
        req[0] = 0x04;
        req[1] = (uint8_t)id;
        req[2] = (uint8_t)(id >> 8);
        req[3] = 0x1A;
        std::vector<uint8_t> reply;
        if (!Query(handle, req, 64, AtLeast(col.outputLength, 64), deadline, 500,
                [id](const std::vector<uint8_t>& body) {
                    return body.size() >= 10 && body[0] == 0x04 && body[1] == (uint8_t)id && body[2] == (uint8_t)(id >> 8) &&
                        body[3] == 0x1A && body[8] <= 100 && body[9] <= 2;
                }, reply))
            continue;
        poll::Add(found, claimed, col.vid, col.pid, L"endorfy-celeris", L"ENDORFY Celeris 1800", L"keyboard", reply[8],
            reply[9] != 0, L"2.4 GHz");
    }
}

uint8_t NrfSum(const uint8_t* frame, int length) {
    int sum = 0;
    int n = length < 63 ? length : 63;
    for (int i = 0; i < n; i++) sum += frame[i];
    return (uint8_t)(0xA1 - sum);
}

bool LauncherQuery(HANDLE handle, uint8_t command, int64_t deadline, std::vector<uint8_t>& reply) {
    uint8_t payload[64]{};
    payload[0] = command;
    payload[2] = 0x81;
    payload[3] = 0x01;
    payload[63] = NrfSum(payload, 64);
    uint8_t req[65]{};
    for (int i = 0; i < 64; i++) req[i + 1] = payload[i];
    std::vector<uint8_t> raw;
    if (!Query(handle, req, 65, 65, deadline, 600,
            [command](const std::vector<uint8_t>& body) {
                return body.size() >= 13 && body[0] == command && body[3] == 0x01;
            }, raw)) {
        reply.clear();
        return false;
    }
    if (raw.size() == 65 && raw[0] == 0) reply.assign(raw.begin() + 1, raw.end());
    else reply = raw;
    return reply.size() >= 13 && reply[0] == command;
}

void Launcher(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x1915 || !OneOf(col.pid, 0x0723, 0x072D, 0x0727)) continue;
        if (col.pid == 0x0727 && poll::Iface(col.path) != 3) continue;
        if (col.usagePage != 0xFF0A || col.usage != 1 || col.inputLength != 65 || col.outputLength != 65) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        std::vector<uint8_t> reply;
        if (!LauncherQuery(handle, 0x41, deadline, reply)) continue;
        if (reply.size() < 64 || reply[2] != 0x8C || reply[6] > 100 || reply[63] != NrfSum(reply.data(), (int)reply.size()))
            continue;
        bool owl = col.pid == 0x0727;
        poll::Add(found, claimed, col.vid, col.pid, owl ? L"waizowl:0727" : L"darmoshark-" + Hex4(col.pid),
            owl ? L"WAIZOWL OGM Wireless" : OrProduct(col.product, L"Darmoshark"),
            L"mouse", reply[6], false, col.pid == 0x072D ? L"USB" : L"2.4 GHz");
    }
}

void Xiberia(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid == 0x36F9 && col.pid == 0xC001 && col.usagePage == 0xFF90 && col.usage == 1 &&
            col.inputLength == 64 && col.outputLength == 64 && poll::Iface(col.path) == 0) {
            if (col.product != L"XIBERIA K03S Wireless 7.1" || poll::Taken(claimed, col.vid, col.pid)) continue;
            HANDLE handle = poll::Open(col, true);
            if (!Opened(handle)) continue;
            Guard guard(handle);
            const uint8_t ask[] = {0x55, 0x65, 0x01};
            std::vector<uint8_t> reply;
            if (!Query(handle, ask, 3, 64, deadline, 1000,
                    [](const std::vector<uint8_t>& body) {
                        return body.size() >= 4 && body[0] == 0x55 && body[1] == 0x65 && body[2] <= 100 &&
                            (body[3] == 2 || (body[3] == 0 && body[2] > 1));
                    }, reply))
                continue;
            poll::Add(found, claimed, col.vid, col.pid, L"xiberia:k03s:c001", L"XIBERIA K03S Wireless 7.1",
                L"headset", reply[2], reply[3] == 0, L"2.4 GHz");
            continue;
        }
        if (col.vid != 0x36F9 || !OneOf(col.pid, 0xF001, 0xF002, 0xF008, 0xF016) || col.usage != 1) continue;
        if (!OneOf(col.usagePage, 0xFF90, 0xFF82, 0xFF00) || col.inputLength < 64 || col.outputLength < 64) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        int percent = -1;
        std::vector<uint8_t> first;
        const uint8_t askA[] = {0x55, 0x65, 0x00, 0x00};
        if (Query(handle, askA, (int)sizeof(askA), col.outputLength, deadline, 400,
                [](const std::vector<uint8_t>& body) {
                    return body.size() >= 4 && body[0] == 0x55 && body[1] == 0x65 && body[2] == 0 && body[3] >= 1 &&
                        body[3] <= 100;
                }, first))
            percent = first[3];
        else {
            std::vector<uint8_t> second;
            const uint8_t askB[] = {0x55, 0x10, 0x01};
            if (Query(handle, askB, (int)sizeof(askB), col.outputLength, deadline, 400,
                    [](const std::vector<uint8_t>& body) {
                        return body.size() >= 8 && body[0] == 0x55 && body[1] == 0x10 && body[2] == 0x01 && body[4] == 0x01 &&
                            (body[7] & 0x7F) <= 100;
                    }, second))
                percent = second[7] & 0x7F;
        }
        if (percent < 0) continue;
        poll::Add(found, claimed, col.vid, col.pid, L"xiberia-" + Hex4(col.pid), OrProduct(col.product, L"XIBERIA"),
            L"headset", percent, false, L"2.4 GHz");
    }
}

void Sc580(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        bool id = (col.vid == 0x088D && col.pid == 0x062E) || (col.vid == 0x089D && col.pid == 0x062F);
        if (!id) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        if (col.usagePage != 0xFF02 || col.usage != 0 || col.inputLength < 33 || col.outputLength < 33) continue;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        uint8_t req[33]{};
        req[1] = 0x30;
        req[3] = 0x01;
        std::vector<uint8_t> reply;
        if (!Query(handle, req, 33, col.outputLength, deadline, 1000,
                [](const std::vector<uint8_t>& body) { return body.size() >= 32 && body[0] == 0x30 && body[1] == 0; }, reply))
            continue;
        int sum = 0;
        for (int i = 4; i < 31; i++) sum += reply[i];
        if ((sum & 0xFF) != reply[31]) continue;
        if (reply[14] == 0 || reply[13] > 100) continue;
        bool charging = reply[12] == 1;
        int percent = charging ? -1 : reply[13];
        if (reply[12] == 2) {
            percent = reply[13];
            charging = false;
        }
        poll::Add(found, claimed, col.vid, col.pid, L"aula-sc580", OrProduct(col.product, L"AULA SC580"), L"mouse",
            percent, charging, col.pid == 0x062E ? L"USB" : L"2.4 GHz");
    }
}

void Zebronics(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    for (const auto& col : all) {
        if (col.vid != 0x3554 || col.pid != 0xFC0A || col.usagePage != 0xFF02 || col.usage != 2 || col.featureLength < 8)
            continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, false);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        std::vector<uint8_t> reply;
        if (!poll::GetFeature(handle, 0x06, col.featureLength, reply) || reply.size() < 8 || reply[0] != 0x06 ||
            reply[1] != 0 || reply[2] != 0x02 || reply[5] > 100)
            continue;
        poll::Add(found, claimed, col.vid, col.pid, L"zebronics-3554-FC0A", L"Zebronics wireless mouse", L"mouse",
            reply[5], false, L"2.4 GHz");
    }
}

int ZowiePercent(int mv) {
    int volts[] = {4200, 4000, 3890, 3760, 3680, 3500};
    int percents[] = {100, 75, 50, 25, 10, 0};
    if (mv >= volts[0]) return 100;
    if (mv <= volts[5]) return 0;
    for (int i = 0; i < 5; i++) {
        if (mv <= volts[i] && mv >= volts[i + 1])
            return percents[i + 1] + (mv - volts[i + 1]) * (percents[i] - percents[i + 1]) / (volts[i] - volts[i + 1]);
    }
    return 0;
}

struct Trend {
    uint16_t pid;
    bool has;
    bool charging;
    int peak;
    int trough;
};

bool ZowieCharging(uint16_t pid, int mv) {
    static std::vector<Trend> rows;
    Trend* slot = nullptr;
    for (auto& row : rows)
        if (row.pid == pid) slot = &row;
    if (!slot || !slot->has) {
        Trend next{pid, true, mv >= 4250, mv, mv};
        if (!slot) rows.push_back(next);
        else *slot = next;
        return mv >= 4250;
    }
    if (slot->charging) {
        int peak = slot->peak > mv ? slot->peak : mv;
        if (mv <= peak - 20) {
            *slot = {pid, true, false, peak, mv};
            return false;
        }
        *slot = {pid, true, true, peak, slot->trough};
        return true;
    }
    int trough = slot->trough < mv ? slot->trough : mv;
    if (mv >= trough + 50) {
        *slot = {pid, true, true, mv, trough};
        return true;
    }
    *slot = {pid, true, false, slot->peak, trough};
    return false;
}

std::wstring ZowieDwName(uint16_t pid, const std::wstring& product) {
    if (pid == 0x8008) return L"ZOWIE U2";
    if (product.empty() || ContainsI(product, L"Receiver")) return L"ZOWIE DW mouse";
    return product;
}

void Zowie(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (const auto& col : all) {
        if (col.vid != 0x04A5 || !OneOf(col.pid, 0x8005, 0x8006)) continue;
        if (!((col.usagePage >= 0xFF00 || col.usagePage == 0x00FF) && col.outputLength == 65)) continue;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        HANDLE handle = poll::Open(col, true);
        if (!Opened(handle)) continue;
        Guard guard(handle);
        const uint8_t req[] = {0x00, 0xA5, 0x03};
        std::vector<uint8_t> reply;
        if (!Query(handle, req, (int)sizeof(req), 65, deadline, 1000,
                [](const std::vector<uint8_t>& body) { return body.size() >= 3; }, reply))
            continue;
        int mv = reply[0] | (reply[1] << 8);
        if (mv != 0 && (mv < 3000 || mv > 4500)) continue;
        if (mv == 0) {
            poll::Claim(claimed, col.vid, col.pid);
            continue;
        }
        int percent = (reply[2] >= 1 && reply[2] <= 100) ? reply[2] : ZowiePercent(mv);
        bool cable = col.pid == 0x8005;
        poll::Add(found, claimed, col.vid, col.pid, L"zowie-" + Hex4(col.pid), L"ZOWIE EC-CW", L"mouse", percent, cable,
            cable ? L"USB" : L"2.4 GHz");
    }
    std::vector<uint16_t> pids;
    for (const auto& col : all) {
        if (col.vid != 0x04A5) continue;
        bool seen = false;
        for (uint16_t pid : pids)
            if (pid == col.pid) seen = true;
        if (!seen) pids.push_back(col.pid);
    }
    for (uint16_t pid : pids) {
        if (OneOf(pid, 0x8005, 0x8006) || poll::Taken(claimed, 0x04A5, pid)) continue;
        const HidInfo* cmd = nullptr;
        const HidInfo* rep = nullptr;
        for (const auto& col : all) {
            if (col.vid != 0x04A5 || col.pid != pid) continue;
            if (!cmd && col.usagePage == 0xFF03 && col.outputLength == 16) cmd = &col;
            if (!rep && col.usagePage == 0xFF04 && col.inputLength == 16) rep = &col;
        }
        if (!cmd || !rep) continue;
        HANDLE input = poll::Open(*rep, true);
        HANDLE output = poll::Open(*cmd, true);
        Guard2 guard(input, output);
        if (!Opened(input) || !Opened(output)) continue;
        const uint8_t req[] = {0x08, 0xB4, 0x15};
        if (!poll::Write(output, req, (int)sizeof(req), 16)) continue;
        int64_t end = NowMs() + Budget(deadline, 1500);
        std::vector<uint8_t> reply;
        bool ok = false;
        while (NowMs() < end) {
            int left = (int)(end - NowMs());
            if (left <= 0 || !poll::ReadBody(input, left, reply) || reply.size() < 5 || reply[0] != 0x09) continue;
            ok = true;
            break;
        }
        if (!ok || reply[1] == 0xE6 || reply[4] != 0xC8) continue;
        int mv = (reply[1] * 256 + reply[2]) * 10;
        if (mv == 0) continue;
        bool cable = !OneOf(pid, 0x800A, 0x8008);
        poll::Add(found, claimed, 0x04A5, pid, L"zowie-" + Hex4(pid), ZowieDwName(pid, cmd->product), L"mouse",
            ZowiePercent(mv), cable || ZowieCharging(pid, mv), cable ? L"USB" : L"2.4 GHz");
    }
}

void Akko(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    struct Model { uint16_t pid; const wchar_t* name; };
    const Model models[] = {{0x000C, L"Akko V9 Dash Pro"}, {0x000F, L"Akko Dash V9 Ultra"}};
    for (const Model& model : models) {
        for (const auto& col : all) {
            if (col.vid != 0x38EE || col.pid != model.pid || col.usagePage != 0xFF1C || col.usage != 0x0092) continue;
            if (col.inputLength != 64 || col.outputLength != 64) continue;
            if (poll::Taken(claimed, col.vid, col.pid)) continue;
            HANDLE handle = poll::Open(col, true);
            if (!Opened(handle)) continue;
            Guard guard(handle);
            uint8_t frame[64]{};
            frame[0] = 0x04;
            frame[3] = 0x1A;
            frame[4] = 0x03;
            frame[7] = 0x55;
            int sum = 0;
            for (int i = 3; i < 64; i++) sum += frame[i];
            frame[1] = (uint8_t)sum;
            frame[2] = (uint8_t)(sum >> 8);
            std::vector<uint8_t> reply;
            if (!Query(handle, frame, 64, 64, deadline, 400,
                    [](const std::vector<uint8_t>& body) {
                        return body.size() >= 10 && body[0] == 0x04 && body[3] == 0x1A && body[8] <= 100;
                    }, reply))
                continue;
            poll::Add(found, claimed, col.vid, col.pid, L"akko-" + Hex4(model.pid), model.name, L"mouse", reply[8],
                reply[9] != 0, L"2.4 GHz");
        }
    }
}

bool PulsarFeat(HANDLE handle, int featLen, uint8_t cat, uint8_t reg, uint8_t sub, std::vector<uint8_t>& reply) {
    int len = featLen < 65 ? 65 : featLen;
    std::vector<uint8_t> req(len);
    req[2] = cat;
    req[3] = reg;
    req[4] = sub;
    unsigned sum = 0;
    for (int i = 1; i < 63; i++) sum += req[i];
    req[63] = (uint8_t)(sum & 0xFF);
    req[64] = (uint8_t)(sum >> 8);
    for (int attempt = 0; attempt < 3; attempt++) {
        if (!poll::SetFeature(handle, req.data(), len)) return false;
        for (int read = 0; read < 6; read++) {
            Sleep(50);
            if (!poll::GetFeature(handle, 0, len, reply) || (int)reply.size() < 8) return false;
            if (reply[2] != cat || reply[3] != reg || reply[4] != sub) continue;
            if (reply[1] == 0x01 || reply[1] == 0x05) return true;
        }
    }
    return false;
}

void Pulsar(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    struct Row { uint16_t pid; bool cable; bool b4; const wchar_t* name; };
    const Row rows[] = {
        {0x3402, true, false, L"Pulsar X2 V3"},
        {0x3406, true, false, L"Pulsar X2 V3 eS"},
        {0x5402, false, false, nullptr},
        {0x5403, false, false, nullptr},
        {0x5404, false, false, L"Pulsar Feinmann FO1"},
        {0x5405, false, true, nullptr},
        {0x7401, true, true, nullptr},
    };
    for (auto& row : rows) {
        if (!Live(deadline) || poll::Taken(claimed, 0x3710, row.pid)) continue;
        if (row.b4) {
            for (const auto& col : all) {
                if (col.vid != 0x3710 || col.pid != row.pid || col.usagePage != 1 || col.usage != 0) continue;
                if (col.inputLength != 65 || col.outputLength != 65) continue;
                HANDLE handle = poll::Open(col, true);
                if (!Opened(handle)) continue;
                Guard guard(handle);
                const uint8_t req[] = {0x00, 0xB4};
                std::vector<uint8_t> reply;
                if (!poll::Ask(handle, req, 2, 65, 1000, [](const std::vector<uint8_t>& body) {
                        return body.size() >= 7 && body[0] == 0xB4 && body[1] <= 100 && body[5] == 0x40 && body[6] <= 1;
                    }, reply))
                    continue;
                const wchar_t* name = row.pid == 0x7401 ? L"Pulsar ZYWOO The Chosen X" : L"Pulsar wireless mouse";
                if (row.pid == 0x7401 && !col.product.empty()) name = col.product.c_str();
                poll::Add(found, claimed, 0x3710, row.pid, L"pulsar:" + Hex4(row.pid), name, L"mouse", reply[1],
                    reply[6] != 0, row.cable ? L"USB" : L"2.4 GHz");
                break;
            }
            continue;
        }
        for (const auto& col : all) {
            if (col.vid != 0x3710 || col.pid != row.pid || col.featureLength < 65) continue;
            if (row.pid == 0x5404 && !(poll::Iface(col.path) == 3 && col.usagePage == 0xFFFF && col.usage == 1)) continue;
            HANDLE handle = poll::Open(col, true);
            if (!Opened(handle)) continue;
            Guard guard(handle);
            if (row.pid == 0x5402) poll::Claim(claimed, 0x3710, row.pid);
            std::vector<uint8_t> reply;
            if (!PulsarFeat(handle, col.featureLength, 0x08, 0x81, 0x01, reply) || reply[1] != 0x01) continue;
            if (reply.size() < 8 || reply[7] < 1 || reply[7] > 100) continue;
            bool charging = row.cable;
            std::vector<uint8_t> charge;
            if (!row.cable && PulsarFeat(handle, col.featureLength, 0x08, 0x83, 0x01, charge) && charge[1] == 0x01 &&
                charge.size() > 7)
                charging = charge[7] == 1;
            const wchar_t* name = row.name;
            if (!name) {
                bool generic = col.product.empty() || col.product.find(L"Dongle") != std::wstring::npos ||
                    col.product.find(L"Receiver") != std::wstring::npos;
                name = generic ? L"Pulsar wireless mouse" : col.product.c_str();
            }
            poll::Add(found, claimed, 0x3710, row.pid, L"pulsar:" + Hex4(row.pid), name, L"mouse", reply[7], charging,
                row.cable ? L"USB" : L"2.4 GHz");
            break;
        }
    }
}

void Qcy(std::vector<Device>& found, ClaimSet& claimed) {
    const GUID battery{0x72631e54, 0x78a4, 0x11d0, {0xbc, 0xf7, 0x00, 0xaa, 0x00, 0xb7, 0xb3, 0x2a}};
    HDEVINFO list = SetupDiGetClassDevsW(&battery, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (list == INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA iface{sizeof(iface)};
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(list, nullptr, &battery, i, &iface); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(list, &iface, nullptr, 0, &need, nullptr);
        if (need < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        std::vector<uint8_t> buf(need);
        auto* detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)buf.data();
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(list, &iface, detail, need, nullptr, nullptr)) continue;
        std::wstring path = detail->DevicePath;
        for (auto& ch : path) ch = (wchar_t)towlower(ch);
        if (path.find(L"vid_3654&pid_4a55") == std::wstring::npos) continue;
        if (poll::Taken(claimed, 0x3654, 0x4A55)) break;
        HANDLE handle = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) continue;
        DWORD got = 0, wait = 0;
        ULONG tag = 0;
        bool ok = DeviceIoControl(handle, IOCTL_BATTERY_QUERY_TAG, &wait, sizeof(wait), &tag, sizeof(tag), &got, nullptr) && tag;
        int percent = -1;
        bool charging = false;
        if (ok) {
            BATTERY_QUERY_INFORMATION query{};
            query.BatteryTag = tag;
            query.InformationLevel = BatteryInformation;
            BATTERY_INFORMATION info{};
            BATTERY_WAIT_STATUS statusWait{};
            statusWait.BatteryTag = tag;
            BATTERY_STATUS status{};
            ok = DeviceIoControl(handle, IOCTL_BATTERY_QUERY_INFORMATION, &query, sizeof(query), &info, sizeof(info), &got, nullptr) &&
                DeviceIoControl(handle, IOCTL_BATTERY_QUERY_STATUS, &statusWait, sizeof(statusWait), &status, sizeof(status), &got, nullptr) &&
                info.FullChargedCapacity > 0 && info.FullChargedCapacity != BATTERY_UNKNOWN_CAPACITY &&
                status.Capacity != BATTERY_UNKNOWN_CAPACITY;
            if (ok) {
                unsigned long long p = ((unsigned long long)status.Capacity * 100 + info.FullChargedCapacity / 2) / info.FullChargedCapacity;
                percent = (int)(p > 100 ? 100 : p);
                charging = (status.PowerState & BATTERY_CHARGING) != 0;
            }
        }
        CloseHandle(handle);
        if (percent >= 0) poll::Add(found, claimed, 0x3654, 0x4A55, L"qcy:h3pro", L"QCY H3 Pro", L"headset", percent, charging, L"USB");
    }
    SetupDiDestroyDeviceInfoList(list);
}

}  // namespace

void CatalogRun(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    auto run = [&](const char* name, auto fn) {
        if (!Live(deadline)) return;
        try {
            fn();
        } catch (...) {
            LogLine(std::string(name) + " failed");
        }
    };
    run("bitmouse", [&] { Bitmouse(all, found, claimed, deadline); });
    run("holtek", [&] { Holtek(all, found, claimed, deadline); });
    run("pulsar", [&] { Pulsar(all, found, claimed, deadline); });
    run("kysona", [&] { Kysona(all, found, claimed, deadline); });
    run("sprime", [&] { Sprime(all, found, claimed, deadline); });
    run("sinowealth", [&] { Sinowealth(all, found, claimed, deadline); });
    run("nuphy", [&] { Nuphy(all, found, claimed, deadline); });
    run("lamzu", [&] { Lamzu(all, found, claimed, deadline); });
    run("mchoseg3", [&] { MchoseG3(all, found, claimed, deadline); });
    run("blk", [&] { Blk(all, found, claimed, deadline); });
    run("raigor", [&] { Raigor(all, found, claimed, deadline); });
    run("semico", [&] { Semico(all, found, claimed, deadline); });
    run("telink", [&] { Telink(all, found, claimed, deadline); });
    run("icarus", [&] { Icarus(all, found, claimed, deadline); });
    run("race", [&] { Race(all, found, claimed, deadline); });
    run("evision", [&] { Evision(all, found, claimed, deadline); });
    run("launcher", [&] { Launcher(all, found, claimed, deadline); });
    run("xiberia", [&] { Xiberia(all, found, claimed, deadline); });
    run("sc580", [&] { Sc580(all, found, claimed, deadline); });
    run("zebronics", [&] { Zebronics(all, found, claimed); });
    run("zowie", [&] { Zowie(all, found, claimed, deadline); });
    run("akko", [&] { Akko(all, found, claimed, deadline); });
    run("qcy", [&] { Qcy(found, claimed); });
}
