#include "app.h"

namespace {

int64_t g_deadline = 0;
bool Live() { return ::Live(g_deadline); }
bool Bad(HANDLE h) { return h == INVALID_HANDLE_VALUE; }

struct Hid {
    HANDLE h;
    explicit Hid(HANDLE handle) : h(handle) {}
    Hid(const Hid&) = delete;
    Hid& operator=(const Hid&) = delete;
    ~Hid() { poll::Close(h); }
    bool bad() const { return h == INVALID_HANDLE_VALUE; }
};

struct DevInfoData {
    DWORD cbSize;
    GUID classGuid;
    DWORD devInst;
    ULONG_PTR reserved;
};

extern "C" {
__declspec(dllimport) HANDLE __stdcall SetupDiGetClassDevsW(const GUID*, const wchar_t*, HWND, DWORD);
__declspec(dllimport) int __stdcall SetupDiEnumDeviceInfo(HANDLE, DWORD, DevInfoData*);
__declspec(dllimport) int __stdcall SetupDiGetDeviceInstanceIdW(HANDLE, DevInfoData*, wchar_t*, DWORD, DWORD*);
__declspec(dllimport) HKEY __stdcall SetupDiOpenDevRegKey(HANDLE, DevInfoData*, DWORD, DWORD, DWORD, DWORD);
__declspec(dllimport) int __stdcall SetupDiDestroyDeviceInfoList(HANDLE);
}

std::wstring Hex(uint16_t v) {
    const wchar_t* digits = L"0123456789ABCDEF";
    std::wstring s(4, L'0');
    s[0] = digits[(v >> 12) & 0xF];
    s[1] = digits[(v >> 8) & 0xF];
    s[2] = digits[(v >> 4) & 0xF];
    s[3] = digits[v & 0xF];
    return s;
}

int Clamp(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

bool IsSpace(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == L'\v' || c == L'\f';
}

wchar_t AsciiLower(wchar_t c) {
    return (c >= L'A' && c <= L'Z') ? (wchar_t)(c - L'A' + L'a') : c;
}

std::wstring Trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && IsSpace(s[a])) a++;
    while (b > a && IsSpace(s[b - 1])) b--;
    return s.substr(a, b - a);
}

bool Ieq(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (AsciiLower(a[i]) != AsciiLower(b[i])) return false;
    return true;
}

bool ContainsI(const std::wstring& s, const wchar_t* token) {
    size_t n = wcslen(token);
    if (n == 0 || s.size() < n) return n == 0;
    for (size_t i = 0; i + n <= s.size(); i++) {
        bool ok = true;
        for (size_t j = 0; j < n; j++)
            if (AsciiLower(s[i + j]) != AsciiLower(token[j])) { ok = false; break; }
        if (ok) return true;
    }
    return false;
}

bool EndsWithI(const std::wstring& s, const wchar_t* suf) {
    size_t n = wcslen(suf);
    if (s.size() < n) return false;
    return Ieq(s.substr(s.size() - n), suf);
}

bool HasI(const std::vector<std::wstring>& set, const std::wstring& key) {
    for (auto& s : set) if (Ieq(s, key)) return true;
    return false;
}

bool HaveKey(const std::vector<Device>& found, const std::wstring& key) {
    for (auto& d : found) if (d.key == key) return true;
    return false;
}

std::wstring TrimProduct(std::wstring name) {
    name = Trim(name);
    const wchar_t* suffixes[] = {L" 2.4G Dongle", L" 2.4G", L" Dongle", L" Receiver"};
    for (auto suf : suffixes)
        if (EndsWithI(name, suf) && name.size() > wcslen(suf))
            name.resize(name.size() - wcslen(suf));
    return Trim(name);
}

std::wstring ReceiverKey(const std::wstring& path) {
    std::wstring text = path;
    for (auto& c : text) c = AsciiLower(c);
    auto a = text.find(L'#');
    auto b = a == std::wstring::npos ? std::wstring::npos : text.find(L'#', a + 1);
    auto end = b == std::wstring::npos ? std::wstring::npos : text.find(L'#', b + 1);
    if (end == std::wstring::npos) return text;
    std::wstring hw = text.substr(a + 1, b - a - 1);
    std::wstring inst = text.substr(b + 1, end - b - 1);
    auto col = hw.find(L"&col");
    if (col != std::wstring::npos && col + 6 <= hw.size()) hw.erase(col, 6);
    auto amp = inst.rfind(L'&');
    if (amp != std::wstring::npos) inst.erase(amp);
    return hw + L"#" + inst;
}

template <class T>
struct Table {
    std::vector<std::pair<std::wstring, T>> rows;
    T* find(const std::wstring& key) {
        for (auto& row : rows)
            if (row.first == key) return &row.second;
        return nullptr;
    }
    void set(const std::wstring& key, const T& value) {
        if (T* slot = find(key)) *slot = value;
        else rows.push_back({key, value});
    }
    void erase(const std::wstring& key) {
        for (auto it = rows.begin(); it != rows.end(); ++it)
            if (it->first == key) { rows.erase(it); return; }
    }
    std::vector<std::wstring> keys() const {
        std::vector<std::wstring> out;
        for (auto& row : rows) out.push_back(row.first);
        return out;
    }
};

template <class K, class V>
struct NumTable {
    std::vector<std::pair<K, V>> rows;
    V* find(K key) {
        for (auto& row : rows)
            if (row.first == key) return &row.second;
        return nullptr;
    }
    void set(K key, const V& value) {
        if (V* slot = find(key)) *slot = value;
        else rows.push_back({key, value});
    }
    void erase(K key) {
        for (auto it = rows.begin(); it != rows.end(); ++it)
            if (it->first == key) { rows.erase(it); return; }
    }
    bool contains(K key) { return find(key) != nullptr; }
};

std::vector<const HidInfo*> Cols(const std::vector<HidInfo>& all, uint16_t vid, uint16_t pid,
    const std::function<bool(const HidInfo&)>& ok) {
    std::vector<const HidInfo*> out;
    for (auto& c : all)
        if (c.vid == vid && c.pid == pid && ok(c)) out.push_back(&c);
    return out;
}

std::vector<uint16_t> PidsOf(const std::vector<HidInfo>& all, uint16_t vid) {
    std::vector<uint16_t> pids;
    for (auto& c : all) {
        if (c.vid != vid) continue;
        bool seen = false;
        for (auto p : pids) if (p == c.pid) seen = true;
        if (!seen) pids.push_back(c.pid);
    }
    return pids;
}

std::vector<uint16_t> PidsWhere(const std::vector<HidInfo>& all, uint16_t vid,
    const std::function<bool(uint16_t)>& ok) {
    std::vector<uint16_t> pids;
    for (auto pid : PidsOf(all, vid))
        if (ok(pid)) pids.push_back(pid);
    return pids;
}

bool AnyPid(const std::vector<HidInfo>& all, uint16_t vid, uint16_t pid) {
    for (auto& c : all) if (c.vid == vid && c.pid == pid) return true;
    return false;
}

void PreferUsage(std::vector<const HidInfo*>& cols, uint16_t usage) {
    std::stable_sort(cols.begin(), cols.end(), [&](const HidInfo* a, const HidInfo* b) {
        return (a->usage == usage) > (b->usage == usage);
    });
}

void PreferIface(std::vector<const HidInfo*>& cols, int iface) {
    std::stable_sort(cols.begin(), cols.end(), [&](const HidInfo* a, const HidInfo* b) {
        return (poll::Iface(a->path) == iface) > (poll::Iface(b->path) == iface);
    });
}

HANDLE OpenCol(const HidInfo& col, bool overlapped) {
    if (!Live()) return INVALID_HANDLE_VALUE;
    return poll::Open(col, overlapped);
}

bool ReadRep(HANDLE h, int ms, int reportLen, std::vector<uint8_t>& body) {
    if (reportLen <= 128) return poll::ReadBody(h, ms, body);
    body.clear();
    std::vector<uint8_t> buf((size_t)reportLen);
    int n = 0;
    if (!hiddev::ReadReport(h, buf.data(), reportLen, ms, n) || n <= 0) return false;
    int start = n > 1 && buf[0] == 0 ? 1 : 0;
    body.assign(buf.begin() + start, buf.begin() + n);
    return !body.empty();
}

bool SetFeat(HANDLE h, const HidInfo& col, const std::vector<uint8_t>& data) {
    int n = col.featureLength > 0 ? (int)col.featureLength : (int)data.size();
    if (n == (int)data.size()) return poll::SetFeature(h, data.data(), (int)data.size());
    std::vector<uint8_t> buf((size_t)n);
    int copy = (int)data.size() < n ? (int)data.size() : n;
    if (copy > 0) std::copy(data.begin(), data.begin() + copy, buf.begin());
    return poll::SetFeature(h, buf.data(), n);
}

bool Ask(HANDLE h, const std::vector<uint8_t>& req, int outputLength, int timeoutMs,
    const std::function<bool(const std::vector<uint8_t>&)>& match, std::vector<uint8_t>& body) {
    return poll::Ask(h, req.data(), (int)req.size(), outputLength, timeoutMs, match, body);
}

bool WriteOut(HANDLE h, const std::vector<uint8_t>& req, int outputLength) {
    return poll::Write(h, req.data(), (int)req.size(), outputLength);
}

std::vector<uint8_t> Pad(int len, std::initializer_list<uint8_t> head) {
    int n = len > (int)head.size() ? len : (int)head.size();
    std::vector<uint8_t> buf((size_t)n);
    std::copy(head.begin(), head.end(), buf.begin());
    return buf;
}

void Hit(std::vector<Device>& found, ClaimSet& claimed, uint16_t vid, uint16_t pid,
    const std::wstring& key, const std::wstring& name, const std::wstring& kind,
    int percent, bool charging, const std::wstring& via, bool full = false) {
    if (percent < 0 || percent > 100) { poll::Claim(claimed, vid, pid); return; }
    poll::Add(found, claimed, vid, pid, key, name, kind, percent, charging, via, full);
}

uint8_t CompxTail(const std::vector<uint8_t>& f) {
    int sum = 0;
    for (int i = 0; i < 16 && i < (int)f.size(); i++) sum += f[i];
    return (uint8_t)(0x55 - sum);
}

bool Sum55(const std::vector<uint8_t>& r, int n) {
    if ((int)r.size() < n) return false;
    int sum = 0;
    for (int i = 0; i < n; i++) sum += r[i];
    return (sum & 0xFF) == 0x55;
}

uint8_t KeychronSum(const std::vector<uint8_t>& payload) {
    int sum = 0;
    for (int i = 0; i < 63 && i < (int)payload.size(); i++) sum += payload[i];
    return (uint8_t)(0xA1 - sum);
}

bool KeychronQuery(HANDLE h, int outLen, uint8_t cmd, uint8_t sub, std::vector<uint8_t>& body) {
    std::vector<uint8_t> payload(64);
    payload[0] = cmd;
    payload[2] = 0x81;
    payload[3] = sub;
    payload[63] = KeychronSum(payload);
    std::vector<uint8_t> req(65);
    std::copy(payload.begin(), payload.end(), req.begin() + 1);
    int olen = outLen > 65 ? outLen : 65;
    return Ask(h, req, olen, 600, [&](const std::vector<uint8_t>& b) {
        return b.size() >= 13 && b[0] == cmd && b[3] == sub;
    }, body);
}

bool Raw32(HANDLE h, int outLen, const std::vector<uint8_t>& cmd, std::vector<uint8_t>& body) {
    std::vector<uint8_t> req(33);
    for (int i = 0; i < (int)cmd.size() && i < 32; i++) req[1 + i] = cmd[i];
    int olen = outLen > 33 ? outLen : 33;
    return Ask(h, req, olen, 600, [&](const std::vector<uint8_t>& b) {
        if (b.size() < cmd.size() + 2) return false;
        for (size_t i = 0; i < cmd.size(); i++) if (b[i] != cmd[i]) return false;
        return true;
    }, body);
}

bool LinkCmd(HANDLE h, int outLen, uint8_t cmd, std::vector<uint8_t>& body) {
    return Raw32(h, outLen, {cmd}, body) && body.size() >= 8 && body[0] == cmd;
}

std::wstring QmkName(uint16_t pid) {
    if (pid >= 0x0A50 && pid <= 0x0A58) return L"Keychron K5 Max";
    if (pid >= 0x0A80 && pid <= 0x0A85) return L"Keychron K8 Max";
    return L"Keychron keyboard";
}

const wchar_t* UltraKb(uint16_t pid) { return pid == 0x1260 ? L"Keychron Q6 Ultra 8K" : nullptr; }

std::wstring LegacyName(uint16_t pid) {
    switch (pid) {
    case 0xD032: case 0xD033: return L"Keychron M3";
    case 0xD035: return L"Keychron M1";
    case 0xD036: case 0xD03E: return L"Keychron M3 mini";
    case 0xD03B: return L"Keychron M2";
    case 0xD03D: return L"Keychron M2 mini";
    case 0xD03F: return L"Keychron M6";
    case 0xD044: return L"Keychron M7";
    default: return L"Keychron mouse";
    }
}

const wchar_t* Name4k(uint16_t pid) {
    switch (pid) {
    case 0x0620: case 0x0622: return L"Keychron M3 mini 4K";
    case 0x0621: return L"Keychron M4 4K";
    case 0x0624: return L"Keychron M6 4K";
    case 0x07A0: return L"Keychron M3 4K";
    default: return nullptr;
    }
}

bool UltraAsk(HANDLE h, int outLen, uint8_t id, uint8_t cmd, uint8_t replyId, std::vector<uint8_t>& body) {
    std::vector<uint8_t> req{id, cmd};
    int olen = outLen > 21 ? outLen : 21;
    return Ask(h, req, olen, 600, [&](const std::vector<uint8_t>& b) {
        return b.size() >= 21 && b.size() > 1 && b[1] == cmd && (replyId == 0 || b[0] == replyId);
    }, body);
}

std::wstring ProductOr(const std::wstring& product, const wchar_t* fallback) {
    if (ContainsI(product, L"Link") || ContainsI(product, L"Receiver") || product.empty()) return fallback;
    return product;
}

void KeychronLinkKeyboard(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, uint16_t vid, uint16_t pid) {
    if (pid == 0xD026 || pid == 0x0440 || UltraKb(pid) != nullptr) return;
    for (auto* col : Cols(all, vid, pid, [](const HidInfo& c) {
        return c.usagePage == 0xFF60 && c.usage == 0x61 && c.outputLength == 33;
    })) {
        if (!Live() || poll::Taken(claimed, vid, pid)) return;
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        uint16_t kb = 0;
        std::vector<uint8_t> r;
        bool via = LinkCmd(dev.h, col->outputLength, 0xB2, r);
        if (via) {
            int slots = r.size() > 1 && r[1] < 5 ? r[1] : 5;
            for (int i = 0; i < slots && 2 + 5 * i + 4 < (int)r.size(); i++) {
                int o = 2 + 5 * i;
                if ((uint16_t)(r[o] | (r[o + 1] << 8)) == 0x3434 && r[o + 4] != 0) {
                    kb = (uint16_t)(r[o + 2] | (r[o + 3] << 8));
                    break;
                }
            }
            if (kb == 0 || UltraKb(kb) != nullptr) return;
            if (!LinkCmd(dev.h, col->outputLength, 0xA4, r) && !LinkCmd(dev.h, col->outputLength, 0xA4, r)) return;
        } else {
            kb = pid;
            if (!LinkCmd(dev.h, col->outputLength, 0xA4, r)) continue;
        }
        if (r.size() < 5 || r[1] > 100) return;
        Hit(found, claimed, vid, pid, L"keychron-kb:" + Hex(kb), QmkName(kb), L"keyboard", r[1], r[4] == 1, via ? L"2.4 GHz" : L"USB");
        return;
    }
}

