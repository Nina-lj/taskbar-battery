#include "app.h"

#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#include <winsock2.h>
#include <ws2bth.h>
#include <cfgmgr32.h>
#include <mmdeviceapi.h>
#include <roapi.h>

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <thread>

namespace {

void Try(const char* name, const std::function<void()>& read) {
    try { read(); }
    catch (const std::exception& ex) { LogLine(std::string(name) + ": " + ex.what()); }
    catch (...) { LogLine(std::string(name) + ": error"); }
}

void Add(std::vector<Device>& found, Device device) {
    if (device.percent < 0 || device.percent > 100) return;
    for (auto& other : found)
        if (other.key == device.key) return;
    found.push_back(std::move(device));
}

int Iface(const std::wstring& path) { return poll::Iface(path); }

std::wstring Hex4(uint16_t v) {
    wchar_t b[8];
    swprintf(b, 8, L"%04X", v);
    return b;
}

std::wstring Hex12(uint64_t v) {
    wchar_t b[16];
    swprintf(b, 16, L"%012llX", (unsigned long long)v);
    return b;
}

uint32_t Fnv(const std::wstring& s) {
    uint32_t hash = 2166136261u;
    for (wchar_t ch : s) {
        hash ^= (uint16_t)ch;
        hash *= 16777619u;
    }
    return hash;
}

bool HasI(const std::wstring& s, const wchar_t* token) {
    std::wstring a = s, b = token;
    for (auto& c : a) c = towlower(c);
    for (auto& c : b) c = towlower(c);
    return a.find(b) != std::wstring::npos;
}

std::wstring Pct(int value) { return value < 0 ? L"—" : std::to_wstring(value) + L"%"; }

std::vector<uint8_t> Payload(const uint8_t* raw, int n) {
    if (n > 1 && raw[0] == 0) return std::vector<uint8_t>(raw + 1, raw + n);
    return std::vector<uint8_t>(raw, raw + n);
}

bool Ask(HANDLE handle, const uint8_t* request, int reqLen, int outputLength, int timeoutMs,
    const std::function<bool(const std::vector<uint8_t>&)>& match, std::vector<uint8_t>& reply) {
    reply.clear();
    std::vector<uint8_t> buffer(request, request + reqLen);
    if (outputLength > reqLen) {
        buffer.assign(outputLength, 0);
        memcpy(buffer.data(), request, reqLen);
    }
    hiddev::Flush(handle);
    if (!hiddev::WriteReport(handle, buffer.data(), (int)buffer.size())) return false;
    int cap = outputLength > 96 ? outputLength : 96;
    std::vector<uint8_t> got(cap);
    int64_t end = NowMs() + timeoutMs;
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        if (left <= 0) break;
        int read = 0;
        if (!hiddev::ReadReport(handle, got.data(), cap, left < 200 ? left : 200, read)) continue;
        auto body = Payload(got.data(), read > 0 ? read : cap);
        if (!match(body)) continue;
        reply = std::move(body);
        return true;
    }
    return false;
}

template <class T>
T Vt(void* obj, int index) {
    return reinterpret_cast<T>((*reinterpret_cast<void***>(obj))[index]);
}

void Release(void* obj) {
    if (obj) Vt<ULONG(STDMETHODCALLTYPE*)(void*)>(obj, 2)(obj);
}

struct WinRt {
    using CreateStr = HRESULT(WINAPI*)(const wchar_t*, uint32_t, HSTRING*);
    using DelStr = HRESULT(WINAPI*)(HSTRING);
    using GetRaw = const wchar_t*(WINAPI*)(HSTRING, uint32_t*);
    using Activate = HRESULT(WINAPI*)(HSTRING, IInspectable**);
    using InitFn = HRESULT(WINAPI*)(RO_INIT_TYPE);
    CreateStr create = nullptr;
    DelStr del = nullptr;
    GetRaw raw = nullptr;
    Activate activate = nullptr;
    bool ready = false;
    WinRt() {
        HMODULE lib = LoadLibraryW(L"combase.dll");
        if (!lib) return;
        create = (CreateStr)GetProcAddress(lib, "WindowsCreateString");
        del = (DelStr)GetProcAddress(lib, "WindowsDeleteString");
        raw = (GetRaw)GetProcAddress(lib, "WindowsGetStringRawBuffer");
        activate = (Activate)GetProcAddress(lib, "RoActivateInstance");
        auto init = (InitFn)GetProcAddress(lib, "RoInitialize");
        if (init) init(RO_INIT_MULTITHREADED);
        ready = create && del && raw && activate;
    }
    HSTRING Str(const wchar_t* s) {
        HSTRING h = nullptr;
        if (create) create(s, (uint32_t)wcslen(s), &h);
        return h;
    }
};

WinRt& Rt() {
    static WinRt rt;
    return rt;
}

std::wstring Hstr(HSTRING h) {
    if (!h || !Rt().raw) return L"";
    uint32_t n = 0;
    const wchar_t* p = Rt().raw(h, &n);
    return p ? std::wstring(p, n) : L"";
}

const GUID kBufAccess{0x905a0fef, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
const GUID kRecvHandler{0x90eb4eca, 0xd465, 0x5ea0, {0xa6, 0x1c, 0x03, 0x3c, 0x8c, 0x5e, 0xce, 0xf2}};
const GUID kArgs2{0x12d9c87b, 0x0399, 0x5f0e, {0xa3, 0x48, 0x53, 0xb0, 0x2b, 0x6b, 0x16, 0x2e}};
const GUID kAgile{0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};

std::vector<uint8_t> BufBytes(void* buffer) {
    std::vector<uint8_t> out;
    if (!buffer) return out;
    uint32_t len = 0;
    if (FAILED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, uint32_t*)>(buffer, 7)(buffer, &len)) || !len || len > 4096) return out;
    void* access = nullptr;
    if (FAILED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, const GUID&, void**)>(buffer, 0)(buffer, kBufAccess, &access)) || !access) return out;
    uint8_t* raw = nullptr;
    if (SUCCEEDED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, uint8_t**)>(access, 3)(access, &raw)) && raw)
        out.assign(raw, raw + len);
    Release(access);
    return out;
}

struct RecvHandler {
    void* lpVtbl;
    volatile long refs;
    void (*cb)(void* args, void* ctx);
    void* ctx;
};

