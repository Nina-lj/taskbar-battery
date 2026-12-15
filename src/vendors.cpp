#include "app.h"

// Read-only battery queries. Report bytes, VID/PID, checksums, and offsets match VendorBattery.cs.
namespace {

constexpr uint8_t kSw = 0x0D;

std::wstring Hex4(uint16_t v) {
    static const wchar_t* k = L"0123456789ABCDEF";
    std::wstring s(4, L'0');
    s[0] = k[(v >> 12) & 0xF];
    s[1] = k[(v >> 8) & 0xF];
    s[2] = k[(v >> 4) & 0xF];
    s[3] = k[v & 0xF];
    return s;
}

wchar_t Low(wchar_t c) { return c >= L'A' && c <= L'Z' ? wchar_t(c - L'A' + L'a') : c; }

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = Low(c);
    return s;
}

bool ContainsI(const std::wstring& s, const wchar_t* word) {
    size_t n = 0;
    while (word[n]) ++n;
    if (n == 0 || s.size() < n) return false;
    for (size_t i = 0; i + n <= s.size(); ++i) {
        size_t j = 0;
        for (; j < n; ++j)
            if (Low(s[i + j]) != Low(word[j])) break;
        if (j == n) return true;
    }
    return false;
}

bool Starts(const std::wstring& s, const wchar_t* p) {
    size_t n = 0;
    while (p[n]) ++n;
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i)
        if (s[i] != p[i]) return false;
    return true;
}

bool StartsI(const std::wstring& s, const wchar_t* p) {
    size_t n = 0;
    while (p[n]) ++n;
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i)
        if (Low(s[i]) != Low(p[i])) return false;
    return true;
}

std::wstring KindOf(const std::wstring& name) {
    if (ContainsI(name, L"headphone") || ContainsI(name, L"headset") || ContainsI(name, L"earbud") ||
        ContainsI(name, L"airpod") || ContainsI(name, L"buds") || ContainsI(name, L"耳机") ||
        ContainsI(name, L"arctis") || ContainsI(name, L"cloud") || ContainsI(name, L"void") ||
        ContainsI(name, L"virtuoso"))
        return L"headset";
    if (ContainsI(name, L"keyboard") || ContainsI(name, L"键盘")) return L"keyboard";
    if (ContainsI(name, L"mouse") || ContainsI(name, L"鼠标")) return L"mouse";
    if (ContainsI(name, L"controller") || ContainsI(name, L"gamepad") || ContainsI(name, L"手柄")) return L"gamepad";
    return L"bluetooth";
}

int Clamp(int n) { return n < 0 ? 0 : n > 100 ? 100 : n; }

int Map(int value, int min, int max) {
    if (max <= min) return Clamp(value);
    return Clamp((value - min) * 100 / (max - min));
}

template <size_t N>
bool IsPid(uint16_t pid, const uint16_t (&xs)[N]) {
    for (uint16_t x : xs)
        if (x == pid) return true;
    return false;
}

template <size_t N>
int Curve(int mv, const int (&volts)[N], const int (&percent)[N]) {
    if (mv >= volts[0]) return percent[0];
    if (mv <= volts[N - 1]) return percent[N - 1];
    for (size_t i = 1; i < N; ++i) {
        if (mv > volts[i]) {
            int span = volts[i - 1] - volts[i];
            if (span == 0) return percent[i];
            return percent[i - 1] + (percent[i] - percent[i - 1]) * (volts[i - 1] - mv) / span;
        }
    }
    return percent[N - 1];
}

int LiIon(int mv) {
    static const int v[] = {4186, 4067, 3989, 3922, 3859, 3811, 3778, 3751, 3717, 3671, 3646, 3579, 3500};
    static const int p[] = {100, 90, 80, 70, 60, 50, 40, 30, 20, 10, 5, 2, 0};
    return Curve(mv, v, p);
}

int HeadsetVolts(uint16_t pid, int mv) {
    static const int defv[] = {4100, 3850, 3780, 3730, 3650, 3300};
    static const int defp[] = {100, 50, 30, 20, 5, 0};
    static const int a5v[] = {4175, 4127, 4086, 4054, 4001, 3968, 3944, 3914, 3875, 3840, 3818,
        3800, 3783, 3771, 3759, 3744, 3725, 3695, 3675, 3630, 3341};
    static const int a5p[] = {100, 95, 90, 85, 80, 75, 70, 65, 60, 55, 50, 45, 40, 35, 30, 25, 20, 15, 10, 5, 0};
    static const int aav[] = {4102, 4046, 3993, 3950, 3915, 3877, 3838, 3809, 3789, 3772, 3758,
        3747, 3736, 3722, 3707, 3687, 3661, 3644, 3548, 3426, 3293};
    static const int aap[] = {100, 95, 90, 85, 80, 75, 70, 65, 60, 55, 50, 45, 40, 35, 30, 25, 20, 15, 10, 5, 0};
    if (pid == 0x0AB5) return Curve(mv, a5v, a5p);
    if (pid == 0x0AAA || pid == 0x0ABA) return Curve(mv, aav, aap);
    return Curve(mv, defv, defp);
}