void Keychron(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const uint16_t nape[] = {0xD026, 0x0440};
    for (uint16_t pid : nape) {
        if (!Live() || poll::Taken(claimed, 0x3434, pid)) continue;
        for (auto* col : Cols(all, 0x3434, pid, [](const HidInfo& c) {
            return c.usagePage == 0xFF60 && c.usage == 0x61 && c.outputLength == 33;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            if (pid == 0xD026) {
                std::vector<uint8_t> slots;
                if (!Raw32(dev.h, col->outputLength, {0xB2}, slots) || slots.size() < 17) continue;
                bool on = false;
                const int offs[] = {2, 7, 12};
                for (int off : offs)
                    if (((slots[off + 2] << 8) | slots[off + 3]) == 0x4004) on = slots[off + 4] == 1;
                if (!on) continue;
            }
            std::vector<uint8_t> bat;
            if (!Raw32(dev.h, col->outputLength, {0xA7, 0x31}, bat) || bat.size() < 4 || bat[2] > 100) continue;
            Hit(found, claimed, 0x3434, pid, L"keychron:nape", L"Keychron Nape Pro", L"mouse", bat[2], bat[3] != 0, pid == 0xD026 ? L"2.4 GHz" : L"USB");
            return;
        }
    }

    const uint16_t legacy[] = {0xD032, 0xD033, 0xD035, 0xD036, 0xD03B, 0xD03D, 0xD03E, 0xD03F, 0xD044, 0xD030, 0xD031};
    for (uint16_t pid : legacy) {
        if (!Live() || poll::Taken(claimed, 0x3434, pid)) continue;
        bool wired = pid != 0xD030 && pid != 0xD031;
        for (auto* col : Cols(all, 0x3434, pid, [](const HidInfo& c) {
            return c.usagePage == 0x8C && c.featureLength >= 16;
        })) {
            Hid dev(OpenCol(*col, false));
            if (dev.bad()) continue;
            auto pad = Pad(col->featureLength, {0x51, 0x06});
            if (!poll::SetFeature(dev.h, pad.data(), (int)pad.size())) continue;
            std::vector<uint8_t> r;
            bool got = false;
            for (int i = 0; i < 5 && !got; i++) {
                Sleep(40);
                got = poll::GetFeature(dev.h, 0x51, col->featureLength, r) && r.size() >= 13 && r[0] == 0x51 && r[1] == 0x06;
            }
            if (!got || r[2] != 0x01 || (uint16_t)(r[4] | (r[5] << 8)) != 0x3434 || r[11] > 100) continue;
            uint16_t mpid = wired ? pid : (uint16_t)(r[6] | (r[7] << 8));
            std::wstring key = L"keychron:" + Hex(mpid);
            if (HaveKey(found, key)) { poll::Claim(claimed, 0x3434, pid); break; }
            Hit(found, claimed, 0x3434, pid, key, LegacyName(mpid), L"mouse", r[11], r[12] == 0x01, wired ? L"USB" : L"2.4 GHz");
            break;
        }
    }

    const uint16_t ultras[] = {0xD028, 0xD029, 0xD05A, 0xD048, 0xD09D};
    for (uint16_t pid : ultras) {
        if (!Live() || poll::Taken(claimed, 0x3434, pid)) continue;
        bool cable = pid == 0xD048 || pid == 0xD09D;
        for (auto* col : Cols(all, 0x3434, pid, [](const HidInfo& c) {
            return c.usagePage == 0xFFC1 && c.usage == 1 && c.outputLength >= 21 && c.inputLength >= 21;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            uint16_t mouse = 0;
            bool connected = cable;
            if (!cable) {
                std::vector<uint8_t> slots;
                if (!UltraAsk(dev.h, col->outputLength, 0xB5, 0x03, 0, slots)) continue;
                const int offs[] = {3, 8, 13};
                for (int off : offs) {
                    if (off + 4 >= (int)slots.size()) break;
                    uint16_t slotPid = (uint16_t)(slots[off + 2] | (slots[off + 3] << 8));
                    bool here = UltraKb(slotPid) == nullptr && (slots[off] | slots[off + 1]) != 0 && slots[off + 4] != 0;
                    if (here && mouse == 0) mouse = slotPid;
                    connected = connected || here;
                }
            }
            std::vector<uint8_t> info;
            if (!connected || !UltraAsk(dev.h, col->outputLength, 0xB3, 0x06, 0, info) || info.size() < 21) continue;
            int pct = info[20] & 0x7F;
            if (pct < 1 || pct > 100) continue;
            std::wstring name;
            if (pid == 0xD029) name = mouse == 0xD064 ? L"Keychron M6" : L"Keychron mouse";
            else if (pid == 0xD048) name = L"Keychron M5";
            else if (pid == 0xD09D) name = L"Keychron G6 HE 8K";
            else name = ProductOr(col->product, L"Keychron mouse");
            Hit(found, claimed, 0x3434, pid, L"keychron:" + Hex(pid), name, L"mouse", pct, (info[20] & 0x80) != 0, cable ? L"USB" : L"2.4 GHz");
            break;
        }
    }

    const uint16_t bm[] = {0xD062, 0xD026};
    for (uint16_t pid : bm) {
        if (!Live() || poll::Taken(claimed, 0x3434, pid)) continue;
        bool wired = pid == 0xD062;
        for (auto* col : Cols(all, 0x3434, pid, [](const HidInfo& c) {
            return c.usagePage == 0xFFC1 && c.usage == 1 && c.inputLength == 64 && c.outputLength == 64;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            uint16_t mouse = 0xD062;
            if (!wired) {
                std::vector<uint8_t> slots;
                if (!UltraAsk(dev.h, col->outputLength, 0xB5, 0x03, 0xB6, slots)) continue;
                mouse = 0;
                const int offs[] = {3, 8, 13};
                for (int off : offs) {
                    if (off + 4 >= (int)slots.size()) break;
                    uint16_t vid = (uint16_t)(slots[off] | (slots[off + 1] << 8));
                    uint16_t model = (uint16_t)(slots[off + 2] | (slots[off + 3] << 8));
                    if (vid == 0x3434 && (model == 0xD062 || model == 0xD064) && slots[off + 4] == 1 && mouse == 0) mouse = model;
                }
                if (mouse == 0) { poll::Claim(claimed, 0x3434, pid); break; }
            }
            std::vector<uint8_t> info;
            if (!UltraAsk(dev.h, col->outputLength, 0xB3, 0x06, 0xB4, info) || info.size() < 21) continue;
            int pct = info[20] & 0x7F;
            if (info[20] == 0 || pct > 100) continue;
            Hit(found, claimed, 0x3434, pid, L"keychron:" + Hex(mouse), mouse == 0xD062 ? L"Keychron BM25" : L"Keychron M6", L"mouse", pct, (info[20] & 0x80) != 0, wired ? L"USB" : L"2.4 GHz");
            break;
        }
    }

    for (auto* col : Cols(all, 0x3434, 0xD028, [](const HidInfo& c) {
        return c.usagePage == 0xFF60 && c.usage == 0x61 && c.outputLength == 33;
    })) {
        if (!Live()) break;
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        std::vector<uint8_t> slots;
        if (!Raw32(dev.h, col->outputLength, {0xB2}, slots) || slots.size() < 17) continue;
        const int offs[] = {2, 7, 12};
        for (int off : offs) {
            uint16_t kb = (uint16_t)(slots[off + 2] | (slots[off + 3] << 8));
            const wchar_t* name = UltraKb(kb);
            if ((uint16_t)(slots[off] | (slots[off + 1] << 8)) != 0x3434 || name == nullptr || slots[off + 4] != 1) continue;
            std::vector<uint8_t> bat;
            if (!Raw32(dev.h, col->outputLength, {0xA7, 0x31}, bat) || bat.size() < 4 || bat[2] < 1 || bat[2] > 100 || bat[3] > 1) break;
            poll::Add(found, claimed, 0x3434, kb, L"keychron-kb:" + Hex(kb), name, L"keyboard", bat[2], bat[3] != 0, L"2.4 GHz");
            break;
        }
    }
    if (UltraKb(0x1260) != nullptr && !poll::Taken(claimed, 0x3434, 0x1260)) {
        for (auto* col : Cols(all, 0x3434, 0x1260, [](const HidInfo& c) {
            return c.usagePage == 0xFF60 && c.usage == 0x61 && c.outputLength == 33;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            std::vector<uint8_t> bat;
            if (!Raw32(dev.h, col->outputLength, {0xA7, 0x31}, bat) || bat.size() < 4 || bat[2] < 1 || bat[2] > 100 || bat[3] > 1) continue;
            Hit(found, claimed, 0x3434, 0x1260, L"keychron-kb:1260", L"Keychron Q6 Ultra 8K", L"keyboard", bat[2], bat[3] != 0, L"USB");
            break;
        }
    }

    for (uint16_t pid : PidsOf(all, 0x3434)) {
        if (!Live() || poll::Taken(claimed, 0x3434, pid)) continue;
        for (auto* col : Cols(all, 0x3434, pid, [](const HidInfo& c) {
            return c.usagePage >= 0xFF00 && c.outputLength == 65 && c.inputLength == 65;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            std::vector<uint8_t> r1;
            bool got1 = KeychronQuery(dev.h, col->outputLength, 0x01, 0x01, r1);
            uint16_t tag = got1 && r1.size() > 7 ? (uint16_t)(r1[6] | (r1[7] << 8)) : (uint16_t)0;
            if (got1 && col->usagePage == 0xFF0A && col->usage == 1 && tag != 0x3434 && tag != 0x362D) {
                std::vector<uint8_t> r4;
                if (!KeychronQuery(dev.h, col->outputLength, 0x41, 0x01, r4) || r4.size() < 7 || r4[6] < 1 || r4[6] > 100) continue;
                std::wstring name = ProductOr(col->product, L"Keychron mouse");
                std::vector<uint8_t> st;
                if (KeychronQuery(dev.h, col->outputLength, 0x40, 0x00, st) && st.size() > 5) {
                    const wchar_t* n4 = Name4k((uint16_t)(st[4] | (st[5] << 8)));
                    if (n4) name = n4;
                }
                Hit(found, claimed, 0x3434, pid, L"keychron:" + Hex(pid), name, L"mouse", r4[6], r4[5] != 0, L"2.4 GHz");
                break;
            }
            int percent = -1;
            bool charging = false, wireless = true;
            if (got1 && tag == 0x3434 && r1.size() > 11 && r1[11] <= 100) {
                percent = r1[11];
                charging = r1[10] != 0;
            } else {
                std::vector<uint8_t> r8;
                if (KeychronQuery(dev.h, col->outputLength, 0x41, 0x01, r8) && r8.size() > 11 && r8[10] <= 3 && r8[11] <= 100) {
                    percent = r8[11];
                    charging = r8[10] == 1;
                } else if (got1 && r1.size() > 11 && r1[10] <= 3 && r1[11] >= 1 && r1[11] <= 100 && r1[5] >= 1 && r1[5] <= 8) {
                    percent = r1[11];
                    charging = r1[10] == 1;
                    wireless = false;
                }
            }
            if (percent < 0) continue;
            Hit(found, claimed, 0x3434, pid, L"keychron:" + Hex(pid), ProductOr(col->product, L"Keychron mouse"), L"mouse", percent, charging, wireless ? L"2.4 GHz" : L"USB");
            break;
        }
        KeychronLinkKeyboard(all, found, claimed, 0x3434, pid);
    }
}

std::vector<uint8_t> CherryFrame() {
    std::vector<uint8_t> f(64);
    f[0] = 0x04;
    f[3] = 0x1A;
    f[4] = 0x03;
    f[7] = 0x55;
    int sum = 0;
    for (int i = 3; i < (int)f.size(); i++) sum += f[i];
    f[1] = (uint8_t)sum;
    f[2] = (uint8_t)(sum >> 8);
    return f;
}

bool CompxAsk(HANDLE h, int outLen, uint8_t cmd, std::vector<uint8_t>& body) {
    std::vector<uint8_t> req(17);
    req[0] = 0x08;
    req[1] = cmd;
    req[16] = CompxTail(req);
    int olen = outLen > 17 ? outLen : 17;
    return Ask(h, req, olen, 500, [&](const std::vector<uint8_t>& b) {
        return b.size() >= 17 && b[0] == 0x08 && b[1] == cmd && b[16] == CompxTail(b);
    }, body);
}

void Cherry(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Model { const wchar_t* key; const wchar_t* name; uint16_t rx; uint16_t cable; };
    const Model models[] = {
        {L"cherry:mx30s", L"CHERRY MX 3.0S Wireless", 0x00EA, 0x00E3},
        {L"cherry:mxlp21", L"CHERRY MX-LP 2.1 Compact Wireless", 0x01B7, 0x01B2},
    };
    auto frame = CherryFrame();
    for (auto& m : models) {
        bool next = false;
        const struct { uint16_t pid; const wchar_t* via; } ends[] = {{m.cable, L"USB"}, {m.rx, L"2.4 GHz"}};
        for (auto end : ends) {
            if (next) break;
            if (end.pid == 0 || !Live() || poll::Taken(claimed, 0x046A, end.pid)) continue;
            for (auto* col : Cols(all, 0x046A, end.pid, [](const HidInfo& c) {
                return c.usagePage == 0xFF1C && c.usage == 0x0092 && c.inputLength == 64 && c.outputLength == 64;
            })) {
                Hid dev(OpenCol(*col, true));
                if (dev.bad()) continue;
                std::vector<uint8_t> reply;
                bool ok = false;
                for (int attempt = 0; attempt < 2 && !ok; attempt++)
                    ok = Ask(dev.h, frame, 64, 400, [](const std::vector<uint8_t>& b) {
                        return b.size() >= 10 && b[0] == 0x04 && b[3] == 0x1A;
                    }, reply);
                if (!ok) continue;
                if (reply[8] > 100) { poll::Claim(claimed, 0x046A, end.pid); return; }
                Hit(found, claimed, 0x046A, end.pid, m.key, m.name, L"keyboard", reply[8], reply[9] != 0, end.via);
                next = true;
                break;
            }
        }
    }
    if (poll::Taken(claimed, 0x046A, 0x0330)) return;
    for (auto* col : Cols(all, 0x046A, 0x0330, [](const HidInfo& c) {
        return c.usagePage == 0xFF02 && c.usage == 2 && c.inputLength == 17 && c.outputLength == 17;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) return;
        bool answered = false, connected = false;
        std::vector<uint8_t> link;
        if (CompxAsk(dev.h, 17, 0x03, link)) {
            answered = true;
            connected = link.size() > 6 && link[6] != 0;
        }
        int percent = -1;
        bool charging = false;
        std::vector<uint8_t> bat;
        if ((!answered || connected) && CompxAsk(dev.h, 17, 0x04, bat)) {
            answered = connected = true;
            if (bat.size() > 6 && bat[6] <= 100) percent = bat[6];
            charging = bat.size() > 7 && bat[7] != 0;
        }
        if (!answered) return;
        if (!connected) { poll::Claim(claimed, 0x046A, 0x0330); return; }
        Hit(found, claimed, 0x046A, 0x0330, L"cherry:xtrfy", L"Cherry XTRFY wireless mouse", L"mouse", percent, charging, L"2.4 GHz");
        return;
    }
}

Table<HANDLE> g_wobkey;

void Wobkey(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    std::vector<std::wstring> present;
    bool trim = false;
    const uint16_t pids[] = {0x3075, 0x3071};
    for (uint16_t pid : pids) {
        if (trim) break;
        if (!Live() || poll::Taken(claimed, 0x36B0, pid)) continue;
        for (auto* col : Cols(all, 0x36B0, pid, [](const HidInfo& c) {
            return c.usagePage == 0xFF60 && c.usage == 0x0061 && c.inputLength >= 256 && c.outputLength >= 256;
        })) {
            present.push_back(col->path);
            HANDLE h = INVALID_HANDLE_VALUE;
            HANDLE* slot = g_wobkey.find(col->path);
            if (!slot || Bad(*slot)) {
                h = OpenCol(*col, true);
                if (Bad(h)) continue;
                if (!WriteOut(h, {0x00, 0xBE, 0x93, 0x05, 0x01, 0xED}, col->outputLength)) { poll::Close(h); continue; }
                g_wobkey.set(col->path, h);
            } else h = *slot;
            int64_t end = NowMs() + 4000;
            int percent = -1;
            bool charging = false;
            while (NowMs() < end) {
                int left = (int)(end - NowMs());
                std::vector<uint8_t> r;
                if (left <= 0 || !ReadRep(h, left < 200 ? left : 200, col->inputLength, r)) continue;
                if (r.size() < 6 || r[0] != 0xBE || r[1] != 0xBB || r[2] != 0x06 || r[3] > 100) continue;
                percent = r[3];
                charging = r[4] != 0;
            }
            if (percent < 0) continue;
            Hit(found, claimed, 0x36B0, pid, L"wobkey:rainy75v2", L"Rainy75 V2", L"keyboard", percent, charging, pid == 0x3075 ? L"USB" : L"2.4 GHz");
            if (pid == 0x3075) poll::Claim(claimed, 0x36B0, 0x3071);
            trim = true;
            break;
        }
    }
    for (auto key : g_wobkey.keys()) {
        if (HasI(present, key)) continue;
        if (HANDLE* h = g_wobkey.find(key)) poll::Close(*h);
        g_wobkey.erase(key);
    }
}

struct HaloEar {
    int percent = -1;
    bool charging = false;
    int64_t at = 0;
    volatile LONG stop = 0;
    CRITICAL_SECTION lock;
    int next = 0;
    int pct = 0;
    bool chg = false;
    int64_t started = 0;
    HANDLE hid = INVALID_HANDLE_VALUE;
};

void HaloFeed(HaloEar& ear, const std::vector<uint8_t>& report, int64_t now) {
    if (report.size() < 3 || report[0] != 0x03) return;
    int usage = report[1] | (report[2] << 8);
    if (usage == 0x0F) { ear.next = 1; ear.started = now; }
    else if (usage == 0x07) { ear.chg = ear.next == 1 && now - ear.started <= 500; ear.next = 2; ear.started = now; }
    else if (now - ear.started > 500) ear.next = 0;
    else if (ear.next == 2 && usage >= 0x08 && usage <= 0x0E) { ear.pct = (usage - 0x08) << 4; ear.next = 3; }
    else if (ear.next == 3 && usage >= 0x10 && usage <= 0x1F) { ear.pct |= usage - 0x10; ear.next = 4; }
    else {
        bool valid = ear.next == 4 && usage == 0 && ear.pct <= 100;
        ear.next = 0;
        if (!valid) return;
        ear.percent = ear.pct;
        ear.charging = ear.chg;
        ear.at = now;
    }
}

DWORD WINAPI HaloProc(void* param) {
    auto* ear = static_cast<HaloEar*>(param);
    while (!ear->stop) {
        std::vector<uint8_t> report;
        if (!ReadRep(ear->hid, 250, 3, report)) continue;
        EnterCriticalSection(&ear->lock);
        HaloFeed(*ear, report, NowMs());
        LeaveCriticalSection(&ear->lock);
    }
    poll::Close(ear->hid);
    DeleteCriticalSection(&ear->lock);
    delete ear;
    return 0;
}

Table<HaloEar*> g_halo;

void Halo96(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    std::vector<std::wstring> present;
    for (auto* col : Cols(all, 0x19F5, 0x3247, [](const HidInfo& c) {
        return poll::Iface(c.path) == 1 && c.usagePage == 0x000C && c.usage == 1 && c.inputLength == 3;
    })) {
        if (!Live()) break;
        if (col->product != L"NuPhy Halo96 V2 Dongle") continue;
        present.push_back(col->path);
        HaloEar* ear = nullptr;
        if (HaloEar** slot = g_halo.find(col->path)) ear = *slot;
        if (!ear) {
            HANDLE handle = OpenCol(*col, true);
            if (Bad(handle)) continue;
            ear = new HaloEar();
            InitializeCriticalSection(&ear->lock);
            ear->hid = handle;
            HANDLE thread = CreateThread(nullptr, 0, HaloProc, ear, 0, nullptr);
            if (!thread) {
                poll::Close(handle);
                DeleteCriticalSection(&ear->lock);
                delete ear;
                continue;
            }
            CloseHandle(thread);
            g_halo.set(col->path, ear);
        }
        int pct;
        bool chg;
        EnterCriticalSection(&ear->lock);
        bool stale = NowMs() - ear->at > 35000;
        pct = ear->percent;
        chg = ear->charging;
        LeaveCriticalSection(&ear->lock);
        if (stale) continue;
        if (pct < 0) continue;
        Hit(found, claimed, 0x19F5, 0x3247, L"nuphy:" + col->path, L"NuPhy Halo96 V2", L"keyboard", pct, chg, L"2.4 GHz");
    }
    for (auto key : g_halo.keys()) {
        if (HasI(present, key)) continue;
        if (HaloEar** slot = g_halo.find(key))
            if (*slot) (*slot)->stop = 1;
        g_halo.erase(key);
    }
}

void IChip(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x056D, 0xC077)) return;
    for (auto* col : Cols(all, 0x056D, 0xC077, [](const HidInfo& c) {
        return poll::Iface(c.path) == 1 && c.usagePage == 0xFF00 && c.usage == 1 && c.inputLength == 64 && c.outputLength == 64 && c.featureLength == 0;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        std::vector<uint8_t> req(64);
        req[0] = 0x0A;
        req[1] = 0x05;
        std::vector<uint8_t> r;
        if (!Ask(dev.h, req, 64, 500, [](const std::vector<uint8_t>& b) {
            return b.size() > 15 && b[0] == 0x0A && b[1] == 0x05 && b[14] >= 1 && b[14] <= 100;
        }, r)) continue;
        std::wstring name = col->product;
        if (name.empty() || ContainsI(name, L"receiver")) name = L"I-CHIP wireless keyboard";
        Hit(found, claimed, 0x056D, 0xC077, L"ichip:056D:C077", name, L"keyboard", r[14], false, L"2.4 GHz");
        return;
    }
}

uint16_t g_atkSeq = 0;
int64_t g_atkNext = 0;
int g_atkLast = -1;
bool g_atkChg = false;

struct Z87Cache { uint16_t seq = 0; int64_t next = 0; int pct = -1; bool chg = false; };
NumTable<uint16_t, Z87Cache> g_z87;

bool EvisionRead(HANDLE h, int outLen, uint8_t sub, int waitMs, int& percent, bool& charging) {
    percent = -1;
    charging = false;
    g_atkSeq = (uint16_t)(g_atkSeq % 0xFFFF + 1);
    uint8_t lo = (uint8_t)g_atkSeq, hi = (uint8_t)(g_atkSeq >> 8);
    std::vector<uint8_t> req(32);
    req[0] = 0x04;
    req[1] = lo;
    req[2] = hi;
    req[3] = 0x1A;
    req[4] = sub;
    int pct = -1;
    bool chg = false;
    std::vector<uint8_t> body;
    int olen = outLen > 32 ? outLen : 32;
    bool ok = Ask(h, req, olen, waitMs, [&](const std::vector<uint8_t>& b) {
        if (b.size() < 10 || b[0] != 0x04 || b[1] != lo || b[2] != hi || b[3] != 0x1A || b[5] != 0 || b[6] != 0) return false;
        if (b[8] > 100 || b[9] > 2) return false;
        pct = b[8];
        chg = b[9] == 1 || b[9] == 2;
        return true;
    }, body);
    percent = pct;
    charging = chg;
    return ok;
}

void AtkKeyboard(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Z87 { uint16_t pid; const wchar_t* product; const wchar_t* key; const wchar_t* name; };
    const Z87 z87[] = {
        {0x1012, L"ATK Z87 Dongle", L"atk_keyboard:1012", L"ATK Z87"},
        {0x305F, L"ATK V100 2.4G Dongle", L"atk_keyboard:305F", L"ATK V100"},
    };
    for (auto& m : z87) {
        if (!Live() || poll::Taken(claimed, 0x373B, m.pid)) continue;
        Z87Cache cache;
        if (Z87Cache* cur = g_z87.find(m.pid)) cache = *cur;
        for (auto* col : Cols(all, 0x373B, m.pid, [](const HidInfo& c) {
            return c.usagePage == 0xFF1C && c.usage == 0x0092 && c.inputLength == 64 && c.outputLength == 64;
        })) {
            if (!Ieq(Trim(col->product), m.product)) continue;
            int64_t now = NowMs();
            if (now >= cache.next) {
                Hid dev(OpenCol(*col, true));
                if (dev.bad()) continue;
                cache.seq = (uint16_t)(cache.seq % 0xFFFF + 1);
                uint8_t lo = (uint8_t)cache.seq, hi = (uint8_t)(cache.seq >> 8);
                std::vector<uint8_t> req(32);
                req[0] = 4; req[1] = lo; req[2] = hi; req[3] = 0x1A;
                std::vector<uint8_t> r;
                if (Ask(dev.h, req, 64, 1000, [&](const std::vector<uint8_t>& b) {
                    return b.size() >= 4 && b[0] == 4 && b[1] == lo && b[2] == hi && b[3] != 0xFF;
                }, r) && r.size() >= 10 && r[3] == 0x1A && r[5] == 0 && r[6] == 0 && r[8] <= 100 && r[9] <= 2) {
                    cache.pct = r[8];
                    cache.chg = r[9] == 1 || r[9] == 2;
                    cache.next = now + 10 * 60 * 1000;
                } else {
                    cache.pct = -1;
                    cache.next = now + 30000;
                }
            }
            g_z87.set(m.pid, cache);
            if (cache.pct < 0) poll::Claim(claimed, 0x373B, m.pid);
            else Hit(found, claimed, 0x373B, m.pid, m.key, m.name, L"keyboard", cache.pct, cache.chg, L"2.4 GHz");
            break;
        }
    }

    struct Kb { const wchar_t* product; bool vgn; };
    const Kb models[] = {
        {L"ATK V75X 2.4G Dongle", false}, {L"ATK V75X", false},
        {L"VGN S99 2.4G Dongle", true}, {L"VGN S99", true},
        {L"VGN V98pro V2 2.4G Dongle", true}, {L"VGN V98pro V2", true},
        {L"VGN V98 PRO 2.4G Dongle", true}, {L"VGN V98pro", true},
        {L"VGN N75 PRO 2.4G Dongle", true}, {L"VGN N75 PRO", true},
        {L"VGN VXE75 V2 2.4G Dongle", true}, {L"VGN VXE75 V2", true},
        {L"VGN VXE75 2.4G Dongle", true}, {L"VGN VXE75", true},
        {L"VXE V87 2.4G Dongle", true}, {L"VXE V87", true}, {L"VXE V87 RGB", true},
        {L"Wireless Gaming Keyboard", false}, {L"Rainy 75", false},
    };
    const uint16_t pids[] = {0x5055, 0x5088};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x320F, pid)) continue;
        bool cable = pid == 0x5055;
        for (auto* col : Cols(all, 0x320F, pid, [](const HidInfo& c) {
            return c.usagePage == 0xFF1C && c.usage == 0x0092;
        })) {
            std::wstring product = Trim(col->product);
            const Kb* model = nullptr;
            for (auto& m : models) if (Ieq(m.product, product)) { model = &m; break; }
            if (!model) continue;
            int64_t now = NowMs();
            bool ask = cable || now >= g_atkNext;
            int percent = -1;
            bool charging = false;
            if (ask) {
                Hid dev(OpenCol(*col, true));
                if (!dev.bad()) {
                    int olen = col->outputLength > 32 ? col->outputLength : 32;
                    if (EvisionRead(dev.h, olen, model->vgn ? (uint8_t)0x06 : (uint8_t)0x00, 2500, percent, charging)) {
                        g_atkLast = percent;
                        g_atkChg = charging;
                        g_atkNext = now + 10 * 60 * 1000;
                    } else g_atkNext = now + (g_atkLast < 0 ? 30000 : 10 * 60 * 1000);
                }
            }
            int show = ask ? percent : g_atkLast;
            if (show < 0) {
                poll::Claim(claimed, 0x320F, pid);
                if (cable) poll::Claim(claimed, 0x320F, 0x5088);
                return;
            }
            Hit(found, claimed, 0x320F, pid, L"atk_keyboard:5088", TrimProduct(model->product), L"keyboard", show, ask ? charging : g_atkChg, cable ? L"USB" : L"2.4 GHz");
            if (cable) poll::Claim(claimed, 0x320F, 0x5088);
            return;
        }
    }
}

struct AtkPort { std::wstring name; uint16_t pid; const wchar_t* label; bool wired; };

bool AtkCmd(HANDLE h, uint8_t cmd, uint8_t sub, std::vector<uint8_t>& data) {
    data.clear();
    uint8_t frame[64] = {};
    frame[0] = 2; frame[1] = cmd; frame[2] = sub;
    DWORD wrote = 0;
    if (!WriteFile(h, frame, 64, &wrote, nullptr) || wrote != 64) return false;
    std::vector<uint8_t> buf;
    int64_t end = NowMs() + 800;
    uint8_t chunk[128];
    while (NowMs() < end) {
        DWORD n = 0;
        if (!ReadFile(h, chunk, 128, &n, nullptr)) return false;
        for (DWORD i = 0; i < n; i++) buf.push_back(chunk[i]);
        while (buf.size() >= 64) {
            if (buf[1] == cmd && buf[2] == sub) {
                data.assign(buf.begin() + 3, buf.begin() + 64);
                return true;
            }
            buf.erase(buf.begin(), buf.begin() + 64);
        }
    }
    return false;
}

std::vector<AtkPort> AtkPorts() {
    std::vector<AtkPort> list;
    struct Model { uint16_t pid; const wchar_t* label; bool wired; };
    const Model models[] = {
        {0x11CB, L"ATK N9 Pro", false}, {0x11CA, L"ATK N9 Pro", true},
        {0x1204, L"ATK N9 Ultra", false}, {0x1203, L"ATK N9 Ultra", true},
    };
    GUID guid = {0x4d36e978, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};
    HANDLE set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, 2);
    if (set == INVALID_HANDLE_VALUE) return list;
    DevInfoData info{};
    info.cbSize = sizeof(info);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info); i++) {
        wchar_t inst[512];
        if (!SetupDiGetDeviceInstanceIdW(set, &info, inst, 512, nullptr)) continue;
        std::wstring id(inst);
        for (auto& c : id) if (c >= L'a' && c <= L'z') c = (wchar_t)(c - L'a' + L'A');
        for (auto& m : models) {
            std::wstring needle = L"VID_373B&PID_" + Hex(m.pid);
            if (id.find(needle) == std::wstring::npos) continue;
            HKEY key = SetupDiOpenDevRegKey(set, &info, 1, 0, 1, 0x20019);
            if (key == INVALID_HANDLE_VALUE) continue;
            wchar_t name[32];
            DWORD size = 64;
            DWORD type = 0;
            if (RegQueryValueExW(key, L"PortName", nullptr, &type, (BYTE*)name, &size) == 0)
                list.push_back({name, m.pid, m.label, m.wired});
            RegCloseKey(key);
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return list;
}

void AtkSerial(std::vector<Device>& found, ClaimSet& claimed) {
    for (auto& port : AtkPorts()) {
        if (!Live() || poll::Taken(claimed, 0x373B, port.pid)) continue;
        std::wstring path = L"\\\\.\\" + port.name;
        HANDLE h = CreateFileW(path.c_str(), 0xC0000000, 0, nullptr, 3, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        DCB dcb{};
        dcb.DCBlength = sizeof(dcb);
        if (!GetCommState(h, &dcb)) { CloseHandle(h); continue; }
        dcb.BaudRate = 9600;
        dcb.ByteSize = 8;
        dcb.Parity = 0;
        dcb.StopBits = 0;
        if (!SetCommState(h, &dcb)) { CloseHandle(h); continue; }
        COMMTIMEOUTS to{};
        to.ReadIntervalTimeout = 50;
        to.ReadTotalTimeoutConstant = 300;
        to.WriteTotalTimeoutConstant = 300;
        SetCommTimeouts(h, &to);
        PurgeComm(h, 0x0008 | 0x0004);
        std::vector<uint8_t> st;
        if (!AtkCmd(h, 0x00, 0x04, st) || st.size() < 2) { CloseHandle(h); continue; }
        if (st[1] != 1) { poll::Claim(claimed, 0x373B, port.pid); CloseHandle(h); continue; }
        std::vector<uint8_t> bat;
        if (!AtkCmd(h, 0x00, 0x03, bat) || bat.size() < 2) { poll::Claim(claimed, 0x373B, port.pid); CloseHandle(h); continue; }
        int pct = bat[1] & 0x7F;
        Hit(found, claimed, 0x373B, port.pid, L"atk-serial:" + Hex(port.pid), port.label, L"headset", pct, (bat[1] & 0x80) != 0, port.wired ? L"USB" : L"2.4 GHz");
        CloseHandle(h);
    }
}

bool MercuryQuery(HANDLE h, const HidInfo& col, const std::vector<uint8_t>& req, std::vector<uint8_t>& reply) {
    reply.clear();
    if (!SetFeat(h, col, req)) return false;
    Sleep(300);
    return poll::GetFeature(h, req[0], col.featureLength, reply) && reply.size() >= 64;
}

bool MercuryMem(HANDLE h, const HidInfo& col, uint32_t address, uint32_t& value) {
    value = 0;
    std::vector<uint8_t> req(64);
    req[0] = 0xAA; req[1] = 3; req[3] = 1; req[4] = 4;
    req[5] = (uint8_t)(address >> 24); req[6] = (uint8_t)(address >> 16); req[7] = (uint8_t)(address >> 8); req[8] = (uint8_t)address;
    std::vector<uint8_t> r;
    if (!MercuryQuery(h, col, req, r) || r[0] != 0xAA || r[1] != 3 || r[2] != 4) return false;
    value = (uint32_t)(r[3] | (r[4] << 8) | (r[5] << 16) | (r[6] << 24));
    return true;
}

void Mercury(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x373B, 0x107C)) return;
    if (!AnyPid(all, 0x373B, 0x107C)) return;
    poll::Claim(claimed, 0x373B, 0x107C);
    for (auto* col : Cols(all, 0x373B, 0x107C, [](const HidInfo& c) {
        return c.usagePage == 0xFF22 && c.usage == 1 && c.featureLength == 64 && ContainsI(c.path, L"&mi_00&col02");
    })) {
        Hid dev(OpenCol(*col, false));
        if (dev.bad()) continue;
        std::vector<uint8_t> hello(64);
        hello[0] = 0xAA; hello[1] = 0x01;
        std::vector<uint8_t> id;
        if (!MercuryQuery(dev.h, *col, hello, id)) continue;
        bool known = id.size() >= 6 && id[0] == 0xAA && id[1] == 1 && id[2] == 0 && id[3] == 0 && id[4] == 0 && id[5] == 7;
        known = known || (id.size() >= 12 && id[0] == 0xAA && id[1] == 1 && id[5] == 3 && id[6] == 0xFF && id[7] == 0x25);
        if (!known) continue;
        uint32_t ptr = 0, level = 0;
        if (!MercuryMem(dev.h, *col, 0x0100FE94, ptr) || ptr != 0x0100FE5C) continue;
        if (!MercuryMem(dev.h, *col, 0x0100FE78, level) || level > 100) continue;
        poll::Add(found, claimed, 0x373B, 0x107C, L"atk_mercury:107C", L"ATK Mercury I / M1", L"headset", (int)level, false, L"2.4 GHz");
        return;
    }
}

void Redragon(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x320F, 0x226F)) return;
    for (auto* col : Cols(all, 0x320F, 0x226F, [](const HidInfo& c) {
        return c.usagePage == 0xFF1C && c.usage == 0x0092;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        int pct = -1;
        bool chg = false;
        int olen = col->outputLength > 32 ? col->outputLength : 32;
        if (!EvisionRead(dev.h, olen, 0x02, 1000, pct, chg)) {
            poll::Claim(claimed, 0x320F, 0x226F);
            return;
        }
        Hit(found, claimed, 0x320F, 0x226F, L"redragon_evision:226F", L"Redragon wireless mouse", L"mouse", pct, chg, L"2.4 GHz");
        return;
    }
}

void RoyalKludge(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    for (uint16_t pid : PidsWhere(all, 0x2E3C, [](uint16_t p) {
        return p == 0x00A5 || p == 0x00A6 || p == 0x00E5 || p == 0x00E6;
    })) {
        if (!Live() || poll::Taken(claimed, 0x2E3C, pid)) continue;
        uint16_t page = (pid == 0x00A5 || pid == 0x00E5) ? (uint16_t)0xFFF2 : (uint16_t)0xFF00;
        bool cable = pid == 0x00A5 || pid == 0x00E5;
        for (auto* col : Cols(all, 0x2E3C, pid, [&](const HidInfo& c) {
            return c.usagePage == page && c.usage == 1 && c.outputLength == 65 && c.inputLength == 65;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            bool answered = false, online = false;
            int percent = -1;
            bool plugged = false;
            for (int attempt = 0; attempt < 3 && !online; attempt++) {
                if (attempt > 0) Sleep(100);
                std::vector<uint8_t> r;
                if (!Ask(dev.h, {0x00, 0x01, 0x01, 0x02, 0x01}, 65, 600, [](const std::vector<uint8_t>& b) {
                    return b.size() >= 11 && (b[0] & 0x1F) == 1 && (b[1] & 0x0F) == 1 && b[2] == 2;
                }, r)) break;
                answered = true;
                if (((r[3] >> 4) & 1) == 0) break;
                int p = r[6] | (r[7] << 8);
                if (p > 100) break;
                online = true;
                percent = p;
                plugged = r[10] != 0;
            }
            if (!answered) continue;
            if (!online) { poll::Claim(claimed, 0x2E3C, pid); break; }
            Hit(found, claimed, 0x2E3C, pid, L"rk:2E3C:" + Hex(pid), L"RK MG6 Pro", L"mouse", percent, plugged || cable, cable ? L"USB" : L"2.4 GHz");
            break;
        }
    }
}

Table<HANDLE> g_rapoo;

struct RapooModel { uint16_t cable; uint16_t rx; const wchar_t* name; };
const RapooModel kRapoo[] = {
    {0x4610, 0x1410, L"Rapoo VT0"}, {0x4620, 0x1420, L"Rapoo VT0 Max"}, {0x4615, 0x1415, L"Rapoo VT1"},
    {0x4644, 0x1444, L"Rapoo VT1 Max"}, {0x4622, 0x1422, L"Rapoo VT2"}, {0x4623, 0x1423, L"Rapoo VT2 Max"},
    {0x4612, 0x1412, L"Rapoo VT3"}, {0x4617, 0x1417, L"Rapoo VT3 Max (Gen 2)"}, {0x4B06, 0x1B06, L"Rapoo VT3 Max V2"},
    {0x4611, 0x1411, L"Rapoo VT3S"}, {0x4621, 0x1421, L"Rapoo VT3S Max"}, {0x4613, 0x1413, L"Rapoo VT7"},
    {0x4616, 0x1416, L"Rapoo VT7 Max"}, {0x4614, 0x1414, L"Rapoo VT9 (Gen 2)"}, {0x4618, 0x1418, L"Rapoo VT9 Max"},
    {0x4415, 0x1215, L"Rapoo VT3 Pro"}, {0x4433, 0x1233, L"Rapoo VT1 Pro Max"},
    {0x185A, 0x185A, L"Rapoo VT9 PRO"}, {0x1200, 0x1200, L"Rapoo VT9 Air"},
};

bool RapooLegacy(uint16_t pid) {
    return pid == 0x1215 || pid == 0x4415 || pid == 0x1233 || pid == 0x4433 || pid == 0x1244 || pid == 0x185A || pid == 0x1200;
}

bool RapooFrame(const std::vector<uint8_t>& r, bool legacy, int& percent, bool& charging, std::wstring& via, uint16_t& mouse) {
    percent = -1; charging = false; via = L"2.4 GHz"; mouse = 0;
    if (!legacy && r.size() >= 9 && r[0] == 0x07 && (r[1] & 0x0F) <= 2) {
        int link = r[1] & 0x0F;
        via = link == 1 ? L"蓝牙" : link == 2 ? L"USB" : L"2.4 GHz";
        int state = r[7], level = r[8];
        if ((state != 1 && state != 2) || level > 100) return false;
        charging = state == 2;
        percent = level;
        if (r.size() >= 15) mouse = (uint16_t)(r[13] | (r[14] << 8));
        return true;
    }
    if (legacy && r.size() >= 7 && r[0] == 0xBB && r[1] == 0xB0) {
        int state = r[5], level = r[6];
        if (state != 1 && state != 2) return false;
        if (level > 100 && !(state == 2 && level == 0x7F)) return false;
        charging = state == 2;
        if (level <= 100) percent = level;
        return true;
    }
    return false;
}

void Rapoo(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    std::vector<std::wstring> present;
    for (uint16_t pid : PidsOf(all, 0x24AE)) {
        if (!Live() || poll::Taken(claimed, 0x24AE, pid)) continue;
        bool legacy = RapooLegacy(pid);
        for (auto* col : Cols(all, 0x24AE, pid, [&](const HidInfo& c) {
            return c.usagePage == 0xFF00 && c.usage == 2 &&
                (c.inputLength == 16 || c.inputLength == 19 || (c.inputLength == 13 && (pid == 0x1417 || pid == 0x1214)) || (c.inputLength == 7 && legacy));
        })) {
            present.push_back(col->path);
            bool fresh = true;
            HANDLE h = INVALID_HANDLE_VALUE;
            if (HANDLE* slot = g_rapoo.find(col->path)) {
                if (!Bad(*slot)) { fresh = false; h = *slot; }
            }
            if (fresh) {
                h = OpenCol(*col, true);
                if (Bad(h)) continue;
                g_rapoo.set(col->path, h);
            }
            int percent = -1;
            bool charging = false;
            std::wstring via = L"2.4 GHz";
            uint16_t mouse = 0;
            bool got = false;
            int64_t end = NowMs() + (fresh ? 5000 : 40);
            while (NowMs() < end) {
                int left = (int)(end - NowMs());
                std::vector<uint8_t> r;
                int wait = fresh ? 200 : 30;
                if (left <= 0 || !ReadRep(h, left < wait ? left : wait, col->inputLength, r)) break;
                int p; bool ch; std::wstring v; uint16_t m;
                if (RapooFrame(r, col->inputLength == 7, p, ch, v, m)) {
                    percent = p; charging = ch; via = v; mouse = m; got = true;
                }
            }
            if (!got) continue;
            uint16_t look = mouse != 0 ? mouse : pid;
            const RapooModel* model = nullptr;
            for (auto& m : kRapoo) if (m.cable == look || m.rx == look) { model = &m; break; }
            uint16_t id = model ? (model->cable != 0 ? model->cable : model->rx) : look;
            std::wstring name;
            if (pid == 0x1244) name = L"Rapoo VT3 Pro Max";
            else if (model) name = model->name;
            else if (col->product.empty() || col->product == L"Rapoo Gaming Device") name = L"Rapoo wireless mouse";
            else name = col->product;
            if (via == L"2.4 GHz" && model && pid == model->cable) via = L"USB";
            Hit(found, claimed, 0x24AE, pid, L"rapoo:" + Hex(id), name, L"mouse", percent, charging, via);
            break;
        }
    }
    for (auto key : g_rapoo.keys()) {
        if (HasI(present, key)) continue;
        if (HANDLE* h = g_rapoo.find(key)) poll::Close(*h);
        g_rapoo.erase(key);
    }
    if (poll::Taken(claimed, 0x24AE, 0x189F)) return;
    auto inputs = Cols(all, 0x24AE, 0x189F, [](const HidInfo& c) { return c.usagePage == 0xFF01 && c.usage == 1 && c.inputLength >= 8; });
    auto triggers = Cols(all, 0x24AE, 0x189F, [](const HidInfo& c) { return c.usagePage == 0xFF02 && c.usage == 1 && c.featureLength == 9; });
    for (auto* inn : inputs) {
        for (auto* tr : triggers) {
            HANDLE rx = OpenCol(*inn, true);
            HANDLE tx = OpenCol(*tr, false);
            if (Bad(rx) || Bad(tx)) { poll::Close(rx); poll::Close(tx); continue; }
            bool done = false;
            if (SetFeat(tx, *tr, {0x00, 0x80, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7E})) {
                int64_t end = NowMs() + 2000;
                while (NowMs() < end) {
                    int left = (int)(end - NowMs());
                    std::vector<uint8_t> r;
                    if (left <= 0 || !ReadRep(rx, left, inn->inputLength, r)) break;
                    if (r.size() >= 3 && r[0] == 0x06 && r[1] == 0x56 && r[2] <= 100) {
                        Hit(found, claimed, 0x24AE, 0x189F, L"rapoo:vt3se", L"Rapoo VT3SE", L"mouse", r[2], false, L"2.4 GHz");
                        done = true;
                        break;
                    }
                }
            }
            poll::Close(rx);
            poll::Close(tx);
            if (done) return;
        }
    }
}

int FinalMv(int mv) {
    int xs[] = {3000, 3620, 3660, 3740, 3880, 4170, 4380};
    double ys[] = {0.2, 5, 10, 25, 50, 75, 100};
    if (mv <= xs[0]) return 0;
    for (int i = 1; i < 7; i++) {
        if (mv > xs[i]) continue;
        double f = (double)(mv - xs[i - 1]) / (xs[i] - xs[i - 1]);
        return (int)(ys[i - 1] + (ys[i] - ys[i - 1]) * f + 0.5);
    }
    return 100;
}

void FinalDecode(const std::vector<uint8_t>& r, uint8_t inId, int& soc, int& mv, int& charging, int& link) {
    if (r.size() < 4 || r[0] != inId) return;
    int inner = (int)r[1] < (int)r.size() - 2 ? (int)r[1] : (int)r.size() - 2;
    if (inner < 2) return;
    int n = (int)r[3] < inner - 2 ? (int)r[3] : inner - 2;
    if (4 + n > (int)r.size()) return;
    if (r[2] == 5 && n >= 2) {
        int v = r[4] | (r[5] << 8);
        if (v > 0 && v < 5000) mv = v;
    } else if (r[2] == 38 && n >= 3 && r[4] <= 100) {
        soc = r[4];
        int u = r[5] | (r[6] << 8);
        if (u > 0 && u < 5000) mv = u;
    } else if (r[2] == 37 && n >= 1) charging = r[4];
    else if (r[2] == 36 && n >= 1) link = r[4];
}

void Finalmouse(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Model { uint16_t pid; const wchar_t* name; bool slx; uint8_t outId; uint8_t inId; uint8_t first; };
    const Model models[] = {
        {0x0100, L"Finalmouse UltralightX", false, 0x04, 0x05, 21},
        {0x0300, L"Finalmouse Starlight X", true, 0x01, 0x02, 57},
        {0x0301, L"Finalmouse Starlight X", true, 0x01, 0x02, 57},
    };
    for (auto& m : models) {
        if (!Live() || poll::Taken(claimed, 0x361D, m.pid)) continue;
        auto cols = Cols(all, 0x361D, m.pid, [&](const HidInfo& c) {
            return c.usagePage == 0xFF00 && (m.slx || c.usage == 1) && c.inputLength >= 4 && c.outputLength >= 4;
        });
        PreferUsage(cols, 1);
        for (auto* col : cols) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            if (!WriteOut(dev.h, {m.outId, 2, (uint8_t)(0x80 | m.first), 0}, col->outputLength)) continue;
            if (!WriteOut(dev.h, {m.outId, 2, (uint8_t)(0x80 | 96), 0}, col->outputLength)) continue;
            int soc = -1, mv = 0, charging = -1, link = -1;
            int64_t end = NowMs() + 1000;
            bool shorted = false;
            while (NowMs() < end) {
                bool level = soc >= 0 || (!m.slx && mv > 0);
                if (level && charging >= 0) break;
                if (level && !shorted) { end = end < NowMs() + 150 ? end : NowMs() + 150; shorted = true; }
                int left = (int)(end - NowMs());
                std::vector<uint8_t> r;
                if (left <= 0 || !ReadRep(dev.h, left, col->inputLength, r)) break;
                FinalDecode(r, m.inId, soc, mv, charging, link);
            }
            int percent = soc >= 0 ? soc : mv > 0 ? FinalMv(mv) : -1;
            if (percent < 0) { if (link == 0) poll::Claim(claimed, 0x361D, m.pid); continue; }
            Hit(found, claimed, 0x361D, m.pid, L"finalmouse:" + Hex(m.pid), m.name, L"mouse", percent, charging == 1, L"2.4 GHz");
            break;
        }
    }
}

bool JsonNum(const std::string& json, const char* key, long long& value) {
    value = 0;
    std::string pat = std::string("\"") + key + "\":";
    auto p = json.find(pat);
    if (p == std::string::npos) return false;
    size_t i = p + pat.size();
    size_t e = i;
    if (e < json.size() && json[e] == '-') e++;
    while (e < json.size() && json[e] >= '0' && json[e] <= '9') e++;
    if (e <= i || (json[i] == '-' && e == i + 1)) return false;
    bool neg = json[i] == '-';
    size_t dig = neg ? i + 1 : i;
    if (e - dig > 18) return false;
    long long v = 0;
    for (size_t k = dig; k < e; k++) v = v * 10 + (json[k] - '0');
    value = neg ? -v : v;
    return true;
}

std::string JsonStr(const std::string& json, const char* key) {
    std::string k = std::string("\"") + key + "\":\"";
    auto p = json.find(k);
    if (p == std::string::npos) return "";
    p += k.size();
    auto e = json.find('"', p);
    return e == std::string::npos ? "" : json.substr(p, e - p);
}

std::wstring WideAscii(const std::string& s) {
    std::wstring w;
    w.reserve(s.size());
    for (unsigned char c : s) w.push_back(c < 128 ? (wchar_t)c : L'?');
    return w;
}

struct RawmStream {
    std::vector<uint8_t> buf;
    bool have = false;
    std::string json;
    int percent = -1;
    bool charging = false;
    void onInfo(int at, int n) {
        int use = n;
        for (int i = 0; i < n; i++) if (buf[(size_t)at + i] == 0) { use = i; break; }
        std::string s;
        for (int i = 0; i < use; i++) {
            unsigned char c = buf[(size_t)at + i];
            s.push_back(c < 128 ? (char)c : '?');
        }
        if (s.empty() || s[0] != '{') return;
        have = true;
        json = s;
        long long v = 0;
        if (JsonNum(s, "battery", v) && v >= 0 && v <= 100) percent = (int)v;
        if (JsonNum(s, "chr", v)) charging = v == 1;
    }
    void append(const std::vector<uint8_t>& data, int from, int count) {
        for (int i = 0; i < count; i++) buf.push_back(data[(size_t)from + i]);
        if (buf.size() > 8192) buf.erase(buf.begin(), buf.begin() + (buf.size() - 4096));
        int o = 0;
        while (o + 6 <= (int)buf.size()) {
            if (buf[o] != 0xFF || buf[o + 1] != 0xFF || buf[o + 2] != 0xFF || buf[o + 3] != 0xFF) { o++; continue; }
            int h = o + 4;
            int cmd = buf[h] & 0x0F;
            int len = ((buf[h] << 4) & 0xF00) | buf[h + 1];
            if (len < 2) { o = h; continue; }
            if (h + len > (int)buf.size()) break;
            if (cmd == 0x02) onInfo(h + 2, len - 2);
            else if (cmd == 0x0B && len - 2 >= 3 && buf[h + 2] == 0x17 && buf[h + 3] <= 100) {
                percent = buf[h + 3];
                charging = buf[h + 4] == 1;
            }
            o = h + len;
        }
        if (o > 0) buf.erase(buf.begin(), buf.begin() + o);
    }
};

void RawmFeed(RawmStream& direct, RawmStream& ch0, const std::vector<uint8_t>& r) {
    if (r.empty()) return;
    int i = 0;
    RawmStream* s = &direct;
    if ((r[0] & 0xC0) == 0xC0) {
        if ((r[0] & 0x3F) != 0) return;
        s = &ch0;
        i = 1;
        if (i >= (int)r.size()) return;
    }
    if ((r[i] & 0xC0) != 0x80) return;
    int n = r[i] & 0x3F;
    if (n > (int)r.size() - i - 1) n = (int)r.size() - i - 1;
    s->append(r, i + 1, n);
}

std::vector<uint8_t> RawmPacket(const std::vector<uint8_t>& ev, int channel) {
    std::vector<uint8_t> p{0x00};
    if (channel >= 0) p.push_back((uint8_t)(0xC0 | (channel & 0x3F)));
    p.push_back((uint8_t)(0x80 | ((int)ev.size() & 0x3F)));
    p.insert(p.end(), ev.begin(), ev.end());
    return p;
}

std::vector<uint8_t> RawmQuery() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    uint64_t unix = (ticks - 116444736000000000ULL) / 10000000ULL;
    std::vector<uint8_t> e(13);
    e[0] = 0x01;
    e[2] = 0x03;
    for (int i = 0; i < 8; i++) e[5 + i] = (uint8_t)(unix >> (8 * i));
    e[1] = (uint8_t)e.size();
    return e;
}

bool RawmRx(uint16_t pid) {
    return pid == 0x232A || pid == 0x232B || pid == 0x2335 || pid == 0x2336 || pid == 0x233B || pid == 0x233C || pid == 0x2346 || pid == 0x2347 || pid == 0x234B;
}
bool RawmMouse(uint16_t pid) {
    return pid == 0x2328 || pid == 0x2329 || pid == 0x232C || pid == 0x232D || pid == 0x232E || pid == 0x232F || pid == 0x2330 || pid == 0x2331 || pid == 0x2332 || pid == 0x2333 || pid == 0x2334 || pid == 0x2337 || pid == 0x2338 || pid == 0x2339 || pid == 0x233A || pid == 0x233E || pid == 0x233F || pid == 0x2340 || pid == 0x2341 || pid == 0x2343 || pid == 0x2344 || pid == 0x2348 || pid == 0x2349 || pid == 0x234A || pid == 0x2352;
}

void Rawm(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    for (uint16_t pid : PidsOf(all, 0x1915)) {
        if (!Live() || poll::Taken(claimed, 0x1915, pid)) continue;
        bool receiver = RawmRx(pid);
        if (!receiver && !RawmMouse(pid)) continue;
        for (auto* col : Cols(all, 0x1915, pid, [](const HidInfo& c) {
            return c.usagePage == 0xFF00 && c.usage == 1 && c.inputLength == 65 && c.outputLength == 65;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            RawmStream direct, ch0;
            int64_t end = NowMs() + 1200;
            auto want = [&](int channel) -> RawmStream* { return channel < 0 ? &direct : &ch0; };
            auto query = [&](int channel) -> bool {
                if (!WriteOut(dev.h, RawmPacket(RawmQuery(), channel), 65)) return false;
                while (NowMs() < end) {
                    if (!WriteOut(dev.h, RawmPacket({0x0E, 4, 0, 0}, channel), 65)) return false;
                    int64_t now = NowMs();
                    int64_t slice = end < now + 80 ? end : now + 80;
                    while (NowMs() < slice) {
                        int left = (int)(slice - NowMs());
                        std::vector<uint8_t> r;
                        if (left <= 0 || !ReadRep(dev.h, left, 65, r)) break;
                        RawmFeed(direct, ch0, r);
                    }
                    if (want(channel)->have) return true;
                }
                return false;
            };
            if (!query(-1)) continue;
            RawmStream* info = &direct;
            if (receiver) {
                if (!query(0)) { poll::Claim(claimed, 0x1915, pid); break; }
                info = &ch0;
            }
            if (info->percent < 0) continue;
            long long mouse = 0;
            JsonNum(info->json, "pi", mouse);
            std::string dn = JsonStr(info->json, "dn");
            if (dn.empty()) dn = "wireless mouse";
            if (dn.find("RAWM") == std::string::npos && dn.find("SADES") == std::string::npos) dn = "RAWM " + dn;
            uint16_t id = mouse > 0 && mouse <= 0xFFFF ? (uint16_t)mouse : pid;
            Hit(found, claimed, 0x1915, pid, L"rawm:" + Hex(id), WideAscii(dn), L"mouse", info->percent, info->charging, receiver ? L"2.4 GHz" : L"USB");
            break;
        }
    }
}

bool VaxeeQuery(HANDLE h, const HidInfo& col, uint8_t cmd, uint8_t& value) {
    value = 0;
    std::vector<uint8_t> req(64);
    req[0] = 0x0E; req[1] = 0xA5; req[2] = cmd; req[3] = 0x01; req[4] = 0x01;
    if (!SetFeat(h, col, req)) return false;
    Sleep(100);
    std::vector<uint8_t> r;
    if (!poll::GetFeature(h, 0x0E, col.featureLength, r) || r.size() < 6 || r[0] != 0x0E || r[1] != 0xA5 || r[2] != cmd || r[4] != 1) return false;
    value = r[5];
    return true;
}

void Vaxee(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const uint16_t pids[] = {0x1011, 0x1002, 0x2002};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x3057, pid)) continue;
        for (auto* col : Cols(all, 0x3057, pid, [](const HidInfo& c) {
            return c.usagePage == 0xFF05 && c.usage == 1 && c.featureLength == 64;
        })) {
            Hid dev(OpenCol(*col, false));
            if (dev.bad()) continue;
            uint8_t battery = 0;
            bool ok = false;
            for (int i = 0; i < 2 && !ok; i++) ok = VaxeeQuery(dev.h, *col, 0x0B, battery) && battery <= 20;
            if (!ok) continue;
            uint8_t ch = 0;
            bool charging = VaxeeQuery(dev.h, *col, 0x10, ch) && ch != 0;
            const wchar_t* name = pid == 0x1011 ? L"ZYGEN NP-01S V2 Wireless" : pid == 0x2002 ? L"VAXEE 8K Wireless" : L"VAXEE wireless mouse";
            Hit(found, claimed, 0x3057, pid, L"vaxee:" + Hex(pid), name, L"mouse", battery * 5, charging, pid == 0x1011 ? L"USB" : L"2.4 GHz");
            break;
        }
    }
}

int WlDecode(const std::vector<uint8_t>& r, bool& charging) {
    charging = false;
    uint8_t status, chg, level;
    if (r.size() >= 9 && r[4] == 0x02 && r[6] == 0x83) { status = r[1]; chg = r[7]; level = r[8]; }
    else if (r.size() >= 8 && r[3] == 0x02 && r[5] == 0x83) { status = r[0]; chg = r[6]; level = r[7]; }
    else return -2;
    if (status == 0xA0) return -1;
    if ((status != 0xA1 && status != 0xA2) || level > 100) return -2;
    charging = chg == 1;
    return level;
}

int Feature83(HANDLE h, const HidInfo& col, int reads, int firstWait, bool& charging) {
    charging = false;
    int nlen = col.featureLength > 65 ? (int)col.featureLength : 65;
    std::vector<uint8_t> req((size_t)nlen);
    req[3] = 2; req[4] = 2; req[6] = 0x83;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!SetFeat(h, col, req)) return -2;
        for (int i = 0; i < reads; i++) {
            Sleep(i == 0 ? firstWait : 60);
            std::vector<uint8_t> r;
            if (!poll::GetFeature(h, 0, col.featureLength, r)) return -2;
            bool ch = false;
            int n = WlDecode(r, ch);
            if (n == -2) continue;
            charging = ch;
            return n;
        }
    }
    return -2;
}

void Wlmouse(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Model { uint16_t pid; bool rx; const wchar_t* name; uint16_t pair; };
    const Model models[] = {
        {0xA879, false, L"WLMouse Sword X 8K", 0xA878}, {0xA884, false, L"WLMouse Beast X 8K", 0xA883},
        {0xA861, false, L"WLMouse Beast G", 0xA860}, {0xA869, false, L"WLMouse Beast X Mini Pro", 0xA868},
        {0xA866, false, L"WLMouse mouse", 0}, {0xA867, false, L"WLMouse mouse", 0},
        {0xA871, false, L"WLMouse Beast X Pro", 0xA870}, {0xA886, false, L"WLMouse Beast X Mini", 0xA885},
        {0xA856, true, L"WLMouse Beast X V2", 0}, {0xA860, true, L"WLMouse Beast G", 0},
        {0xA868, true, L"WLMouse Beast X Mini Pro", 0}, {0xA870, true, L"WLMouse Beast X Pro", 0},
        {0xA878, true, L"WLMouse Sword X 8K", 0}, {0xA880, true, L"WLMouse Beast MAX", 0},
        {0xA882, true, L"WLMouse mouse", 0}, {0xA883, true, L"WLMouse Beast X 8K", 0},
        {0xA885, true, L"WLMouse Beast X Mini", 0},
    };
    for (auto& m : models) {
        if (!Live() || poll::Taken(claimed, 0x36A7, m.pid)) continue;
        auto cols = Cols(all, 0x36A7, m.pid, [](const HidInfo& c) { return c.usagePage == 0xFFFF && c.featureLength >= 65; });
        PreferUsage(cols, 0);
        for (auto* col : cols) {
            Hid dev(OpenCol(*col, false));
            if (dev.bad()) continue;
            bool chg = false;
            int n = Feature83(dev.h, *col, 6, 60, chg);
            if (n == -2) continue;
            if (n < 0) { poll::Claim(claimed, 0x36A7, m.pid); if (m.pair != 0) poll::Claim(claimed, 0x36A7, m.pair); break; }
            Hit(found, claimed, 0x36A7, m.pid, L"wlmouse:" + Hex(m.pid), m.name, L"mouse", n, chg, m.rx ? L"2.4 GHz" : L"USB");
            if (m.pair != 0) poll::Claim(claimed, 0x36A7, m.pair);
            break;
        }
    }
}

Table<std::wstring> g_endgameNames;

int EndgameCmd(HANDLE h, const HidInfo& col, uint8_t cmd, uint8_t target, std::vector<uint8_t>& r) {
    r.clear();
    int nlen = col.featureLength > 64 ? (int)col.featureLength : 64;
    std::vector<uint8_t> req((size_t)nlen);
    req[0] = 0xA1; req[1] = cmd; req[2] = target;
    if (!SetFeat(h, col, req)) return -1;
    for (int attempt = 0; attempt < 3; attempt++) {
        Sleep(150 + attempt * 100);
        if (!poll::GetFeature(h, 0xA1, col.featureLength, r) || r.size() < 20 || r[0] != 0xA1) return -1;
        if (r[1] != 0x03) return r[1];
    }
    return 0x03;
}

void Scyrox(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x395A, 0x0006)) return;
    for (auto* col : Cols(all, 0x395A, 0x0006, [](const HidInfo& c) {
        return c.usagePage == 0xFF00 && c.usage == 2 && c.outputLength == 64 && c.inputLength == 64;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        std::vector<uint8_t> req(64);
        req[0] = 0x08; req[1] = 0x01; req[63] = 0x09;
        if (!WriteOut(dev.h, req, 64)) continue;
        int pct = -1;
        int64_t end = NowMs() + 1500;
        while (NowMs() < end) {
            int left = (int)(end - NowMs());
            std::vector<uint8_t> r;
            if (left <= 0 || !ReadRep(dev.h, left, 64, r)) break;
            if (r.size() != 64 || r[0] != 0x08 || r[1] != 0x01) continue;
            if (r[3] == 0) break;
            if (r[62] == 1 || r[4] > 3 || r[4] != r[5] || r[7] < 1 || r[7] > 5) continue;
            if (r[20] > 100) break;
            pct = r[20];
            break;
        }
        if (pct < 0) continue;
        Hit(found, claimed, 0x395A, 0x0006, L"scyrox:0006", L"Scyrox V12M", L"mouse", pct, false, L"2.4 GHz");
        return;
    }
}

void Endgame(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x3367, 0x1970)) return;
    for (auto* col : Cols(all, 0x3367, 0x1970, [](const HidInfo& c) {
        return c.usagePage == 0xFF01 && c.usage == 2 && c.featureLength >= 64;
    })) {
        Hid dev(OpenCol(*col, false));
        if (dev.bad()) continue;
        std::vector<uint8_t> r, ignore, info;
        int st = EndgameCmd(dev.h, *col, 0xB4, 0, r);
        if (st != 1) {
            if (EndgameCmd(dev.h, *col, 0x0F, 0x0F, ignore) != 1) EndgameCmd(dev.h, *col, 0x0F, 0x01, ignore);
            st = EndgameCmd(dev.h, *col, 0xB4, 0, r);
        }
        bool awake = st == 1 && r.size() > 16 && r[16] <= 100;
        bool asleep = st == 0x08 || st == 0x11;
        if (!awake && !asleep) continue;
        std::wstring name = L"Endgame Gear 4k wireless mouse";
        if (awake && EndgameCmd(dev.h, *col, 0x0E, 0, info) == 1 && info.size() > 19 && info[16] == 0x67 && info[17] == 0x33) {
            uint16_t mpid = (uint16_t)(info[18] | (info[19] << 8));
            const wchar_t* n = nullptr;
            if (mpid == 0x1972) n = L"Endgame Gear OP1w 4k";
            else if (mpid == 0x1984) n = L"Endgame Gear OP1w 4k v2";
            else if (mpid == 0x1968) n = L"Endgame Gear XM2w 4k";
            else if (mpid == 0x1982) n = L"Endgame Gear XM2w 4k v2";
            if (n) g_endgameNames.set(col->path, n);
        }
        if (std::wstring* saved = g_endgameNames.find(col->path)) name = *saved;
        if (!awake) { poll::Claim(claimed, 0x3367, 0x1970); return; }
        Hit(found, claimed, 0x3367, 0x1970, L"endgame:1970", name, L"mouse", r[16], false, L"2.4 GHz");
        return;
    }
}

bool WeQuery(HANDLE feat, const HidInfo& fcol, HANDLE inn, const HidInfo& icol, uint8_t op, std::vector<uint8_t>& payload) {
    payload.clear();
    std::vector<uint8_t> frame(17);
    frame[0] = 0x08; frame[1] = op; frame[16] = CompxTail(frame);
    int64_t end = NowMs() + 400;
    if (!SetFeat(feat, fcol, frame)) return false;
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        int report = icol.inputLength > 17 ? icol.inputLength : 17;
        std::vector<uint8_t> r;
        if (left <= 0 || !ReadRep(inn, left, report, r)) return false;
        if (r.size() < 17 || r[0] != 0x09 || r[1] != op || r[2] != 0 || r[3] != 0 || r[4] != 0 || !Sum55(r, 17)) continue;
        int size = r[5];
        if (size < 1 || size > 10 || 6 + size > (int)r.size()) continue;
        payload.assign(r.begin() + 6, r.begin() + 6 + size);
        return true;
    }
    return false;
}