HRESULT STDMETHODCALLTYPE Hqi(RecvHandler* self, const GUID& iid, void** out) {
    if (!out) return E_POINTER;
    if (iid == IID_IUnknown || iid == kRecvHandler || iid == kAgile) {
        *out = self;
        InterlockedIncrement(&self->refs);
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE Hadd(RecvHandler* self) { return InterlockedIncrement(&self->refs); }
ULONG STDMETHODCALLTYPE Hrel(RecvHandler* self) {
    ULONG n = InterlockedDecrement(&self->refs);
    if (!n) delete self;
    return n;
}
HRESULT STDMETHODCALLTYPE Hinvoke(RecvHandler* self, void*, void* args) {
    if (self->cb) self->cb(args, self->ctx);
    return S_OK;
}

using VtFn = void*;
VtFn kHandlerVt[] = {(VtFn)Hqi, (VtFn)Hadd, (VtFn)Hrel, (VtFn)Hinvoke};

RecvHandler* MakeHandler(void (*cb)(void*, void*), void* ctx) {
    auto* h = new RecvHandler();
    h->lpVtbl = kHandlerVt;
    h->refs = 1;
    h->cb = cb;
    h->ctx = ctx;
    return h;
}

struct Watcher {
    IInspectable* obj = nullptr;
    ~Watcher() { Release(obj); }
    bool Open(int mode) {
        if (!Rt().ready) return false;
        HSTRING name = Rt().Str(L"Windows.Devices.Bluetooth.Advertisement.BluetoothLEAdvertisementWatcher");
        HRESULT hr = Rt().activate(name, &obj);
        Rt().del(name);
        if (FAILED(hr) || !obj) return false;
        Vt<HRESULT(STDMETHODCALLTYPE*)(void*, int)>(obj, 12)(obj, mode);
        return true;
    }
    void Start() { if (obj) Vt<HRESULT(STDMETHODCALLTYPE*)(void*)>(obj, 17)(obj); }
    void Stop() { if (obj) Vt<HRESULT(STDMETHODCALLTYPE*)(void*)>(obj, 18)(obj); }
    int Status() {
        int s = 0;
        if (obj) Vt<HRESULT(STDMETHODCALLTYPE*)(void*, int*)>(obj, 10)(obj, &s);
        return s;
    }
    void On(RecvHandler* handler, int64_t& token) {
        if (obj) Vt<HRESULT(STDMETHODCALLTYPE*)(void*, void*, int64_t*)>(obj, 19)(obj, handler, &token);
    }
    void Off(int64_t token) {
        if (obj) Vt<HRESULT(STDMETHODCALLTYPE*)(void*, int64_t)>(obj, 20)(obj, token);
    }
};

struct Advert {
    uint64_t address = 0;
    int16_t rssi = -127;
    int addrType = -1;
    std::wstring local;
    struct Section { uint16_t company = 0; uint8_t type = 0; std::vector<uint8_t> data; bool manufacturer = false; };
    std::vector<Section> sections;
};

void ReadVector(void* vec, const std::function<void(void*)>& each) {
    if (!vec) return;
    uint32_t n = 0;
    if (FAILED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, uint32_t*)>(vec, 7)(vec, &n))) { Release(vec); return; }
    for (uint32_t i = 0; i < n && i < 64; i++) {
        void* item = nullptr;
        if (SUCCEEDED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, uint32_t, void**)>(vec, 6)(vec, i, &item)) && item) each(item);
        Release(item);
    }
    Release(vec);
}

Advert Decode(void* args) {
    Advert ad;
    if (!args) return ad;
    Vt<HRESULT(STDMETHODCALLTYPE*)(void*, int16_t*)>(args, 6)(args, &ad.rssi);
    Vt<HRESULT(STDMETHODCALLTYPE*)(void*, uint64_t*)>(args, 7)(args, &ad.address);
    void* args2 = nullptr;
    if (SUCCEEDED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, const GUID&, void**)>(args, 0)(args, kArgs2, &args2)) && args2) {
        int type = 2;
        Vt<HRESULT(STDMETHODCALLTYPE*)(void*, int*)>(args2, 6)(args2, &type);
        ad.addrType = type == 0 ? 0 : type == 1 ? 1 : -1;
        Release(args2);
    }
    void* advert = nullptr;
    if (FAILED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, void**)>(args, 10)(args, &advert)) || !advert) return ad;
    HSTRING name = nullptr;
    if (SUCCEEDED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, HSTRING*)>(advert, 8)(advert, &name))) {
        ad.local = Hstr(name);
        if (name) Rt().del(name);
    }
    void* mans = nullptr;
    if (SUCCEEDED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, void**)>(advert, 11)(advert, &mans))) {
        ReadVector(mans, [&](void* item) {
            Advert::Section s;
            s.manufacturer = true;
            Vt<HRESULT(STDMETHODCALLTYPE*)(void*, uint16_t*)>(item, 6)(item, &s.company);
            void* buf = nullptr;
            if (SUCCEEDED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, void**)>(item, 8)(item, &buf))) s.data = BufBytes(buf);
            Release(buf);
            ad.sections.push_back(std::move(s));
        });
    }
    void* secs = nullptr;
    if (SUCCEEDED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, void**)>(advert, 12)(advert, &secs))) {
        ReadVector(secs, [&](void* item) {
            Advert::Section s;
            Vt<HRESULT(STDMETHODCALLTYPE*)(void*, uint8_t*)>(item, 6)(item, &s.type);
            void* buf = nullptr;
            if (SUCCEEDED(Vt<HRESULT(STDMETHODCALLTYPE*)(void*, void**)>(item, 8)(item, &buf))) s.data = BufBytes(buf);
            Release(buf);
            ad.sections.push_back(std::move(s));
        });
    }
    Release(advert);
    return ad;
}

struct Wsa {
    using Startup = int(WSAAPI*)(WORD, LPWSADATA);
    using SocketFn = SOCKET(WSAAPI*)(int, int, int);
    using ConnectFn = int(WSAAPI*)(SOCKET, const sockaddr*, int);
    using CloseFn = int(WSAAPI*)(SOCKET);
    using SendFn = int(WSAAPI*)(SOCKET, const char*, int, int);
    using RecvFn = int(WSAAPI*)(SOCKET, char*, int, int);
    using SelectFn = int(WSAAPI*)(int, fd_set*, fd_set*, fd_set*, const timeval*);
    using IoctlFn = int(WSAAPI*)(SOCKET, long, u_long*);
    using ErrFn = int(WSAAPI*)();
    Startup startup = nullptr;
    SocketFn socket = nullptr;
    ConnectFn connect = nullptr;
    CloseFn close = nullptr;
    SendFn send = nullptr;
    RecvFn recv = nullptr;
    SelectFn select = nullptr;
    IoctlFn ioctl = nullptr;
    ErrFn error = nullptr;
    bool ready = false;
    Wsa() {
        HMODULE lib = LoadLibraryW(L"ws2_32.dll");
        if (!lib) return;
        startup = (Startup)GetProcAddress(lib, "WSAStartup");
        socket = (SocketFn)GetProcAddress(lib, "socket");
        connect = (ConnectFn)GetProcAddress(lib, "connect");
        close = (CloseFn)GetProcAddress(lib, "closesocket");
        send = (SendFn)GetProcAddress(lib, "send");
        recv = (RecvFn)GetProcAddress(lib, "recv");
        select = (SelectFn)GetProcAddress(lib, "select");
        ioctl = (IoctlFn)GetProcAddress(lib, "ioctlsocket");
        error = (ErrFn)GetProcAddress(lib, "WSAGetLastError");
        ready = startup && socket && connect && close && send && recv && select && ioctl && error;
        if (ready) {
            WSADATA data{};
            startup(MAKEWORD(2, 2), &data);
        }
    }
};

Wsa& Sock() {
    static Wsa w;
    return w;
}

struct Rf {
    SOCKET s = INVALID_SOCKET;
    ~Rf() { Close(); }
    void Close() {
        if (s != INVALID_SOCKET && Sock().close) Sock().close(s);
        s = INVALID_SOCKET;
    }
};