std::wstring Physical(const std::wstring& path) {
    std::wstring text = Lower(path);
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

void Drain(HANDLE h) {
    if (!h || h == INVALID_HANDLE_VALUE) return;
    for (int i = 0; i < 4; ++i) {
        std::vector<uint8_t> scratch;
        if (!poll::ReadBody(h, 1, scratch)) break;
    }
}

struct Link {
    HANDLE h = INVALID_HANDLE_VALUE;
    Link() = default;
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;
    ~Link() {
        if (h != INVALID_HANDLE_VALUE) poll::Close(h);
    }
    bool Open(const HidInfo& info, bool overlapped) {
        h = poll::Open(info, overlapped);
        return h != INVALID_HANDLE_VALUE;
    }
};

void Publish(std::vector<Device>& found, ClaimSet& claimed, uint16_t vid, uint16_t pid, const Device& d) {
    poll::Add(found, claimed, vid, pid, d.key, d.name, d.kind, d.percent, d.charging, d.via, d.full, d.live);
}

// ---- Logitech HID++ ----------------------------------------------------------------------------

struct Hidpp {
    static constexpr uint8_t Sw = kSw;
    HANDLE sh = INVALID_HANDLE_VALUE;
    HANDLE lh = INVALID_HANDLE_VALUE;

    Hidpp() = default;
    Hidpp(const Hidpp&) = delete;
    Hidpp& operator=(const Hidpp&) = delete;
    ~Hidpp() { Close(); }

    void Close() {
        if (sh != INVALID_HANDLE_VALUE) {
            poll::Close(sh);
            sh = INVALID_HANDLE_VALUE;
        }
        if (lh != INVALID_HANDLE_VALUE) {
            poll::Close(lh);
            lh = INVALID_HANDLE_VALUE;
        }
    }

    bool Open(const HidInfo* s, const HidInfo* l) {
        if (s) sh = poll::Open(*s, true);
        if (l) lh = poll::Open(*l, true);
        if (sh == INVALID_HANDLE_VALUE) sh = INVALID_HANDLE_VALUE;
        if (lh == INVALID_HANDLE_VALUE) lh = INVALID_HANDLE_VALUE;
        return sh != INVALID_HANDLE_VALUE || lh != INVALID_HANDLE_VALUE;
    }

    int Request(uint8_t index, uint8_t b2, uint8_t b3, const uint8_t* args, int argc, bool forceShort, int timeoutMs,
        std::vector<uint8_t>& payload, uint8_t& err) {
        payload.clear();
        err = 0;
        bool useLong = lh != INVALID_HANDLE_VALUE && !forceShort;
        HANDLE link = useLong ? lh : sh;
        if (link == INVALID_HANDLE_VALUE) return -1;
        uint8_t msg[20] = {};
        int len = useLong ? 20 : 7;
        msg[0] = useLong ? 0x11 : 0x10;
        msg[1] = index;
        msg[2] = b2;
        msg[3] = b3;
        for (int i = 0; i < argc && 4 + i < len; ++i) msg[4 + i] = args[i];
        if (sh != INVALID_HANDLE_VALUE) Drain(sh);
        if (lh != INVALID_HANDLE_VALUE) Drain(lh);
        if (!poll::Write(link, msg, len, len)) return -1;
        int64_t end = NowMs() + timeoutMs;
        while (NowMs() < end) {
            HANDLE sides[2] = {lh, sh};
            for (HANDLE side : sides) {
                if (side == INVALID_HANDLE_VALUE) continue;
                int left = (int)(end - NowMs());
                if (left <= 0) continue;
                std::vector<uint8_t> got;
                if (!poll::ReadBody(side, left < 20 ? left : 20, got)) continue;
                uint8_t buf[64] = {};
                size_t n = got.size() < 64 ? got.size() : 64;
                for (size_t i = 0; i < n; ++i) buf[i] = got[i];
                if ((buf[0] != 0x10 && buf[0] != 0x11) || buf[1] != index) continue;
                if (buf[2] == b2 && buf[3] == b3) {
                    payload.assign(buf + 4, buf + 64);
                    return 1;
                }
                if ((buf[2] == 0xFF || buf[2] == 0x8F) && buf[3] == b2 && buf[4] == b3) {
                    err = buf[5];
                    return 0;
                }
            }
        }
        return -1;
    }

    bool Call(uint8_t index, uint8_t feature, uint8_t fn, const uint8_t* args, int argc, std::vector<uint8_t>& payload) {
        uint8_t err = 0;
        return Request(index, feature, (uint8_t)((fn << 4) | Sw), args, argc, false, 500, payload, err) == 1;
    }

    bool Feature(uint8_t index, uint16_t id, uint8_t& feat) {
        uint8_t args[2] = {(uint8_t)(id >> 8), (uint8_t)id};
        std::vector<uint8_t> p;
        if (!Call(index, 0, 0, args, 2, p) || p.empty() || p[0] == 0) return false;
        feat = p[0];
        return true;
    }

    bool Ping(uint8_t index, int timeoutMs, uint8_t& proto) {
        proto = 0;
        uint8_t err = 0;
        return PingResult(index, timeoutMs, err, proto) == 1;
    }

    int PingResult(uint8_t index, int timeoutMs, uint8_t& err, uint8_t& proto) {
        err = 0;
        proto = 0;
        uint8_t args[3] = {0, 0, 0x5A};
        std::vector<uint8_t> payload;
        int rc = Request(index, 0x00, (uint8_t)(0x10 | Sw), args, 3, false, timeoutMs, payload, err);
        if (rc == 1 && !payload.empty()) proto = payload[0];
        return rc;
    }

    bool ReadBattery20(uint8_t index, uint16_t pid, int& percent, bool& charging, bool& full) {
        percent = -1;
        charging = false;
        full = false;
        uint8_t feat = 0;
        std::vector<uint8_t> p;
        if (Feature(index, 0x1004, feat) && Call(index, feat, 1, nullptr, 0, p) && p.size() >= 3) {
            int soc = p[0], level = p[1], state = p[2];
            percent = (soc > 0 && soc <= 100) ? soc : (level & 8) != 0 ? 100 : (level & 4) != 0 ? 60 : (level & 2) != 0 ? 20 : 5;
            charging = state == 1 || state == 2 || state == 3;
            full = state == 3;
            return percent >= 0 && percent <= 100;
        }
        if (Feature(index, 0x1000, feat) && Call(index, feat, 0, nullptr, 0, p) && p.size() >= 3) {
            int state = p[2];
            charging = state >= 1 && state <= 4;
            full = state == 3;
            percent = p[0] <= 100 ? p[0] : -1;
            if (percent == 0 && state == 3) percent = 100;
            return percent >= 0 && percent <= 100;
        }
        if (Feature(index, 0x1001, feat) && Call(index, feat, 0, nullptr, 0, p) && p.size() >= 3) {
            int mv = (p[0] << 8) | p[1];
            charging = (p[2] & 0x80) != 0;
            if (mv == 0) return false;
            percent = LiIon(mv);
            return true;
        }
        if (Feature(index, 0x1F20, feat) && Call(index, feat, 0, nullptr, 0, p) && p.size() >= 3) {
            int mv = (p[0] << 8) | p[1];
            charging = p[2] == 0x03;
            if (mv == 0) return false;
            percent = HeadsetVolts(pid, mv);
            return true;
        }
        return false;
    }

    bool ReadBattery10(uint8_t index, int& percent, bool& charging) {
        percent = -1;
        charging = false;
        std::vector<uint8_t> p;
        uint8_t err = 0;
        if (Request(index, 0x81, 0x0D, nullptr, 0, true, 400, p, err) == 1 && p.size() >= 3 && p[0] > 0 && p[0] <= 100) {
            percent = p[0];
            charging = p[2] >= 0x21 && p[2] <= 0x26;
            return true;
        }
        if (Request(index, 0x81, 0x07, nullptr, 0, true, 400, p, err) == 1 && p.size() >= 2 && p[0] > 0) {
            static const int steps[] = {0, 5, 10, 20, 35, 50, 75, 100};
            percent = steps[p[0] < 7 ? p[0] : 7];
            charging = p[1] >= 0x21 && p[1] <= 0x26;
            return true;
        }
        return false;
    }

    void ReadName(uint8_t index, const std::wstring& current, std::wstring& name, std::wstring& kind) {
        name.clear();
        kind.clear();
        uint8_t feature = 0;
        if (!Feature(index, 0x0005, feature)) return;
        std::vector<uint8_t> p;
        if (!Call(index, feature, 0, nullptr, 0, p) || p.empty()) return;
        int len = p[0];
        std::vector<uint8_t> text;
        while ((int)text.size() < len) {
            uint8_t off = (uint8_t)text.size();
            if (!Call(index, feature, 1, &off, 1, p) || p.empty()) break;
            size_t before = text.size();
            for (uint8_t ch : p) {
                if ((int)text.size() >= len || ch == 0) break;
                text.push_back(ch);
            }
            if (text.size() == before) break;
        }
        if (!text.empty()) {
            std::wstring raw;
            raw.reserve(text.size());
            for (uint8_t ch : text) raw.push_back(ch < 128 ? (wchar_t)ch : L'?');
            if (!(StartsI(raw, L"Logitech") || Starts(raw, L"G ") || Starts(raw, L"MX"))) raw = L"Logitech " + raw;
            name = raw;
        }
        if (Call(index, feature, 2, nullptr, 0, p) && !p.empty()) {
            switch (p[0]) {
            case 0x00:
            case 0x02: kind = L"keyboard"; break;
            case 0x03:
            case 0x04:
            case 0x05: kind = L"mouse"; break;
            case 0x08: kind = L"headset"; break;
            case 0x0B:
            case 0x0C: kind = L"gamepad"; break;
            default: kind = KindOf(!name.empty() ? name : current); break;
            }
        }
    }

    std::wstring UnitId(uint8_t index) {
        uint8_t feature = 0;
        if (!Feature(index, 0x0003, feature)) return L"";
        std::vector<uint8_t> p;
        if (!Call(index, feature, 0, nullptr, 0, p) || p.size() < 5) return L"";
        if (p[1] == 0 && p[2] == 0 && p[3] == 0 && p[4] == 0) return L"";
        return Hex4((uint16_t)((p[1] << 8) | p[2])) + Hex4((uint16_t)((p[3] << 8) | p[4]));
    }
};

struct LogiKeep {
    uint16_t pid = 0;
    std::wstring suffix;
    uint8_t index = 0;
    Device device;
};
std::vector<LogiKeep> g_logi;

void RememberLogi(uint16_t pid, const std::wstring& suffix, uint8_t index, const Device& device) {
    for (auto& row : g_logi)
        if (row.pid == pid && row.suffix == suffix && row.index == index) {
            row.device = device;
            return;
        }
    g_logi.push_back({pid, suffix, index, device});
}

bool PollLogitech(uint16_t pid, const std::vector<const HidInfo*>& shorts, const std::vector<const HidInfo*>& longs,
    const std::wstring& suffix, bool passthrough, std::vector<Device>& found, ClaimSet& claimed) {
    if (shorts.empty() && longs.empty()) return false;
    Hidpp link;
    if (!link.Open(shorts.empty() ? nullptr : shorts[0], longs.empty() ? nullptr : longs[0])) return false;
    const HidInfo* sample = !longs.empty() ? longs[0] : shorts[0];
    std::wstring product = sample->product;
    bool receiver = ContainsI(product, L"Receiver");
    std::wstring path = Lower(sample->path);
    bool bluetooth = path.find(L"{00001812-") != std::wstring::npos || path.find(L"{00001124-") != std::wstring::npos;
    uint8_t ver = 0;
    bool direct = false;
    if (!passthrough) {
        if (bluetooth) direct = true;
        else if (!receiver && link.Ping(0xFF, 400, ver) && ver >= 2) direct = true;
    }
    uint8_t indices[6];
    int nidx;
    if (passthrough) {
        indices[0] = 1;
        nidx = 1;
    } else if (direct) {
        indices[0] = 0xFF;
        nidx = 1;
    } else {
        for (int i = 0; i < 6; ++i) indices[i] = (uint8_t)(i + 1);
        nidx = 6;
    }
    bool any = false;
    for (int i = 0; i < nidx; ++i) {
        uint8_t index = indices[i];
        uint8_t err = 0, proto = 0;
        int ping = link.PingResult(index, index == 0xFF ? 400 : 700, err, proto);
        if (ping == 1 && proto >= 2) {
            Device device;
            device.key = L"logi:" + Hex4(pid) + suffix + L":" + std::to_wstring(index);
            device.name = index == 0xFF && !product.empty() ? product : std::wstring(L"Logitech 无线设备");
            device.via = index == 0xFF ? L"USB / 蓝牙" : L"罗技接收器";
            device.live = true;
            std::wstring named, kind;
            link.ReadName(index, device.name, named, kind);
            if (!named.empty()) device.name = named;
            if (!kind.empty()) device.kind = kind;
            int percent = -1;
            bool charging = false, full = false;
            if (!link.ReadBattery20(index, pid, percent, charging, full)) continue;
            std::wstring unit = link.UnitId(index);
            if (!unit.empty()) device.key = L"logi:unit:" + unit;
            if (device.kind.empty() || device.kind == L"bluetooth") device.kind = KindOf(device.name);
            if (device.kind.empty()) device.kind = KindOf(device.name);
            device.percent = percent;
            device.charging = charging;
            device.full = full;
            RememberLogi(pid, suffix, index, device);
            Publish(found, claimed, 0x046D, pid, device);
            any = true;
        } else if (ping == 0 && err == 0x01) {
            int percent = -1;
            bool charging = false;
            if (!link.ReadBattery10(index, percent, charging)) continue;
            Device device;
            device.key = L"logi:" + Hex4(pid) + suffix + L":" + std::to_wstring(index);
            device.name = !product.empty() ? product : std::wstring(L"Logitech 无线设备");
            device.kind = KindOf(product);
            device.percent = percent;
            device.charging = charging;
            device.live = true;
            device.via = L"罗技接收器";
            RememberLogi(pid, suffix, index, device);
            Publish(found, claimed, 0x046D, pid, device);
            any = true;
        }
    }
    for (auto& row : g_logi) {
        if (row.pid != pid || row.suffix != suffix || row.device.percent < 0) continue;
        bool fresh = false;
        for (auto& have : found)
            if (have.key == row.device.key) fresh = true;
        if (fresh) continue;
        Device asleep = row.device;
        asleep.live = false;
        Publish(found, claimed, 0x046D, pid, asleep);
        any = true;
    }
    return any;
}

void ReadLogitech(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    std::vector<uint16_t> pids;
    for (auto& c : all) {
        if (c.vid != 0x046D) continue;
        bool seen = false;
        for (auto p : pids)
            if (p == c.pid) seen = true;
        if (!seen) pids.push_back(c.pid);
    }
    for (uint16_t pid : pids) {
        if (!Live(deadline)) return;
        bool passthrough = pid == 0xC54F;
        std::vector<const HidInfo*> shorts, longs;
        for (auto& c : all) {
            if (c.vid != 0x046D || c.pid != pid) continue;
            bool shortOk = c.outputLength == 7 && ((c.usagePage == 0xFF00 && c.usage == 0x0001) ||
                (passthrough && c.usagePage == 0xFF43 && c.usage == 0x0301));
            bool longOk = c.outputLength == 20 && ((c.usagePage == 0xFF00 && c.usage == 0x0002) ||
                (c.usagePage == 0xFF43 && (c.usage == 0x0202 || (passthrough && c.usage == 0x0302))));
            if (shortOk) shorts.push_back(&c);
            if (longOk) longs.push_back(&c);
        }
        std::vector<std::wstring> groups;
        auto consider = [&](const HidInfo* c) {
            std::wstring g = Physical(c->path);
            for (auto& e : groups)
                if (e == g) return;
            groups.push_back(std::move(g));
        };
        for (auto* c : shorts) consider(c);
        for (auto* c : longs) consider(c);
        bool any = false;
        for (size_t g = 0; g < groups.size(); ++g) {
            std::vector<const HidInfo*> gs, gl;
            for (auto* c : shorts)
                if (Physical(c->path) == groups[g]) gs.push_back(c);
            for (auto* c : longs)
                if (Physical(c->path) == groups[g]) gl.push_back(c);
            std::wstring suffix = g == 0 ? L"" : L"#" + std::to_wstring(g + 1);
            if (PollLogitech(pid, gs, gl, suffix, passthrough, found, claimed)) any = true;
        }
        if (any) poll::Claim(claimed, 0x046D, pid);
    }
    for (auto it = g_logi.begin(); it != g_logi.end();) {
        bool present = false;
        for (auto pid : pids)
            if (pid == it->pid) present = true;
        if (!present) it = g_logi.erase(it);
        else ++it;
    }
}

// ---- Razer --------------------------------------------------------------------------------------

struct RazerSlot {
    uint16_t pid;
    uint8_t tid;
    bool active;
};

enum class Rz { Ok, Offline, Unsupported, NoReply };

Rz RazerCommand(HANDLE link, uint8_t tid, uint8_t cls, uint8_t id, uint8_t size, std::vector<uint8_t>& args, uint8_t first = 0) {
    args.clear();
    uint8_t rep[91] = {};
    uint8_t* body = rep + 1;
    body[1] = tid;
    body[5] = size;
    body[6] = cls;
    body[7] = id;
    body[8] = first;
    uint8_t crc = 0;
    for (int i = 2; i < 88; ++i) crc ^= body[i];
    body[88] = crc;
    bool slotQuery = cls == 0x00 && id == 0xBF;
    bool send = true;
    Rz result = Rz::NoReply;
    for (int attempt = 0; attempt < (slotQuery ? 4 : 8); ++attempt) {
        if (send && !poll::SetFeature(link, rep, 91)) return Rz::NoReply;
        ::Sleep(slotQuery ? 5 : (attempt == 0 ? 15 : 40));
        send = true;
        result = Rz::NoReply;
        std::vector<uint8_t> resp;
        if (!poll::GetFeature(link, 0, 91, resp) || resp.size() < 91) continue;
        const uint8_t* answer = resp.data() + 1;
        uint8_t check = 0;
        for (int i = 2; i < 88; ++i) check ^= answer[i];
        if (answer[1] != tid || answer[2] != 0 || answer[3] != 0 || answer[4] != 0 || answer[5] != size ||
            answer[6] != cls || answer[7] != id || answer[88] != check)
            continue;
        if (answer[0] == 0x01) { send = false; continue; }
        if (answer[0] == 0x02) {
            args.assign(answer + 8, answer + 88);
            return Rz::Ok;
        }
        if (answer[0] == 0x04) { result = Rz::Offline; continue; }
        if (answer[0] == 0x03 || answer[0] == 0x05) return Rz::Unsupported;
    }
    return result;
}

bool RazerSlots(HANDLE link, std::vector<RazerSlot>& slots) {
    slots.clear();
    std::vector<uint8_t> args;
    if (RazerCommand(link, 0x1F, 0x00, 0xBF, 0x31, args, 0x10) != Rz::Ok || args.size() < 7 || args[0] != 2) return false;
    if (args[1] > 1 || args[4] > 1) return false;
    uint16_t a = (uint16_t)((args[2] << 8) | args[3]);
    uint16_t b = (uint16_t)((args[5] << 8) | args[6]);
    if (a == 0 || b == 0 || a == 0xFFFF || b == 0xFFFF || a == b) return false;
    slots.push_back({a, 0x1F, args[1] == 1});
    slots.push_back({b, 0x9F, args[4] == 1});
    return true;
}

bool Basilisk(uint16_t pid) { return pid == 0x0086 || pid == 0x0088 || pid == 0x007E; }

std::wstring RazerTitle(uint16_t pid, const std::wstring& product, bool mouse) {
    if (Basilisk(pid)) return L"Basilisk Ultimate";
    if (!product.empty() && product != L"Razer 鼠标" && product != L"Razer 键盘") return product;
    return mouse ? L"Razer 鼠标" : L"Razer 键盘";
}

struct RazerLast { Device device; std::wstring path; };
std::vector<RazerLast> g_razer;

void RememberRazer(const std::wstring& path, const Device& device) {
    for (auto& row : g_razer)
        if (row.device.key == device.key) { row.path = path; row.device = device; return; }
    g_razer.push_back({device, path});
}

void ReadRazer(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (auto it = g_razer.begin(); it != g_razer.end();) {
        bool present = false;
        for (auto& col : all)
            if (col.path == it->path) present = true;
        if (present) { ++it; continue; }
        it = g_razer.erase(it);
    }
    for (auto& col : all) {
        if (col.vid != 0x1532 || col.featureLength != 91) continue;
        if (!Live(deadline)) return;
        Link link;
        if (!link.Open(col, false)) continue;
        std::vector<uint8_t> args;
        std::vector<RazerSlot> slots;
        bool published = false;
        if (RazerSlots(link.h, slots)) {
            for (auto& slot : slots) {
                Rz got = slot.active ? RazerCommand(link.h, slot.tid, 0x07, 0x80, 0x02, args) : Rz::Offline;
                if (got != Rz::Ok || args.size() < 2) continue;
                std::vector<uint8_t> ch;
                bool charging = RazerCommand(link.h, slot.tid, 0x07, 0x84, 0x02, ch) == Rz::Ok && ch.size() > 1 && ch[1] == 1;
                Device device;
                device.key = L"razer:" + Hex4(slot.pid);
                device.name = RazerTitle(Basilisk(col.pid) ? col.pid : slot.pid, L"", slot.tid == 0x1F);
                device.kind = slot.tid == 0x1F ? L"mouse" : L"keyboard";
                device.percent = Clamp((args[1] * 100 + 127) / 255);
                device.charging = charging;
                device.live = true;
                device.via = slot.pid == 0x0086 || col.pid == 0x0086 ? L"USB" : L"雷蛇接收器";
                RememberRazer(col.path, device);
                Publish(found, claimed, col.vid, col.pid, device);
                published = true;
            }
            if (published) {
                poll::Claim(claimed, col.vid, col.pid);
                continue;
            }
        }
        uint8_t tids[] = {0x1F, 0x3F, 0xFF, 0x08, 0x9F};
        bool offline = false;
        for (uint8_t tid : tids) {
            Rz got = RazerCommand(link.h, tid, 0x07, 0x80, 0x02, args);
            if (got == Rz::Offline) { offline = true; continue; }
            if (got != Rz::Ok || args.size() < 2) continue;
            std::vector<uint8_t> ch;
            bool charging = RazerCommand(link.h, tid, 0x07, 0x84, 0x02, ch) == Rz::Ok && ch.size() > 1 && ch[1] == 1;
            std::wstring name = RazerTitle(col.pid, col.product, KindOf(col.product) != L"keyboard");
            Device device;
            device.key = L"razer:" + Hex4(col.pid);
            device.name = name;
            device.kind = Basilisk(col.pid) ? L"mouse" : KindOf(name);
            device.percent = Clamp((args[1] * 100 + 127) / 255);
            device.charging = charging;
            device.live = true;
            device.via = col.pid == 0x0086 ? L"USB" : L"雷蛇接收器";
            RememberRazer(col.path, device);
            Publish(found, claimed, col.vid, col.pid, device);
            poll::Claim(claimed, col.vid, col.pid);
            published = true;
            break;
        }
        if (published || !offline) continue;
        for (auto& row : g_razer) {
            if (row.path != col.path || row.device.kind != L"mouse") continue;
            Device asleep = row.device;
            asleep.live = false;
            Publish(found, claimed, col.vid, col.pid, asleep);
            poll::Claim(claimed, col.vid, col.pid);
            break;
        }
    }
}

// ---- Glorious / Hitscan / G-Wolves -------------------------------------------------------------

std::wstring GloriousName(uint16_t vid, uint16_t pid) {
    if (vid == 0x258A && (pid == 0x2022 || pid == 0x2011)) return L"Glorious Model O Wireless";
    if (vid == 0x258A && (pid == 0x2023 || pid == 0x2012)) return L"Glorious Model D Wireless";
    if (vid == 0x258A && (pid == 0x2024 || pid == 0x2013)) return L"Glorious Model O- Wireless";
    if (vid == 0x258A && (pid == 0x2025 || pid == 0x2014)) return L"Glorious Model D- Wireless";
    if (vid == 0x258A && pid == 0x2033) return L"Glorious Model O 2 Wireless";
    if (vid == 0x258A && (pid == 0x2034 || pid == 0x2036 || pid == 0x201A)) return L"Glorious Model D 2 PRO";
    if (vid == 0x3770) return L"Hitscan Hyperlight";
    if (vid == 0x36A7) return L"WLMouse YING";
    return L"";
}

void ReadGlorious(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    struct Spec {
        uint16_t vid;
        const wchar_t* prefix;
        int delay;
    };
    static const Spec vendors[] = {
        {0x258A, L"glorious:", 50},
        {0x3770, L"hitscan:", 200},
        {0x33E4, L"gwolves:", 100},
        {0x36A7, L"wlmouse:", 100},
    };
    for (auto& vendor : vendors) {
        for (auto& col : all) {
            if (col.vid != vendor.vid || col.featureLength != 65) continue;
            if (!Live(deadline)) return;
            if (vendor.vid == 0x36A7 && (col.pid != 0xA874 || col.usagePage != 0xFFFF)) continue;
            Link link;
            if (!link.Open(col, false)) continue;
            bool awake = false;
            uint8_t percent = 0, charge = 0;
            for (int attempt = 0; attempt < 2; ++attempt) {
                uint8_t report[65] = {};
                report[3] = 0x02;
                report[4] = 0x02;
                report[6] = 0x83;
                if (!poll::SetFeature(link.h, report, 65)) break;
                ::Sleep(vendor.delay);
                std::vector<uint8_t> resp;
                if (!poll::GetFeature(link.h, 0, 65, resp) || resp.size() < 9 || resp[6] != 0x83 || (resp[1] & 0xF0) != 0xA0)
                    break;
                if (resp[1] == 0xA0 && attempt == 0) {
                    ::Sleep(400);
                    continue;
                }
                awake = resp[1] == 0xA1 && resp[8] <= 100;
                percent = resp[8];
                charge = resp[7];
                break;
            }
            if (!awake) continue;
            std::wstring known = GloriousName(vendor.vid, col.pid);
            std::wstring name = !known.empty() ? known : !col.product.empty() ? col.product : std::wstring(L"无线鼠标");
            Device device;
            device.key = std::wstring(vendor.prefix) + Hex4(col.pid);
            device.name = name;
            device.kind = !known.empty() ? std::wstring(L"mouse") : KindOf(name);
            device.percent = Clamp(percent == 0 ? 1 : percent);
            device.charging = charge == 0x01;
            device.live = true;
            device.via = L"2.4 GHz";
            Publish(found, claimed, col.vid, col.pid, device);
            poll::Claim(claimed, col.vid, col.pid);
        }
    }
}

// ---- SteelSeries --------------------------------------------------------------------------------

using SteelPoll = bool (*)(HANDLE, const HidInfo&, Device&);

bool NovaPid(uint16_t pid) {
    static const uint16_t ids[] = {0x220E, 0x2212, 0x2216, 0x2236, 0x2269, 0x226D, 0x2232, 0x2253, 0x230A, 0x2317,
        0x2202, 0x22A1, 0x227E, 0x2206, 0x2258, 0x229E, 0x22AD, 0x223A, 0x22A9, 0x227A, 0x22A4, 0x22A5, 0x220A, 0x22A7};
    return IsPid(pid, ids);
}

bool Aerox(uint16_t pid) {
    static const uint16_t ids[] = {0x1838, 0x183A, 0x1878, 0x187A, 0x1890, 0x1892, 0x1852, 0x1854, 0x185C, 0x185E,
        0x1858, 0x185A, 0x1840, 0x1842, 0x1848, 0x184A, 0x1860};
    return IsPid(pid, ids);
}

void Headset(Device& d, const std::wstring& key, const std::wstring& name, int percent, bool charging) {
    d.key = key;
    d.name = name;
    d.kind = L"headset";
    d.percent = percent;
    d.charging = charging;
    d.full = false;
    d.live = true;
    d.via = L"2.4 GHz";
}

bool SteelArctis1(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t req[] = {0x06, 0x12};
    std::vector<uint8_t> r;
    if (!poll::Ask(link, req, 2, col.outputLength, 800, [](const std::vector<uint8_t>& b) { return b.size() >= 4; }, r) || r[2] == 0x01)
        return false;
    Headset(device, L"steelseries:" + Hex4(col.pid), L"SteelSeries Arctis 1 Wireless", Clamp(r[3]), false);
    return true;
}

bool SteelArctis7(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t req[] = {0x06, 0x18};
    std::vector<uint8_t> r;
    if (!poll::Ask(link, req, 2, col.outputLength, 800, [](const std::vector<uint8_t>& b) { return b.size() >= 3; }, r) || r[2] == 0)
        return false;
    Headset(device, L"steelseries:" + Hex4(col.pid), col.pid == 0x1252 ? L"SteelSeries Arctis Pro" : L"SteelSeries Arctis 7",
        Clamp(r[2]), false);
    return true;
}

bool SteelArctis9(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t req[] = {0x00, 0x20};
    std::vector<uint8_t> r;
    if (!poll::Ask(link, req, 2, col.outputLength, 800, [](const std::vector<uint8_t>& b) { return b.size() >= 5; }, r)) return false;
    Headset(device, L"steelseries:" + Hex4(col.pid), L"SteelSeries Arctis 9", Map(r[3], 0x64, 0x9A), r[4] == 0x01);
    return true;
}

bool SteelProWireless(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t a[] = {0x00, 0x41, 0xAA};
    uint8_t b[] = {0x41, 0xAA};
    std::vector<uint8_t> online;
    auto any = [](const std::vector<uint8_t>& body) { return !body.empty(); };
    if (!poll::Ask(link, a, 3, col.outputLength, 800, any, online) &&
        !poll::Ask(link, b, 2, col.outputLength, 800, any, online))
        return false;
    if (online.empty() || online[0] == 0x02) return false;
    uint8_t lvl[] = {0x00, 0x40, 0xAA};
    std::vector<uint8_t> level;
    if (!poll::Ask(link, lvl, 3, col.outputLength, 800, any, level) || level.empty() || level[0] > 4) return false;
    Headset(device, L"steelseries:" + Hex4(col.pid), L"SteelSeries Arctis Pro Wireless", Map(level[0], 0, 4), false);
    return true;
}

bool SteelNovaPro(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t req[] = {0x06, 0xB0};
    std::vector<uint8_t> r;
    if (!poll::Ask(link, req, 2, col.outputLength, 800, [](const std::vector<uint8_t>& b) { return b.size() >= 16; }, r) || r[15] == 0x01)
        return false;
    Headset(device, L"steelseries:" + Hex4(col.pid), L"SteelSeries Arctis Nova Pro Wireless", Map(r[6], 0, 8), r[15] == 0x02);
    return true;
}

bool SteelNova(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t req[] = {0x00, 0xB0};
    std::vector<uint8_t> r;
    if (!poll::Ask(link, req, 2, col.outputLength, 800, [](const std::vector<uint8_t>& b) { return b.size() >= 7; }, r)) return false;
    uint16_t pid = col.pid;
    std::wstring name = L"SteelSeries Arctis Nova 7";
    int percent = 0;
    bool charging = false;
    bool connected = true;
    if (pid == 0x220E || pid == 0x2212 || pid == 0x2216 || pid == 0x2236) {
        name = L"SteelSeries Arctis 7+";
        connected = r[1] != 0x01;
        percent = Map(r[2], 0, 4);
        charging = r[3] == 0x01;
    } else if (pid == 0x2269 || pid == 0x226D || pid == 0x2232 || pid == 0x2253) {
        name = pid == 0x2232 || pid == 0x2253 ? L"SteelSeries Arctis Nova 5" : L"SteelSeries Arctis Nova 3P Wireless";
        connected = r[1] != 0x02;
        percent = Clamp(r[3]);
        charging = r[4] == 0x01;
    } else {
        bool discrete = pid == 0x2202 || pid == 0x2206 || pid == 0x220A || pid == 0x223A || pid == 0x227A || pid == 0x22A4;
        connected = r[3] != 0x00;
        charging = r[3] == 0x01 || r[3] == 0x02;
        percent = discrete ? Map(r[2], 0, 4) : Clamp(r[2]);
    }
    if (!connected) return false;
    Headset(device, L"steelseries:" + Hex4(pid), name, percent, charging);
    return true;
}

bool SteelAerox(HANDLE link, const HidInfo& col, Device& device) {
    bool wired = col.pid == 0x183A || col.pid == 0x187A || col.pid == 0x1892 || col.pid == 0x1854 || col.pid == 0x185E ||
        col.pid == 0x185A || col.pid == 0x1842 || col.pid == 0x184A;
    bool percentLayout = col.pid == 0x1890 || col.pid == 0x1892;
    uint8_t cmd = wired ? 0x92 : 0xD2;
    uint8_t req[] = {0x00, cmd};
    std::vector<uint8_t> r;
    if (!poll::Ask(link, req, 2, col.outputLength, 1000,
            [percentLayout, cmd](const std::vector<uint8_t>& b) {
                return b.size() >= (percentLayout ? 3u : 2u) && b[0] == cmd;
            },
            r))
        return false;
    int percent;
    bool charging;
    if (percentLayout) {
        if (r[1] > 0x02 || (!wired && r[1] == 0 && r[2] == 0) || r[2] > 100) return false;
        percent = r[2];
        charging = r[1] != 0;
    } else {
        int steps = r[1] & 0x7F;
        if (steps == 0 || steps > 21) return false;
        percent = (steps - 1) * 5;
        charging = (r[1] & 0x80) != 0;
    }
    uint16_t key = col.pid;
    if (col.pid == 0x183A) key = 0x1838;
    else if (col.pid == 0x187A) key = 0x1878;
    else if (col.pid == 0x1892) key = 0x1890;
    else if (col.pid == 0x1854) key = 0x1852;
    else if (col.pid == 0x185E) key = 0x185C;
    else if (col.pid == 0x185A) key = 0x1858;
    else if (col.pid == 0x1842) key = 0x1840;
    else if (col.pid == 0x184A) key = 0x1848;
    device.key = L"steelseries:" + Hex4(key);
    device.name = L"SteelSeries Aerox / Prime";
    device.kind = L"mouse";
    device.percent = Clamp(percent);
    device.charging = charging;
    device.live = true;
    device.via = wired ? L"USB" : L"2.4 GHz";
    return true;
}

bool SteelRival(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t req[] = {0x00, 0xAA, 0x01};
    std::vector<uint8_t> r;
    if (!poll::Ask(link, req, 3, col.outputLength, 400, [](const std::vector<uint8_t>& b) { return b.size() >= 3; }, r))
        return false;
    bool rival650 = col.pid == 0x172B || col.pid == 0x1726;
    device.key = L"steelseries:" + (rival650 ? std::wstring(L"172B") : Hex4(col.pid));
    device.name = rival650 ? L"SteelSeries Rival 650 Wireless"
                           : col.pid == 0x1872 ? L"SteelSeries Rival 3 Wireless Gen 2"
                                               : L"SteelSeries Rival 3 Wireless";
    device.kind = L"mouse";
    device.percent = Clamp(r[0]);
    device.charging = r[2] != 0;
    device.live = true;
    device.via = col.pid == 0x172B ? L"USB" : L"2.4 GHz";
    return true;
}

SteelPoll SteelPick(const HidInfo& col) {
    int iface = poll::Iface(col.path);
    uint16_t pid = col.pid;
    if ((pid == 0x12B3 || pid == 0x12B6 || pid == 0x12D7) && col.usagePage == 0xFF43 && col.usage == 0x0202) return SteelArctis1;
    if ((pid == 0x1260 || pid == 0x12AD || pid == 0x1252) && col.usagePage == 0xFF43 && col.usage == 0x0202) return SteelArctis7;
    if (pid == 0x12C2 && iface == 0) return SteelArctis9;
    if (pid == 0x1290 && iface == 0) return SteelProWireless;
    if ((pid == 0x12E0 || pid == 0x12E5 || pid == 0x225D) && iface == 4) return SteelNovaPro;
    if (NovaPid(pid) && col.usagePage == 0xFFC0 && col.usage == 0x0001) return SteelNova;
    if (Aerox(pid) && iface == 3) return SteelAerox;
    if ((pid == 0x1830 || pid == 0x1872 || pid == 0x172B || pid == 0x1726) &&
        (iface == 3 || ((pid == 0x172B || pid == 0x1726) && iface == 0)))
        return SteelRival;
    return nullptr;
}

void ReadSteelSeries(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (auto& col : all) {
        if (col.vid != 0x1038 || col.outputLength == 0) continue;
        if (!Live(deadline)) return;
        SteelPoll read = SteelPick(col);
        if (!read) continue;
        Link link;
        if (!link.Open(col, true)) continue;
        Device device;
        if (!read(link.h, col, device)) continue;
        Publish(found, claimed, col.vid, col.pid, device);
        poll::Claim(claimed, col.vid, col.pid);
    }
}

// ---- Corsair ------------------------------------------------------------------------------------

bool CorsairCompx(const HidInfo& col, Device& device) {
    Link link;
    if (!link.Open(col, true)) return false;
    uint8_t req[17] = {};
    req[0] = 0x08;
    req[1] = 0x04;
    int sum = 0;
    for (int i = 0; i < 16; ++i) sum += req[i];
    req[16] = (uint8_t)(0x55 - sum);
    std::vector<uint8_t> level;
    if (!poll::Ask(link.h, req, 17, col.outputLength, 500,
            [](const std::vector<uint8_t>& b) { return b.size() >= 17 && b[0] == 0x08 && b[1] == 0x04; }, level) ||
        level.size() < 8 || level[6] > 100)
        return false;
    device.key = L"corsair:" + Hex4(col.pid);
    device.name = col.pid == 0x2B34 ? L"Corsair Sabre v2 PRO" : L"Corsair Sabre V2 Pro Ultralight";
    device.kind = L"mouse";
    device.percent = level[6];
    device.charging = level[7] != 0;
    device.live = true;
    device.via = L"2.4 GHz";
    return true;
}

bool BragiFrame(HANDLE link, int outputLength, bool numbered, bool plain, uint8_t target, uint8_t prop, uint32_t& value) {
    value = 0;
    uint8_t plainReq[] = {0x00, target, 0x02, prop};
    uint8_t numberedReq[] = {0x02, target, 0x02, prop};
    uint8_t otherReq[] = {0x00, 0x02, target, 0x02, prop};
    const uint8_t* req = plain ? plainReq : numbered ? numberedReq : otherReq;
    int reqLen = plain || numbered ? 4 : 5;
    int origin = plain ? 0 : 1;
    uint8_t source = (uint8_t)(target & 0x07);
    std::vector<uint8_t> reply;
    if (!poll::Ask(link, req, reqLen, outputLength, 300,
            [origin, source](const std::vector<uint8_t>& b) {
                return (int)b.size() >= origin + 7 && b[origin] == source && b[origin + 1] == 0x02 && b[origin + 2] == 0;
            },
            reply))
        return false;
    value = reply[origin + 3] | (uint32_t(reply[origin + 4]) << 8) | (uint32_t(reply[origin + 5]) << 16) |
        (uint32_t(reply[origin + 6]) << 24);
    return true;
}

bool BragiGet(HANDLE link, int outputLength, bool numbered, uint8_t target, uint8_t prop, uint32_t& value) {
    value = 0;
    if (BragiFrame(link, outputLength, numbered, false, target, prop, value)) return true;
    return BragiFrame(link, outputLength, numbered, true, target, prop, value);
}

bool CorsairBragi(const HidInfo& col, std::vector<Device>& found, ClaimSet& claimed) {
    Link link;
    if (!link.Open(col, true)) return false;
    bool numbered = col.outputLength == 64;
    bool any = false;
    uint8_t targets[] = {0x09, 0x0A, 0x0B, 0x08};
    for (uint8_t target : targets) {
        uint32_t level = 0;
        if (!BragiGet(link.h, col.outputLength, numbered, target, 0x0F, level) || level > 1000) continue;
        uint32_t charge = 0;
        bool charging = BragiGet(link.h, col.outputLength, numbered, target, 0x10, charge) && (charge == 1 || charge == 3);
        std::wstring name = !col.product.empty() ? col.product : std::wstring(L"Corsair 无线设备");
        Device device;
        device.key = L"corsair:" + Hex4(col.pid) + L":" + std::to_wstring(target);
        device.name = name;
        device.kind = KindOf(name);
        device.percent = Clamp((int)level / 10);
        device.charging = charging;
        device.full = charge == 3;
        device.live = true;
        device.via = target == 0x08 ? L"USB / 蓝牙" : L"海盗船接收器";
        Publish(found, claimed, col.vid, col.pid, device);
        any = true;
        if (target != 0x08) continue;
        break;
    }
    return any;
}

void ReadCorsair(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    static const uint16_t kVoid[] = {0x1B1C, 0x1B27, 0x0A14, 0x0A16, 0x0A17, 0x0A1D, 0x0A1A, 0x1B2A, 0x1B23, 0x1B29,
        0x0A55, 0x0A51, 0x0A52, 0x0A38, 0x0A4F, 0x0A2B, 0x0A75, 0x0A56};
    static const uint16_t kBragi[] = {0x2A08, 0x2A02, 0x0A97, 0x0A64, 0x0A62, 0x0A3E, 0x0A3D, 0x2B00, 0x2B22, 0x1BDC, 0x1BA6};
    std::vector<uint16_t> pids;
    for (auto& c : all) {
        if (c.vid != 0x1B1C) continue;
        bool seen = false;
        for (auto p : pids)
            if (p == c.pid) seen = true;
        if (!seen) pids.push_back(c.pid);
    }
    for (uint16_t pid : pids) {
        if (!Live(deadline)) return;
        if (IsPid(pid, kVoid)) {
            for (auto& col : all) {
                if (col.vid != 0x1B1C || col.pid != pid) continue;
                if (!((col.usagePage == 0xFFC5 || col.usagePage == 0xFF00) && col.outputLength > 0)) continue;
                Link link;
                if (!link.Open(col, true)) continue;
                uint8_t req[] = {0xC9, 0x64};
                std::vector<uint8_t> r;
                if (!poll::Ask(link.h, req, 2, col.outputLength, 800, [](const std::vector<uint8_t>& b) { return b.size() >= 5; }, r))
                    continue;
                uint8_t state = r[4];
                if (!(state == 1 || state == 2 || state == 4 || state == 5)) continue;
                std::wstring name = !col.product.empty() ? col.product : std::wstring(L"Corsair 无线耳机");
                Device device;
                device.key = L"corsair:" + Hex4(pid);
                device.name = name;
                device.kind = L"headset";
                device.percent = Clamp(r[2] & 0x7F);
                device.charging = state == 4 || state == 5;
                device.live = true;
                device.via = L"2.4 GHz";
                Publish(found, claimed, 0x1B1C, pid, device);
                poll::Claim(claimed, 0x1B1C, pid);
                break;
            }
            continue;
        }
        if (pid == 0x2B2A || pid == 0x2B34) {
            for (auto& col : all) {
                if (col.vid != 0x1B1C || col.pid != pid) continue;
                if (!(col.usagePage == 0xFF02 && col.usage == 0x0002 && col.outputLength >= 17 && col.inputLength >= 17)) continue;
                Device device;
                if (!CorsairCompx(col, device)) continue;
                Publish(found, claimed, 0x1B1C, pid, device);
                poll::Claim(claimed, 0x1B1C, pid);
                break;
            }
            continue;
        }
        bool known = IsPid(pid, kBragi);
        for (auto& col : all) {
            if (col.vid != 0x1B1C || col.pid != pid) continue;
            if (!((col.outputLength == 64 || col.outputLength == 65) && (col.inputLength == 64 || col.inputLength == 65) &&
                    (col.usagePage == 0xFF42 || (known && col.usagePage >= 0xFF00))))
                continue;
            if (CorsairBragi(col, found, claimed)) poll::Claim(claimed, 0x1B1C, pid);
        }
    }
}

// ---- HyperX -------------------------------------------------------------------------------------

bool HyperCloud3(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t levelReq[] = {0x66, 0x89};
    std::vector<uint8_t> level;
    if (!poll::Ask(link, levelReq, 2, col.outputLength, 800,
            [](const std::vector<uint8_t>& b) { return b.size() >= 5 && b[0] == 0x66 && b[1] == 0x89 && b[4] <= 100; }, level))
        return false;
    uint8_t chargeReq[] = {0x66, 0x8A};
    std::vector<uint8_t> charge;
    bool chargeOk = poll::Ask(link, chargeReq, 2, col.outputLength, 800,
        [](const std::vector<uint8_t>& b) { return b.size() >= 3 && b[0] == 0x66 && b[1] == 0x8A; }, charge);
    bool core = col.pid == 0x069F || col.pid == 0x0995 || col.pid == 0x0795;
    Headset(device, L"hyperx:" + (col.pid == 0x0795 ? std::wstring(L"0995") : Hex4(col.pid)),
        core ? L"HyperX Cloud II Core Wireless" : L"HyperX Cloud III Wireless", level[4], chargeOk && charge[2] == 1);
    return true;
}

bool HyperCloud3S(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t levelReq[] = {0x0C, 0x02, 0x03, 0x01, 0x00, 0x06};
    std::vector<uint8_t> level;
    if (!poll::Ask(link, levelReq, 6, col.outputLength, 800,
            [](const std::vector<uint8_t>& b) { return b.size() >= 7 && b[0] == 0x0C && b[5] == 0x06 && b[6] <= 100; }, level))
        return false;
    uint8_t chargeReq[] = {0x0C, 0x02, 0x03, 0x01, 0x00, 0x48};
    std::vector<uint8_t> charge;
    bool chargeOk = poll::Ask(link, chargeReq, 6, col.outputLength, 800,
        [](const std::vector<uint8_t>& b) { return b.size() >= 7 && b[0] == 0x0C && b[5] == 0x48; }, charge);
    bool full = chargeOk && charge[6] == 2;
    Headset(device, L"hyperx:" + Hex4(col.pid),
        col.pid == 0x03C6 ? L"HyperX Cloud Stinger 3 Wireless" : L"HyperX Cloud III S Wireless", level[6],
        chargeOk && (charge[6] == 1 || charge[6] == 2));
    if (full) {
        device.charging = true;
        device.full = true;
    }
    return true;
}

bool HyperCloud2(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t levelReq[] = {0x06, 0xFF, 0xBB, 0x02};
    std::vector<uint8_t> level;
    if (!poll::Ask(link, levelReq, 4, col.outputLength, 800,
            [](const std::vector<uint8_t>& b) { return b.size() >= 8 && b[0] == 0x06 && b[3] == 0x02 && b[7] <= 100; }, level))
        return false;
    uint8_t chargeReq[] = {0x06, 0xFF, 0xBB, 0x03};
    std::vector<uint8_t> charge;
    bool chargeOk = poll::Ask(link, chargeReq, 4, col.outputLength, 800,
        [](const std::vector<uint8_t>& b) { return b.size() >= 5 && b[0] == 0x06 && b[3] == 0x03; }, charge);
    Headset(device, L"hyperx:" + Hex4(col.pid), L"HyperX Cloud II Wireless", level[7], chargeOk && charge[4] == 1);
    return true;
}

bool HyperAlpha(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t levelReq[] = {0x21, 0xBB, 0x0B};
    std::vector<uint8_t> level;
    if (!poll::Ask(link, levelReq, 3, col.outputLength, 800,
            [](const std::vector<uint8_t>& b) { return b.size() >= 4 && b[0] == 0x21 && b[2] == 0x0B && b[3] <= 100; }, level))
        return false;
    uint8_t chargeReq[] = {0x21, 0xBB, 0x0C};
    std::vector<uint8_t> charge;
    bool chargeOk = poll::Ask(link, chargeReq, 3, col.outputLength, 800,
        [](const std::vector<uint8_t>& b) { return b.size() >= 4 && b[0] == 0x21 && b[2] == 0x0C; }, charge);
    Headset(device, L"hyperx:" + Hex4(col.pid), L"HyperX Cloud Alpha Wireless", level[3], chargeOk && charge[3] == 1);
    return true;
}

bool HyperHaste1(HANDLE link, const HidInfo& col, Device& device) {
    if (col.usagePage != 0xFF00 || col.usage != 1 || col.inputLength < 65 || col.outputLength < 65) return false;
    uint8_t req[] = {0x00, 0x51};
    std::vector<uint8_t> level;
    if (!poll::Ask(link, req, 2, col.outputLength, 800,
            [](const std::vector<uint8_t>& b) { return b.size() >= 6 && b[0] == 0x51; }, level))
        return false;
    if (level[4] < 1 || level[4] > 100) return true;
    device.key = L"hyperx:" + Hex4(col.pid);
    device.name = L"HyperX Pulsefire Haste Wireless";
    device.kind = L"mouse";
    device.percent = level[4];
    device.charging = level[5] == 0x01 || level[5] == 0x02;
    device.full = level[5] == 0x02;
    device.live = true;
    device.via = col.pid == 0x028E ? L"2.4 GHz" : L"USB";
    return true;
}

bool HyperHaste(HANDLE link, const HidInfo& col, Device& device) {
    uint8_t req[] = {0x50, 0x02};
    std::vector<uint8_t> level;
    if (!poll::Ask(link, req, 2, col.outputLength, 1000,
            [](const std::vector<uint8_t>& b) { return b.size() >= 8 && b[0] == 0x51 && b[1] == 0x02 && b[2] <= 100; }, level))
        return false;
    bool wired = col.pid == 0x0D97;
    std::wstring name = L"HyperX Pulsefire Haste 2 Wireless";
    if (col.pid == 0x0AB5) name = L"HyperX Pulsefire Haste 2 Core Wireless";
    else if (col.pid == 0x0DA0) name = L"HyperX Pulsefire Haste 2 Mini";
    else if (col.pid == 0x06BF) name = L"HyperX Pulsefire Saga Pro";
    device.key = L"hyperx:" + (wired ? std::wstring(L"0F98") : Hex4(col.pid));
    device.name = name;
    device.kind = L"mouse";
    device.percent = level[2];
    device.charging = level[3] == 0x01 || level[3] == 0x02;
    device.live = true;
    device.via = wired ? L"USB" : L"2.4 GHz";
    return true;
}

bool Hyper(const HidInfo& col, Device& device) {
    Link link;
    if (!link.Open(col, true)) return false;
    if (col.vid == 0x03F0 && (col.pid == 0x0FCC || col.pid == 0x05B7 || col.pid == 0x0C9D || col.pid == 0x069F ||
                                 col.pid == 0x0995 || col.pid == 0x0795))
        return HyperCloud3(link.h, col, device);
    if (col.vid == 0x03F0 && (col.pid == 0x06BE || col.pid == 0x02CC || col.pid == 0x03C6) && col.outputLength == 64)
        return HyperCloud3S(link.h, col, device);
    if (col.vid == 0x03F0 && (col.pid == 0x0696 || col.pid == 0x018B || col.pid == 0x0C8C) && col.usagePage == 0xFF90)
        return HyperCloud2(link.h, col, device);
    if (col.vid == 0x03F0 && col.pid == 0x098D) return HyperAlpha(link.h, col, device);
    if (col.vid == 0x03F0 && (col.pid == 0x028E || col.pid == 0x048E)) return HyperHaste1(link.h, col, device);
    if (col.vid == 0x03F0 && (col.pid == 0x0AB5 || col.pid == 0x0D97 || col.pid == 0x0F98 || col.pid == 0x0DA0 || col.pid == 0x06BF))
        return HyperHaste(link.h, col, device);
    return false;
}

void ReadHyperX(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (auto& col : all) {
        if (!((col.vid == 0x03F0 || col.vid == 0x0951) && col.outputLength > 0)) continue;
        if (!Live(deadline)) return;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        Device device;
        if (!Hyper(col, device)) continue;
        Publish(found, claimed, col.vid, col.pid, device);
        poll::Claim(claimed, col.vid, col.pid);
    }
}

// ---- generic HID battery usage ------------------------------------------------------------------

void ReadStandard(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    std::unordered_set<uint32_t> digitizers;
    for (auto& c : all)
        if (c.usagePage == 0x0D) digitizers.insert(ClaimId(c.vid, c.pid));
    for (auto& col : all) {
        if (!Live(deadline)) return;
        if (poll::Taken(claimed, col.vid, col.pid)) continue;
        if (col.vid == 0x093A) continue;
        if (col.usagePage == 0x84 || col.usagePage == 0x85) continue;
        if (digitizers.count(ClaimId(col.vid, col.pid))) continue;
        int level = hiddev::StandardBattery(col);
        if (level < 1 || level > 100) continue;
        std::wstring name = !col.product.empty() ? col.product : std::wstring(L"无线设备");
        Device device;
        device.key = L"hid:" + Hex4(col.vid) + L":" + Hex4(col.pid);
        device.name = name;
        device.kind = KindOf(name);
        device.percent = level;
        device.live = true;
        device.via = L"HID";
        Publish(found, claimed, col.vid, col.pid, device);
        poll::Claim(claimed, col.vid, col.pid);
    }
}

}  // namespace