void EndgameWe(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x3367, 0x1961)) return;
    auto ins = Cols(all, 0x3367, 0x1961, [](const HidInfo& c) { return c.usagePage == 0xFF01 && c.usage == 0 && c.inputLength >= 17; });
    for (auto* f : Cols(all, 0x3367, 0x1961, [](const HidInfo& c) { return c.usagePage == 0xFF02 && c.usage == 2 && c.featureLength >= 17; })) {
        const HidInfo* inn = nullptr;
        for (auto* i : ins) if (ReceiverKey(i->path) == ReceiverKey(f->path)) { inn = i; break; }
        if (!inn) continue;
        HANDLE feat = OpenCol(*f, false);
        HANDLE input = OpenCol(*inn, true);
        if (Bad(feat) || Bad(input)) { poll::Close(feat); poll::Close(input); continue; }
        std::vector<uint8_t> battery, link;
        bool gotBat = WeQuery(feat, *f, input, *inn, 0x04, battery);
        bool gotLink = WeQuery(feat, *f, input, *inn, 0x03, link);
        bool stop = false;
        if (gotBat && !battery.empty() && battery[0] <= 100) {
            bool charging = battery.size() > 1 && battery[1] == 1;
            if (!(charging || (gotLink && !link.empty() && link[0] == 1))) {
                poll::Claim(claimed, 0x3367, 0x1961);
                stop = true;
            } else {
                Hit(found, claimed, 0x3367, 0x1961, L"endgame:1961", L"Endgame Gear XM2we", L"mouse", battery[0], charging, L"2.4 GHz");
                stop = true;
            }
        }
        poll::Close(feat);
        poll::Close(input);
        if (stop && HaveKey(found, L"endgame:1961")) return;
        if (stop) return;
    }
}