bool RfConnect(uint64_t addr, const GUID& service, int timeoutMs, Rf& rf) {
    auto& w = Sock();
    rf.Close();
    if (!w.ready) return false;
    rf.s = w.socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM);
    if (rf.s == INVALID_SOCKET) return false;
    u_long nb = 1;
    w.ioctl(rf.s, FIONBIO, &nb);
    SOCKADDR_BTH sa{};
    sa.addressFamily = AF_BTH;
    sa.btAddr = addr;
    sa.serviceClassId = service;
    sa.port = 0;
    int rc = w.connect(rf.s, (sockaddr*)&sa, (int)sizeof(sa));
    if (rc != 0 && w.error() != 10035) { rf.Close(); return false; }
    fd_set wr, er;
    FD_ZERO(&wr);
    FD_SET(rf.s, &wr);
    er = wr;
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    int sel = w.select(0, nullptr, &wr, &er, &tv);
    if (sel <= 0 || FD_ISSET(rf.s, &er) || !FD_ISSET(rf.s, &wr)) { rf.Close(); return false; }
    return true;
}

bool RfSend(Rf& rf, const uint8_t* data, int n) {
    if (rf.s == INVALID_SOCKET || !Sock().send) return false;
    int sent = Sock().send(rf.s, (const char*)data, n, 0);
    return sent == n;
}

bool RfPoll(Rf& rf, int timeoutMs, bool write) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(rf.s, &set);
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    fd_set* rd = write ? nullptr : &set;
    fd_set* wr = write ? &set : nullptr;
    return Sock().select(0, rd, wr, nullptr, &tv) > 0;
}

int RfRecv(Rf& rf, uint8_t* buf, int cap) {
    if (rf.s == INVALID_SOCKET || !Sock().recv) return -1;
    return Sock().recv(rf.s, (char*)buf, cap, 0);
}

struct Prop {
    GUID fmtid;
    uint32_t pid;
};

Prop kConnected{{0x83da6326, 0x97a6, 0x4088, {0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29}}, 15};
Prop kFriendly{{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

bool PropBytes(uint32_t node, Prop key, uint32_t& type, std::vector<uint8_t>& data) {
    type = 0;
    data.clear();
    DEVPROPKEY prop{};
    prop.fmtid = key.fmtid;
    prop.pid = key.pid;
    DEVPROPTYPE kind = 0;
    ULONG size = 0;
    CM_Get_DevNode_PropertyW(node, &prop, &kind, nullptr, &size, 0);
    if (size == 0 || size > 1024) return false;
    data.resize(size);
    if (CM_Get_DevNode_PropertyW(node, &prop, &kind, data.data(), &size, 0) != CR_SUCCESS || !size) return false;
    type = kind;
    return true;
}

bool PropFlag(uint32_t node, Prop key) {
    uint32_t type = 0;
    std::vector<uint8_t> data;
    return PropBytes(node, key, type, data) && type == 0x11 && !data.empty() && data[0] != 0;
}

std::wstring PropText(uint32_t node, Prop key) {
    uint32_t type = 0;
    std::vector<uint8_t> data;
    if (!PropBytes(node, key, type, data) || type != 0x12 || data.size() < 4) return L"";
    size_t bytes = data.size() - (data.size() % 2);
    std::wstring text((wchar_t*)data.data(), bytes / 2);
    auto end = text.find(L'\0');
    if (end != std::wstring::npos) text.resize(end);
    return text;
}

std::vector<std::wstring> BtIds() {
    std::vector<std::wstring> out;
    ULONG length = 0;
    if (CM_Get_Device_ID_List_SizeW(&length, L"BTHENUM", CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS || length <= 1) return out;
    std::vector<wchar_t> buf(length);
    if (CM_Get_Device_ID_ListW(L"BTHENUM", buf.data(), length, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS) return out;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) out.emplace_back(p);
    return out;
}

struct AirSample {
    int left = -1, right = -1, box = -1;
    bool leftChg = false, rightChg = false, boxChg = false, single = false;
    int64_t tick = 0;
    uint64_t addr = 0;
};

struct FastSample {
    int left = -1, right = -1, box = -1;
    bool leftChg = false, rightChg = false, boxChg = false;
    int64_t tick = 0;
};

std::mutex gAirMu;
std::unordered_map<uint16_t, AirSample> gAir;
std::unordered_map<uint64_t, FastSample> gFast;
Watcher* gAirWatch = nullptr;

int AirLevel(int nibble) { return nibble >= 0 && nibble <= 10 ? nibble * 10 : -1; }

bool Proximity(const uint8_t* data, int n, uint16_t& model, AirSample& sample) {
    model = 0;
    sample = {};
    if (n < 27 || data[0] != 0x07 || data[1] != 0x19 || data[2] != 0x01) return false;
    model = (uint16_t)(data[3] | (data[4] << 8));
    if ((model & 0xFF00) != 0x2000) return false;
    sample.single = model == 0x200A || model == 0x201F || model == 0x202D || model == 0x2003 || model == 0x2005 ||
        model == 0x2006 || model == 0x2009 || model == 0x200C || model == 0x200D || model == 0x2010 || model == 0x2017 ||
        model == 0x2025 || model == 0x201A;
    bool leftBroadcasts = (data[5] & 0x20) != 0;
    int cur = data[6] & 0x0F, other = data[6] >> 4, chg = data[7] >> 4;
    if (sample.single) {
        int nibble = cur;
        bool charging = (chg & 0x01) != 0;
        if (cur == 0 && other >= 1 && other <= 10) {
            nibble = other;
            charging = (chg & 0x02) != 0;
        }
        int pct = nibble <= 10 ? nibble * 10 : -1;
        if (pct < 0) return false;
        sample.left = pct;
        sample.leftChg = charging;
        return true;
    }
    sample.left = AirLevel(leftBroadcasts ? cur : other);
    sample.right = AirLevel(leftBroadcasts ? other : cur);
    sample.leftChg = sample.left >= 0 && (chg & (leftBroadcasts ? 0x01 : 0x02)) != 0;
    sample.rightChg = sample.right >= 0 && (chg & (leftBroadcasts ? 0x02 : 0x01)) != 0;
    sample.box = AirLevel(data[7] & 0x0F);
    sample.boxChg = sample.box >= 0 && (chg & 0x04) != 0;
    return sample.left >= 0 || sample.right >= 0 || sample.box >= 0;
}

bool ParseAir(const std::vector<uint8_t>& buf, uint16_t& model, AirSample& sample) {
    for (int i = 0; i + 1 < (int)buf.size();) {
        int type = buf[i];
        int len = buf[i + 1];
        if (i + 2 + len > (int)buf.size()) break;
        if (type == 0x07 && Proximity(buf.data() + i, 2 + len, model, sample)) return true;
        i += 2 + len;
    }
    return false;
}

int FastPart(uint8_t value, bool& charging) {
    int level = value & 0x7F;
    charging = level <= 100 && (value & 0x80) != 0;
    return level <= 100 ? level : -1;
}

bool FastPair(const uint8_t* data, int n, FastSample& fast) {
    fast = {};
    if (n < 2 || data[0] != 0x00) return false;
    for (int i = 1; i < n;) {
        int len = data[i] >> 4, type = data[i] & 0x0F;
        if (i + 1 + len > n) return false;
        if ((type == 3 || type == 4) && len >= 1) {
            fast.left = FastPart(data[i + 1], fast.leftChg);
            if (len >= 2) fast.right = FastPart(data[i + 2], fast.rightChg);
            if (len >= 3) fast.box = FastPart(data[i + 3], fast.boxChg);
            return fast.left >= 0 || fast.right >= 0 || fast.box >= 0;
        }
        i += 1 + len;
    }
    return false;
}

void OnAir(void* args, void*) {
    Advert ad = Decode(args);
    for (auto& section : ad.sections) {
        if (section.manufacturer) {
            if (section.company != 0x004C) continue;
            uint16_t model = 0;
            AirSample sample;
            if (!ParseAir(section.data, model, sample)) continue;
            sample.tick = NowMs();
            sample.addr = ad.address;
            std::lock_guard lock(gAirMu);
            gAir[model] = sample;
        } else if (section.type == 0x16) {
            if (section.data.size() < 4 || section.data[0] != 0x2C || section.data[1] != 0xFE) continue;
            FastSample fast;
            if (!FastPair(section.data.data() + 2, (int)section.data.size() - 2, fast)) continue;
            fast.tick = NowMs();
            std::lock_guard lock(gAirMu);
            gFast[ad.address] = fast;
        }
    }
}

bool AddrConnected(uint64_t addr) {
    if (!addr) return false;
    const wchar_t* enums[] = {L"BTHENUM", L"BTHLE"};
    for (auto* enumerator : enums) {
        ULONG length = 0;
        if (CM_Get_Device_ID_List_SizeW(&length, enumerator, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS || length <= 1) continue;
        std::vector<wchar_t> buf(length);
        if (CM_Get_Device_ID_ListW(enumerator, buf.data(), length, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS) continue;
        for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) {
            std::wstring id = p;
            auto at = id.find(L"DEV_");
            if (at == std::wstring::npos || at + 4 + 12 > id.size()) continue;
            std::wstring hex = id.substr(at + 4, 12);
            bool hexOk = true;
            for (wchar_t c : hex)
                if (!iswxdigit(c)) hexOk = false;
            if (!hexOk) continue;
            wchar_t* end = nullptr;
            uint64_t found = wcstoull(hex.c_str(), &end, 16);
            if (!end || *end || found != addr) continue;
            DEVINST node = 0;
            if (CM_Locate_DevNodeW(&node, id.data(), 0) != CR_SUCCESS) continue;
            if (PropFlag(node, kConnected)) return true;
        }
    }
    return false;
}

bool AppleName(const std::wstring& name) {
    std::wstring low = name;
    for (auto& c : low) c = towlower(c);
    return low.find(L"airpod") != std::wstring::npos || low.find(L"beats") != std::wstring::npos;
}

std::wstring AppleLabel(std::wstring name) {
    auto open = name.find(L'(');
    auto close = name.rfind(L')');
    if (open != std::wstring::npos && close != std::wstring::npos && close > open + 1)
        name = name.substr(open + 1, close - open - 1);
    return name;
}

bool AppleAudioConnected(std::wstring& nameOut) {
    nameOut.clear();
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) || !enumerator)
        return false;
    IMMDeviceCollection* devices = nullptr;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices)) || !devices) {
        enumerator->Release();
        return false;
    }
    UINT count = 0;
    devices->GetCount(&count);
    const PROPERTYKEY friendly{ {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14 };
    bool hit = false;
    for (UINT i = 0; i < count && !hit; i++) {
        IMMDevice* device = nullptr;
        if (FAILED(devices->Item(i, &device)) || !device) continue;
        IPropertyStore* store = nullptr;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) && store) {
            PROPVARIANT value;
            PropVariantInit(&value);
            if (SUCCEEDED(store->GetValue(friendly, &value)) && value.vt == VT_LPWSTR && value.pwszVal && AppleName(value.pwszVal)) {
                nameOut = AppleLabel(value.pwszVal);
                hit = true;
            }
            PropVariantClear(&value);
            store->Release();
        }
        device->Release();
    }
    devices->Release();
    enumerator->Release();
    return hit;
}