void VendorsRead(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    if (Live(deadline)) try { ReadLogitech(all, found, claimed, deadline); } catch (...) { LogLine("logi"); }
    if (Live(deadline)) try { ReadRazer(all, found, claimed, deadline); } catch (...) { LogLine("razer"); }
    if (Live(deadline)) try { ReadGlorious(all, found, claimed, deadline); } catch (...) { LogLine("glorious"); }
    if (Live(deadline)) try { ReadSteelSeries(all, found, claimed, deadline); } catch (...) { LogLine("steel"); }
    if (Live(deadline)) try { ReadCorsair(all, found, claimed, deadline); } catch (...) { LogLine("corsair"); }
    if (Live(deadline)) try { ReadHyperX(all, found, claimed, deadline); } catch (...) { LogLine("hyperx"); }
    if (Live(deadline)) try { CatalogRun(all, found, claimed, deadline); } catch (...) { LogLine("catalog"); }
    if (Live(deadline)) try { MicePoll(all, found, claimed, deadline); } catch (...) { LogLine("mice"); }
    if (Live(deadline)) try { AudioPoll(all, found, claimed, deadline); } catch (...) { LogLine("audio"); }
    if (Live(deadline)) try { ReadStandard(all, found, claimed, deadline); } catch (...) { LogLine("hid"); }
}