void Arbiter(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Model { uint16_t pid; bool rx; const wchar_t* name; uint16_t pair; };
    const Model models[] = {
        {0x0009, false, L"Arbiter Studio Akitsu", 0x000A},
        {0x0038, false, L"Arbiter Studio Akitsu 3950", 0x0039},
        {0x0066, false, L"Arbiter Studio Akitsu Medium", 0x0067},
        {0x000A, true, L"Arbiter Studio Akitsu", 0},
        {0x0039, true, L"Arbiter Studio Akitsu 3950", 0},
        {0x0067, true, L"Arbiter Studio Akitsu Medium", 0},
    };
    for (auto& m : models) {
        if (!Live() || poll::Taken(claimed, 0x373E, m.pid)) continue;
        auto cols = Cols(all, 0x373E, m.pid, [](const HidInfo& c) { return c.usagePage == 0xFFFF && c.featureLength == 65; });
        PreferUsage(cols, 0);
        if (cols.empty()) continue;
        bool handled = false;
        for (auto* col : cols) {
            Hid dev(OpenCol(*col, false));
            if (dev.bad()) continue;
            bool chg = false;
            int n = Feature83(dev.h, *col, 3, 100, chg);
            if (n == -2) continue;
            uint16_t keyPid = m.pair != 0 ? m.pair : m.pid;
            if (n < 0) { poll::Claim(claimed, 0x373E, m.pid); if (m.pair != 0) poll::Claim(claimed, 0x373E, m.pair); handled = true; break; }
            if (m.rx && n == 0) { poll::Claim(claimed, 0x373E, m.pid); handled = true; break; }
            Hit(found, claimed, 0x373E, m.pid, L"arbiter:373E:" + Hex(keyPid), m.name, L"mouse", n, chg, m.rx ? L"2.4 GHz" : L"USB");
            if (m.pair != 0) poll::Claim(claimed, 0x373E, m.pair);
            handled = true;
            break;
        }
        if (!handled) poll::Claim(claimed, 0x373E, m.pid);
    }
}

void Crociris(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x36F9, 0xAA20)) return;
    for (auto* col : Cols(all, 0x36F9, 0xAA20, [](const HidInfo& c) {
        return c.usagePage == 0xFF0A && c.usage == 1 && c.inputLength >= 6 && c.outputLength >= 5;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        int nlen = col->outputLength > 5 ? (int)col->outputLength : 5;
        std::vector<uint8_t> req((size_t)nlen);
        req[1] = 0xAA; req[2] = 0x12;
        std::vector<uint8_t> r;
        if (!Ask(dev.h, req, col->outputLength, 1000, [](const std::vector<uint8_t>& b) {
            return b.size() >= 6 && b[0] == 0x55 && b[1] == 0x12 && b[2] >= 2 && (int)b.size() >= 4 + b[2] && b[4] <= 1 && b[5] >= 1 && b[5] <= 100;
        }, r)) {
            poll::Claim(claimed, 0x36F9, 0xAA20);
            return;
        }
        Hit(found, claimed, 0x36F9, 0xAA20, L"crociris:x7", col->product.empty() ? L"CROCIRIS X7" : col->product, L"mouse", r[5], r[4] == 1, L"2.4 GHz", r[2] > 2 && r[6] == 1);
        return;
    }
}

bool Togran(HANDLE h, const HidInfo& col, uint8_t slot, uint8_t len, uint8_t cls, uint8_t cmd, std::vector<uint8_t>& r) {
    r.clear();
    int nlen = col.featureLength > 65 ? (int)col.featureLength : 65;
    std::vector<uint8_t> req((size_t)nlen);
    req[0] = 0x0A; req[1] = (uint8_t)(slot << 4); req[2] = len; req[3] = cls; req[4] = cmd;
    if (!SetFeat(h, col, req)) return false;
    for (int i = 0; i < 15; i++) {
        Sleep(30);
        if (!poll::GetFeature(h, 0x0A, col.featureLength, r) || r.size() < 11) return false;
        if ((r[1] & 0x0F) == 2 && r[3] == cls && r[4] == cmd) return true;
    }
    return false;
}

void TogranAdd(std::vector<Device>& found, ClaimSet& claimed, HANDLE h, const HidInfo& col, uint8_t slot, uint16_t pid, uint16_t device) {
    std::vector<uint8_t> b;
    if (!Togran(h, col, slot, 4, 0x07, 0x80, b) || b.size() < 10) return;
    int max = b[9] == 0 ? 100 : b[9];
    if (max == 0 || b[8] > max) return;
    uint16_t stable = device == 0x0046 && pid == 0x0046 ? (uint16_t)0x0042 : pid;
    std::wstring key = L"dareu:260D:" + Hex(stable) + (stable == device ? L"" : L":" + Hex(device));
    std::wstring name = device == 0x1148 ? L"DAREU A980 Pro" : device == 0x0046 ? L"DAREU EK75 Pro" : L"DAREU " + Hex(device);
    Hit(found, claimed, 0x260D, pid, key, name, device == 0x0046 ? L"keyboard" : L"mouse", b[8] * 100 / max, b[7] == 1, slot == 0 ? L"USB" : L"2.4 GHz");
    if (device == 0x0046 && pid == 0x0046) poll::Claim(claimed, 0x260D, 0x0042);
}

bool CompxOut(HANDLE h, int outLen, std::vector<uint8_t>& r) {
    std::vector<uint8_t> req(17);
    req[0] = 0x08; req[1] = 0x04; req[16] = 0x49;
    int64_t end = NowMs() + 1000;
    r.clear();
    if (!WriteOut(h, req, outLen > 17 ? outLen : 17)) return false;
    for (int i = 0; i < 32 && NowMs() < end; i++) {
        int left = (int)(end - NowMs());
        if (left <= 0 || !ReadRep(h, left, 17, r)) return false;
        if (r.size() == 17 && r[0] == 0x08 && r[1] == 0x04 && r[6] <= 100 && Sum55(r, 17)) return true;
    }
    return false;
}

void Dareu(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const uint16_t pids[] = {0x1131, 0x0046, 0x0042, 0x1148};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x260D, pid)) continue;
        auto cols = Cols(all, 0x260D, pid, [](const HidInfo& c) { return c.usagePage == 0x000C && c.usage == 1 && c.featureLength == 65; });
        if (cols.size() != 1) continue;
        Hid dev(OpenCol(*cols[0], false));
        if (dev.bad()) continue;
        if (pid == 0x1148 || pid == 0x0046) { TogranAdd(found, claimed, dev.h, *cols[0], 0, pid, pid); continue; }
        std::vector<uint8_t> list;
        if (!Togran(dev.h, *cols[0], 0, 6, 0x00, 0xA0, list) || list.size() < 8) continue;
        int count = list[7];
        for (int slot = 1; slot <= count && slot <= 5; slot++) {
            int o = 8 + (slot - 1) * 3;
            if (o + 2 >= (int)list.size() || list[o] == 0) continue;
            TogranAdd(found, claimed, dev.h, *cols[0], (uint8_t)slot, pid, (uint16_t)((list[o + 1] << 8) | list[o + 2]));
        }
    }
    if (!poll::Taken(claimed, 0x260D, 0x0022)) {
        auto cols = Cols(all, 0x260D, 0x0022, [](const HidInfo& c) {
            return poll::Iface(c.path) == 0 && c.usagePage == 0x01 && c.usage == 0x06 && c.featureLength == 65;
        });
        if (cols.size() == 1) {
            Hid dev(OpenCol(*cols[0], false));
            if (!dev.bad()) {
                std::vector<uint8_t> req(65);
                req[1] = 0x04; req[2] = 0xF6;
                if (SetFeat(dev.h, *cols[0], req)) {
                    Sleep(10);
                    std::vector<uint8_t> dump, r;
                    for (int i = 0; i < 3; i++) { poll::GetFeature(dev.h, 0, 65, dump); Sleep(10); }
                    for (int i = 0; i < 3; i++) {
                        if (i > 0) Sleep(10);
                        if (!poll::GetFeature(dev.h, 0, 65, r) || r.size() < 16 || r[15] == 0) continue;
                        if (r[5] > 100) break;
                        std::wstring name = cols[0]->product;
                        if (name.empty() || ContainsI(name, L"broadcom")) name = L"A84 Keyboard";
                        std::wstring via = L"USB";
                        if (cols[0]->bluetooth) via = L"蓝牙";
                        else if (ContainsI(cols[0]->product, L"receiver") || ContainsI(cols[0]->product, L"dongle") || ContainsI(cols[0]->product, L"2.4"))
                            via = L"2.4 GHz";
                        Hit(found, claimed, 0x260D, 0x0022, L"dareu:260D:0022", name, L"keyboard", r[5], false, via);
                        break;
                    }
                }
            }
        }
    }
    const uint16_t wing[] = {0x1196, 0x1154};
    for (uint16_t pid : wing) {
        if (!Live() || poll::Taken(claimed, 0x260D, pid)) continue;
        auto cols = Cols(all, 0x260D, pid, [](const HidInfo& c) {
            return poll::Iface(c.path) == 1 && c.usagePage == 0xFF02 && c.usage == 2 && c.inputLength == 17 && c.outputLength == 17;
        });
        if (cols.size() != 1) continue;
        Hid dev(OpenCol(*cols[0], true));
        if (dev.bad()) continue;
        std::vector<uint8_t> r;
        if (!CompxOut(dev.h, 17, r)) continue;
        Hit(found, claimed, 0x260D, pid, L"dareu:260D:1154", L"DAREU A950 Wing", L"mouse", r[6], r[7] != 0, pid == 0x1196 ? L"USB" : L"2.4 GHz");
        if (pid == 0x1196) poll::Claim(claimed, 0x260D, 0x1154);
    }
    bool em = false;
    struct Comp { uint16_t vid; uint16_t pid; const wchar_t* name; bool cable; bool any; };
    const Comp compx[] = {
        {0x260D, 0x1090, L"DAREU EM901X", true, false}, {0x260D, 0x1074, L"DAREU EM901X", false, false},
        {0x260D, 0x1125, L"Sharkoon Skiller SGM50W", false, false}, {0x14A5, 0xC009, L"iRocks M31R", false, true},
    };
    for (auto& m : compx) {
        if (!Live() || poll::Taken(claimed, m.vid, m.pid) || (em && m.pid == 0x1074)) continue;
        auto inputs = Cols(all, m.vid, m.pid, [&](const HidInfo& c) {
            return (m.any || poll::Iface(c.path) == 1) && c.usagePage == 0xFF01 && c.usage == 0 && c.inputLength == 17;
        });
        auto feats = Cols(all, m.vid, m.pid, [&](const HidInfo& c) {
            return (m.any || poll::Iface(c.path) == 1) && c.usagePage == 0xFF02 && c.usage == 2 && c.featureLength == 17;
        });
        if (inputs.size() != 1 || feats.size() != 1) continue;
        HANDLE inn = OpenCol(*inputs[0], true);
        HANDLE feat = OpenCol(*feats[0], false);
        if (Bad(inn) || Bad(feat)) { poll::Close(inn); poll::Close(feat); continue; }
        std::vector<uint8_t> req(17);
        req[0] = 0x08; req[1] = 0x04; req[16] = 0x49;
        if (SetFeat(feat, *feats[0], req)) {
            int64_t end = NowMs() + 1000;
            for (int i = 0; i < 32 && NowMs() < end; i++) {
                int left = (int)(end - NowMs());
                std::vector<uint8_t> r;
                if (left <= 0 || !ReadRep(inn, left, 17, r)) break;
                if (r.size() != 17 || r[0] != 0x09 || r[1] != 0x04 || r[2] != 0 || r[6] > 100) continue;
                Hit(found, claimed, m.vid, m.pid, L"dareu:" + Hex(m.vid) + L":" + Hex(m.pid), m.name, L"mouse", r[6], r[7] != 0, m.cable ? L"USB" : L"2.4 GHz");
                em = m.vid == 0x260D && m.pid != 0x1125;
                break;
            }
        }
        poll::Close(inn);
        poll::Close(feat);
    }
}

void Zenith(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const struct { uint16_t pid; const wchar_t* via; } ends[] = {{0x1114, L"2.4 GHz"}, {0x1143, L"USB"}};
    for (auto end : ends) {
        if (!Live() || poll::Taken(claimed, 0x260D, end.pid)) continue;
        auto cols = Cols(all, 0x260D, end.pid, [](const HidInfo& c) {
            return poll::Iface(c.path) == 1 && c.usagePage == 0xFF02 && c.usage == 2 && c.inputLength == 17 && c.outputLength == 17;
        });
        if (cols.size() != 1) continue;
        Hid dev(OpenCol(*cols[0], true));
        if (dev.bad()) continue;
        std::vector<uint8_t> r;
        if (!CompxOut(dev.h, 17, r)) continue;
        Hit(found, claimed, 0x260D, end.pid, L"zenith:260D:" + Hex(end.pid), L"Zenith Pro", L"mouse", r[6], r[7] != 0, end.via);
    }
}

bool AresonPower(HANDLE cmd, const HidInfo& f, HANDLE reply, bool flexible, int& percent, bool& charging) {
    percent = -1; charging = false;
    std::vector<uint8_t> req(17);
    req[0] = 0x08; req[1] = 0x04; req[16] = CompxTail(req);
    for (int attempt = 0; attempt < 2; attempt++) {
        if (attempt > 0) Sleep(200);
        if (!SetFeat(cmd, f, req)) return false;
        std::vector<uint8_t> r;
        if (!ReadRep(reply, 1800, 17, r) || r.size() < 17) continue;
        if (Sum55(r, 17) && r[0] == 0x09 && r[1] == 0x04 && r[2] == 0 && r[6] <= 10) {
            percent = Clamp(r[6] * 10, 0, 100);
            charging = r[7] != 0;
            return true;
        }
        if (!flexible) continue;
        int got = -1;
        bool chg = false;
        auto take = [&](int level, int charge) {
            if ((int)r.size() <= charge) return false;
            int p = r[level], c = r[charge];
            if (p < 1 || p > 100 || c > 1) return false;
            got = p; chg = c != 0; return true;
        };
        if ((r[0] == 0x04 && (take(5, 6) || take(4, 5))) || (r.size() > 1 && r[1] == 0x04 && take(6, 7))) {
            percent = got;
            charging = chg;
            return true;
        }
    }
    return false;
}

void Areson(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    for (uint16_t pid : PidsWhere(all, 0x25A7, [](uint16_t p) { return p == 0xFA07 || p == 0xFA08 || p == 0xFA99 || p == 0xFA4A; })) {
        if (!Live() || poll::Taken(claimed, 0x25A7, pid)) continue;
        bool next = false;
        for (auto* feat : Cols(all, 0x25A7, pid, [](const HidInfo& c) {
            return poll::Iface(c.path) == 1 && c.usagePage == 0xFF02 && c.usage == 2 && c.featureLength >= 17;
        })) {
            if (next) break;
            for (auto* inn : Cols(all, 0x25A7, pid, [](const HidInfo& c) {
                return poll::Iface(c.path) == 1 && c.usagePage == 0xFF01 && c.usage == 0 && c.inputLength >= 17;
            })) {
                HANDLE cmd = OpenCol(*feat, false);
                HANDLE rx = OpenCol(*inn, true);
                if (Bad(cmd) || Bad(rx)) { poll::Close(cmd); poll::Close(rx); continue; }
                int pct = -1; bool chg = false;
                bool hit = AresonPower(cmd, *feat, rx, pid == 0xFA99, pct, chg);
                if (hit) Hit(found, claimed, 0x25A7, pid, L"areson:25A7:" + Hex(pid), pid == 0xFA99 ? L"Xtrfy M4 RGB Wireless" : L"Redragon wireless mouse", L"mouse", pct, chg, L"2.4 GHz");
                poll::Close(cmd);
                poll::Close(rx);
                if (hit) { next = true; break; }
            }
        }
    }
}

void Msi(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Model { uint16_t pid; bool cable; bool passive; uint16_t page; uint16_t usage; const wchar_t* name; };
    const Model models[] = {
        {0x9E22, false, false, 0xFF0D, 0x00B0, L"MSI VERSA 300 ELITE WIRELESS"},
        {0x0D3C, false, false, 0xFF00, 0x0001, L"MSI Clutch GM31 Lightweight Wireless"},
        {0x0D3B, true, false, 0xFF00, 0x0001, L"MSI Clutch GM31 Lightweight Wireless"},
        {0x0D4C, false, true, 0xFF10, 0x0006, L"MSI Clutch GM41 Lightweight Wireless"},
        {0x0D4B, true, true, 0xFF10, 0x0006, L"MSI Clutch GM41 Lightweight Wireless"},
    };
    for (auto& m : models) {
        if (!Live() || poll::Taken(claimed, 0x0DB0, m.pid)) continue;
        for (auto* col : Cols(all, 0x0DB0, m.pid, [&](const HidInfo& c) {
            return poll::Iface(c.path) == 1 && c.usagePage == m.page && c.usage == m.usage && (m.passive ? c.inputLength >= 7 : c.outputLength >= 65 && c.inputLength >= 65);
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            int pct = -1; bool chg = false;
            bool giveUp = false;
            if (!m.passive) {
                std::vector<uint8_t> r;
                if (!Ask(dev.h, {0x00, 0x0F, 0x20}, col->outputLength, 1000, [](const std::vector<uint8_t>& b) {
                    return b.size() >= 15 && b[0] == 0x0F && b[1] == 0x20 && (b[14] & 0x7F) <= 100;
                }, r)) { giveUp = true; }
                else { pct = r[14] & 0x7F; chg = (r[14] & 0x80) != 0; }
            } else {
                int64_t end = NowMs() + 2000;
                bool got = false;
                while (NowMs() < end) {
                    int left = (int)(end - NowMs());
                    std::vector<uint8_t> r;
                    if (left <= 0 || !ReadRep(dev.h, left, col->inputLength, r)) break;
                    if (r.size() < 7 || r[0] != 0xA0 || r[2] != 0x07) continue;
                    pct = Clamp((r[1] * 51 + 1760 + 50) / 100, 0, 100);
                    got = true;
                    break;
                }
                if (!got) giveUp = true;
            }
            if (giveUp) break;
            if (pct == 0 && !chg) { poll::Claim(claimed, 0x0DB0, m.pid); break; }
            Hit(found, claimed, 0x0DB0, m.pid, L"msi:" + Hex(m.pid), m.name, L"mouse", pct, chg, m.cable ? L"USB" : L"2.4 GHz");
            break;
        }
    }
}

int MchoseStatus(const std::vector<uint8_t>& r, uint8_t report, uint16_t vid, uint16_t pid, int& level, int& charging, int& flags) {
    level = charging = flags = 0;
    if (r.size() < 13 || r[0] != report || r[1] != (0x06 ^ 0xFF)) return -1;
    uint8_t p[11];
    bool zero = true;
    for (int i = 0; i < 11; i++) { p[i] = (uint8_t)(r[2 + i] ^ 0xFF); if (p[i] != 0) zero = false; }
    if (zero) return 0;
    uint16_t paired = (uint16_t)(p[0] | (p[1] << 8));
    uint16_t model = (uint16_t)(p[2] | (p[3] << 8));
    if (vid == 0x0BDA && pid == 0x4762) {
        if ((paired != 0x0001 && paired != 0x0BDA) || model != 0x4762 || p[9] > 100) return -1;
        if (p[9] == 0) return 0;
    } else {
        bool l7 = vid == 0x5253 && pid == 0x1020 && paired == 0x3837 && model == 0x4016;
        if (paired != vid && !(vid == 0x3837 && paired == 0x41E4) && !l7) return -1;
    }
    level = p[9]; charging = p[10]; flags = p[8];
    return level <= 100 ? 1 : -1;
}

void MchoseProduct(std::vector<Device>& found, ClaimSet& claimed, const HidInfo& col) {
    Hid dev(OpenCol(col, false));
    if (dev.bad()) return;
    int state = -1, level = 0, charging = 0, flags = 0;
    uint8_t reports[2];
    int nrep = 1;
    reports[0] = 0x11;
    if (col.vid != 0x0BDA) { reports[0] = 0x12; reports[1] = 0x11; nrep = 2; }
    for (int ri = 0; ri < nrep; ri++) {
        uint8_t report = reports[ri];
        int nlen = col.featureLength > 65 ? (int)col.featureLength : 65;
        std::vector<uint8_t> req((size_t)nlen, 0xFF);
        req[0] = report; req[1] = 0x06 ^ 0xFF;
        for (int attempt = 0; attempt < 5 && state != 1; attempt++) {
            if (attempt > 0) Sleep(100);
            if (!SetFeat(dev.h, col, req)) break;
            Sleep(120);
            std::vector<uint8_t> r;
            if (!poll::GetFeature(dev.h, report, col.featureLength, r)) continue;
            int lv = 0, ch = 0, fl = 0;
            int st = MchoseStatus(r, report, col.vid, col.pid, lv, ch, fl);
            if (st > state) { state = st; level = lv; charging = ch; flags = fl; }
        }
        if (state >= 0) break;
    }
    if (state < 0) return;
    std::wstring name = col.product.empty() ? L"MCHOSE mouse" : col.product;
    if (state != 1) { poll::Claim(claimed, col.vid, col.pid); return; }
    Hit(found, claimed, col.vid, col.pid, L"mchose:" + Hex(col.pid), name, L"mouse", Clamp(level, 0, 100), charging != 0, flags == 0 && charging != 0 ? L"USB" : L"2.4 GHz");
}

void Mchose(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    for (uint16_t pid : PidsOf(all, 0x5253)) {
        if (!Live() || poll::Taken(claimed, 0x5253, pid)) continue;
        for (auto* col : Cols(all, 0x5253, pid, [](const HidInfo& c) { return c.usagePage == 0xFF01 && c.usage == 1 && c.featureLength >= 65; })) {
            MchoseProduct(found, claimed, *col); break;
        }
    }
    const uint16_t pids[] = {0x100C, 0x100B, 0x100A, 0x1001, 0x1012};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x3837, pid)) continue;
        for (auto* col : Cols(all, 0x3837, pid, [](const HidInfo& c) { return c.usagePage == 0xFF01 && c.usage == 1 && c.featureLength >= 65; })) {
            MchoseProduct(found, claimed, *col); break;
        }
    }
    if (poll::Taken(claimed, 0x0BDA, 0x4762)) return;
    const HidInfo* a5 = nullptr;
    for (auto& c : all) if (c.vid == 0x0BDA && c.pid == 0x4762) { a5 = &c; break; }
    if (!a5) return;
    std::wstring n = Trim(a5->product);
    for (auto& c : n) c = AsciiLower(c);
    if (n == L"a5 ultra" || n == L"mchose a5 ultra") {
        for (auto* col : Cols(all, 0x0BDA, 0x4762, [](const HidInfo& c) { return c.usagePage == 0xFF01 && c.usage == 1 && c.featureLength >= 65; })) {
            MchoseProduct(found, claimed, *col); break;
        }
    }
}

bool A5Parse(const std::vector<uint8_t>& r, int& level, bool& charging) {
    level = 0; charging = false;
    if (r.size() < 9 || (r[0] != 0xA1 && r[1] != 0xA1)) return false;
    int at = r[1] == 0xA1 ? 1 : 0;
    if (at + 7 >= (int)r.size() || r[at + 4] != 0 || r[at + 5] != 0x83) return false;
    if (r[at + 7] == 0xFF) return false;
    level = r[at + 7] > 100 ? 100 : r[at + 7];
    charging = r[at + 6] != 0;
    return true;
}

std::vector<uint16_t> g_a5Answered;

void MchoseA5(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Model { uint16_t pid; const wchar_t* name; bool cable; };
    const Model models[] = {
        {0xF013, L"MCHOSE A5 Pro / Pro Max", false}, {0xF015, L"MCHOSE A5 Pro / Pro Max", false},
        {0xF017, L"MCHOSE A5 Pro", true}, {0xF018, L"MCHOSE A5 Pro Max", false}, {0xF019, L"MCHOSE A5 Pro Max", true},
    };
    for (auto& m : models) {
        if (!Live() || poll::Taken(claimed, 0x2023, m.pid)) continue;
        int state = -1, level = 0; bool charging = false;
        auto cols = Cols(all, 0x2023, m.pid, [](const HidInfo& c) { return c.usagePage == 0xFFFF && c.featureLength >= 65; });
        PreferIface(cols, 2);
        for (auto* col : cols) {
            Hid dev(OpenCol(*col, false));
            if (dev.bad()) continue;
            std::vector<uint8_t> req(col->featureLength);
            req[3] = 2; req[4] = 2; req[6] = 0x83;
            if (!SetFeat(dev.h, *col, req)) continue;
            Sleep(34);
            for (int attempt = 0; attempt < 8; attempt++) {
                if (attempt == 3) { if (!SetFeat(dev.h, *col, req)) break; Sleep(34); }
                std::vector<uint8_t> r;
                if (poll::GetFeature(dev.h, 0, col->featureLength, r) && A5Parse(r, level, charging)) { state = 1; break; }
                Sleep(30);
            }
            if (state < 0) state = 0;
            if (state == 1) break;
        }
        if (state < 0) continue;
        if (state == 1) g_a5Answered.push_back(m.pid);
        else {
            bool seen = false;
            for (auto p : g_a5Answered) if (p == m.pid) seen = true;
            if (m.cable || !seen) continue;
            poll::Claim(claimed, 0x2023, m.pid);
            continue;
        }
        Hit(found, claimed, 0x2023, m.pid, L"mchose-a5:" + Hex(m.pid), m.name, L"mouse", level, charging, m.cable ? L"USB" : L"2.4 GHz");
    }
}

int ModernInfo(const std::vector<uint8_t>& r, bool keyboard, int& percent, bool& charging) {
    percent = -1; charging = false;
    if (r.size() < 10 || r[0] != 0x4D || (uint16_t)(r[4] | (r[5] << 8)) != 0x0900) return -1;
    int len = r[3];
    if (8 + len >= (int)r.size()) return -1;
    if (len < 14) return keyboard ? (len == 1 && r[8] == 0xFF ? 0 : -1) : 0;
    uint8_t x = 0;
    for (int i = 2; i <= 7 + len && i < (int)r.size(); i++) x ^= r[i];
    if (r[8 + len] != x) return -1;
    if ((uint16_t)(r[8] | (r[9] << 8)) != 0x3837) return -1;
    if (keyboard && (len < 20 || r[10] != 0x23 || r[11] != 0x20)) return -1;
    if (r[18] == 0) return 0;
    if (r[20] > 100) return -1;
    percent = r[20];
    charging = r[19] == 1;
    return 1;
}

Table<int64_t> g_modernKb;