void AirEnsure() {
    if (gAirWatch) return;
    auto* w = new Watcher();
    if (!w->Open(1)) { delete w; return; }
    int64_t token = 0;
    w->On(MakeHandler(OnAir, nullptr), token);
    w->Start();
    {
        std::lock_guard lock(gAirMu);
        if (gAirWatch) { delete w; return; }
        gAirWatch = w;
    }
    Sleep(1500);
}

void AirCollect(std::vector<Device>& found) {
    AirEnsure();
    int64_t now = NowMs();
    std::vector<std::pair<uint16_t, AirSample>> rows;
    std::vector<std::pair<uint64_t, FastSample>> buds;
    {
        std::lock_guard lock(gAirMu);
        for (auto it = gAir.begin(); it != gAir.end();) {
            if (now - it->second.tick > 60000) it = gAir.erase(it);
            else ++it;
        }
        rows.assign(gAir.begin(), gAir.end());
        for (auto it = gFast.begin(); it != gFast.end();) {
            if (now - it->second.tick > 300000) it = gFast.erase(it);
            else ++it;
        }
        buds.assign(gFast.begin(), gFast.end());
    }
    std::wstring appleName;
    bool appleOn = AppleAudioConnected(appleName);
    for (auto& [model, sample] : rows) {
        int percent;
        bool charging;
        std::wstring detail;
        if (sample.single) {
            percent = sample.left;
            charging = sample.leftChg;
        } else {
            int discharging = -1, chargingLevel = -1;
            auto take = [&](int value, bool onCharge) {
                if (value < 0) return;
                int& slot = onCharge ? chargingLevel : discharging;
                if (slot < 0 || value < slot) slot = value;
            };
            take(sample.left, sample.leftChg);
            take(sample.right, sample.rightChg);
            if (discharging >= 0) { percent = discharging; charging = false; }
            else if (chargingLevel >= 0) { percent = chargingLevel; charging = true; }
            else { percent = sample.box; charging = sample.boxChg; }
            detail = L"L " + Pct(sample.left) + (sample.leftChg ? L"⚡" : L"") + L", R " + Pct(sample.right) +
                (sample.rightChg ? L"⚡" : L"") + L", case " + Pct(sample.box) + (sample.boxChg ? L"⚡" : L"");
        }
        if (percent < 0 || percent > 100) continue;
        if (!AddrConnected(sample.addr) && !appleOn) continue;
        Device d;
        d.key = L"airpods-" + Hex4(model);
        d.name = sample.single && model == 0x201A ? L"Beats Pill" : L"AirPods";
        if (!appleName.empty() && d.name == L"AirPods") d.name = appleName;
        d.kind = model == 0x201A ? L"bluetooth" : L"headset";
        d.percent = percent;
        d.charging = charging;
        d.full = charging && percent >= 100;
        d.live = true;
        d.via = detail.empty() ? L"蓝牙" : detail;
        Add(found, d);
    }
    for (auto& [addr, bud] : buds) {
        int percent = bud.left >= 0 && bud.right >= 0 ? (bud.left < bud.right ? bud.left : bud.right)
            : bud.left >= 0 ? bud.left : bud.right >= 0 ? bud.right : bud.box;
        if (percent < 0 || percent > 100 || !AddrConnected(addr)) continue;
        bool charging = percent == bud.left ? bud.leftChg : percent == bud.right ? bud.rightChg : bud.boxChg;
        Device d;
        d.key = L"fastpair-" + Hex12(addr);
        d.name = L"Fast Pair";
        d.kind = L"headset";
        d.percent = percent;
        d.charging = charging;
        d.live = true;
        d.via = L"L " + Pct(bud.left) + (bud.leftChg ? L"⚡" : L"") + L", R " + Pct(bud.right) +
            (bud.rightChg ? L"⚡" : L"") + L", case " + Pct(bud.box) + (bud.boxChg ? L"⚡" : L"");
        Add(found, d);
    }
}