void MchoseModern(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Target { uint16_t pid; const wchar_t* via; bool keyboard; };
    const Target targets[] = {
        {0x1014, L"2.4 GHz", false}, {0x1018, L"2.4 GHz", false}, {0x1016, L"2.4 GHz", false},
        {0x102C, L"2.4 GHz", false}, {0x102D, L"2.4 GHz", false}, {0x4028, L"USB", false},
        {0x1015, L"2.4 GHz", true},
    };
    for (auto& t : targets) {
        if (!Live() || poll::Taken(claimed, 0x3837, t.pid)) continue;
        std::wstring cacheKey = L"3837:" + Hex(t.pid);
        if (t.keyboard) {
            if (int64_t* next = g_modernKb.find(cacheKey))
                if (NowMs() < *next) continue;
        }
        for (auto* col : Cols(all, 0x3837, t.pid, [&](const HidInfo& c) {
            return t.keyboard
                ? c.usagePage == 0xFF80 && c.usage == 1 && c.outputLength == 64 && c.inputLength == 64
                : (c.usagePage == 0xFF01 || c.usagePage == 0xFF0B) && c.outputLength >= 64 && c.inputLength >= 21;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            int state = -1, percent = -1; bool charging = false;
            int64_t limit = NowMs() + 1000;
            for (int attempt = 0; attempt < 3 && state < 0; attempt++) {
                if (attempt > 0) { if (limit - NowMs() <= 150) break; Sleep(150); }
                int nlen = col->outputLength > 9 ? (int)col->outputLength : 9;
                std::vector<uint8_t> req((size_t)nlen);
                req[0] = 0x4D; req[1] = 1; req[2] = 1; req[4] = 0x00; req[5] = 0x09;
                uint8_t x = 0; for (int i = 2; i <= 7; i++) x ^= req[i];
                req[8] = x;
                if (!WriteOut(dev.h, req, col->outputLength)) continue;
                int64_t now = NowMs();
                int64_t slice = limit < now + 250 ? limit : now + 250;
                while (NowMs() < slice) {
                    int left = (int)(slice - NowMs());
                    std::vector<uint8_t> r;
                    if (left <= 0 || !ReadRep(dev.h, left, col->inputLength, r)) break;
                    state = ModernInfo(r, t.keyboard, percent, charging);
                    if (state >= 0) break;
                }
            }
            if (state < 0 && !t.keyboard) continue;
            std::wstring name = TrimProduct(col->product);
            if (name.empty()) name = t.keyboard ? L"MCHOSE K87 V3" : L"MCHOSE mouse";
            if (state == 1) Hit(found, claimed, 0x3837, t.pid, L"mchose:3837:" + Hex(t.pid), name, t.keyboard ? L"keyboard" : L"mouse", percent, charging, t.via);
            else poll::Claim(claimed, 0x3837, t.pid);
            if (t.keyboard) g_modernKb.set(cacheKey, NowMs() + 3 * 60 * 1000);
            break;
        }
    }
}

struct KbCache { int64_t next = 0; int pct = -1; bool chg = false; };
NumTable<uint16_t, KbCache> g_mchoseKb;

void MchoseKeyboard(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Target { uint16_t pid; const wchar_t* fallback; };
    const Target targets[] = {{0x3033, L"MCHOSE keyboard"}, {0x300D, L"MCHOSE Mix 87-III"}};
    for (auto& t : targets) {
        if (!Live() || poll::Taken(claimed, 0x3837, t.pid)) continue;
        auto cols = Cols(all, 0x3837, t.pid, [](const HidInfo& c) {
            return c.inputLength == 65 && c.outputLength == 65 && ((c.usagePage == 1 && c.usage == 0) || (c.usagePage == 0xFF31 && c.usage == 0x0074));
        });
        if (cols.empty()) { g_mchoseKb.erase(t.pid); continue; }
        KbCache cache;
        if (KbCache* cur = g_mchoseKb.find(t.pid)) cache = *cur;
        int percent = -1; bool charging = false;
        bool ask = cache.next == 0 || NowMs() - cache.next >= 10 * 60 * 1000;
        if (ask) {
            cache.next = NowMs();
            for (auto* col : cols) {
                Hid dev(OpenCol(*col, true));
                if (dev.bad()) continue;
                for (int attempt = 0; attempt < 2 && percent < 0; attempt++) {
                    if (attempt > 0) Sleep(150);
                    std::vector<uint8_t> body;
                    Ask(dev.h, {0x00, 0x55, 0x05, 0x00, 56, 56, 0x00, 0x00, 0x00}, col->outputLength, 500, [&](const std::vector<uint8_t>& b) {
                        if (b.size() < 41 || b[0] != 0xAA || b[1] != 0x05 || b[5] != 0 || b[6] != 0) return false;
                        int size = b[4];
                        if (size < 33 || 8 + size > (int)b.size()) return false;
                        int sum = b[4] + b[5] + b[6] + b[7];
                        for (int i = 0; i < size; i++) sum += b[8 + i];
                        if ((sum & 0xFF) != b[3]) return false;
                        percent = b[8 + 32] & 0x7F;
                        charging = (b[8 + 32] & 0x80) != 0;
                        return percent <= 100;
                    }, body);
                }
                if (percent >= 0) break;
            }
        } else { percent = cache.pct; charging = cache.chg; }
        if (percent >= 0) { cache.pct = percent; cache.chg = charging; }
        g_mchoseKb.set(t.pid, cache);
        if (cache.pct < 0) continue;
        std::wstring name = TrimProduct(cols[0]->product);
        if (name.empty()) name = t.fallback;
        Hit(found, claimed, 0x3837, t.pid, L"mchose:3837:" + Hex(t.pid), name, L"keyboard", cache.pct, charging, L"2.4 GHz");
    }
}

bool Frame5565(const std::vector<uint8_t>& r, int& percent, bool& charging, bool& full, bool& off) {
    percent = 0; charging = full = off = false;
    if (r.size() < 2 || r[0] != 0x55) return false;
    if (r[1] == 0x0A) { off = true; return true; }
    if (r[1] != 0x65 || r.size() < 4) return false;
    if (r[3] == 0x1A) { off = true; return true; }
    if (r[3] == 4) { full = true; percent = r[2] > 0 && r[2] <= 100 ? r[2] : 100; return true; }
    if ((r[3] == 2 || r[3] == 3) && r[2] <= 100) { percent = r[2]; charging = r[3] == 3; return true; }
    return false;
}

void MchoseV9Turbo(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const uint16_t pids[] = {0x600A, 0x6009, 0x600D};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x3837, pid)) continue;
        for (auto* col : Cols(all, 0x3837, pid, [](const HidInfo& c) {
            return c.usage == 1 && (c.usagePage == 0xFF90 || c.usagePage == 0xFF82) && c.outputLength >= 64 && c.inputLength >= 64;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            std::vector<uint8_t> r;
            if (!Ask(dev.h, {0x55, 0x65, 0x01}, col->outputLength, 1000, [](const std::vector<uint8_t>& b) {
                int p; bool c, f, o; return Frame5565(b, p, c, f, o);
            }, r)) continue;
            int pct; bool chg, full, off;
            if (!Frame5565(r, pct, chg, full, off)) continue;
            if (off) { poll::Claim(claimed, 0x3837, pid); break; }
            std::wstring name = col->product.empty() ? (pid == 0x600A ? L"MCHOSE V9 Turbo+" : L"MCHOSE V9 Turbo") : col->product;
            Hit(found, claimed, 0x3837, pid, L"mchose:" + Hex(pid), name, L"headset", pct, chg, L"2.4 GHz", full);
            break;
        }
    }
}

bool McBattery(const std::vector<uint8_t>& r, int& percent, bool& charging, bool& off) {
    percent = 0; charging = off = false;
    if (r.size() < 9 || r[0] != 0x55 || r[1] != 0xAA || r[2] != 0x01 || r[5] != 0) return false;
    bool reply = r[6] == 0x01 && r[7] == 0x0B;
    bool notify = r[6] == 0x04 && r[7] == 0x22;
    if (!reply && !notify) return false;
    int len = r[4];
    if (len < 3 || 7 + len >= (int)r.size()) return false;
    if (r[3] == 1) {
        uint8_t check = (uint8_t)(r[3] ^ r[4] ^ r[5] ^ r[6]);
        for (int i = 0; i < len; i++) check ^= r[7 + i];
        if (r[7 + len] != check) return false;
    }
    if (r[8] == 0) { off = true; return true; }
    percent = r[9] & 0x7F;
    charging = (r[9] & 0x80) != 0;
    return percent <= 100;
}

void MchoseHeadset(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x3837, 0x6011)) return;
    for (auto* col : Cols(all, 0x3837, 0x6011, [](const HidInfo& c) {
        return c.usagePage == 0xFF07 && c.usage == 0x0222 && c.outputLength >= 64 && c.inputLength >= 64;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        std::vector<uint8_t> r;
        if (!Ask(dev.h, {0x55, 0xAA, 0x01, 0x00, 0x01, 0x00, 0x01, 0x0B, 0x00}, col->outputLength, 1000, [](const std::vector<uint8_t>& b) {
            int p; bool c, o; return McBattery(b, p, c, o);
        }, r)) continue;
        int pct; bool chg, off;
        if (!McBattery(r, pct, chg, off)) continue;
        if (off) { poll::Claim(claimed, 0x3837, 0x6011); return; }
        Hit(found, claimed, 0x3837, 0x6011, L"mchose:v9pro2", col->product.empty() ? L"MCHOSE V9 Pro 2" : col->product, L"headset", pct, chg, L"2.4 GHz");
        return;
    }
}

void VgnZhou(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x372E, 0x10BB)) return;
    for (auto* col : Cols(all, 0x372E, 0x10BB, [](const HidInfo& c) {
        return c.usagePage == 0x000C && c.usage == 1 && c.outputLength >= 63 && c.inputLength >= 3;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        if (!WriteOut(dev.h, {0x55, 0x65, 0x01}, col->outputLength)) continue;
        int pct = -1;
        int64_t end = NowMs() + 800;
        while (NowMs() < end && pct < 0) {
            int left = (int)(end - NowMs());
            std::vector<uint8_t> r;
            int wait = left < 500 ? left : 500;
            if (left <= 0 || !ReadRep(dev.h, wait, col->inputLength, r)) break;
            if (r.size() >= 3 && r[0] == 0x55 && r[1] == 0x65 && r[2] <= 100) pct = r[2];
            else if (r.size() >= 2 && r[0] == 0x65 && r[1] <= 100) pct = r[1];
        }
        if (pct < 0) continue;
        Hit(found, claimed, 0x372E, 0x10BB, L"vgn:zhou", col->product.empty() ? L"VGN OMNISOUND (ZHOUTING)" : col->product, L"headset", pct, false, L"2.4 GHz");
        return;
    }
}

void VgnTurbo(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Model { uint16_t pid; const wchar_t* name; };
    const Model mice[] = {
        {0x1A20, L"VGN Dragonfly 3 Turbo"}, {0x1A21, L"VGN Dragonfly 3 Turbo+"},
        {0x1A22, L"VGN Dragonfly F1 V5 Turbo"}, {0x1A23, L"VGN Dragonfly F1 V5 Turbo+"},
        {0x1A35, L"VGN Dragonfly 3 MINI Turbo"}, {0x1A36, L"VGN Dragonfly 3 MINI Turbo+"},
        {0x1A3B, L"VGN Dragonfly F1 V5 Air Turbo"}, {0x1A3C, L"VGN Dragonfly F1 V5 Air Turbo+"},
        {0x1A3E, L"VGN Dragonfly 3 RT+"},
    };
    for (auto& m : mice) {
        if (!Live() || poll::Taken(claimed, 0x391D, m.pid)) continue;
        auto cols = Cols(all, 0x391D, m.pid, [](const HidInfo& c) {
            return c.usagePage == 0xFFC1 && c.usage == 1 && c.inputLength == 64 && c.outputLength == 64;
        });
        if (cols.empty()) continue;
        Hid dev(OpenCol(*cols[0], true));
        if (dev.bad()) continue;
        std::vector<uint8_t> r;
        if (!Ask(dev.h, {0xB3, 0x06}, 64, 600, [](const std::vector<uint8_t>& b) {
            return b.size() >= 21 && b[0] == 0xB4 && b[1] == 0x06 && (b[20] & 0x7F) >= 1 && (b[20] & 0x7F) <= 100;
        }, r)) { poll::Claim(claimed, 0x391D, m.pid); continue; }
        Hit(found, claimed, 0x391D, m.pid, L"vgn:" + Hex(m.pid), m.name, L"mouse", r[20] & 0x7F, false, L"2.4 GHz");
    }
}

enum class VgF { Da, King, Kc2, LdMs, Yong, Tjx, Wei, Bei, Rong };

const wchar_t* VgName(VgF f) {
    switch (f) {
    case VgF::Da: return L"Da";
    case VgF::King: return L"King";
    case VgF::Kc2: return L"Kc2";
    case VgF::LdMs: return L"LdMs";
    case VgF::Yong: return L"Yong";
    case VgF::Tjx: return L"Tjx";
    case VgF::Wei: return L"Wei";
    case VgF::Bei: return L"Bei";
    case VgF::Rong: return L"Rong";
    }
    return L"";
}

struct VgnDev { uint16_t v, p; VgF f; bool feat; uint16_t page, use; uint8_t id; bool rx; };
const VgnDev kVgn[] = {
    {0x258A,0x010C,VgF::Bei,true,0xFF00,1,6,false},{0x258A,0x024E,VgF::Bei,true,0xFF00,1,9,false},{0x258A,0x024F,VgF::Bei,false,0xFF02,2,19,true},
    {0x258A,0x026A,VgF::Bei,true,0xFF00,1,9,false},{0x258A,0x027B,VgF::Bei,false,0xFF02,2,19,true},{0x258A,0x027E,VgF::Bei,true,0xFF00,1,9,false},{0x258A,0x027F,VgF::Bei,false,0xFF02,2,19,true},
    {0x3151,0x502D,VgF::Rong,true,0xFFFF,2,0,false},{0x3151,0x502F,VgF::Rong,true,0xFFFF,2,0,false},{0x3151,0x5054,VgF::Rong,true,0xFFFF,2,0,false},{0x3151,0x5055,VgF::Rong,true,0xFFFF,2,0,true},
    {0x3554,0xF502,VgF::Da,false,0xFF02,2,8,false},{0x3554,0xF503,VgF::Da,false,0xFF02,2,8,true},{0x3554,0xF50A,VgF::Da,false,0xFF02,2,8,false},{0x3554,0xF50B,VgF::Da,false,0xFF02,2,8,true},
    {0x3554,0xF511,VgF::Da,false,0xFF02,2,8,false},{0x3554,0xFB3D,VgF::Da,false,0xFF02,2,8,false},{0x3554,0xFB3E,VgF::Da,false,0xFF02,2,8,true},{0x3554,0xFB49,VgF::Da,false,0xFF02,2,8,true},
    {0x3554,0xFB4A,VgF::Da,false,0xFF02,2,8,true},{0x3554,0xFB4B,VgF::Da,false,0xFF02,2,8,true},{0x3554,0xFB50,VgF::Da,false,0xFF02,2,8,true},{0x3554,0xFB51,VgF::Da,false,0xFF02,2,8,false},
    {0x3554,0xFB52,VgF::Da,false,0xFF02,2,8,true},{0x3554,0xFB53,VgF::Da,false,0xFF02,2,8,false},{0x3554,0xFB54,VgF::Da,false,0xFF02,2,8,true},{0x3554,0xFB55,VgF::Da,false,0xFF02,2,8,false},
    {0x3554,0xFB56,VgF::Da,false,0xFF02,2,8,true},{0x3554,0xFB57,VgF::Da,false,0xFF02,2,8,false},{0x3554,0xFB58,VgF::Da,false,0xFF02,2,8,true},{0x3554,0xFB59,VgF::Da,false,0xFF02,2,8,false},
    {0x372E,0x10AC,VgF::King,false,0xFF10,16,32,false},{0x372E,0x10AD,VgF::King,false,0xFF10,16,32,true},
    {0x373B,0x1028,VgF::Wei,false,0xFF1C,146,4,false},{0x373B,0x1029,VgF::Wei,false,0xFF1C,146,4,true},{0x3837,0x4042,VgF::Yong,false,0xFF01,16,0,false},
    {0x391D,0x1001,VgF::Yong,false,0xFF01,16,0,false},{0x391D,0x1003,VgF::Yong,false,0xFF01,16,0,false},{0x391D,0x1005,VgF::Da,false,0xFF02,2,8,false},
    {0x391D,0x100A,VgF::Yong,false,0xFF01,16,0,false},{0x391D,0x100B,VgF::Yong,false,0xFF01,16,0,false},{0x391D,0x1017,VgF::Yong,false,0xFF01,16,0,false},{0x391D,0x1019,VgF::Yong,false,0xFF01,16,0,false},
    {0x391D,0x101B,VgF::LdMs,false,0xFFA0,2,160,false},{0x391D,0x101D,VgF::Da,false,0xFF02,2,8,false},
    {0x391D,0x1023,VgF::Kc2,false,0xFFC1,1,0,false},{0x391D,0x1024,VgF::Kc2,false,0xFFC1,1,0,false},{0x391D,0x1025,VgF::Kc2,false,0xFFC1,1,0,false},{0x391D,0x1026,VgF::Kc2,false,0xFFC1,1,0,false},
    {0x391D,0x102D,VgF::Da,false,0xFF02,2,8,true},{0x391D,0x102E,VgF::LdMs,false,0xFFA0,2,160,false},{0x391D,0x1032,VgF::Da,false,0xFF02,2,8,false},{0x391D,0x1034,VgF::Da,false,0xFF02,2,8,false},
    {0x391D,0x1035,VgF::Da,false,0xFF02,2,8,false},{0x391D,0x1036,VgF::Da,false,0xFF02,2,8,false},{0x391D,0x1037,VgF::LdMs,false,0xFFA0,2,160,false},{0x391D,0x1038,VgF::Da,false,0xFF02,2,8,false},
    {0x391D,0x1039,VgF::Da,false,0xFF02,2,8,true},{0x391D,0x103C,VgF::Kc2,false,0xFFC1,1,0,false},{0x391D,0x103D,VgF::Kc2,false,0xFFC1,1,0,false},{0x391D,0x1042,VgF::Kc2,false,0xFFC1,1,0,false},
    {0x391D,0x1043,VgF::Kc2,false,0xFFC1,1,0,false},{0x391D,0x1045,VgF::Kc2,false,0xFFC1,1,0,false},
    {0x391D,0x1A01,VgF::Yong,false,0xFF01,16,0,true},{0x391D,0x1A03,VgF::Yong,false,0xFF01,16,0,true},{0x391D,0x1A05,VgF::Da,false,0xFF02,2,8,true},
    {0x391D,0x1A09,VgF::Yong,false,0xFF01,16,0,true},{0x391D,0x1A0A,VgF::Yong,false,0xFF01,16,0,true},{0x391D,0x1A14,VgF::Yong,false,0xFF01,16,0,true},{0x391D,0x1A16,VgF::Yong,false,0xFF01,16,0,true},
    {0x391D,0x1A18,VgF::LdMs,false,0xFFA0,2,160,true},{0x391D,0x1A1A,VgF::Da,false,0xFF02,2,8,true},
    {0x391D,0x1A20,VgF::Kc2,false,0xFFC1,1,0,true},{0x391D,0x1A21,VgF::Kc2,false,0xFFC1,1,0,true},{0x391D,0x1A22,VgF::Kc2,false,0xFFC1,1,0,true},{0x391D,0x1A23,VgF::Kc2,false,0xFFC1,1,0,true},
    {0x391D,0x1A29,VgF::LdMs,false,0xFFA0,2,160,true},{0x391D,0x1A2A,VgF::LdMs,false,0xFFA0,2,160,true},
    {0x391D,0x1A2F,VgF::Da,false,0xFF02,2,8,true},{0x391D,0x1A30,VgF::Da,false,0xFF02,2,8,true},{0x391D,0x1A31,VgF::Da,false,0xFF02,2,8,true},{0x391D,0x1A32,VgF::Da,false,0xFF02,2,8,true},{0x391D,0x1A33,VgF::Da,false,0xFF02,2,8,false},
    {0x391D,0x1A35,VgF::Kc2,false,0xFFC1,1,0,true},{0x391D,0x1A36,VgF::Kc2,false,0xFFC1,1,0,true},{0x391D,0x1A3B,VgF::Kc2,false,0xFFC1,1,0,true},{0x391D,0x1A3C,VgF::Kc2,false,0xFFC1,1,0,true},{0x391D,0x1A3E,VgF::Kc2,false,0xFFC1,1,0,true},
    {0x391D,0x2001,VgF::Rong,true,0xFFFF,2,0,false},{0x391D,0x2003,VgF::Bei,true,0xFF00,1,9,false},{0x391D,0x2004,VgF::Bei,true,0xFF00,1,9,false},{0x391D,0x2005,VgF::Bei,true,0xFF00,1,9,false},{0x391D,0x2006,VgF::Bei,true,0xFF00,1,9,false},
    {0x391D,0x200D,VgF::Rong,true,0xFFFF,2,0,false},{0x391D,0x200F,VgF::Rong,true,0xFFFF,2,0,false},{0x391D,0x2016,VgF::Rong,true,0xFFFF,2,0,false},
    {0x391D,0x2A01,VgF::Bei,false,0xFF02,2,19,true},{0x391D,0x2A02,VgF::Bei,false,0xFF02,2,19,true},{0x391D,0x2A05,VgF::Rong,true,0xFFFF,2,0,true},{0x391D,0x2A07,VgF::Rong,true,0xFFFF,2,0,true},
    {0x9981,0x6002,VgF::King,false,0xFF10,16,32,false},{0x9981,0x7002,VgF::King,false,0xFF10,16,32,true},
    {0xA8A4,0x2355,VgF::Tjx,false,0xFF01,16,240,false},{0xA8A5,0x2255,VgF::Tjx,false,0xFF01,16,240,true},
};

uint8_t WireId(VgF f, uint8_t id) { return f == VgF::Kc2 ? (uint8_t)179 : id; }
int SkipId(const std::vector<uint8_t>& r, uint8_t id) { return r.size() > 1 && id != 0 && r[0] == id ? 1 : 0; }

bool VgLevel(const std::vector<uint8_t>& d, int at, int need, int& level, bool& charging, int chargeAt = -1) {
    level = 0; charging = false;
    if (at + need > (int)d.size()) return false;
    level = d[at];
    if (level > 100) return false;
    if (chargeAt >= 0 && chargeAt < (int)d.size()) charging = d[chargeAt] == 1;
    return true;
}

bool DecodeVgn(VgF f, bool feature, const std::vector<uint8_t>& raw, uint8_t id, int& percent, bool& charging) {
    percent = -1; charging = false;
    std::vector<uint8_t> r = raw;
    if (f == VgF::Rong && raw.size() > 1 && raw[0] == 0) r.assign(raw.begin() + 1, raw.end());
    int off = f == VgF::Rong ? 0 : SkipId(r, WireId(f, id));
    if (f == VgF::Bei && feature) off = (!r.empty() && (r[0] == 6 || r[0] == 9)) ? 1 : 0;
    if (f == VgF::Bei && !feature) off = (!r.empty() && r[0] == 19) ? 1 : 0;
    bool ok = false;
    switch (f) {
    case VgF::Da:
        ok = off + 9 <= (int)r.size() && r[off] == 4 && VgLevel(r, off + 5, 1, percent, charging, off + 6);
        break;
    case VgF::King:
        ok = off + 17 <= (int)r.size() && r[off + 7] == 8 && VgLevel(r, off + 16, 1, percent, charging);
        if (ok) charging = (r[off + 15] & 2) == 0;
        break;
    case VgF::Kc2:
        ok = off + 20 <= (int)r.size() && r[off] == 6 && VgLevel(r, off + 19, 1, percent, charging) && ((percent = percent & 127) <= 100);
        break;
    case VgF::LdMs:
        if (off + 3 <= (int)r.size() && r[off] == 2 && r[off + 1] == 37 && VgLevel(r, off + 2, 1, percent, charging)) ok = true;
        else if (off + 3 <= (int)r.size() && r[off] == 0x50 && off + 8 <= (int)r.size() && VgLevel(r, off + 7, 1, percent, charging)) {
            charging = r[off + 1] == 0 && r[off + 2] == 0;
            ok = true;
        }
        break;
    case VgF::Yong:
        ok = off + 10 <= (int)r.size() && r[off] == 0x55 && r[off + 1] == 0x30 && VgLevel(r, off + 8, 1, percent, charging);
        if (ok) charging = r[off + 9] == 1;
        break;
    case VgF::Tjx:
        ok = off + 9 <= (int)r.size() && r[off] == 0x30 && r[off + 1] == 0x02 && r[off + 3] >= 2 && VgLevel(r, off + 7, 1, percent, charging, off + 8);
        break;
    case VgF::Wei:
        ok = off + 9 <= (int)r.size() && r[off + 2] == 26 && r[off + 3] != 0xFF && VgLevel(r, off + 7, 1, percent, charging);
        break;
    case VgF::Bei:
        if (feature) ok = off + 9 <= (int)r.size() && VgLevel(r, off + 8, 1, percent, charging);
        else ok = off + 5 <= (int)r.size() && r[off] == 0x4A && VgLevel(r, off + 4, 1, percent, charging);
        break;
    case VgF::Rong:
        if (r.size() >= 2 && r[0] == 130 && VgLevel(r, 1, 1, percent, charging)) ok = true;
        else if (!r.empty() && r[0] != 130 && VgLevel(r, 0, 1, percent, charging)) ok = true;
        break;
    }
    if (f == VgF::Kc2 && off + 20 <= (int)r.size() && r[off] == 6) {
        percent = r[off + 19] & 127;
        ok = percent <= 100;
        charging = false;
    }
    return ok && percent >= 0 && percent <= 100;
}

std::vector<uint8_t> VgnBody(VgF f, uint8_t id) {
    uint8_t wire = WireId(f, id);
    std::vector<uint8_t> b;
    if (f == VgF::Da) b.assign(16, 0);
    else if (f == VgF::King) b.assign(8, 0);
    else if (f == VgF::Kc2 || f == VgF::LdMs) b.assign(32, 0);
    else if (f == VgF::Yong || f == VgF::Rong) b.assign(f == VgF::Yong ? 64 : 64, 0);
    else if (f == VgF::Tjx) b.assign(63, 0);
    else if (f == VgF::Wei) b.assign(7, 0);
    else if (f == VgF::Bei) b.assign(id == 6 || id == 9 ? 520 : 19, 0);
    else b.assign(16, 0);
    if (f == VgF::Rong) b.assign(64, 0);
    if (f == VgF::Da) {
        b[0] = 4;
        int sum = 0; for (int i = 0; i < 15; i++) sum += b[i];
        b[15] = (uint8_t)((85 - (sum & 0xFF) - wire) & 0xFF);
    } else if (f == VgF::King) { b[0] = 0x11; b[2] = 1; b[3] = 1; b[5] = 1; b[7] = 8; }
    else if (f == VgF::Kc2) b[0] = 6;
    else if (f == VgF::LdMs) { b[0] = 2; b[1] = 37; }
    else if (f == VgF::Yong) { b[0] = 0x55; b[1] = 0x30; }
    else if (f == VgF::Tjx) { b[0] = 0x30; b[1] = 2; b[3] = 2; }
    else if (f == VgF::Wei) { b[2] = 26; b[3] = 6; }
    else if (f == VgF::Bei && b.size() == 520) { b[0] = 135; b[3] = 1; b[5] = 2; }
    else if (f == VgF::Bei) {
        b[0] = 0x4A; b[1] = 1;
        int s2 = wire; for (int i = 0; i < 18; i++) s2 += b[i];
        b[18] = (uint8_t)s2;
    } else if (f == VgF::Rong) {
        b[0] = 130;
        int s3 = 0; for (int i = 0; i < 7; i++) s3 += b[i];
        b[7] = (uint8_t)(255 - (s3 & 0xFF));
    }
    std::vector<uint8_t> w(b.size() + 1);
    w[0] = wire;
    std::copy(b.begin(), b.end(), w.begin() + 1);
    return w;
}

void VgnClient(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Seen { uint16_t vid, pid; };
    std::vector<Seen> seen;
    for (auto& c : all) {
        bool known = false;
        for (auto& d : kVgn) if (d.v == c.vid && d.p == c.pid) known = true;
        if (!known) continue;
        bool dup = false;
        for (auto& s : seen) if (s.vid == c.vid && s.pid == c.pid) dup = true;
        if (!dup) seen.push_back({c.vid, c.pid});
    }
    for (auto s : seen) {
        if (!Live() || poll::Taken(claimed, s.vid, s.pid)) continue;
        const VgnDev* e = nullptr;
        for (auto& d : kVgn) if (d.v == s.vid && d.p == s.pid) { e = &d; break; }
        if (!e) continue;
        for (auto* col : Cols(all, s.vid, s.pid, [&](const HidInfo& c) {
            return c.usagePage == e->page && c.usage == e->use && (e->feat ? c.featureLength >= 9 : c.outputLength >= 8 && c.inputLength >= 8);
        })) {
            Hid dev(OpenCol(*col, !e->feat));
            if (dev.bad()) continue;
            auto req = VgnBody(e->f, e->id);
            bool ok = false;
            int percent = -1; bool charging = false;
            if (e->feat) {
                if (SetFeat(dev.h, *col, req)) {
                    Sleep(100);
                    for (int i = 0; i < 3 && !ok; i++) {
                        std::vector<uint8_t> r;
                        if (!poll::GetFeature(dev.h, WireId(e->f, e->id), col->featureLength, r)) break;
                        ok = DecodeVgn(e->f, true, r, e->id, percent, charging);
                        if (!ok) Sleep(60);
                    }
                }
            } else if (WriteOut(dev.h, req, col->outputLength)) {
                int64_t end = NowMs() + 1000;
                while (NowMs() < end && !ok) {
                    int left = (int)(end - NowMs());
                    std::vector<uint8_t> r;
                    if (left <= 0 || !ReadRep(dev.h, left, col->inputLength, r)) break;
                    ok = DecodeVgn(e->f, false, r, e->id, percent, charging);
                }
            }
            if (!ok && e->f == VgF::Rong && e->feat) {
                int nlen = col->featureLength > 65 ? (int)col->featureLength : 65;
                std::vector<uint8_t> fetch((size_t)nlen);
                fetch[1] = 0xF7; fetch[8] = (uint8_t)(255 - 0xF7);
                if (SetFeat(dev.h, *col, fetch)) {
                    Sleep(150);
                    std::vector<uint8_t> rr;
                    if (poll::GetFeature(dev.h, 0, col->featureLength, rr) && rr.size() > 1 && rr[1] <= 100) { ok = true; percent = rr[1]; }
                }
            }
            if (!ok) continue;
            bool kb = e->f == VgF::Tjx || e->f == VgF::Wei || e->f == VgF::Bei || e->f == VgF::Rong;
            std::wstring name = col->product.empty() ? (kb ? L"VGN wireless keyboard" : L"VGN wireless mouse") : col->product;
            Hit(found, claimed, s.vid, s.pid, L"vgn:" + Hex(s.vid) + L":" + Hex(s.pid) + L":" + VgName(e->f), name, kb ? L"keyboard" : L"mouse", percent, charging, e->rx ? L"2.4 GHz" : L"USB");
            break;
        }
    }
}

const uint32_t kRong[] = {
    0x0DB0197E,0x0DB08E9A,0x145F0376,0x145F038D,0x14A5C045,0x25AA2008,0x25AA4008,0x25AA4018,0x31514011,
    0x31514014,0x31514017,0x31514021,0x31514027,0x3151402D,0x31514038,0x31515006,0x31515007,0x31515008,
    0x31515020,0x31515026,0x3151502B,0x31515031,0x31515037,0x31515038,0x3151503D,0x3151503F,0x31515040,
    0x31515042,0x31515045,0x3151504B,0x3151504E,0x31515050,0x31515052,0x31515055,0x3151505A,0x342DE3E0,
    0x342DE3E1,0x342DE3E2,0x342DE3E6,0x342DE3E7,0x342DE3E8,0x342DE3F5,0x342DE3F6,0x342DE3F7,0x342DE3FB,
    0x342DE3FC,0x342DE3FD,0x347AA302,0x347AA305,0x374AA205,0x374AA217,0x374AA220,0x374AA223,0x374AA226,
    0x374AA229,0x374AA234,0x374AA237,0x374AA251,0x374AA263,0x374AA268,0x374AA311,0x374AA314,0x374AA319,
    0x374AA322,0x374AA329,0x374AA355,0x379A1804,0x379A1807,0x38A90002,0x38EE0000,0x38EE0002,0x38EE0039,
    0x391D1A04,0x391D1A08,0x391D1A0E,0x391D1A13,0x391D1A25,0x391D1A2B,0x391D1A34,0x391D2017,0x391D2A05,
};

bool RongHas(uint32_t key) {
    for (uint32_t id : kRong) if (id == key) return true;
    return false;
}

void Rongyuan(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Pair { uint16_t vid, pid; };
    std::vector<Pair> pairs;
    for (auto& c : all) {
        bool dup = false;
        for (auto& p : pairs) if (p.vid == c.vid && p.pid == c.pid) dup = true;
        if (!dup) pairs.push_back({c.vid, c.pid});
    }
    for (auto pair : pairs) {
        uint32_t key = ((uint32_t)pair.vid << 16) | pair.pid;
        if (!RongHas(key) || !Live() || poll::Taken(claimed, pair.vid, pair.pid)) continue;
        for (auto* col : Cols(all, pair.vid, pair.pid, [](const HidInfo& c) {
            return poll::Iface(c.path) == 2 && c.usagePage == 0xFFFF && c.usage == 2 && c.featureLength >= 7;
        })) {
            Hid dev(OpenCol(*col, false));
            if (dev.bad()) continue;
            std::vector<uint8_t> r;
            bool got = false;
            for (int attempt = 0; attempt < 3 && !got; attempt++) {
                if (attempt > 0) Sleep(100);
                int nlen = col->featureLength > 7 ? (int)col->featureLength : 7;
                std::vector<uint8_t> cmd((size_t)nlen);
                cmd[1] = 0xF7;
                if (!SetFeat(dev.h, *col, cmd)) break;
                Sleep(20);
                got = poll::GetFeature(dev.h, 0, col->featureLength, r) && r.size() >= 7 && (r[2] | r[3] | r[4] | r[5] | r[6]) != 0;
            }
            if (!got) continue;
            bool any = false;
            for (int slot = 0; slot < 2; slot++) {
                bool keyboard = slot == 0;
                if (r[keyboard ? 4 : 5] != 0) continue;
                int level = r[keyboard ? 2 : 3];
                if (level < 1 || level > 100) continue;
                std::wstring name = keyboard ? L"Wireless keyboard" : L"Wireless mouse";
                if (pair.vid == 0x3151 && pair.pid == 0x402D && !keyboard) name = L"Attack Shark R3";
                else if (pair.vid == 0x3151 && pair.pid == 0x5038 && keyboard) name = L"MonsGeek keyboard";
                else if (!col->product.empty() && !ContainsI(col->product, L"Receiver")) name = col->product;
                Hit(found, claimed, pair.vid, pair.pid, L"rongyuan:" + Hex(pair.vid) + L":" + Hex(pair.pid) + (keyboard ? L":kb" : L":ms"), name, keyboard ? L"keyboard" : L"mouse", level, false, L"2.4 GHz");
                any = true;
            }
            if (!any) poll::Claim(claimed, pair.vid, pair.pid);
            else poll::Claim(claimed, pair.vid, pair.pid);
            break;
        }
    }
}

bool FantechParse(const std::vector<uint8_t>& r, int& pct, bool& charging) {
    pct = -1; charging = false;
    int got = -1;
    bool chg = false;
    auto take = [&](int level, int charge) {
        if ((int)r.size() <= charge) return false;
        int p = r[level], c = r[charge];
        if (p < 1 || p > 100 || c > 1) return false;
        got = p; chg = c != 0; return true;
    };
    bool ok = (r.size() >= 7 && r[0] == 0x04 && (take(5, 6) || take(4, 5))) || (r.size() >= 8 && r[1] == 0x04 && take(6, 7));
    if (!ok) return false;
    pct = got;
    charging = chg;
    return true;
}

void Fantech(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    for (uint16_t pid : PidsWhere(all, 0x25A7, [](uint16_t p) { return p == 0xFA7B || p == 0xFA7C || p == 0xFA7E; })) {
        if (!Live() || poll::Taken(claimed, 0x25A7, pid)) continue;
        const HidInfo* feat = nullptr;
        for (auto& c : all) if (c.vid == 0x25A7 && c.pid == pid && c.featureLength >= 17) { feat = &c; break; }
        if (!feat) continue;
        HANDLE cmd = OpenCol(*feat, false);
        if (Bad(cmd)) continue;
        struct Reader { HANDLE h; const HidInfo* c; };
        std::vector<Reader> readers;
        if (feat->inputLength >= 6) readers.push_back({cmd, feat});
        for (auto& c : all) {
            if (c.vid == 0x25A7 && c.pid == pid && c.inputLength >= 6 && c.path != feat->path) {
                HANDLE h = OpenCol(c, true);
                if (!Bad(h)) readers.push_back({h, &c});
            }
        }
        std::vector<uint8_t> req(17);
        req[0] = 0x08; req[1] = 0x04; req[16] = CompxTail(req);
        bool hit = false;
        if (SetFeat(cmd, *feat, req)) {
            int pct = -1; bool charging = false;
            int64_t end = NowMs() + 500;
            while (NowMs() < end && pct < 0) {
                for (auto& rd : readers) {
                    int left = (int)(end - NowMs());
                    int report = rd.c->inputLength > 17 ? rd.c->inputLength : 17;
                    std::vector<uint8_t> r;
                    if (left <= 0 || !ReadRep(rd.h, left < 40 ? left : 40, report, r)) continue;
                    if (FantechParse(r, pct, charging)) break;
                }
            }
            std::vector<uint8_t> fr;
            if (pct < 0 && poll::GetFeature(cmd, 0x08, feat->featureLength, fr) && FantechParse(fr, pct, charging)) {}
            if (pct >= 0) {
                if (pid == 0xFA7E) pct = Clamp(pct * 10, 0, 100);
                Hit(found, claimed, 0x25A7, pid, (pid == 0xFA7E ? std::wstring(L"redragon:") : std::wstring(L"fantech:")) + Hex(pid), pid == 0xFA7E ? L"Redragon Invader Pro" : L"Fantech Helios Go XD5", L"mouse", pct, charging, pid == 0xFA7B ? L"USB" : L"2.4 GHz");
                hit = true;
            }
        }
        for (auto& rd : readers) if (rd.h != cmd) poll::Close(rd.h);
        poll::Close(cmd);
        if (hit) break;
    }
}

void Dexp(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x32C2, 0x0027)) return;
    for (auto* col : Cols(all, 0x32C2, 0x0027, [](const HidInfo& c) {
        return c.usagePage == 0xFF0F && c.usage == 1 && c.inputLength == 32 && c.outputLength == 16;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        std::vector<uint8_t> req(16);
        req[0] = 0x0E; req[1] = 0x20;
        std::vector<uint8_t> r;
        if (!Ask(dev.h, req, 16, 1000, [](const std::vector<uint8_t>& b) { return b.size() >= 10 && b[0] == 0x0E && b[1] == 0x20; }, r)) continue;
        if ((r[9] & 0x80) == 0 || (r[8] & 0x7F) > 100) { poll::Claim(claimed, 0x32C2, 0x0027); return; }
        Hit(found, claimed, 0x32C2, 0x0027, L"dexp:0027", L"DEXP GS Flare", L"mouse", r[8] & 0x7F, (r[8] & 0x80) != 0, L"2.4 GHz");
        return;
    }
}

Table<HANDLE> g_passive;

void Solakaka(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    std::vector<std::wstring> present;
    const uint16_t pids[] = {0x026E, 0x026F};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x04F3, pid)) continue;
        for (auto* col : Cols(all, 0x04F3, pid, [](const HidInfo& c) { return c.usagePage == 0x000A && c.usage == 0 && c.inputLength == 32; })) {
            if (pid == 0x026F && ContainsI(col->product, L"X23")) continue;
            present.push_back(col->path);
            bool fresh = true;
            HANDLE h = INVALID_HANDLE_VALUE;
            if (HANDLE* slot = g_passive.find(col->path)) if (!Bad(*slot)) { fresh = false; h = *slot; }
            if (fresh) { h = OpenCol(*col, true); if (Bad(h)) continue; g_passive.set(col->path, h); }
            int percent = -1; bool charging = false, active = false;
            int64_t end = NowMs() + (fresh ? 5000 : 40);
            while (NowMs() < end) {
                int left = (int)(end - NowMs());
                int wait = fresh ? 200 : 30;
                std::vector<uint8_t> r;
                if (left <= 0 || !ReadRep(h, left < wait ? left : wait, 32, r)) break;
                if (r.size() < 12 || r[0] != 4 || r[2] != 1 || r[3] != 1 || r[1] > 1 || r[4] > 100 || r[5] > 1) continue;
                active = r[1] == 1; percent = r[4]; charging = r[5] == 1;
            }
            poll::Claim(claimed, 0x04F3, pid);
            if (!active || percent < 0) break;
            Hit(found, claimed, 0x04F3, pid, L"solakaka:sm809pro", L"Solakaka SM809 Pro", L"mouse", percent, charging, pid == 0x026E ? L"USB" : L"2.4 GHz");
            break;
        }
    }
    for (auto key : g_passive.keys()) {
        if (!ContainsI(key, L"04f3") || HasI(present, key)) continue;
        if (HANDLE* h = g_passive.find(key)) poll::Close(*h);
        g_passive.erase(key);
    }
}

int NiceboyPct(int mv) {
    int xs[] = {4200, 4100, 4000, 3900, 3800, 3700, 3500, 3400, 3200};
    int ys[] = {100, 90, 80, 70, 60, 50, 40, 30, 20};
    for (int i = 0; i < 9; i++) if (mv >= xs[i]) return ys[i];
    return 10;
}

void Niceboy(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x248A, 0xFA02)) return;
    for (auto* col : Cols(all, 0x248A, 0xFA02, [](const HidInfo& c) {
        return poll::Iface(c.path) == 0 && c.usagePage == 1 && c.usage == 0 && c.inputLength == 33 && c.outputLength == 33;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        std::vector<uint8_t> r;
        if (!Ask(dev.h, {0x05, 0x24, 0xFA, 0x48}, 33, 500, [](const std::vector<uint8_t>& b) {
            return b.size() >= 7 && b[0] == 5 && b[2] == 0xFA && b[3] == 0x48;
        }, r)) continue;
        if ((r[4] | r[5] | r[6]) == 0) { poll::Claim(claimed, 0x248A, 0xFA02); return; }
        int mv = (r[4] | (r[5] << 8)) * 990 / 240;
        Hit(found, claimed, 0x248A, 0xFA02, L"niceboy:FA02", L"Niceboy MW400", L"mouse", NiceboyPct(mv), r[6] != 0, L"2.4 GHz");
        return;
    }
}

void AjazzAk992(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x320F, 0x50C3)) return;
    for (auto* col : Cols(all, 0x320F, 0x50C3, [](const HidInfo& c) {
        return poll::Iface(c.path) == 1 && c.usagePage == 0xFF1C && c.usage == 0x0092 && c.inputLength == 64 && c.outputLength == 64 && c.featureLength == 0;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        int pct = -1; bool chg = false;
        if (!EvisionRead(dev.h, 64, 0, 600, pct, chg)) continue;
        Hit(found, claimed, 0x320F, 0x50C3, L"ajazz-ak992:320F:50C3", L"AJAZZ AK992", L"keyboard", pct, chg, L"2.4 GHz");
        return;
    }
}

void AjazzAj200(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const uint16_t pids[] = {0xED00, 0xED05, 0xED08, 0xED0A, 0xED0C, 0xED1C, 0xED1E, 0xED26, 0xFC08, 0xFC0A, 0xFC0C, 0xFC1C, 0xFC1E, 0xFC26};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x363C, pid)) continue;
        for (auto* col : Cols(all, 0x363C, pid, [](const HidInfo& c) {
            return c.usagePage == 0xFFA0 && c.usage == 2 && c.inputLength == 128 && c.outputLength == 128;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            std::vector<uint8_t> r;
            if (!Ask(dev.h, {0x0B, 0x13, 0x00}, 128, 500, [](const std::vector<uint8_t>& b) {
                return b.size() >= 21 && (b[0] == 0x0A || b[0] == 0x0B) && b[1] == 0x13 && b[2] >= 18 && b[3] == 0 && b[18] >= 1 && b[18] <= 100;
            }, r)) { poll::Claim(claimed, 0x363C, pid); break; }
            Hit(found, claimed, 0x363C, pid, L"aj200p:" + Hex(pid), col->product.empty() ? L"AJAZZ AJ200 mouse" : col->product, L"mouse", r[18], r[20] != 1 && r[17] == 1, L"2.4 GHz");
            break;
        }
    }
}

void SonixFefc(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x0C45, 0xFEFC)) return;
    for (auto* col : Cols(all, 0x0C45, 0xFEFC, [](const HidInfo& c) {
        return c.usagePage == 0xFF80 && c.usage == 1 && c.inputLength == 33 && c.outputLength == 33;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        std::vector<uint8_t> r;
        bool ok = false;
        for (int i = 0; i < 2 && !ok; i++)
            ok = Ask(dev.h, {0x00, 0xAA, 0x10}, 33, 750, [](const std::vector<uint8_t>& b) {
                return b.size() > 25 && b[0] == 0x55 && b[1] == 0x10 && b[25] >= 1 && b[25] <= 100;
            }, r);
        if (!ok) continue;
        std::wstring name = col->product;
        if (name.empty() || ContainsI(name, L"2.4g") || ContainsI(name, L"dongle") || ContainsI(name, L"receiver")) name = L"Wireless keyboard";
        Hit(found, claimed, 0x0C45, 0xFEFC, L"aula-hub:fefc", name, L"keyboard", r[25], false, L"2.4 GHz");
        return;
    }
}

void AulaF99(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x05AC, 0x024F)) return;
    for (auto* col : Cols(all, 0x05AC, 0x024F, [](const HidInfo& c) {
        return poll::Iface(c.path) == 3 && c.usagePage == 0xFF60 && c.usage == 0x61 && c.inputLength == 33 && c.outputLength == 33;
    })) {
        if (!Ieq(Trim(col->product), L"F99 MAX Dongle")) continue;
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        std::vector<uint8_t> a(33);
        a[1] = 0xAA; a[2] = 0x10; a[3] = 0x18;
        std::vector<uint8_t> b(33);
        std::copy(a.begin(), a.begin() + 8, b.begin());
        b[4] = 0x18; b[7] = 1;
        auto matchBat = [](const std::vector<uint8_t>& r) {
            return r.size() == 32 && r[0] == 0x55 && r[1] == 0x10 && r[2] == 0x18 && r[3] == 0 && r[12] == 0x45 && r[13] == 0x0C && r[14] == 0x0A && r[15] == 0x80 && r[25] >= 1 && r[25] <= 100 && r[26] <= 1;
        };
        auto matchB = [](const std::vector<uint8_t>& r) {
            return r.size() == 32 && r[0] == 0x55 && r[1] == 0x10 && r[2] == 0x18 && r[3] == 0x18 && r[4] == 0 && r[5] == 0 && r[6] == 1;
        };
        std::vector<uint8_t> bat, ignore;
        bool once = Ask(dev.h, a, 33, 750, matchBat, bat) && Ask(dev.h, b, 33, 750, matchB, ignore);
        if (!once) once = Ask(dev.h, a, 33, 750, matchBat, bat) && Ask(dev.h, b, 33, 750, matchB, ignore);
        if (once) { Hit(found, claimed, 0x05AC, 0x024F, L"aula-f99max:05AC:024F", L"AULA F99 MAX", L"keyboard", bat[25], bat[26] == 1, L"2.4 GHz"); return; }
    }
}

int g_fnaticLast = -1;
int64_t g_fnaticAt = 0;