void Ninjutso(const std::vector<HidInfo>& all, std::vector<Device>& found) {
    for (auto& col : all) {
        if (col.vid != 0x1915 || (col.pid != 0xAE1C && col.pid != 0xAE11) || col.usagePage != 0xFFA0 || col.usage != 1 || col.featureLength < 32)
            continue;
        HANDLE handle = hiddev::Open(col.path, false);
        if (handle == INVALID_HANDLE_VALUE) continue;
        bool cable = col.pid == 0xAE11;
        uint8_t req[32]{};
        req[0] = 0x05;
        req[1] = 0x15;
        req[4] = 1;
        for (int attempt = 0; attempt < 4; attempt++) {
            if (attempt > 0) Sleep(90);
            if (!hiddev::SetFeature(handle, req, 32)) break;
            Sleep(15);
            uint8_t reply[32]{};
            reply[0] = 0x05;
            if (!hiddev::GetFeature(handle, reply, 32) || reply[1] != 0x15 || reply[9] > 100) continue;
            bool online = cable || reply[12] != 0;
            if (!online) continue;
            Device d;
            d.key = L"ninjutso-1915-" + Hex4(col.pid);
            d.name = L"Ninjutso Sora V2";
            d.kind = L"mouse";
            d.percent = reply[9] == 0 ? 100 : reply[9];
            d.charging = reply[10] != 0;
            d.live = true;
            d.via = cable ? L"USB" : L"2.4 GHz";
            Add(found, d);
            break;
        }
        hiddev::Close(handle);
    }
    for (auto& col : all) {
        if (col.vid != 0x093A || (col.pid != 0xEB01 && col.pid != 0xE020) || col.usagePage != 0xFF01 || col.usage != 1 || col.featureLength != 16)
            continue;
        HANDLE handle = hiddev::Open(col.path, false);
        if (handle == INVALID_HANDLE_VALUE) continue;
        auto ten = [&](uint8_t cmd, uint8_t& value) {
            value = 0;
            uint8_t query[16]{};
            query[0] = 0x06;
            query[1] = cmd;
            query[4] = 1;
            if (!hiddev::SetFeature(handle, query, 16)) return false;
            for (int attempt = 0; attempt < 3; attempt++) {
                Sleep(30);
                uint8_t reply[16]{};
                reply[0] = 0x06;
                if (!hiddev::GetFeature(handle, reply, 16) || reply[1] != cmd) continue;
                value = reply[8];
                return true;
            }
            return false;
        };
        uint8_t online = 0, percent = 0, charging = 0;
        if (ten(0x13, online) && online == 1 && ten(0x12, percent) && percent <= 100 && ten(0x11, charging)) {
            Device d;
            d.key = L"ninjutso-ten-" + Hex4(col.pid);
            d.name = col.product.empty() ? L"Ninjutso Ten" : col.product;
            d.kind = L"mouse";
            d.percent = percent;
            d.charging = charging != 0;
            d.live = true;
            d.via = col.pid == 0xE020 ? L"USB" : L"2.4 GHz";
            Add(found, d);
        }
        hiddev::Close(handle);
    }
}

void SwitchPro(const std::vector<HidInfo>& all, std::vector<Device>& found) {
    for (auto& col : all) {
        if (col.vid != 0x057E || col.pid != 0x2009 || col.usagePage != 0x01 || (col.usage != 0x04 && col.usage != 0x05) || col.inputLength < 13)
            continue;
        HANDLE handle = hiddev::Open(col.path, true);
        if (handle == INVALID_HANDLE_VALUE) continue;
        int cap = col.inputLength > 64 ? col.inputLength : 64;
        std::vector<uint8_t> buf(cap);
        int64_t end = NowMs() + 350;
        while (NowMs() < end) {
            int left = (int)(end - NowMs());
            int read = 0;
            if (left <= 0 || !hiddev::ReadReport(handle, buf.data(), cap, left, read)) continue;
            if (buf[0] != 0x30) continue;
            int level = (buf[2] & 0xE0) >> 5;
            if (level > 4) continue;
            Device d;
            wchar_t key[32];
            swprintf(key, 32, L"switchpro-%08X", Fnv(col.path));
            d.key = key;
            d.name = col.product.empty() ? L"Nintendo Switch Pro Controller" : col.product;
            d.kind = L"gamepad";
            d.percent = 25 * level;
            d.charging = (buf[2] & 0x10) != 0 && level < 4;
            d.live = true;
            d.via = L"Switch";
            Add(found, d);
            break;
        }
        hiddev::Close(handle);
    }
}

bool FeatureByte(HANDLE handle, uint8_t id, int length, uint8_t& value) {
    value = 0;
    int n = length > 2 ? length : 2;
    std::vector<uint8_t> buf(n);
    buf[0] = id;
    if (!hiddev::GetFeature(handle, buf.data(), n) || buf[0] != id) return false;
    value = buf[1];
    return true;
}

void Jbl(const std::vector<HidInfo>& all, std::vector<Device>& found) {
    struct V3 { uint16_t pid; const wchar_t* name; };
    const V3 hidv3[] = {
        {0x2125, L"JBL Quantum 650"}, {0x2126, L"JBL Quantum 650"},
        {0x213B, L"JBL Quantum 650X"}, {0x213D, L"JBL Quantum 650X"},
        {0x2127, L"JBL Quantum 950"}, {0x2128, L"JBL Quantum 950"},
        {0x213E, L"JBL Quantum 950X"}, {0x2140, L"JBL Quantum 950X"},
        {0x218D, L"JBL Quantum 520"}, {0x218E, L"JBL Quantum 520"},
        {0x21A7, L"JBL Quantum 520X"}, {0x21A9, L"JBL Quantum 520X"},
        {0x219A, L"JBL Quantum 850"}, {0x219B, L"JBL Quantum 850"},
    };
    for (auto& col : all) {
        if (col.vid != 0x0ECB || col.usagePage != 0xFF12) continue;
        const wchar_t* name = nullptr;
        for (auto& m : hidv3) if (m.pid == col.pid) name = m.name;
        if (!name) continue;
        HANDLE handle = hiddev::Open(col.path, true);
        if (handle == INVALID_HANDLE_VALUE) continue;
        uint8_t req[] = {0x88, 0x00, 0xDD, 0x01, 0x00, 0x01, 0x00, 0x02, 0x00, 0x0D, 0x00};
        std::vector<uint8_t> reply;
        bool ok = Ask(handle, req, 11, col.outputLength, 800, [](const std::vector<uint8_t>& b) {
            return b.size() >= 16 && b[0] == 0x86 && b[2] == 0xDD && b[11] == 0x0D && (b[10] & 0x80) == 0;
        }, reply);
        if (ok) {
            int pct = reply[15] & 0x7F;
            if (pct <= 100) {
                Device d;
                d.key = L"jbl-" + Hex4(col.pid);
                d.name = name;
                d.kind = L"headset";
                d.percent = pct;
                d.charging = (reply[15] & 0x80) != 0;
                d.live = true;
                d.via = L"2.4 GHz";
                Add(found, d);
            }
        }
        hiddev::Close(handle);
    }
    struct V1 { uint16_t pid; int iface; const wchar_t* name; };
    const V1 hidv1[] = {
        {0x206B, 3, L"JBL Quantum 350"}, {0x205C, 5, L"JBL Quantum 610"}, {0x2115, 5, L"JBL Quantum 360"},
        {0x2069, 5, L"JBL Quantum 810"}, {0x2088, 5, L"JBL Quantum 910"}, {0x203E, 5, L"JBL Quantum 800"},
    };
    for (auto& col : all) {
        if (col.vid != 0x0ECB || col.featureLength < 2) continue;
        const wchar_t* name = nullptr;
        for (auto& m : hidv1)
            if (m.pid == col.pid && Iface(col.path) == m.iface) name = m.name;
        if (!name) continue;
        HANDLE handle = hiddev::Open(col.path, false);
        if (handle == INVALID_HANDLE_VALUE) continue;
        uint8_t linked = 0, percent = 0;
        if (FeatureByte(handle, 0x68, col.featureLength, linked) && linked == 1 &&
            FeatureByte(handle, 0x49, col.featureLength, percent) && percent <= 100) {
            Device d;
            d.key = L"jbl-" + Hex4(col.pid);
            d.name = name;
            d.kind = L"headset";
            d.percent = percent;
            d.live = true;
            d.via = L"2.4 GHz";
            Add(found, d);
        }
        hiddev::Close(handle);
    }
}