void Fnatic(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    bool cable = AnyPid(all, 0x2F0E, 0x0204);
    bool dongle = AnyPid(all, 0x2F0E, 0x0203);
    if (!cable && !dongle) return;
    if ((cable && poll::Taken(claimed, 0x2F0E, 0x0204)) || (dongle && poll::Taken(claimed, 0x2F0E, 0x0203))) return;
    int level = -1;
    if (dongle) {
        for (auto* col : Cols(all, 0x2F0E, 0x0203, [](const HidInfo& c) {
            return poll::Iface(c.path) == 1 && c.usagePage == 0x00FF && c.usage == 1 && c.inputLength == 65 && c.outputLength == 65;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            std::vector<uint8_t> r;
            if (Ask(dev.h, {0x00, 0x0C}, 65, 1200, [](const std::vector<uint8_t>& b) { return b.size() == 64 && b[0] == 0x0C && b[1] <= 100; }, r)) { level = r[1]; break; }
        }
    }
    if (level >= 0) { g_fnaticLast = level; g_fnaticAt = NowMs(); }
    else if (g_fnaticLast >= 0 && NowMs() - g_fnaticAt <= 15 * 60 * 1000) level = g_fnaticLast;
    else g_fnaticLast = -1;
    if (level < 0) { if (cable) poll::Claim(claimed, 0x2F0E, 0x0204); if (dongle) poll::Claim(claimed, 0x2F0E, 0x0203); return; }
    Hit(found, claimed, 0x2F0E, cable ? (uint16_t)0x0204 : (uint16_t)0x0203, L"fnatic:bolt", L"FNATIC BOLT", L"mouse", level, cable && level != 100, cable ? L"USB" : L"2.4 GHz");
    if (cable) poll::Claim(claimed, 0x2F0E, 0x0204);
    if (dongle) poll::Claim(claimed, 0x2F0E, 0x0203);
}

void EweadnX23(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (poll::Taken(claimed, 0x04F3, 0x026F)) return;
    auto cols = Cols(all, 0x04F3, 0x026F, [](const HidInfo& c) {
        return c.usagePage == 0x000A && c.inputLength == 32 && ContainsI(c.product, L"X23");
    });
    if (cols.empty()) return;
    for (auto* col : cols) {
        std::wstring key = L"x23:" + col->path;
        bool fresh = true;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (HANDLE* slot = g_passive.find(key)) if (!Bad(*slot)) { fresh = false; h = *slot; }
        if (fresh) { h = OpenCol(*col, true); if (Bad(h)) continue; g_passive.set(key, h); }
        int level = -1;
        int64_t end = NowMs() + (fresh ? 6000 : 40);
        while (NowMs() < end) {
            int left = (int)(end - NowMs());
            int wait = fresh ? 200 : 30;
            std::vector<uint8_t> r;
            if (left <= 0 || !ReadRep(h, left < wait ? left : wait, 32, r)) break;
            if (r.size() >= 5 && r[0] == 4 && (r[1] | r[2] | r[3]) != 0 && r[4] <= 100) level = r[4];
        }
        if (level < 0) { poll::Claim(claimed, 0x04F3, 0x026F); return; }
        Hit(found, claimed, 0x04F3, 0x026F, L"eweadn:026f", L"EWEADN X23 Pro", L"mouse", level, false, L"2.4 GHz");
        return;
    }
}

std::vector<uint8_t> PmoFrame(int payload, uint8_t cmd, uint8_t len) {
    std::vector<uint8_t> f((size_t)(1 + payload));
    f[1] = 0xAA; f[2] = cmd; f[5] = len;
    return f;
}

void ViaDongle(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Board { uint16_t pid; const wchar_t* name; };
    const Board boards[] = {{0x3009, L"WAVE 75"}, {0x3004, L"Aurora 80"}, {0x302B, L"PMO P75"}, {0x3012, L"PMO 80"}};
    bool cable = false;
    for (auto& b : boards) {
        if (!Live() || poll::Taken(claimed, 0x36B0, b.pid)) continue;
        for (auto* col : Cols(all, 0x36B0, b.pid, [](const HidInfo& c) {
            return poll::Iface(c.path) == 1 && c.usagePage == 0xFF60 && c.usage == 0x61 && c.inputLength == c.outputLength && (c.outputLength == 33 || c.outputLength == 65);
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            int payload = col->outputLength - 1;
            uint8_t plen = (uint8_t)(payload - 8);
            std::vector<uint8_t> ignore, bat;
            auto hello = [&](const std::vector<uint8_t>& r) { return r.size() > 8 && r[0] == 0xAA && r[1] == 0x10 && r[7] == 0x55; };
            if (!Ask(dev.h, PmoFrame(payload, 0x10, plen), col->outputLength, 600, hello, ignore)
                && !Ask(dev.h, PmoFrame(payload, 0x10, plen), col->outputLength, 600, hello, ignore)) {
                WriteOut(dev.h, PmoFrame(payload, 0x11, plen), col->outputLength);
                continue;
            }
            if (!Ask(dev.h, PmoFrame(payload, 0x30, 0x18), col->outputLength, 600, [](const std::vector<uint8_t>& r) {
                return r.size() > 8 && r[0] == 0xAA && r[1] == 0x30 && r[7] == 0x55 && r[8] <= 100;
            }, bat)) {
                Ask(dev.h, PmoFrame(payload, 0x11, plen), col->outputLength, 300, [](const std::vector<uint8_t>& r) { return r.size() > 4 && r[0] == 0xAA; }, ignore);
                continue;
            }
            Ask(dev.h, PmoFrame(payload, 0x11, plen), col->outputLength, 600, [](const std::vector<uint8_t>& r) { return r.size() > 4 && r[0] == 0xAA; }, ignore);
            Hit(found, claimed, 0x36B0, b.pid, L"via:36B0:" + Hex(b.pid), b.name, L"keyboard", bat[8], false, L"USB");
            cable = true;
            break;
        }
    }
    if (cable || poll::Taken(claimed, 0x36B0, 0x3002)) { if (cable) poll::Claim(claimed, 0x36B0, 0x3002); return; }
    for (auto* col : Cols(all, 0x36B0, 0x3002, [](const HidInfo& c) {
        return poll::Iface(c.path) == 1 && c.usagePage == 0xFF60 && c.usage == 0x61 && c.outputLength == 33 && c.inputLength == 33;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        bool urx = ContainsI(col->product, L"URX");
        bool done = false;
        if (!urx) {
            std::vector<uint8_t> start, bat, ignore;
            auto hello = [](const std::vector<uint8_t>& r) { return r.size() > 8 && r[0] == 0xAA && r[1] == 0x10 && r[7] == 0x55; };
            if (Ask(dev.h, PmoFrame(32, 0x10, 0x18), 33, 600, hello, start) || Ask(dev.h, PmoFrame(32, 0x10, 0x18), 33, 600, hello, start)) {
                uint16_t paired = start.size() > 12 && (uint16_t)(start[9] | (start[10] << 8)) == 0x36B0 ? (uint16_t)(start[11] | (start[12] << 8)) : (uint16_t)0;
                if (Ask(dev.h, PmoFrame(32, 0x30, 0x18), 33, 600, [](const std::vector<uint8_t>& r) {
                    return r.size() > 8 && r[0] == 0xAA && r[1] == 0x30 && r[7] == 0x55 && r[8] <= 100;
                }, bat)) {
                    Ask(dev.h, PmoFrame(32, 0x11, 0x18), 33, 600, [](const std::vector<uint8_t>&) { return true; }, ignore);
                    const wchar_t* name = L"Wireless keyboard";
                    for (auto& x : boards) if (x.pid == paired) { name = x.name; break; }
                    uint16_t id = paired == 0 ? (uint16_t)0x3002 : paired;
                    Hit(found, claimed, 0x36B0, 0x3002, L"via:36B0:" + Hex(id), name, L"keyboard", bat[8], false, L"2.4 GHz");
                    done = true;
                } else Ask(dev.h, PmoFrame(32, 0x11, 0x18), 33, 300, [](const std::vector<uint8_t>&) { return true; }, ignore);
            }
        }
        if (done) return;
        std::vector<uint8_t> via(33), vr;
        via[1] = 0x08; via[3] = 0x07;
        auto viaOk = [](const std::vector<uint8_t>& r) { return r.size() > 3 && r[0] == 0x08 && r[1] == 0 && r[2] == 0x07 && r[3] >= 1 && r[3] <= 100; };
        if (!Ask(dev.h, via, 33, 600, viaOk, vr) && !Ask(dev.h, via, 33, 600, viaOk, vr)) continue;
        std::wstring vname = ContainsI(col->product, L"Dongle") ? L"Wireless keyboard" : TrimProduct(col->product);
        if (vname.empty()) vname = L"Wireless keyboard";
        Hit(found, claimed, 0x36B0, 0x3002, L"via:36B0:3002", vname, L"keyboard", vr[3], false, L"2.4 GHz");
        return;
    }
}

struct SonixDongle { uint16_t v, p; int iface; };
const SonixDongle kSonix[] = {
    {0x05AC,0x024F,3},{0x0C45,0xFEFE,3},{0x0C45,0xFDFD,3},{0x342D,0xE479,-1},{0x342D,0xE411,1},{0x342D,0xE489,2},
    {0x342D,0xE485,-1},{0x342D,0xE4BC,-1},{0x342D,0xE4C2,-1},{0x342D,0xE407,-1},{0x388D,0x0003,-1},{0x0DB0,0x0CA0,-1},
    {0x36B0,0x30BD,-1},{0x342D,0xE51A,-1},{0x342D,0xE487,-1},{0x342D,0xE537,-1},{0x19F5,0x3245,-1},{0x362D,0xD028,-1},
    {0x362D,0xD030,-1},{0x362D,0xD101,-1},{0x342D,0xE49F,-1},{0x0DB0,0x8A8F,-1},{0x373B,0x111F,-1},{0x55D4,0x0664,-1},
    {0xFFFE,0x003D,-1},{0xFFFE,0x0047,-1},{0x373B,0x1053,-1},{0x6D66,0x8888,-1},{0x373B,0x1151,-1},{0x373B,0x1193,-1},
    {0x373B,0x11FF,-1},{0x6D66,0x8572,-1},{0x36B0,0x3122,-1},{0x342D,0xE4C5,-1},{0x342D,0xE471,-1},{0x19F5,0x32F5,-1},
    {0x36B0,0x3035,-1},{0x36B0,0x3005,-1},{0x342D,0xEA80,-1},{0x36B0,0x2003,-1},{0x362D,0xD107,-1},
};

uint8_t SonixSum(const std::vector<uint8_t>& b, int from, int n) {
    int s = 0;
    for (int i = from; i < from + n && i < (int)b.size(); i++) s += b[i];
    return (uint8_t)s;
}

std::vector<uint8_t> SonixReq() {
    std::vector<uint8_t> req(33);
    req[1] = 0x20; req[2] = 0x01;
    req[32] = SonixSum(req, 1, 31);
    return req;
}

bool SonixPacket(HANDLE h, int addr, bool last, std::vector<uint8_t>& dest, int at) {
    std::vector<uint8_t> req(33);
    req[1] = 0xAA; req[2] = 0x10; req[3] = 24; req[4] = (uint8_t)addr; req[5] = (uint8_t)(addr >> 8); req[7] = last ? (uint8_t)1 : (uint8_t)0;
    std::vector<uint8_t> r;
    if (!Ask(h, req, 33, 500, [&](const std::vector<uint8_t>& b) {
        return b.size() >= 32 && b[0] == 0x55 && b[1] == 0x10 && b[2] == 24 && b[3] == req[4] && b[4] == req[5];
    }, r)) return false;
    std::copy(r.begin() + 8, r.begin() + 32, dest.begin() + at);
    return true;
}

bool SonixInfo(HANDLE h, int& level, bool& charging) {
    level = -1; charging = false;
    std::vector<uint8_t> data(48);
    if (!SonixPacket(h, 0, false, data, 0) || !SonixPacket(h, 24, true, data, 24)) return false;
    if (data[16] > 3 || data[17] < 1 || data[17] > 100) return false;
    level = data[17];
    charging = data[18] != 0;
    return true;
}

void Sonix(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    for (auto& m : kSonix) {
        if (!Live() || poll::Taken(claimed, m.v, m.p)) continue;
        for (auto* col : Cols(all, m.v, m.p, [&](const HidInfo& c) {
            return (m.iface < 0 || poll::Iface(c.path) == m.iface) && c.usagePage == 0xFF60 && c.usage == 0x61 && c.outputLength == 33 && c.inputLength == 33;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            int level = -1; bool charging = false;
            for (int attempt = 0; attempt < 2 && level < 0; attempt++) {
                std::vector<uint8_t> r;
                if (Ask(dev.h, SonixReq(), 33, 500, [](const std::vector<uint8_t>& b) { return b.size() >= 4 && b[0] == 0x20 && b[1] == 0x01 && b[2] == 0; }, r)) level = r[3];
            }
            if (m.v == 0x0C45 && level <= 0) {
                int info = -1; bool ch = false;
                if (SonixInfo(dev.h, info, ch)) { level = info; charging = ch; }
            }
            if (level < 1 || level > 100) continue;
            std::wstring name = TrimProduct(col->product);
            if (name.empty()) name = L"Wireless keyboard";
            Hit(found, claimed, m.v, m.p, L"sonix:" + Hex(m.v) + L":" + Hex(m.p), name, L"keyboard", level, charging, L"2.4 GHz");
            break;
        }
    }
    if (poll::Taken(claimed, 0x388D, 0x0002)) return;
    bool receiver = false;
    for (auto& c : all)
        if (c.vid == 0x388D && c.pid == 0x0002 && poll::Iface(c.path) == 0 && c.usagePage == 1 && c.usage == 0 && c.inputLength == 64 && c.featureLength == 0) receiver = true;
    if (!receiver) return;
    for (auto* col : Cols(all, 0x388D, 0x0002, [](const HidInfo& c) {
        return poll::Iface(c.path) == 2 && c.usagePage == 0xFF60 && c.usage == 0x61 && c.inputLength == 33 && c.outputLength == 33;
    })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        std::vector<uint8_t> r;
        if (!Ask(dev.h, SonixReq(), 33, 2000, [](const std::vector<uint8_t>& b) {
            return b.size() == 32 && b[0] == 0x20 && b[1] == 1 && b[2] == 0 && b[5] == (uint8_t)'L' && b[6] == (uint8_t)'F' && b[7] == (uint8_t)'2' && b[8] == 1 && b[31] == SonixSum(b, 0, 31) && b[4] == 1 && b[3] <= 100;
        }, r)) continue;
        Hit(found, claimed, 0x388D, 0x0002, L"sonix:388D:0002", L"Lofree Flow 2", L"keyboard", r[3], false, L"2.4 GHz");
        return;
    }
}

bool BeiAsk(HANDLE h, const HidInfo& col, bool rk, bool piao, uint8_t cmd, uint8_t sub, std::vector<uint8_t>& data) {
    data.clear();
    uint8_t sn = rk ? (uint8_t)2 : (uint8_t)0;
    int nlen = col.featureLength > 64 ? (int)col.featureLength : 64;
    std::vector<uint8_t> req((size_t)nlen);
    req[0] = 3; req[2] = 0x50; req[4] = sn; req[5] = cmd; req[6] = sub;
    int sum = 0; for (int i = 1; i < 64 && i < (int)req.size(); i++) sum += req[i];
    req[1] = (uint8_t)sum;
    if (!SetFeat(h, col, req)) return false;
    int tries = piao ? 6 : 3;
    for (int attempt = 0; attempt < tries; attempt++) {
        if (piao && attempt == 3 && cmd == 0x4F) {
            std::vector<uint8_t> wake(req.size());
            wake[0] = 3; wake[2] = 0x50; wake[5] = 0x47;
            int s2 = 0; for (int i = 1; i < 64 && i < (int)wake.size(); i++) s2 += wake[i];
            wake[1] = (uint8_t)s2;
            SetFeat(h, col, wake);
        }
        Sleep(rk && attempt == 0 ? 200 : piao ? 120 : 100);
        std::vector<uint8_t> reply;
        if (!poll::GetFeature(h, 3, col.featureLength, reply) || reply.size() < 8 || reply[0] != 3) continue;
        if (reply[2] != 0 || (!piao && reply[4] != sn)) continue;
        if (rk && reply[5] != 1) continue;
        int len = reply[3];
        int offset = 6;
        if (piao) {
            if (reply[5] == cmd) offset = 7;
            else if (reply[5] == sub || reply[5] == (sub & 0x0F) || reply[5] == (sub & 0x7F)) offset = 6;
            else continue;
        }
        if (len == 0 || offset + len > (int)reply.size()) continue;
        data.assign(reply.begin() + offset, reply.begin() + offset + len);
        return true;
    }
    return false;
}

void BeiYing(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, bool piao) {
    struct Row { uint16_t pid; const wchar_t* name; const wchar_t* via; bool link; bool rk; };
    const Row piaoRows[] = {
        {0x1014, L"IPI PIAO wireless mouse", L"2.4 GHz", true, false}, {0x1015, L"IPI PIAO wireless mouse", L"USB", false, false},
        {0x1028, L"IPI PIAO wireless mouse", L"USB", false, false}, {0x1056, L"IPI PIAO wireless mouse", L"USB", false, false},
    };
    const Row eweRows[] = {
        {0x1026, L"EWEADN wireless mouse", L"2.4 GHz", true, false}, {0x1033, L"EWEADN wireless mouse", L"2.4 GHz", true, false},
        {0x103D, L"EWEADN wireless mouse", L"2.4 GHz", true, false}, {0x1055, L"EWEADN wireless mouse", L"2.4 GHz", true, false},
        {0x1027, L"EWEADN S9 Ultra", L"USB", false, false}, {0x1029, L"EWEADN S9 Pro", L"USB", false, false},
        {0x105E, L"EWEADN S9 Max", L"USB", false, false}, {0x108D, L"EWEADN S9 Ultra+", L"USB", false, false},
        {0x1019, L"RK M3", L"2.4 GHz", false, true}, {0x102A, L"RK M3", L"USB", false, true},
        {0x101F, L"MACHENIKE L9 X1", L"2.4 GHz", false, true}, {0x1020, L"MACHENIKE L9 X1", L"USB", false, true}, {0x104F, L"MACHENIKE L9 X1", L"USB", false, true},
    };
    const Row* rows = piao ? piaoRows : eweRows;
    int nrow = (int)((piao ? sizeof(piaoRows) : sizeof(eweRows)) / sizeof(Row));
    for (int i = 0; i < nrow; i++) {
        auto& m = rows[i];
        if (!Live() || poll::Taken(claimed, 0x372E, m.pid)) continue;
        for (auto* col : Cols(all, 0x372E, m.pid, [](const HidInfo& c) { return c.usagePage == 0xFF00 && c.usage == 1 && c.featureLength == 64; })) {
            Hid dev(OpenCol(*col, false));
            if (dev.bad()) continue;
            if (m.link) {
                std::vector<uint8_t> link;
                if (!BeiAsk(dev.h, *col, m.rk, piao, 0x47, 0, link)) continue;
                if (link.empty() || link[0] != 1) { poll::Claim(claimed, 0x372E, m.pid); break; }
            }
            std::vector<uint8_t> data;
            if (!BeiAsk(dev.h, *col, m.rk, piao, 0x4F, 0x81, data) || data.empty()) { poll::Claim(claimed, 0x372E, m.pid); break; }
            int level = data[0] & 0x7F;
            if (level > 100) continue;
            std::wstring key;
            if (piao) key = L"piao:372E:" + Hex(m.pid);
            else if (m.rk) key = ((m.pid == 0x1019 || m.pid == 0x102A) ? L"rk:" : L"machenike:") + Hex(m.pid);
            else key = L"eweadn:" + col->path;
            Hit(found, claimed, 0x372E, m.pid, key, m.name, L"mouse", level, (data[0] & 0x80) != 0, m.via, piao && (data[0] & 0x80) != 0 && level >= 100);
            break;
        }
    }
}

void Eweadn(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) { BeiYing(all, found, claimed, false); }
void Piao(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) { BeiYing(all, found, claimed, true); }

void Motospeed(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const uint16_t pids[] = {0xFFE0, 0xFFF2, 0xFFF1};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x0BDA, pid)) continue;
        for (auto* col : Cols(all, 0x0BDA, pid, [](const HidInfo& c) { return poll::Iface(c.path) == 4 && c.outputLength >= 21; })) {
            if (pid == 0xFFF1) { poll::Claim(claimed, 0x0BDA, pid); break; }
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            std::vector<uint8_t> r;
            if (!Ask(dev.h, {0xB5, 0x06}, col->outputLength, 1500, [](const std::vector<uint8_t>& b) { return b.size() > 20 && b[0] == 0xB4; }, r)) continue;
            int raw = r[20];
            bool chg = raw >= 128;
            Hit(found, claimed, 0x0BDA, pid, L"motospeed:" + Hex(pid), L"Motospeed X6", L"mouse", Clamp(chg ? raw - 128 : raw, 0, 100), chg, L"2.4 GHz");
            break;
        }
    }
}

struct XentaSt {
    std::vector<uint8_t> last, prev;
    int64_t at = 0;
    int ardor = -1, cand = -1, count = 0;
    int64_t ardorAt = 0;
};
Table<XentaSt> g_xenta;

int ArdorPct(const std::vector<uint8_t>& r) {
    if (!(r.size() >= 5 && r[0] == 3 && r[1] == 0 && r[2] == 0x40 && (r[3] & 0x0F) == 3)) return -1;
    switch (r[3] >> 4) {
    case 1: return 25;
    case 3: return 50;
    case 7: return 75;
    case 0xF: return 100;
    default: return -1;
    }
}

void Xenta(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    std::vector<std::wstring> present;
    struct Model { uint8_t code; const wchar_t* name; bool tens; };
    const Model models[] = {
        {0x73, L"Inphic IN10R MAX", false}, {0x74, L"Inphic IN10 MAX", false}, {0x3D, L"Delux M900 Pro", false},
        {0x30, L"Delux M900 Pro", false}, {0x50, L"Delux M900 Pro", false}, {0x55, L"Attack Shark X11", false},
        {0x07, L"Attack Shark X11 SE", false}, {0xBE, L"Attack Shark X11 Pro", false}, {0x02, L"Attack Shark X8 SE", false},
        {0x06, L"Attack Shark X8 Plus", false}, {0x08, L"Attack Shark X8 Pro", false}, {0x4E, L"Attack Shark X3 Max", false},
        {0xE5, L"Attack Shark V3 Pro", false}, {0x24, L"Attack Shark V6", false}, {0x47, L"IO Nova SE", false},
        {0x10, L"Attack Shark X6 / R1", true}, {0xB3, L"Press Play Atlas", true},
    };
    const uint16_t pids[] = {0xFA60, 0xFA61, 0xFA65, 0xFA55, 0x2155, 0x2015};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x1D57, pid)) continue;
        for (auto* col : Cols(all, 0x1D57, pid, [&](const HidInfo& c) {
            return (c.usagePage == 0x000A && c.inputLength >= 5) || (pid == 0xFA65 && c.usagePage == 0xFF00 && c.usage == 1 && c.inputLength == 5 && c.outputLength == 0);
        })) {
            present.push_back(col->path);
            bool fresh = true;
            HANDLE h = INVALID_HANDLE_VALUE;
            if (HANDLE* slot = g_passive.find(col->path)) if (!Bad(*slot)) { fresh = false; h = *slot; }
            if (fresh) { h = OpenCol(*col, true); if (Bad(h)) continue; g_passive.set(col->path, h); }
            XentaSt st;
            if (XentaSt* cur = g_xenta.find(col->path)) st = *cur;
            int64_t until = NowMs() + (fresh ? 4000 : 40);
            while (NowMs() < until) {
                int left = (int)(until - NowMs());
                int wait = fresh ? 200 : 30;
                int report = col->inputLength > 5 ? col->inputLength : 5;
                std::vector<uint8_t> r;
                if (left <= 0 || !ReadRep(h, left < wait ? left : wait, report, r)) break;
                if (r.size() < 5 || r[0] != 3 || (r[2] != 0x40 && r[2] != 0x41)) continue;
                st.prev = st.last;
                st.last.assign(r.begin(), r.begin() + 5);
                st.at = NowMs();
                if (pid == 0xFA60) {
                    int ap = ArdorPct(r);
                    if (ap >= 0) {
                        if (ap == st.cand) { if (st.count < 2) st.count++; }
                        else { st.cand = ap; st.count = 1; }
                        if (st.count >= 2) { st.ardor = ap; st.ardorAt = st.at; }
                    }
                }
            }
            g_xenta.set(col->path, st);
            bool ardorOn = pid == 0xFA60 && st.ardor >= 0 && NowMs() - st.ardorAt <= 45000;
            if (st.last.size() < 5) continue;
            if (!ardorOn && NowMs() - st.at > 15000) continue;
            bool cable = pid == 0xFA55 || pid == 0x2155 || pid == 0x2015;
            uint8_t code = st.last[1], state = st.last[3], level = st.last[4];
            const Model* model = nullptr;
            for (auto& m : models) if (m.code == code) { model = &m; break; }
            std::wstring name = model ? model->name : L"Wireless mouse";
            bool agreed = st.prev.size() == 5 && st.prev == st.last;
            int percent = -1; bool charging = false;
            bool delux = pid == 0xFA65 && (code == 0x30 || code == 0x50);
            int ardor = pid == 0xFA60 && !cable ? ArdorPct(st.last) : -1;
            if (delux) {
                if (state == 2) percent = 100;
                else if (state == 3) { charging = true; if (level <= 100) percent = level; }
                else if (agreed && state == 1 && level >= 1 && level <= 100) percent = level;
            } else if (ardor >= 0) {
                name = L"ARDOR GAMING Fury V2";
                if (ardorOn) percent = st.ardor;
            } else if (cable || state == 2 || state == 3) {
                charging = true;
                if (state == 2 && !cable) percent = 100;
                if (pid == 0x2015 && level >= 1 && level <= 100) percent = level;
            } else if (agreed) {
                if (model && model->tens && level >= 1 && level <= 10) percent = level * 10;
                else if (state == 1 && level >= 1 && level <= 100) percent = level;
            }
            if (percent < 0) { poll::Claim(claimed, 0x1D57, pid); break; }
            Hit(found, claimed, 0x1D57, pid, L"xenta:" + Hex(pid), name, L"mouse", percent, charging, cable ? L"USB" : L"2.4 GHz");
            break;
        }
    }
}

uint8_t g_deluxSeq = 0;

void Delux(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const uint16_t pids[] = {0x5B2E, 0x5B2F};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x248A, pid)) continue;
        for (auto* col : Cols(all, 0x248A, pid, [](const HidInfo& c) { return c.usagePage == 0xFF00 && c.usage == 1 && c.featureLength >= 33; })) {
            Hid dev(OpenCol(*col, false));
            if (dev.bad()) continue;
            std::vector<uint8_t> req(col->featureLength);
            req[0] = 0x0C; req[1] = 1; req[2] = 0x20; req[4] = ++g_deluxSeq;
            if (!SetFeat(dev.h, *col, req)) continue;
            Sleep(20);
            std::vector<uint8_t> r;
            if (!poll::GetFeature(dev.h, 0x0C, col->featureLength, r) || r.size() < 20 || r[0] != 0x0C || r[2] != 0x20) continue;
            if (pid == 0x5B2F && r[6] == 0) {
                req[4] = ++g_deluxSeq;
                if (SetFeat(dev.h, *col, req)) {
                    Sleep(20);
                    std::vector<uint8_t> r2;
                    if (poll::GetFeature(dev.h, 0x0C, col->featureLength, r2) && r2.size() >= 20 && r2[0] == 0x0C && r2[2] == 0x20) r = r2;
                }
            }
            if (r[18] > 100) continue;
            bool connected = r[6] != 0 || r[18] > 0;
            int pct = r[19] == 2 ? 100 : connected && r[18] > 0 ? r[18] : -1;
            bool chg = r[19] == 1 || r[19] == 2;
            std::wstring name = ContainsI(col->product, L"sora") ? L"Ninjutso Sora" : L"Delux M800 Pro";
            if (pct < 0) { poll::Claim(claimed, 0x248A, pid); break; }
            if (pid == 0x5B2E) poll::Claim(claimed, 0x248A, 0x5B2F);
            Hit(found, claimed, 0x248A, pid, L"delux:m800", name, L"mouse", pct, chg, pid == 0x5B2F ? L"2.4 GHz" : L"USB");
            break;
        }
    }
}

void Ajazz179(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const uint16_t vids[] = {0x249A, 0x248A};
    for (uint16_t vid : vids)
    for (uint16_t pid : PidsOf(all, vid)) {
        if (!Live() || poll::Taken(claimed, vid, pid)) continue;
        for (auto* col : Cols(all, vid, pid, [](const HidInfo& c) { return poll::Iface(c.path) == 2 && c.outputLength == 33 && c.inputLength == 33; })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            std::vector<uint8_t> r;
            if (!Ask(dev.h, {0x00, 0x10}, 33, 1500, [](const std::vector<uint8_t>& b) {
                if (b.size() < 32 || b[0] != 0x10 || b[1] != 0) return false;
                int sum = 0; for (int i = 4; i <= 30; i++) sum += b[i];
                return (uint8_t)sum == b[31] && b[13] <= 100;
            }, r)) continue;
            bool receiver = vid == 0x249A;
            if (receiver && r[14] == 0) { poll::Claim(claimed, vid, pid); break; }
            std::wstring model;
            for (int i = 4; i < 8 && r[i] >= 0x20 && r[i] < 0x7F; i++) model.push_back((wchar_t)r[i]);
            std::wstring name = model.size() == 4 && model[0] == L'M' ? L"Ajazz AJ" + model.substr(1) : L"Ajazz mouse";
            Hit(found, claimed, vid, pid, L"ajazz:" + Hex(vid) + L":" + Hex(pid), name, L"mouse", r[13], r[12] != 0, receiver ? L"2.4 GHz" : L"USB");
            break;
        }
    }
}

void AjazzSeries(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    for (uint16_t pid : PidsOf(all, 0x3151)) {
        if (!Live() || poll::Taken(claimed, 0x3151, pid)) continue;
        for (auto* col : Cols(all, 0x3151, pid, [](const HidInfo& c) { return c.usagePage == 0xFFFF && c.usage == 2 && c.featureLength >= 65; })) {
            Hid dev(OpenCol(*col, false));
            if (dev.bad()) continue;
            std::vector<uint8_t> req(col->featureLength);
            req[1] = 0xF7;
            if (!SetFeat(dev.h, *col, req)) continue;
            Sleep(30);
            std::vector<uint8_t> r;
            if (!poll::GetFeature(dev.h, 0x05, col->featureLength, r) || r.size() < 4 || r[0] != 5 || r[1] != 0 || r[2] != 0 || r[3] > 100) continue;
            if (r[3] == 0) { poll::Claim(claimed, 0x3151, pid); break; }
            Hit(found, claimed, 0x3151, pid, L"ajazzaj:3151:" + Hex(pid), col->product.empty() ? L"AJAZZ mouse" : col->product, L"mouse", r[3], false, L"2.4 GHz");
            break;
        }
    }
}

void Ajazz139(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const struct { uint16_t vid, pid; } ids[] = {{0xA8A5, 0x2255}, {0xA8A4, 0x2255}, {0xA8A5, 0x2266}};
    for (auto id : ids) {
        if (!Live() || poll::Taken(claimed, id.vid, id.pid)) continue;
        for (auto* col : Cols(all, id.vid, id.pid, [](const HidInfo& c) {
            return c.usagePage == 0xFF01 && c.usage == 0x0010 && c.outputLength >= 65 && c.inputLength >= 65;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            std::vector<uint8_t> r;
            bool ok = Ask(dev.h, {0x00, 0x55, 0x30, 0xA5, 0x2E, 0x2E}, col->outputLength, 700, [](const std::vector<uint8_t>& b) {
                return b.size() > 9 && b[0] == 0xAA && b[1] == 0x30 && b[8] <= 100;
            }, r) || Ask(dev.h, {0x00, 0x55, 0x30, 0xA5, 0x0B, 0x2E, 0x01, 0x01}, col->outputLength, 800, [](const std::vector<uint8_t>& b) {
                return b.size() > 9 && b[0] == 0xAA && b[1] == 0x30 && b[8] <= 100;
            }, r);
            if (!ok) continue;
            bool cable = id.vid == 0xA8A4;
            if (!cable && r[8] == 0) { poll::Claim(claimed, id.vid, id.pid); break; }
            Hit(found, claimed, id.vid, id.pid, L"ajazz139:" + Hex(id.vid) + L":" + Hex(id.pid), L"AJAZZ wireless mouse", L"mouse", r[8], r[9] != 0, cable ? L"USB" : L"2.4 GHz");
            break;
        }
    }
}

int g_wraith0 = 0, g_wraith1 = 0;

void Wraith(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const uint16_t pids[] = {0x522C, 0x622C};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x093A, pid)) continue;
        int& model = pid == 0x622C ? g_wraith1 : g_wraith0;
        auto cols = Cols(all, 0x093A, pid, [](const HidInfo& c) { return c.usagePage == 0xFF05 && c.featureLength >= 9; });
        std::reverse(cols.begin(), cols.end());
        if (cols.empty()) continue;
        int replied = 0;
        HANDLE feat = INVALID_HANDLE_VALUE;
        const HidInfo* featCol = nullptr;
        for (auto* col : cols) {
            HANDLE h = OpenCol(*col, false);
            if (Bad(h)) continue;
            if (!SetFeat(h, *col, Pad(col->featureLength, {0x09, 0x8F}))) { poll::Close(h); continue; }
            for (int i = 0; i < 10 && replied == 0; i++) {
                Sleep(50);
                std::vector<uint8_t> r;
                if (!poll::GetFeature(h, 0x09, col->featureLength, r)) break;
                if (r.size() >= 4 && r[0] == 0x09 && r[1] == 0x8F) replied = (r[3] == 18 || r[3] == 20) ? r[3] : -1;
            }
            if (replied != 0) { feat = h; featCol = col; break; }
            poll::Close(h);
        }
        if (replied < 0) { model = 0; if (!Bad(feat)) poll::Close(feat); continue; }
        if (replied != 0) model = replied;
        if (model == 0) { if (!Bad(feat)) poll::Close(feat); continue; }
        bool cable = pid == 0x622C;
        int pct = -1; bool chg = false;
        if (!Bad(feat) && featCol) {
            std::vector<HANDLE> ears;
            for (auto* c : Cols(all, 0x093A, pid, [](const HidInfo& x) { return x.usagePage == 0xFF05 && x.inputLength >= 2; })) {
                HANDLE inn = OpenCol(*c, true);
                if (!Bad(inn)) ears.push_back(inn);
            }
            auto readBtn = [&](uint8_t button) {
                if (!SetFeat(feat, *featCol, Pad(featCol->featureLength, {0x09, 0x86, button}))) return false;
                Sleep(150);
                std::vector<uint8_t> ignore;
                poll::GetFeature(feat, 0x09, featCol->featureLength, ignore);
                return true;
            };
            auto listen = [&](int ms) {
                int64_t end = NowMs() + ms;
                while (NowMs() < end && pct < 0) {
                    for (HANDLE inn : ears) {
                        std::vector<uint8_t> r;
                        if (ReadRep(inn, 50, 16, r) && r.size() >= 2 && r[0] == 0x09 && (r[1] & 0x7F) <= 100) {
                            pct = r[1] & 0x7F; chg = (r[1] & 0x80) != 0; return true;
                        }
                    }
                }
                return pct >= 0;
            };
            Sleep(200);
            const uint8_t buttons[] = {0, 1, 2, 4, 3};
            for (uint8_t b : buttons) readBtn(b);
            if (!listen(400))
                for (int beat = 0; beat < 4 && pct < 0; beat++) { if (!readBtn(0)) break; listen(550); }
            for (HANDLE inn : ears) poll::Close(inn);
            poll::Close(feat);
        }
        if (pct < 0 || (!cable && pct == 0 && !chg)) { poll::Claim(claimed, 0x093A, pid); continue; }
        Hit(found, claimed, 0x093A, pid, L"wraithw1:" + Hex(pid), model == 20 ? L"Wraith W1 Freestyle" : L"Wraith W1", L"mouse", pct, chg, cable ? L"USB" : L"2.4 GHz");
    }
}