bool EightPid(uint16_t pid) {
    const uint16_t ids[] = {0x310B, 0x6012, 0x6013, 0x202F, 0x202E, 0x301B, 0x301A, 0x310A, 0x3012, 0x3013,
        0x3109, 0x6007, 0x6009, 0x6003, 0x6006, 0x6001, 0x6101, 0x6000, 0x6100, 0x3106};
    for (auto id : ids) if (id == pid) return true;
    return false;
}

void EightBitDo(const std::vector<HidInfo>& all, std::vector<Device>& found) {
    for (auto& col : all) {
        if (col.vid != 0x2DC8 || !EightPid(col.pid) || (col.usagePage != 0xFF7A && col.usagePage != 0xFFA0) || col.usage != 1 || col.outputLength == 0)
            continue;
        HANDLE handle = hiddev::Open(col.path, true);
        if (handle == INVALID_HANDLE_VALUE) continue;
        uint8_t req[] = {0x81, 0x04, 0x21, 0x01, 0x00, 0x00, 0x06};
        std::vector<uint8_t> reply;
        if (Ask(handle, req, 7, col.outputLength, 300, [](const std::vector<uint8_t>& b) {
                return b.size() >= 19 && b[0] == 0x02 && b[1] == 0x04 && b[4] == 0x21 && b[5] == 0x01;
            }, reply)) {
            int pct = reply[18] & 0x7F;
            if (pct >= 1 && pct <= 100) {
                Device d;
                d.key = (col.pid == 0x310B || col.pid == 0x6012 || col.pid == 0x6013) ? L"8bitdo-ultimate2" : L"8bitdo-" + Hex4(col.pid);
                d.name = col.product.empty() ? L"8BitDo" : col.product;
                d.kind = L"gamepad";
                d.percent = pct;
                d.charging = (reply[18] & 0x80) != 0 && pct < 100;
                d.live = true;
                d.via = L"2.4 GHz";
                Add(found, d);
            }
        }
        hiddev::Close(handle);
    }
    for (auto& col : all) {
        if (col.vid != 0x2DC8 || !EightPid(col.pid) || col.usagePage != 0x01 || col.usage != 0x05 || col.inputLength < 15) continue;
        bool have = false;
        for (auto& d : found)
            if (d.key.rfind(L"8bitdo", 0) == 0) have = true;
        if (have) continue;
        HANDLE handle = hiddev::Open(col.path, true);
        if (handle == INVALID_HANDLE_VALUE) continue;
        int cap = col.inputLength > 34 ? col.inputLength : 34;
        std::vector<uint8_t> buf(cap);
        for (int i = 0; i < 4; i++) {
            int read = 0;
            if (!hiddev::ReadReport(handle, buf.data(), cap, 80, read)) continue;
            if (buf[0] != 0x01 && buf[0] != 0x04) continue;
            int pct = buf[14] & 0x7F;
            if (pct > 100) continue;
            Device d;
            d.key = L"8bitdo-" + Hex4(col.pid);
            d.name = col.product.empty() ? L"8BitDo" : col.product;
            d.kind = L"gamepad";
            d.percent = pct;
            d.charging = (buf[14] & 0x80) != 0;
            d.live = true;
            d.via = L"蓝牙";
            Add(found, d);
            break;
        }
        hiddev::Close(handle);
    }
}

void GameSir(const std::vector<HidInfo>& all, std::vector<Device>& found) {
    auto nova = [](uint16_t pid) { return pid == 0x1098 || pid == 0x100F || pid == 0x1040; };
    auto bit7 = [](uint16_t pid) { return pid == 0x1141 || pid == 0x10BD || pid == 0x105A || pid == 0x10BE; };
    auto cyclone3 = [](uint16_t pid) { return pid == 0x10ED || pid == 0x10EF || pid == 0x10E8 || pid == 0x10E9; };
    auto g7 = [](uint16_t pid) { return pid == 0x10C5 || pid == 0x10C6; };
    for (auto& col : all) {
        if (col.vid != 0x3537) continue;
        if (cyclone3(col.pid) && col.usagePage == 0xFF7A && col.outputLength >= 6 && col.inputLength >= 36) {
            HANDLE handle = hiddev::Open(col.path, true);
            if (handle == INVALID_HANDLE_VALUE) continue;
            uint8_t req[] = {0x00, 0x20, 0x00, 0x04, 0x24};
            std::vector<uint8_t> reply;
            if (Ask(handle, req, 5, col.outputLength, 800, [](const std::vector<uint8_t>& b) {
                    return b.size() >= 22 && b[0] == 0x20 && b[1] == 0x00 && b[2] == 0x23 && b[21] <= 100;
                }, reply)) {
                Device d;
                d.key = L"gamesir-" + Hex4(col.pid);
                d.name = (col.pid == 0x10E8 || col.pid == 0x10E9) ? L"GameSir N3S" : L"GameSir Cyclone 3";
                d.kind = L"gamepad";
                d.percent = reply[21];
                d.charging = reply.size() > 22 && reply[22] == 1;
                d.live = true;
                d.via = L"2.4 GHz";
                Add(found, d);
            }
            hiddev::Close(handle);
            continue;
        }
        if ((nova(col.pid) || bit7(col.pid)) && col.usagePage == 0xFF7A && col.outputLength >= 3) {
            HANDLE handle = hiddev::Open(col.path, true);
            if (handle == INVALID_HANDLE_VALUE) continue;
            bool bits = bit7(col.pid);
            uint8_t req[] = {0x00, 0x01, 0x01};
            std::vector<uint8_t> reply;
            if (Ask(handle, req, 3, col.outputLength, 800, [](const std::vector<uint8_t>& b) {
                    return b.size() >= 19 && b[0] == 0x01;
                }, reply)) {
                int level = bits ? reply[18] & 0x7F : reply[18];
                if (level <= 100) {
                    const wchar_t* name = (col.pid == 0x1141 || col.pid == 0x10BD) ? L"GameSir Nova Vision"
                        : (col.pid == 0x105A || col.pid == 0x10BE) ? L"GameSir T3XS" : L"GameSir Nova";
                    Device d;
                    d.key = L"gamesir-" + Hex4(col.pid);
                    d.name = name;
                    d.kind = L"gamepad";
                    d.percent = level;
                    d.charging = bits && (reply[18] & 0x80) != 0;
                    d.live = true;
                    d.via = (col.pid == 0x100F || col.pid == 0x1141 || col.pid == 0x105A) ? L"USB" : L"2.4 GHz";
                    Add(found, d);
                }
            }
            hiddev::Close(handle);
            continue;
        }
        if ((col.pid == 0x100B || g7(col.pid)) && col.usagePage == 0xFFF0 && col.usage == 0x0040 && col.outputLength >= 3 && col.inputLength >= 37) {
            HANDLE handle = hiddev::Open(col.path, true);
            if (handle == INVALID_HANDLE_VALUE) continue;
            bool seven = g7(col.pid);
            uint8_t req[] = {0x0F, seven ? (uint8_t)0xF2 : (uint8_t)0x03};
            std::vector<uint8_t> reply;
            if (Ask(handle, req, 2, col.outputLength, 1500, [&](const std::vector<uint8_t>& b) {
                    if (b.size() < 37 || b[0] != 0x12 || b[36] > 100) return false;
                    if (!seven) return true;
                    for (size_t i = 1; i < b.size(); i++) if (b[i] != 0) return true;
                    return false;
                }, reply)) {
                Device d;
                d.key = L"gamesir-" + Hex4(col.pid);
                d.name = seven ? L"GameSir G7 Pro 8K" : L"GameSir Cyclone 2";
                d.kind = L"gamepad";
                d.percent = reply[36];
                d.charging = seven ? (reply[35] & 1) != 0 : reply[35] == 1;
                d.live = true;
                d.via = seven && col.pid == 0x10C5 ? L"USB" : L"2.4 GHz";
                Add(found, d);
            }
            hiddev::Close(handle);
        }
    }
}

std::vector<uint8_t> FlydigiBody(const std::vector<uint8_t>& raw) {
    if (raw.size() >= 4 && raw[0] == 0x04 && raw[1] == 0x5A && raw[2] == 0xA5)
        return std::vector<uint8_t>(raw.begin() + 1, raw.end());
    return raw;
}

bool FlydigiReply(const std::vector<uint8_t>& raw, uint8_t command) {
    auto body = FlydigiBody(raw);
    return body.size() >= 5 && body[0] == 0x5A && body[1] == 0xA5 && body[2] == command;
}

void Flydigi(const std::vector<HidInfo>& all, std::vector<Device>& found) {
    struct Model { uint16_t pid; uint8_t report; uint8_t ids[6]; int nids; const wchar_t* name; int step; int max; };
    const Model models[] = {
        {0x2401, 0x00, {130}, 1, L"Flydigi Vader 5 Pro", 20, 5},
        {0x2501, 0x03, {128, 129, 133, 134, 135}, 5, L"Flydigi Apex 5", 20, 5},
        {0x2502, 0x00, {149, 150, 152}, 3, L"Flydigi Apex 6", 10, 10},
    };
    for (auto& model : models) {
        for (auto& col : all) {
            if (col.vid != 0x37D7 || col.pid != model.pid || col.usagePage != 0xFFA0 || col.usage != 1 || col.inputLength < 12 || col.outputLength < 6)
                continue;
            HANDLE handle = hiddev::Open(col.path, true);
            if (handle == INVALID_HANDLE_VALUE) continue;
            uint8_t infoReq[] = {model.report, 0x5A, 0xA5, 0x07, 0, 0};
            uint8_t batReq[] = {model.report, 0x5A, 0xA5, 0x01, 2, 0};
            std::vector<uint8_t> info, reply;
            bool ok = Ask(handle, infoReq, 6, col.outputLength, 800, [&](const std::vector<uint8_t>& b) { return FlydigiReply(b, 0x07); }, info) &&
                (info = FlydigiBody(info), true) &&
                Ask(handle, batReq, 6, col.outputLength, 800, [&](const std::vector<uint8_t>& b) { return FlydigiReply(b, 0x01); }, reply);
            if (ok) {
                reply = FlydigiBody(reply);
                bool modern = info.size() >= 5 && info[3] == 1 && info[4] == 0;
                bool idOk = false;
                if (reply.size() >= 12)
                    for (int i = 0; i < model.nids; i++) if (model.ids[i] == reply[5]) idOk = true;
                if (idOk) {
                    int level = reply[11] & 0x0F;
                    int state = reply[11] >> 4;
                    int connection = reply[6];
                    bool link = modern ? connection <= 1 : (connection == 1 || connection == 2);
                    if (state <= 2 && level <= model.max && link) {
                        Device d;
                        d.key = L"flydigi-" + Hex4(model.pid);
                        d.name = model.pid == 0x2502 && reply[5] != 149 ? L"Flydigi Apex 6 Pro" : model.name;
                        d.kind = L"gamepad";
                        d.percent = state == 2 ? 100 : level * model.step;
                        d.charging = state == 1;
                        d.full = state == 2;
                        d.live = true;
                        d.via = connection == (modern ? 1 : 2) ? L"2.4 GHz" : L"USB";
                        Add(found, d);
                        hiddev::Close(handle);
                        break;
                    }
                }
            }
            hiddev::Close(handle);
        }
    }
}

void CoolerMaster(const std::vector<HidInfo>& all, std::vector<Device>& found) {
    for (auto& col : all) {
        if (col.vid != 0x2516 || (col.pid != 0x01B7 && col.pid != 0x0169 && col.pid != 0x0167) || Iface(col.path) != 3 ||
            col.usagePage != 0xFF0A || col.outputLength == 0)
            continue;
        HANDLE handle = hiddev::Open(col.path, true);
        if (handle == INVALID_HANDLE_VALUE) continue;
        uint8_t req[] = {0x00, 0x46, 0x81, 0x00};
        std::vector<uint8_t> reply;
        if (Ask(handle, req, 4, col.outputLength, 500, [](const std::vector<uint8_t>& b) {
                return b.size() >= 13 && b[0] == 0x47 && b[1] == 0x81;
            }, reply) && reply[10] >= 1 && reply[10] <= 100) {
            const wchar_t* name = (col.pid == 0x0169 || (col.pid == 0x01B7 && reply[2] == 0x50)) ? L"Cooler Master MM712"
                : (col.pid == 0x0167 || (col.pid == 0x01B7 && reply[2] == 0x70)) ? L"Cooler Master MM731" : L"Cooler Master";
            Device d;
            d.key = L"cm-" + Hex4(col.pid);
            d.name = name;
            d.kind = L"mouse";
            d.percent = reply[10];
            d.charging = reply[11] != 0;
            d.live = true;
            d.via = reply[12] == 0 ? L"USB" : L"2.4 GHz";
            Add(found, d);
        }
        hiddev::Close(handle);
    }
}