enum class IncLay { Unknown, Packed, Old };
enum class IncRx { Unknown, Other, EightK };
struct IncSlot { HANDLE h = INVALID_HANDLE_VALUE; IncLay lay = IncLay::Unknown; };
Table<IncSlot> g_incott;
IncRx g_incottKind = IncRx::Unknown;

bool IncPush(const std::vector<uint8_t>& r, IncLay& lay, int& percent, bool& charging) {
    percent = -1; charging = false;
    if (r.size() < 8 || r[0] != 0x09) return false;
    bool packed = (r[1] & 0x7F) <= 100 && (r[2] & 0x0F) <= 6 && (r[2] >> 4) <= 5 && (r[3] & 0x3F) <= 30;
    bool old = r[1] <= 1 && r[2] <= 100 && r[3] <= 5 && r[4] <= 6 && r[6] == 0 && r[7] == 0;
    if ((r[1] | r[2] | r[3] | r[4] | r[5] | r[6] | r[7]) == 0 || (!packed && !old)) return false;
    IncLay use = packed != old ? (packed ? IncLay::Packed : IncLay::Old) : (lay != IncLay::Unknown ? lay : IncLay::Old);
    if (packed != old) lay = use;
    if (use == IncLay::Old) { charging = r[1] != 0; percent = r[2]; }
    else { charging = (r[1] & 0x80) != 0; percent = r[1] & 0x7F; }
    return true;
}

void Incott(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    std::vector<std::wstring> present;
    bool onCable = false;
    const uint16_t pids[] = {0x622C, 0x522C};
    for (uint16_t pid : pids) {
        if (!Live() || poll::Taken(claimed, 0x093A, pid)) continue;
        bool cable = pid == 0x622C;
        auto feats = Cols(all, 0x093A, pid, [](const HidInfo& c) { return c.usagePage == 0xFF05 && c.featureLength >= 9; });
        std::reverse(feats.begin(), feats.end());
        std::vector<std::wstring> ears;
        for (auto* c : Cols(all, 0x093A, pid, [](const HidInfo& x) { return x.usagePage == 0xFF05 && x.inputLength >= 8; })) {
            present.push_back(c->path);
            IncSlot slot;
            bool bad = true;
            if (IncSlot* cur = g_incott.find(c->path)) { slot = *cur; bad = Bad(slot.h); }
            if (bad) {
                HANDLE h = OpenCol(*c, true);
                if (Bad(h)) continue;
                slot = {h, IncLay::Unknown};
                g_incott.set(c->path, slot);
            }
            ears.push_back(c->path);
        }
        if (feats.empty() && ears.empty()) continue;
        int push = -1; bool pushChg = false;
        for (auto& path : ears) {
            IncSlot slot = *g_incott.find(path);
            IncLay lay = slot.lay;
            for (int n = 0; n < 8; n++) {
                std::vector<uint8_t> r;
                if (!ReadRep(slot.h, 30, 16, r)) break;
                int p; bool ch;
                if (IncPush(r, lay, p, ch)) { push = p; pushChg = ch; }
            }
            g_incott.set(path, {slot.h, lay});
        }
        int feature = -1; bool featChg = false;
        if (push < 0 && (cable || g_incottKind != IncRx::EightK)) {
            if (!cable && g_incottKind == IncRx::Unknown) {
                for (auto* col : feats) {
                    Hid dev(OpenCol(*col, false));
                    if (dev.bad()) continue;
                    if (SetFeat(dev.h, *col, Pad(col->featureLength, {0x09, 0x8F}))) {
                        for (int i = 0; i < 10; i++) {
                            Sleep(50);
                            std::vector<uint8_t> r;
                            if (!poll::GetFeature(dev.h, 9, col->featureLength, r)) break;
                            if (r.size() >= 5 && r[0] == 9 && r[1] == 0x8F && r[2] == 1) { g_incottKind = r[4] == 2 ? IncRx::EightK : IncRx::Other; break; }
                        }
                    }
                    if (g_incottKind != IncRx::Unknown) break;
                }
            }
            if (cable || g_incottKind == IncRx::Other) {
                for (auto* col : feats) {
                    Hid dev(OpenCol(*col, false));
                    if (dev.bad()) continue;
                    if (SetFeat(dev.h, *col, Pad(col->featureLength, {0x09, 0x89}))) {
                        for (int i = 0; i < 10; i++) {
                            Sleep(50);
                            std::vector<uint8_t> r;
                            if (!poll::GetFeature(dev.h, 9, col->featureLength, r)) break;
                            if (r.size() >= 4 && r[0] == 9 && r[1] == 0x89 && (r[2] | r[3]) != 0 && (r[2] & 0x7F) <= 100) {
                                feature = r[2] & 0x7F; featChg = (r[2] & 0x80) != 0; break;
                            }
                        }
                    }
                    if (feature >= 0) break;
                }
            }
        }
        int percent = push >= 0 ? push : (feature >= 0 && (cable || g_incottKind != IncRx::EightK) ? feature : -1);
        bool charging = push >= 0 ? pushChg : featChg;
        bool connected = push >= 0 || cable || percent > 0 || charging;
        if (percent < 0 && !cable && g_incottKind == IncRx::EightK) { poll::Claim(claimed, 0x093A, pid); continue; }
        if (percent < 0 || !connected) continue;
        Hit(found, claimed, 0x093A, pid, L"incott:" + Hex(pid), L"Incott mouse", L"mouse", percent, charging, cable ? L"USB" : L"2.4 GHz");
        if (cable) onCable = true;
        if (!cable && onCable && push < 0) continue;
    }
    for (auto key : g_incott.keys()) {
        if (HasI(present, key)) continue;
        if (IncSlot* slot = g_incott.find(key)) poll::Close(slot->h);
        g_incott.erase(key);
    }
}

void Misc(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    Motospeed(all, found, claimed);
    Xenta(all, found, claimed);
    Delux(all, found, claimed);
    Ajazz179(all, found, claimed);
    AjazzSeries(all, found, claimed);
    Wraith(all, found, claimed);
    Incott(all, found, claimed);
}

void Hecate(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const struct { uint16_t pid; uint8_t report, kind; const wchar_t* via; } rows[] = {
        {0xA211, 0xE0, 0x07, L"USB"}, {0xA00B, 0xD0, 0x0A, L"2.4 GHz"},
    };
    for (auto row : rows) {
        if (!Live() || poll::Taken(claimed, 0x35BB, row.pid) || HaveKey(found, L"hecate:g5max")) { poll::Claim(claimed, 0x35BB, row.pid); continue; }
        for (auto* col : Cols(all, 0x35BB, row.pid, [](const HidInfo& c) {
            return c.usagePage == 0xFF02 && c.usage == 2 && c.inputLength == 64 && c.outputLength == 64;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            std::vector<uint8_t> r;
            if (!Ask(dev.h, {row.report, 0x35, 0xBB, 0x01}, 64, 800, [&](const std::vector<uint8_t>& b) {
                return b.size() >= 8 && b[0] == row.report && b[1] == 0x35 && b[2] == 0xBB && b[3] == row.kind && b[4] == 0 && b[5] == 1 && b[6] >= 1 && b[6] <= 100;
            }, r)) { poll::Claim(claimed, 0x35BB, row.pid); break; }
            Hit(found, claimed, 0x35BB, row.pid, L"hecate:g5max", L"HECATE G5 Max", L"headset", r[6], r[7] != 0, row.via);
            break;
        }
    }
    if (poll::Taken(claimed, 0xE2B7, 0x122C)) return;
    auto pads = Cols(all, 0xE2B7, 0x122C, [](const HidInfo& c) { return c.usagePage == 0xFFAB && c.inputLength == 65 && c.outputLength == 65; });
    if (pads.empty()) return;
    Hid dev(OpenCol(*pads[0], true));
    if (dev.bad()) return;
    std::vector<uint8_t> r;
    if (!Ask(dev.h, {0x00, 0xA5, 0x04, 0x04, 0xAD}, 65, 800, [](const std::vector<uint8_t>& b) {
        if (b.size() < 2 || b[0] != 0xA5) return false;
        int len = b[1];
        if (len < 5 || len > (int)b.size() || b[2] != 4 || b[3] > 100) return false;
        int sum = 0; for (int i = 0; i + 1 < len; i++) sum += b[i];
        return (uint8_t)sum == b[len - 1];
    }, r)) { poll::Claim(claimed, 0xE2B7, 0x122C); return; }
    Hit(found, claimed, 0xE2B7, 0x122C, L"mojhon:122c", L"MOJHON gamepad", L"gamepad", r[3], r[1] > 5 && r[4] == 1, L"2.4 GHz");
}

struct ModelEar { HANDLE h = INVALID_HANDLE_VALUE; int pct = -1; int64_t at = 0; };
Table<ModelEar> g_model;

void ModelI2(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Row { uint16_t pid; const wchar_t* key; const wchar_t* name; };
    const Row rows[] = {
        {0x821D, L"glorious:model-i-2", L"Glorious Model I 2 Wireless"},
        {0x822D, L"glorious:822d", L"Glorious Model O 2 Wireless"},
        {0x822A, L"glorious:822a", L"Glorious Model O 2 Wireless"},
        {0x824D, L"glorious:824d", L"Glorious Model D 2 Wireless"},
        {0x826D, L"glorious:826d", L"Glorious Model O 2 Mini Wireless"},
    };
    std::vector<std::wstring> present;
    bool cable = AnyPid(all, 0x093A, 0x821A);
    for (auto& row : rows) {
        if (poll::Taken(claimed, 0x093A, row.pid)) continue;
        for (auto* col : Cols(all, 0x093A, row.pid, [](const HidInfo& c) {
            return poll::Iface(c.path) == 1 && c.usagePage == 0xFF00 && c.usage == 0xFF00 && c.inputLength == 8;
        })) {
            present.push_back(col->path);
            bool fresh = true;
            ModelEar ear;
            if (ModelEar* cur = g_model.find(col->path)) if (!Bad(cur->h)) { fresh = false; ear = *cur; }
            if (fresh) {
                HANDLE h = OpenCol(*col, true);
                if (Bad(h)) continue;
                ear = {h, -1, 0};
            }
            int64_t until = NowMs() + (fresh ? 5000 : 40);
            while (NowMs() < until) {
                int left = (int)(until - NowMs());
                int cap = left < 1 ? 1 : left;
                int wait = fresh ? 200 : 30;
                if (cap > wait) cap = wait;
                std::vector<uint8_t> r;
                if (left <= 0 || !ReadRep(ear.h, cap, 8, r)) break;
                if (r.size() >= 3 && r[0] == 0x06 && r[1] == 0xFB && r[2] <= 100) ear = {ear.h, r[2], NowMs()};
            }
            g_model.set(col->path, ear);
            if (ear.pct < 0) continue;
            if (!cable && NowMs() - ear.at > 90000) continue;
            Hit(found, claimed, 0x093A, row.pid, row.key, row.name, L"mouse", ear.pct, cable, L"2.4 GHz");
            break;
        }
    }
    for (auto key : g_model.keys()) {
        if (HasI(present, key)) continue;
        if (ModelEar* ear = g_model.find(key)) poll::Close(ear->h);
        g_model.erase(key);
    }
}

void Hub5565(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    struct Model { uint16_t v, p; const wchar_t* key; const wchar_t* name; bool need; };
    const Model models[] = {
        {0x3837, 0x6045, L"mchose:x9", L"MCHOSE X9", false},
        {0x373B, 0x1262, L"atkn9:1262", L"ATK N9 V2 Ultimate", false},
        {0x373B, 0x12D4, L"atkn9:12d4", L"ATK N9 V2 PRO", false},
        {0x373B, 0x12D6, L"atkn9:12d6", L"ATK N9 V2 Ultra", false},
        {0x10D6, 0x0016, L"vxe:v1", L"VXE V1", true},
        {0x10D6, 0xB011, L"havit:h2039bg", L"Havit H2039BG", true},
    };
    for (auto& m : models) {
        if (!Live() || poll::Taken(claimed, m.v, m.p)) continue;
        bool answered = false;
        for (auto* col : Cols(all, m.v, m.p, [](const HidInfo& c) {
            return c.usagePage == 0xFF90 && c.usage == 1 && c.inputLength == 64 && c.outputLength == 64;
        })) {
            Hid dev(OpenCol(*col, true));
            if (dev.bad()) continue;
            std::vector<uint8_t> r;
            if (!Ask(dev.h, {0x55, 0x65, 0x01}, 64, 1500, [](const std::vector<uint8_t>& b) {
                int p; bool c, f, o; return Frame5565(b, p, c, f, o);
            }, r)) continue;
            int pct; bool chg, full, off;
            if (!Frame5565(r, pct, chg, full, off)) continue;
            answered = true;
            if (off) { poll::Claim(claimed, m.v, m.p); break; }
            Hit(found, claimed, m.v, m.p, m.key, m.name, L"headset", pct, chg, L"2.4 GHz", full);
            break;
        }
        if (!answered && !m.need) poll::Claim(claimed, m.v, m.p);
    }
}

void Chimera(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    if (!Live() || poll::Taken(claimed, 0x3554, 0xF512)) return;
    for (auto* col : Cols(all, 0x3554, 0xF512, [](const HidInfo& c) {
            return c.usagePage == 0xFF02 && c.usage == 2 && c.inputLength >= 17 && c.outputLength >= 17;
        })) {
        Hid dev(OpenCol(*col, true));
        if (dev.bad()) continue;
        auto query = [&](uint8_t cmd, std::vector<uint8_t>& reply) {
            std::vector<uint8_t> req(17);
            req[0] = 0x08;
            req[1] = cmd;
            int sum = 0;
            for (int i = 0; i < 16; i++) sum += req[i];
            req[16] = (uint8_t)(0x55 - sum);
            return Ask(dev.h, req, col->outputLength, 800, [&](const std::vector<uint8_t>& body) {
                return body.size() >= 17 && body[0] == 0x08 && body[1] == cmd && Sum55(body, 17);
            }, reply);
        };
        std::vector<uint8_t> reply;
        if (!query(0x03, reply) || reply.size() < 7 || reply[5] == 0) continue;
        if (!query(0x04, reply) || reply.size() < 8 || reply[5] != 0x02 || reply[6] < 1 || reply[6] > 100) continue;
        Hit(found, claimed, 0x3554, 0xF512, L"chimera:3554:F512", L"Chimera V2", L"mouse", reply[6], reply[7] != 0, L"2.4 GHz");
        return;
    }
}

const wchar_t* BloodyName(uint8_t model, uint16_t wired) {
    struct Row { uint8_t id; uint16_t wired; const wchar_t* name; };
    static const Row rows[] = {
        {0x01, 0x3065, L"Bloody R72 Ultra"}, {0x02, 0x3066, L"Bloody R72 Pro"},
        {0x03, 0x3067, L"Bloody R73 Ultra"}, {0x04, 0x3068, L"Bloody R73 Pro"},
        {0x0B, 0x3046, L"Bloody R72 Ultra Duo"}, {0x0C, 0x3047, L"Bloody R72 Pro Duo"},
        {0x0F, 0x3050, L"Bloody R73 Ultra Duo"}, {0x10, 0x3051, L"Bloody R73 Pro Duo"},
        {0x15, 0x3078, L"Bloody R72 Ultra Duo3"}, {0x16, 0x3079, L"Bloody R72 Pro Duo3"},
        {0x17, 0x3080, L"Bloody R73 Ultra Duo3"}, {0x18, 0x3081, L"Bloody R73 Pro Duo3"},
        {0x19, 0x3117, L"Bloody R76 Ultra Duo3"}, {0x1A, 0x3118, L"Bloody R76 Pro Duo3"},
        {0x1C, 0x3154, L"Bloody R72A2 Ultra"}, {0x32, 0x3082, L"Bloody R72 Ultra3"},
        {0x33, 0x3083, L"Bloody R72 Pro3"}, {0x34, 0x3084, L"Bloody R73 Ultra3"},
        {0x35, 0x3085, L"Bloody R73 Pro3"}, {0x36, 0x3115, L"Bloody R76 Ultra3"},
        {0x37, 0x3116, L"Bloody R76 Pro3"}, {0x38, 0x3139, L"Bloody R77 Ultra3"},
        {0x40, 0x2149, L"Bloody R73-61F Ultra"}, {0x41, 0x2150, L"Bloody R73-61F Pro"},
        {0x42, 0x1149, L"Bloody R72 Ultra+60E"}, {0x43, 0x1150, L"Bloody R72 Pro+60E"},
        {0x44, 0x3165, L"Bloody R72 Ultra3"}, {0x45, 0x3172, L"Bloody R72 Ultra Duo"},
    };
    for (auto& row : rows)
        if ((model && row.id == model) || (wired && row.wired == wired)) return row.name;
    return L"Bloody Wireless Mouse";
}

void BloodyOne(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, uint16_t pid, bool receiver) {
    if (!Live() || poll::Taken(claimed, 0x1956, pid)) return;
    auto cmd = Cols(all, 0x1956, pid, [](const HidInfo& c) {
        return c.usagePage == 0xFF02 && c.usage == 1 && c.featureLength == 9 && (c.inputLength == 65 || c.inputLength == 64);
    });
    auto note = Cols(all, 0x1956, pid, [](const HidInfo& c) {
        return c.usagePage == 0xFF01 && c.usage == 1 && c.inputLength == 8;
    });
    if (cmd.empty() || note.empty()) return;
    Hid link(OpenCol(*cmd[0], true));
    Hid ear(OpenCol(*note[0], true));
    if (link.bad() || ear.bad()) return;
    uint8_t model = 0;
    if (receiver) {
        std::vector<uint8_t> fw;
        if (!SetFeat(link.h, *cmd[0], {0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7F})) return;
        int64_t end = NowMs() + 250;
        bool got = false;
        while (NowMs() < end) {
            if (!ReadRep(link.h, 80, 65, fw)) break;
            if (fw.size() >= 6 && fw[0] == 0x80) { got = true; break; }
        }
        if (!got || fw[5] == 0) { poll::Claim(claimed, 0x1956, pid); return; }
        model = fw[4];
    }
    if (!SetFeat(link.h, *cmd[0], {0x00, 0x80, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80})) return;
    int percent = -1;
    bool charging = false;
    int64_t end = NowMs() + 600;
    while (NowMs() < end) {
        std::vector<uint8_t> r;
        if (!ReadRep(ear.h, 80, 8, r) || r.size() < 3 || r[0] != 0x06) continue;
        if (r[1] == 0x56 && r[2] <= 100) { percent = r[2]; charging = r.size() > 3 && r[3] != 0; }
        if (r[1] == 0x58 && r.size() > 2 && r[2] != 0) charging = true;
        if (r[1] == 0x55 && r.size() > 2 && r[2] == 0xBB && percent >= 0) break;
    }
    if (percent < 0) { if (receiver) poll::Claim(claimed, 0x1956, pid); return; }
    const wchar_t* name = BloodyName(model, receiver ? 0 : pid);
    Hit(found, claimed, 0x1956, pid, std::wstring(L"bloody:") + Hex(receiver ? model : pid), name, L"mouse", percent, charging, receiver ? L"2.4 GHz" : L"USB");
}

void Bloody(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    const uint16_t wired[] = {0x3065, 0x3066, 0x3067, 0x3068, 0x3046, 0x3047, 0x3050, 0x3051, 0x3078, 0x3079, 0x3080, 0x3081, 0x3117, 0x3118, 0x3154, 0x3082, 0x3083, 0x3084, 0x3085, 0x3115, 0x3116, 0x3139, 0x2149, 0x2150, 0x1149, 0x1150, 0x3165, 0x3172};
    const uint16_t rx[] = {0x3031, 0x3064, 0x3088, 0x2088};
    for (uint16_t pid : wired) BloodyOne(all, found, claimed, pid, false);
    for (uint16_t pid : rx) BloodyOne(all, found, claimed, pid, true);
}

}  // namespace

int XiaomiByte(const std::vector<uint8_t>& b) {
    if (b.size() >= 5 && b[0] == 0x00 && b[1] == 0x16 && b[2] == 0x02 && b[3] == 0x01) return b[4];
    if (b.size() >= 4 && b[0] == 0x16 && b[1] == 0x02 && b[2] == 0x01) return b[3];
    return -1;
}

void Xiaomi(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed) {
    for (uint16_t pid : { (uint16_t)0x5111, (uint16_t)0x5110 }) {
        if (!Live() || poll::Taken(claimed, 0x2717, pid)) continue;
        auto cols = Cols(all, 0x2717, pid, [](const HidInfo& c) {
            return c.usagePage == 0xFFEF && c.usage == 0 && c.featureLength >= 64;
        });
        for (auto* col : cols) {
            if (ContainsI(col->product, L"combo") || ContainsI(col->product, L"keyboard and mouse") || ContainsI(col->product, L"键鼠"))
                continue;
            Hid dev(OpenCol(*col, false));
            if (dev.bad()) continue;
            std::vector<uint8_t> tx(64);
            tx[0] = 0x05;
            tx[1] = 0x01;
            tx[2] = 0x16;
            if (!poll::SetFeature(dev.h, tx.data(), 64)) continue;
            Sleep(50);
            std::vector<uint8_t> rx;
            bool hit = false;
            for (int i = 0; i < 5 && Live(); i++) {
                if (i) Sleep(50);
                if (!poll::GetFeature(dev.h, 0x05, 64, rx) || rx.size() < 6) continue;
                if ((rx[1] >> 4) == 1) continue;
                if (rx[2] == 0x16 && rx[3] == 3 && rx[5] <= 100) hit = true;
                break;
            }
            if (!hit) continue;
            std::wstring name = col->product.empty() ? L"Xiaomi mouse" : col->product;
            wchar_t key[32];
            swprintf(key, 32, L"xiaomi-mouse:%X", pid);
            Hit(found, claimed, 0x2717, pid, key, name, L"mouse", rx[5], rx[4] == 2, pid == 0x5110 ? L"USB" : L"2.4 GHz", rx[4] == 4);
            break;
        }
    }
    if (!Live() || poll::Taken(claimed, 0x2717, 0x50FC)) return;
    auto cols = Cols(all, 0x2717, 0x50FC, [](const HidInfo& c) {
        return poll::Iface(c.path) == 2 && c.usagePage == 0xFF03 && c.usage == 0 && c.inputLength == 33 && c.outputLength == 33;
    });
    if (cols.size() != 1) return;
    Hid dev(OpenCol(*cols[0], true));
    if (dev.bad()) return;
    std::vector<uint8_t> body;
    if (!Ask(dev.h, {0x00, 0x00, 0x16}, 33, 500, [](const std::vector<uint8_t>& b) {
            int n = XiaomiByte(b);
            return n >= 1 && n <= 100;
        }, body))
        return;
    int percent = XiaomiByte(body);
    std::wstring name = cols[0]->product.empty() ? L"Xiaomi mouse" : cols[0]->product;
    Hit(found, claimed, 0x2717, 0x50FC, L"xiaomi-mouse:50FC", name, L"mouse", percent, false, L"2.4 GHz");
}

void MicePoll(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    g_deadline = deadline;
    auto run = [&](const char* name, const std::function<void()>& read) {
        if (!::Live(deadline)) return;
        try { read(); }
        catch (const std::exception& ex) { LogLine(std::string(name) + ": " + ex.what()); }
        catch (...) { LogLine(std::string(name) + " failed"); }
    };
    run("xiaomi", [&] { Xiaomi(all, found, claimed); });
    run("chimera", [&] { Chimera(all, found, claimed); });
    run("bloody", [&] { Bloody(all, found, claimed); });
    run("keychron", [&] { Keychron(all, found, claimed); });
    run("cherry", [&] { Cherry(all, found, claimed); });
    run("wobkey", [&] { Wobkey(all, found, claimed); });
    run("halo96", [&] { Halo96(all, found, claimed); });
    run("ichip", [&] { IChip(all, found, claimed); });
    run("atkkeyboard", [&] { AtkKeyboard(all, found, claimed); });
    run("atkserial", [&] { AtkSerial(found, claimed); });
    run("mercury", [&] { Mercury(all, found, claimed); });
    run("redragon", [&] { Redragon(all, found, claimed); });
    run("rk", [&] { RoyalKludge(all, found, claimed); });
    run("rapoo", [&] { Rapoo(all, found, claimed); });
    run("finalmouse", [&] { Finalmouse(all, found, claimed); });
    run("rawm", [&] { Rawm(all, found, claimed); });
    run("vaxee", [&] { Vaxee(all, found, claimed); });
    run("wlmouse", [&] { Wlmouse(all, found, claimed); });
    run("scyrox", [&] { Scyrox(all, found, claimed); });
    run("endgame", [&] { Endgame(all, found, claimed); });
    run("endgamewe", [&] { EndgameWe(all, found, claimed); });
    run("arbiter", [&] { Arbiter(all, found, claimed); });
    run("crociris", [&] { Crociris(all, found, claimed); });
    run("dareu", [&] { Dareu(all, found, claimed); });
    run("eweadn", [&] { Eweadn(all, found, claimed); });
    run("piao", [&] { Piao(all, found, claimed); });
    run("zenith", [&] { Zenith(all, found, claimed); });
    run("areson", [&] { Areson(all, found, claimed); });
    run("msi", [&] { Msi(all, found, claimed); });
    run("mchose", [&] { Mchose(all, found, claimed); });
    run("mchosea5", [&] { MchoseA5(all, found, claimed); });
    run("mchosemodern", [&] { MchoseModern(all, found, claimed); });
    run("mchosekb", [&] { MchoseKeyboard(all, found, claimed); });
    run("v9turbo", [&] { MchoseV9Turbo(all, found, claimed); });
    run("v9pro2", [&] { MchoseHeadset(all, found, claimed); });
    run("vgnzhou", [&] { VgnZhou(all, found, claimed); });
    run("vgnturbo", [&] { VgnTurbo(all, found, claimed); });
    run("aj139", [&] { Ajazz139(all, found, claimed); });
    run("vgn", [&] { VgnClient(all, found, claimed); });
    run("rongyuan", [&] { Rongyuan(all, found, claimed); });
    run("fantech", [&] { Fantech(all, found, claimed); });
    run("dexp", [&] { Dexp(all, found, claimed); });
    run("solakaka", [&] { Solakaka(all, found, claimed); });
    run("niceboy", [&] { Niceboy(all, found, claimed); });
    run("ak992", [&] { AjazzAk992(all, found, claimed); });
    run("aj200", [&] { AjazzAj200(all, found, claimed); });
    run("fefc", [&] { SonixFefc(all, found, claimed); });
    run("f99", [&] { AulaF99(all, found, claimed); });
    run("fnatic", [&] { Fnatic(all, found, claimed); });
    run("x23", [&] { EweadnX23(all, found, claimed); });
    run("viadongle", [&] { ViaDongle(all, found, claimed); });
    run("sonix", [&] { Sonix(all, found, claimed); });
    run("misc", [&] { Misc(all, found, claimed); });
    run("hecate", [&] { Hecate(all, found, claimed); });
    run("modeli2", [&] { ModelI2(all, found, claimed); });
    run("hub5565", [&] { Hub5565(all, found, claimed); });
}