const GUID kSppNew{0x2e73a4ad, 0x332d, 0x41fc, {0x90, 0xe2, 0x16, 0xbe, 0xf0, 0x65, 0x23, 0xf2}};
const GUID kSppStandard{0x00001101, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};
const GUID kSppLegacy{0x00001102, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfd}};

struct BudGate {
    int64_t next = 0;
    int failures = 0;
    bool has = false;
    Device last;
};
std::unordered_map<uint64_t, BudGate> gBuds;

int BudLevel(uint8_t value) { return value >= 1 && value <= 100 ? value : -1; }

int BudCrc(const std::vector<uint8_t>& data, int offset, int size) {
    int crc = 0;
    for (int i = 0; i < size; i++) {
        crc ^= data[offset + i] << 8;
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000) != 0 ? ((crc << 1) ^ 0x1021) & 0xFFFF : (crc << 1) & 0xFFFF;
    }
    return crc;
}

bool FindStatus(std::vector<uint8_t>& data, bool legacy, int& left, int& right, int& box) {
    uint8_t som = legacy ? 0xFE : 0xFD;
    uint8_t eom = legacy ? 0xEE : 0xDD;
    bool found = false;
    for (int i = 0; i + 6 <= (int)data.size(); i++) {
        if (data[i] != som) continue;
        int len = legacy ? data[i + 2] : (data[i + 1] | (data[i + 2] << 8)) & 0x3FF;
        if (!legacy && (data[i + 2] & 0x20) != 0) continue;
        if (len < 3 || i + 3 + len >= (int)data.size() || data[i + 3 + len] != eom) continue;
        if (BudCrc(data, i + 3, len - 2) != (data[i + 3 + len - 2] | (data[i + 3 + len - 1] << 8))) continue;
        uint8_t id = data[i + 3];
        int payload = i + 4;
        int plen = len - 3;
        int l = -1, r = -1, c = -1;
        if (id == 0x61 && plen >= 4) {
            l = BudLevel(data[payload + 2]);
            r = BudLevel(data[payload + 3]);
            if (!legacy && plen >= 8) c = BudLevel(data[payload + 7]);
        } else if (id == 0x60 && plen >= 3) {
            l = BudLevel(data[payload + 1]);
            r = BudLevel(data[payload + 2]);
            if (!legacy && plen >= 7) c = BudLevel(data[payload + 6]);
        } else continue;
        left = l;
        right = r;
        box = c;
        found = true;
        i += 3 + len;
    }
    return found;
}

bool BudSession(uint64_t addr, const GUID& service, bool legacy, int& left, int& right, int& box) {
    Rf rf;
    try {
        if (!RfConnect(addr, service, 4000, rf)) return false;
        std::vector<uint8_t> buf;
        uint8_t chunk[512];
        int64_t end = NowMs() + 3000;
        while (NowMs() < end && buf.size() < 8192) {
            int leftMs = (int)(end - NowMs());
            if (leftMs <= 0 || !RfPoll(rf, leftMs, false)) break;
            int n = RfRecv(rf, chunk, 512);
            if (n <= 0) break;
            buf.insert(buf.end(), chunk, chunk + n);
            if (FindStatus(buf, legacy, left, right, box)) return true;
        }
        return false;
    } catch (const std::exception& ex) {
        LogLine(std::string("buds: ") + ex.what());
        return false;
    }
}

bool BudRead(uint64_t addr, int& left, int& right, int& box) {
    left = right = box = -1;
    return BudSession(addr, kSppNew, false, left, right, box) ||
        BudSession(addr, kSppStandard, false, left, right, box) ||
        BudSession(addr, kSppLegacy, true, left, right, box);
}

struct Bud { std::wstring name, hex; uint64_t addr; };

std::vector<Bud> BudsPaired() {
    std::vector<Bud> list;
    for (auto& id : BtIds()) {
        const wchar_t prefix[] = L"BTHENUM\\DEV_";
        const size_t plen = sizeof(prefix) / sizeof(wchar_t) - 1;
        if (id.size() < plen + 12) continue;
        bool prefixOk = true;
        for (size_t i = 0; i < plen; i++)
            if (towlower(id[i]) != towlower(prefix[i])) prefixOk = false;
        if (!prefixOk) continue;
        std::wstring hex = id.substr(plen, 12);
        wchar_t* end = nullptr;
        uint64_t addr = wcstoull(hex.c_str(), &end, 16);
        if (!end || *end || addr == 0) continue;
        DEVINST node = 0;
        std::wstring idMut = id;
        if (CM_Locate_DevNodeW(&node, idMut.data(), 0) != CR_SUCCESS) continue;
        if (!PropFlag(node, kConnected)) continue;
        std::wstring name = PropText(node, kFriendly);
        if (name.empty() || !HasI(name, L"buds")) continue;
        for (auto& c : hex) c = towlower(c);
        list.push_back({name, hex, addr});
    }
    return list;
}

void GalaxyBuds(std::vector<Device>& found) {
    auto live = BudsPaired();
    for (auto it = gBuds.begin(); it != gBuds.end();) {
        bool keep = false;
        for (auto& bud : live) if (bud.addr == it->first) keep = true;
        if (!keep) it = gBuds.erase(it);
        else ++it;
    }
    int64_t now = NowMs();
    for (auto& bud : live) {
        auto& gate = gBuds[bud.addr];
        if (now < gate.next) {
            if (gate.has) found.push_back(gate.last);
            continue;
        }
        int left = -1, right = -1, box = -1;
        if (!BudRead(bud.addr, left, right, box)) {
            int shift = gate.failures < 3 ? gate.failures : 3;
            gate.failures++;
            int64_t wait = (5LL * 60000) << shift;
            if (wait > 30LL * 60000) wait = 30LL * 60000;
            gate.next = now + wait;
            gate.has = false;
            continue;
        }
        int percent = left >= 0 && right >= 0 ? (left < right ? left : right) : left >= 0 ? left : right;
        if (percent < 0) continue;
        std::wstring detail = L"L " + Pct(left) + L", R " + Pct(right);
        if (box >= 0) detail += L", case " + Pct(box);
        Device device;
        device.key = L"galaxybuds-" + bud.hex;
        device.name = bud.name;
        device.kind = L"headset";
        device.percent = percent;
        device.live = true;
        device.via = detail;
        gate.failures = 0;
        gate.next = now + 5 * 60000;
        gate.last = device;
        gate.has = true;
        found.push_back(device);
    }
}

}  // namespace

void MoreRead(std::vector<Device>& found, int64_t) {
    auto all = hiddev::Enumerate();
    Try("airpods", [&] { AirCollect(found); });
    Try("ninjutso", [&] { Ninjutso(all, found); });
    Try("switch", [&] { SwitchPro(all, found); });
    Try("jbl", [&] { Jbl(all, found); });
    Try("8bitdo", [&] { EightBitDo(all, found); });
    Try("gamesir", [&] { GameSir(all, found); });
    Try("flydigi", [&] { Flydigi(all, found); });
    Try("cm", [&] { CoolerMaster(all, found); });
    Try("buds", [&] { GalaxyBuds(found); });
}
