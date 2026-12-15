#include "app.h"

#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#include <winsock2.h>
#include <ws2bth.h>
#include <bluetoothleapis.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <tlhelp32.h>
#include <roapi.h>
#include <cwctype>

struct IAudioMeterInformation : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetPeakValue(float* peak) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMeteringChannelCount(UINT* count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChannelsPeakValues(UINT count, float* peaks) = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryHardwareSupport(DWORD* support) = 0;
};

#include <algorithm>
#include <atomic>
#include <deque>
#include <cstring>
#include <cwctype>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <ctime>

namespace {

void Each(const char* name, const std::function<void()>& read) {
    try { read(); }
    catch (const std::exception& ex) { LogLine(std::string(name) + ": " + ex.what()); }
    catch (...) { LogLine(std::string(name) + ": error"); }
}

void Nap(int ms) { if (ms > 0) Sleep((DWORD)ms); }

std::wstring Hex4(uint16_t v) {
    wchar_t b[8];
    swprintf(b, 8, L"%04X", v);
    return b;
}

std::wstring HexN(uint64_t v, int width) {
    wchar_t b[32];
    swprintf(b, 32, L"%0*llX", width, (unsigned long long)v);
    return b;
}

bool HasI(const std::wstring& s, const wchar_t* token) {
    if (!token || !*token) return false;
    std::wstring a = s, b = token;
    for (auto& c : a) c = towlower(c);
    for (auto& c : b) c = towlower(c);
    return a.find(b) != std::wstring::npos;
}

bool StartsI(const std::wstring& s, const wchar_t* token) {
    std::wstring a = s, b = token;
    for (auto& c : a) c = towlower(c);
    for (auto& c : b) c = towlower(c);
    return a.rfind(b, 0) == 0;
}

bool EndsI(const std::wstring& s, const wchar_t* token) {
    std::wstring a = s, b = token;
    for (auto& c : a) c = towlower(c);
    for (auto& c : b) c = towlower(c);
    return a.size() >= b.size() && a.compare(a.size() - b.size(), b.size(), b) == 0;
}

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = towlower(c);
    return s;
}

std::wstring Widen(const char* s, int n) {
    if (!s || n <= 0) return L"";
    int w = MultiByteToWideChar(CP_UTF8, 0, s, n, nullptr, 0);
    if (w <= 0) return L"";
    std::wstring out(w, 0);
    MultiByteToWideChar(CP_UTF8, 0, s, n, out.data(), w);
    return out;
}

std::wstring Widen(const std::string& s) { return Widen(s.data(), (int)s.size()); }

std::string Narrow(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Trim(std::wstring s) {
    while (!s.empty() && iswspace(s.front())) s.erase(s.begin());
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    return s;
}

bool Word(const std::wstring& name, const wchar_t* token) {
    std::wstring low = Lower(name), t = Lower(token);
    for (size_t pos = 0; (pos = low.find(t, pos)) != std::wstring::npos; pos += t.size()) {
        bool left = pos == 0 || !iswalnum(low[pos - 1]);
        bool right = pos + t.size() >= low.size() || !iswalnum(low[pos + t.size()]);
        if (left && right) return true;
    }
    return false;
}

bool OpenCol(const HidInfo& col, HANDLE& h) {
    h = poll::Open(col, true);
    return h != INVALID_HANDLE_VALUE;
}

bool Out(HANDLE h, const HidInfo& col, const uint8_t* req, int n) {
    int len = col.outputLength > n ? col.outputLength : n;
    return poll::Write(h, req, n, len);
}

bool Out(HANDLE h, const HidInfo& col, const std::initializer_list<uint8_t>& req) {
    std::vector<uint8_t> b(req);
    return Out(h, col, b.data(), (int)b.size());
}

std::vector<uint8_t> Fit(const uint8_t* src, int n, int length) {
    if (length <= n) return std::vector<uint8_t>(src, src + n);
    std::vector<uint8_t> b(length);
    memcpy(b.data(), src, n);
    return b;
}

std::vector<uint8_t> Fit(const std::initializer_list<uint8_t>& src, int length) {
    std::vector<uint8_t> b(src);
    return Fit(b.data(), (int)b.size(), length);
}

bool ReadBig(HANDLE h, int timeoutMs, std::vector<uint8_t>& body) {
    body.clear();
    uint8_t buf[512];
    int read = 0;
    if (!hiddev::ReadReport(h, buf, 512, timeoutMs, read) || read <= 0) return false;
    int start = read > 1 && buf[0] == 0 ? 1 : 0;
    body.assign(buf + start, buf + read);
    return !body.empty();
}

uint16_t Crc16(const uint8_t* data, int n, uint16_t crc = 0) {
    for (int i = 0; i < n; i++) {
        crc ^= (uint16_t)(data[i] << 8);
        for (int b = 0; b < 8; b++)
            crc = (uint16_t)((crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1);
    }
    return crc;
}

uint16_t Crc16Modbus(const uint8_t* data, int n) {
    uint16_t crc = 0xFFFF;
    for (int i = 0; i < n; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++)
            crc = (uint16_t)((crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1);
    }
    return crc;
}

uint32_t Crc32(const uint8_t* data, int n) {
    uint32_t c = 0xFFFFFFFFu;
    for (int i = 0; i < n; i++) {
        c ^= data[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

struct Mem {
    std::wstring key, name, kind, via;
    int percent = -1;
    bool charging = false, full = false, known = false;
};

std::map<std::wstring, Mem> Memory;

bool HasKey(const std::vector<Device>& found, const std::wstring& key) {
    for (auto& d : found) if (d.key == key) return true;
    return false;
}

Device* FindKey(std::vector<Device>& found, const std::wstring& key) {
    for (auto& d : found) if (d.key == key) return &d;
    return nullptr;
}

void Remember(const Device& d) {
    Mem m;
    m.key = d.key;
    m.name = d.name;
    m.kind = d.kind;
    m.via = d.via;
    m.percent = d.percent;
    m.charging = d.charging;
    m.full = d.full;
    m.known = d.percent >= 0 && d.percent <= 100;
    Memory[d.key] = m;
}

void Put(std::vector<Device>& found, ClaimSet& claimed, uint16_t vid, uint16_t pid,
    const std::wstring& key, const std::wstring& name, const std::wstring& kind,
    int percent, bool charging, const std::wstring& via, bool full = false) {
    if (percent < 0 || percent > 100 || name.empty()) return;
    if (vid != 0) poll::Add(found, claimed, vid, pid, key, name, kind, percent, charging, via, full);
    else if (!HasKey(found, key)) {
        Device d;
        d.key = key;
        d.name = name;
        d.kind = kind;
        d.percent = percent;
        d.charging = charging;
        d.full = full;
        d.live = true;
        d.via = via;
        found.push_back(d);
    }
    if (auto* saved = FindKey(found, key)) Remember(*saved);
}

void Down(std::vector<Device>& found, ClaimSet& claimed, uint16_t vid, uint16_t pid,
    const std::wstring& key, const std::wstring& name, const std::wstring& kind, const std::wstring& via) {
    if (name.empty() || HasKey(found, key)) {
        if (vid) poll::Claim(claimed, vid, pid);
        return;
    }
    Device d;
    d.key = key;
    d.name = name;
    d.kind = kind;
    d.via = via;
    d.live = false;
    d.offline = true;
    auto it = Memory.find(key);
    if (it != Memory.end() && it->second.known) {
        d.percent = it->second.percent;
        d.charging = it->second.charging;
    } else d.percent = -1;
    found.push_back(d);
    if (vid) poll::Claim(claimed, vid, pid);
}

void Dim(std::vector<Device>& found, ClaimSet& claimed, uint16_t vid, uint16_t pid, const std::wstring& key) {
    auto it = Memory.find(key);
    if (it == Memory.end() || !it->second.known || HasKey(found, key)) return;
    auto& old = it->second;
    Device d;
    d.key = old.key;
    d.name = old.name;
    d.kind = old.kind;
    d.percent = old.percent;
    d.charging = old.charging;
    d.full = old.full;
    d.live = false;
    d.via = old.via;
    found.push_back(d);
    if (vid) poll::Claim(claimed, vid, pid);
}

template <class T>
struct Gate {
    struct Slot { int64_t next = 0; int failures = 0; bool has = false; T last{}; };
    std::map<uint64_t, Slot> map;
    Slot& Get(uint64_t addr) { return map[addr]; }
    bool May(uint64_t addr, int64_t now) {
        auto it = map.find(addr);
        return it == map.end() || now >= it->second.next;
    }
    T* Last(uint64_t addr) {
        auto it = map.find(addr);
        return it != map.end() && it->second.has ? &it->second.last : nullptr;
    }
    void Ok(uint64_t addr, int64_t now, const T& last) {
        auto& s = Get(addr);
        s.failures = 0;
        s.next = now + 5 * 60000;
        s.last = last;
        s.has = true;
    }
    void Fail(uint64_t addr, int64_t now) {
        auto& s = Get(addr);
        int shift = s.failures < 3 ? s.failures : 3;
        s.failures++;
        int64_t wait = (5LL * 60000) << shift;
        if (wait > 30LL * 60000) wait = 30LL * 60000;
        s.next = now + wait;
        s.has = false;
    }
    void Keep(const std::vector<uint64_t>& live) {
        for (auto it = map.begin(); it != map.end();) {
            bool keep = false;
            for (auto a : live) if (a == it->first) keep = true;
            if (!keep) it = map.erase(it);
            else ++it;
        }
    }
};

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

Wsa& Sock() { static Wsa w; return w; }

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
    return Sock().send(rf.s, (const char*)data, n, 0) == n;
}

bool RfSend(Rf& rf, const std::vector<uint8_t>& data) { return RfSend(rf, data.data(), (int)data.size()); }

bool RfPoll(Rf& rf, int timeoutMs, bool write) {
    if (rf.s == INVALID_SOCKET || !Sock().select) return false;
    fd_set set;
    FD_ZERO(&set);
    FD_SET(rf.s, &set);
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    return Sock().select(0, write ? nullptr : &set, write ? &set : nullptr, nullptr, &tv) > 0;
}

int RfRecv(Rf& rf, uint8_t* buf, int cap) {
    if (rf.s == INVALID_SOCKET || !Sock().recv) return -1;
    return Sock().recv(rf.s, (char*)buf, cap, 0);
}

bool ComOpen(const std::wstring& name, uint32_t baud, uint32_t readInterval, uint32_t readConstant,
    uint32_t readMult, uint32_t writeConstant, bool dtr, HANDLE& handle) {
    handle = INVALID_HANDLE_VALUE;
    std::wstring path = name.rfind(L"\\\\", 0) == 0 ? name : L"\\\\.\\" + name;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(h, &dcb)) { CloseHandle(h); return false; }
    dcb.BaudRate = baud;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = 1;
    dcb.fOutxCtsFlow = 0;
    dcb.fOutxDsrFlow = 0;
    dcb.fOutX = 0;
    dcb.fInX = 0;
    if (dtr) {
        dcb.fDtrControl = DTR_CONTROL_ENABLE;
        dcb.fRtsControl = RTS_CONTROL_ENABLE;
    }
    COMMTIMEOUTS to{};
    to.ReadIntervalTimeout = readInterval;
    to.ReadTotalTimeoutMultiplier = readMult;
    to.ReadTotalTimeoutConstant = readConstant;
    to.WriteTotalTimeoutConstant = writeConstant;
    if (!SetCommState(h, &dcb) || !SetCommTimeouts(h, &to)) { CloseHandle(h); return false; }
    PurgeComm(h, 0x000C);
    handle = h;
    return true;
}

bool ComWrite(HANDLE handle, const uint8_t* data, int n) {
    DWORD wrote = 0;
    return WriteFile(handle, data, n, &wrote, nullptr) && (int)wrote == n;
}

std::optional<std::vector<uint8_t>> ComRead(HANDLE handle, int count) {
    std::vector<uint8_t> buf(count);
    DWORD read = 0;
    if (!ReadFile(handle, buf.data(), count, &read, nullptr)) return std::nullopt;
    if (read <= 0) return std::vector<uint8_t>{};
    buf.resize(read);
    return buf;
}

void ComClose(HANDLE handle) { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }

struct RegLib {
    using OpenFn = LSTATUS(WINAPI*)(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY);
    using EnumFn = LSTATUS(WINAPI*)(HKEY, DWORD, LPWSTR, LPDWORD, LPDWORD, LPWSTR, LPDWORD, PFILETIME);
    using CloseFn = LSTATUS(WINAPI*)(HKEY);
    using QueryFn = LSTATUS(WINAPI*)(HKEY, LPCWSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
    using CreateFn = LSTATUS(WINAPI*)(HKEY, LPCWSTR, DWORD, LPWSTR, DWORD, REGSAM, LPSECURITY_ATTRIBUTES, PHKEY, LPDWORD);
    using SetFn = LSTATUS(WINAPI*)(HKEY, LPCWSTR, DWORD, DWORD, const BYTE*, DWORD);
    OpenFn open = nullptr;
    EnumFn en = nullptr;
    CloseFn close = nullptr;
    QueryFn query = nullptr;
    CreateFn create = nullptr;
    SetFn set = nullptr;
    bool ready = false;
    RegLib() {
        HMODULE lib = LoadLibraryW(L"advapi32.dll");
        if (!lib) return;
        open = (OpenFn)GetProcAddress(lib, "RegOpenKeyExW");
        en = (EnumFn)GetProcAddress(lib, "RegEnumKeyExW");
        close = (CloseFn)GetProcAddress(lib, "RegCloseKey");
        query = (QueryFn)GetProcAddress(lib, "RegQueryValueExW");
        create = (CreateFn)GetProcAddress(lib, "RegCreateKeyExW");
        set = (SetFn)GetProcAddress(lib, "RegSetValueExW");
        ready = open && en && close && query && create && set;
    }
};

RegLib& Reg() { static RegLib r; return r; }

std::vector<std::wstring> ComPorts(const wchar_t* token) {
    std::vector<std::wstring> ports;
    if (!Reg().ready) return ports;
    HKEY usb = nullptr;
    if (Reg().open(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Enum\\USB", 0, KEY_READ, &usb) != ERROR_SUCCESS) return ports;
    for (DWORD i = 0;; i++) {
        wchar_t name[256];
        DWORD nlen = 256;
        if (Reg().en(usb, i, name, &nlen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        if (!HasI(name, token)) continue;
        HKEY dev = nullptr;
        if (Reg().open(usb, name, 0, KEY_READ, &dev) != ERROR_SUCCESS) continue;
        for (DWORD j = 0;; j++) {
            wchar_t inst[256];
            DWORD ilen = 256;
            if (Reg().en(dev, j, inst, &ilen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            std::wstring sub = std::wstring(inst) + L"\\Device Parameters";
            HKEY node = nullptr;
            if (Reg().open(dev, sub.c_str(), 0, KEY_READ, &node) != ERROR_SUCCESS) continue;
            wchar_t port[64]{};
            DWORD size = sizeof(port), type = 0;
            if (Reg().query(node, L"PortName", nullptr, &type, (LPBYTE)port, &size) == ERROR_SUCCESS && type == REG_SZ && StartsI(port, L"COM"))
                ports.emplace_back(port);
            Reg().close(node);
        }
        Reg().close(dev);
    }
    Reg().close(usb);
    return ports;
}

struct PropK { GUID fmtid; uint32_t pid; };
PropK kFriendly{{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
PropK kDesc{{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
PropK kConnected{{0x83da6326, 0x97a6, 0x4088, {0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29}}, 15};
PropK kBattery{{0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}}, 2};
PropK kBtAddr{{0x2bd67d8b, 0x8beb, 0x48d5, {0x87, 0xe0, 0x6c, 0xda, 0x34, 0x28, 0x04, 0x0a}}, 1};
PropK kBtSvc{{0x2bd67d8b, 0x8beb, 0x48d5, {0x87, 0xe0, 0x6c, 0xda, 0x34, 0x28, 0x04, 0x0a}}, 2};

bool PropBytes(DEVINST node, PropK key, uint32_t& type, std::vector<uint8_t>& data) {
    type = 0;
    data.clear();
    DEVPROPKEY prop{};
    prop.fmtid = key.fmtid;
    prop.pid = key.pid;
    DEVPROPTYPE kind = 0;
    ULONG size = 0;
    CM_Get_DevNode_PropertyW(node, &prop, &kind, nullptr, &size, 0);
    if (!size || size > 1024) return false;
    data.resize(size);
    if (CM_Get_DevNode_PropertyW(node, &prop, &kind, data.data(), &size, 0) != CR_SUCCESS || !size) return false;
    type = kind;
    return true;
}

std::wstring PropText(DEVINST node, PropK key) {
    uint32_t type = 0;
    std::vector<uint8_t> data;
    if (!PropBytes(node, key, type, data) || type != 0x12 || data.size() < 2) return L"";
    size_t bytes = data.size() - (data.size() % 2);
    std::wstring text((wchar_t*)data.data(), bytes / 2);
    auto end = text.find(L'\0');
    if (end != std::wstring::npos) text.resize(end);
    return text;
}

bool PropFlag(DEVINST node, PropK key) {
    uint32_t type = 0;
    std::vector<uint8_t> data;
    return PropBytes(node, key, type, data) && type == 0x11 && !data.empty() && data[0];
}

bool PropGuid(DEVINST node, PropK key, GUID& value) {
    uint32_t type = 0;
    std::vector<uint8_t> data;
    if (!PropBytes(node, key, type, data) || type != 0x0D || data.size() < 16) return false;
    memcpy(&value, data.data(), 16);
    return true;
}

int Locate(const std::wstring& id, DEVINST& node) {
    std::wstring mut = id;
    return CM_Locate_DevNodeW(&node, mut.data(), 0);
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

struct BtNode { std::wstring name, hex; uint64_t addr = 0; };

std::vector<BtNode> ConnectedDevs(const std::function<bool(const std::wstring&)>& nameOk) {
    std::vector<BtNode> list;
    const wchar_t prefix[] = L"BTHENUM\\DEV_";
    const size_t plen = sizeof(prefix) / sizeof(wchar_t) - 1;
    for (auto& id : BtIds()) {
        if (id.size() < plen + 12) continue;
        bool ok = true;
        for (size_t i = 0; i < plen; i++) if (towlower(id[i]) != towlower(prefix[i])) ok = false;
        if (!ok) continue;
        std::wstring hex = id.substr(plen, 12);
        wchar_t* end = nullptr;
        uint64_t addr = wcstoull(hex.c_str(), &end, 16);
        if (!end || *end || !addr) continue;
        DEVINST node = 0;
        if (Locate(id, node) != CR_SUCCESS || !PropFlag(node, kConnected)) continue;
        std::wstring name = PropText(node, kFriendly);
        if (name.empty() || !nameOk(name)) continue;
        for (auto& c : hex) c = towlower(c);
        list.push_back({name, hex, addr});
    }
    return list;
}

bool UsbHas(const wchar_t* token) {
    ULONG length = 0;
    if (CM_Get_Device_ID_List_SizeW(&length, L"USB", 0x101) != CR_SUCCESS || length <= 1) return false;
    std::vector<wchar_t> buf(length);
    if (CM_Get_Device_ID_ListW(L"USB", buf.data(), length, 0x101) != CR_SUCCESS) return false;
    std::wstring all(buf.data(), buf.size());
    return HasI(all, token);
}

std::vector<HidInfo> Match(const std::vector<HidInfo>& all, uint16_t vid, uint16_t pid, const std::function<bool(const HidInfo&)>& pred) {
    std::vector<HidInfo> out;
    for (auto& c : all)
        if (c.vid == vid && c.pid == pid && pred(c)) out.push_back(c);
    return out;
}

// ---- ROG ----

struct RogModel {
    uint16_t pid;
    const wchar_t* name;
    bool key;
    uint8_t report;
    int iface;
    const wchar_t* col;
    int at;
    int scale;
};

const RogModel kRog[] = {
    {0x1A85, L"ROG Azoth", true, 2, 2, L"col02", 6, 1}, {0x1A85, L"ROG Azoth", true, 0, 1, nullptr, 6, 1},
    {0x1A83, L"ROG Azoth", true, 0, 1, nullptr, 6, 1}, {0x1C10, L"ROG Azoth 96 HE", true, 0, 1, nullptr, 6, 1},
    {0x1B42, L"ROG Azoth Extreme", true, 2, 2, L"col02", 6, 1}, {0x1B3F, L"ROG Azoth Extreme", true, 0, 1, nullptr, 6, 1},
    {0x1CF1, L"ROG Azoth Extreme SE", true, 2, 2, L"col02", 6, 1}, {0x1CEF, L"ROG Azoth Extreme SE", true, 0, 1, nullptr, 6, 1},
    {0x1C25, L"ROG Azoth X", true, 0, 1, nullptr, 6, 1}, {0x1C24, L"ROG Azoth X", true, 0, 1, nullptr, 6, 1},
    {0x193E, L"ROG Falchion", true, 0, 1, nullptr, 11, 1}, {0x193C, L"ROG Falchion", true, 0, 1, nullptr, 11, 1},
    {0x1B04, L"ROG Falchion RX", true, 0, -1, nullptr, 11, 1},
    {0x1B06, L"ROG Falchion RX Low Profile", true, 2, 2, L"col02", 11, 1},
    {0x1AB0, L"ROG Strix Scope II 96", true, 2, 2, L"col02", 6, 1}, {0x1AAE, L"ROG Strix Scope II 96", true, 0, 1, nullptr, 6, 1},
    {0x1B7A, L"ROG Strix Scope II 96 RX", true, 2, 2, L"col02", 6, 1}, {0x1B78, L"ROG Strix Scope II 96 RX", true, 0, 1, nullptr, 6, 1},
    {0x1A07, L"ROG Strix Scope RX TKL", true, 0, -1, nullptr, 6, 1},
    {0x18E5, L"ROG Chakram", false, 0, 0, nullptr, 5, 25}, {0x18E3, L"ROG Chakram", false, 0, 0, nullptr, 5, 25},
    {0x1A1A, L"ROG Chakram X", false, 0, 0, nullptr, 5, 1}, {0x1A18, L"ROG Chakram X", false, 0, 0, nullptr, 5, 1},
    {0x18A0, L"ROG Gladius II Wireless", false, 0, 2, nullptr, 5, 25},
    {0x197F, L"ROG Gladius III Wireless", false, 0, 0, nullptr, 5, 1}, {0x197D, L"ROG Gladius III Wireless", false, 0, 0, nullptr, 5, 1},
    {0x1A72, L"ROG Gladius III Aimpoint", false, 3, 2, L"col03", 5, 1}, {0x1A72, L"ROG Gladius III Aimpoint", false, 0, 0, nullptr, 5, 1},
    {0x1A70, L"ROG Gladius III Aimpoint", false, 0, 0, nullptr, 5, 1},
    {0x1B0C, L"ROG Gladius III Aimpoint EVA-02", false, 0, 0, nullptr, 5, 1}, {0x1B0A, L"ROG Gladius III Aimpoint EVA-02", false, 0, 0, nullptr, 5, 1},
    {0x1A94, L"ROG Harpe Ace Aim Lab Edition", false, 3, 2, L"col03", 5, 1}, {0x1A94, L"ROG Harpe Ace Aim Lab Edition", false, 0, 0, nullptr, 5, 1},
    {0x1A92, L"ROG Harpe Ace Aim Lab Edition", false, 0, 0, nullptr, 5, 1},
    {0x1B68, L"ROG Harpe Ace Extreme", false, 3, 2, L"col03", 5, 1}, {0x1B69, L"ROG Harpe Ace Extreme", false, 3, 2, L"col03", 5, 1},
    {0x1B67, L"ROG Harpe Ace Extreme", false, 0, 0, nullptr, 5, 1},
    {0x1B65, L"ROG Harpe Ace Mini", false, 3, 2, L"col03", 5, 1}, {0x1B63, L"ROG Harpe Ace Mini", false, 0, 0, nullptr, 5, 1},
    {0x1AD0, L"ROG Harpe II Ace", false, 3, 2, L"col03", 5, 1}, {0x1C69, L"ROG Harpe II Ace", false, 0, 0, nullptr, 5, 1},
    {0x1960, L"ROG Keris Wireless", false, 0, 0, nullptr, 5, 25}, {0x195E, L"ROG Keris Wireless", false, 0, 0, nullptr, 5, 25},
    {0x1A59, L"ROG Keris Wireless EVA Edition", false, 0, 0, nullptr, 5, 25}, {0x1A57, L"ROG Keris Wireless EVA Edition", false, 0, 0, nullptr, 5, 25},
    {0x1A68, L"ROG Keris Wireless Aimpoint", false, 3, 2, L"col03", 5, 1}, {0x1A6A, L"ROG Keris Wireless Aimpoint", false, 3, 2, L"col03", 5, 1},
    {0x1A68, L"ROG Keris Wireless Aimpoint", false, 0, 0, nullptr, 5, 1}, {0x1A66, L"ROG Keris Wireless Aimpoint", false, 0, 0, nullptr, 5, 1},
    {0x1B1A, L"ROG Keris II Ace", false, 3, 2, L"col03", 5, 1}, {0x1B18, L"ROG Keris II Ace", false, 3, 2, L"col03", 5, 1},
    {0x1B16, L"ROG Keris II Ace", false, 0, 0, nullptr, 5, 1},
    {0x1C0E, L"ROG Keris II Origin", false, 3, 2, L"col03", 5, 1}, {0x1C0C, L"ROG Keris II Origin", false, 0, 0, nullptr, 5, 1},
    {0x1D4E, L"ROG Keris II Origin KJP", false, 3, 2, L"col03", 5, 1}, {0x1D4C, L"ROG Keris II Origin KJP", false, 0, 0, nullptr, 5, 1},
    {0x1908, L"ROG Pugio II", false, 0, 0, nullptr, 5, 25}, {0x1906, L"ROG Pugio II", false, 0, 0, nullptr, 5, 25},
    {0x1979, L"ROG Spatha X", false, 0, 0, nullptr, 5, 1}, {0x1977, L"ROG Spatha X", false, 0, 0, nullptr, 5, 1},
    {0x18B4, L"ROG Strix Carry", false, 0, 1, nullptr, 7, 25},
    {0x1949, L"ROG Strix Impact II Wireless", false, 0, 0, nullptr, 5, 25}, {0x1947, L"ROG Strix Impact II Wireless", false, 0, 0, nullptr, 5, 25},
    {0x1AD7, L"ROG Strix Impact III Wireless", false, 3, 2, L"col03", 5, 1},
    {0x19F4, L"TUF Gaming M4 Wireless", false, 0, 0, nullptr, 5, 1},
    {0x1A8D, L"TX Gaming Mouse", false, 0, 0, nullptr, 5, 1},
    {0x1AF5, L"TX Gaming Mouse Mini", false, 0, 0, nullptr, 5, 1}, {0x1AF3, L"TX Gaming Mouse Mini", false, 0, 0, nullptr, 5, 1},
    {0x1C57, L"TUF Gaming Mini Miku Edition", false, 0, 0, nullptr, 5, 1}, {0x1C56, L"TUF Gaming Mini Miku Edition", false, 0, 0, nullptr, 5, 1},
};

enum class RogReply { Ok, Asleep, None };

RogReply RogQuery(HANDLE h, const HidInfo& col, uint8_t rid, uint8_t cmd, uint8_t sub, int64_t end, std::vector<uint8_t>& reply) {
    reply.clear();
    uint8_t req[] = {rid, cmd, sub};
    if (!Out(h, col, req, 3)) return RogReply::None;
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        std::vector<uint8_t> body;
        if (left <= 0 || !poll::ReadBody(h, left < 200 ? left : 200, body)) return RogReply::None;
        if (body.size() < 11) return RogReply::None;
        if (rid == 0) {
            std::vector<uint8_t> restored(body.size() + 1);
            memcpy(restored.data() + 1, body.data(), body.size());
            body.swap(restored);
        }
        if (body.size() < 12) continue;
        if (body[1] == 0xFF && body[2] == 0xAA) return RogReply::Asleep;
        if (body[1] == cmd && body[2] == sub) { reply = body; return RogReply::Ok; }
    }
    return RogReply::None;
}

bool RogRead(HANDLE h, const HidInfo& col, const RogModel& m, int64_t deadline, int& percent, bool& charging, bool& asleep) {
    percent = -1;
    charging = false;
    asleep = false;
    int wait = Budget(deadline, 500);
    if (wait <= 0) return false;
    std::vector<uint8_t> r;
    auto res = RogQuery(h, col, m.report, 0x12, m.key ? 0x01 : 0x07, NowMs() + wait, r);
    if (res == RogReply::None || (r.empty() && res == RogReply::Ok)) return false;
    if (res == RogReply::Asleep) { asleep = true; return true; }
    if (m.key) {
        if (m.at < (int)r.size() && r[m.at] <= 100) percent = r[m.at];
        charging = r.size() > 9 && r[9] == 1;
    } else {
        if (m.at >= (int)r.size()) return false;
        int v = r[m.at] * m.scale;
        if (v > 0 && v <= 100) percent = v;
        else asleep = true;
        charging = r.size() > 10 && r[10] != 0;
    }
    return true;
}

std::optional<std::wstring> OmniKey(const std::wstring& path) {
    std::wstring p = Lower(path);
    const std::wstring prefix = L"\\\\?\\hid#vid_0b05&pid_1ace&mi_02&col";
    if (p.rfind(prefix, 0) != 0) return std::nullopt;
    size_t first = p.find(L'#', prefix.size());
    if (first != prefix.size() + 2) return std::nullopt;
    size_t last = p.find(L'#', first + 1);
    if (last == std::wstring::npos || last == first + 1) return std::nullopt;
    std::wstring instance = p.substr(first + 1, last - first - 1);
    size_t suffix = instance.rfind(L'&');
    if (suffix != std::wstring::npos && instance.size() - suffix == 5) {
        bool hex = true;
        for (size_t i = suffix + 1; i < instance.size(); i++)
            if (!iswxdigit(instance[i])) hex = false;
        if (hex) instance.resize(suffix);
    }
    return instance;
}

std::map<uint16_t, bool> RogAwake;
bool gAzothAwake = false;

RogReply PeltaQuery(HANDLE h, const HidInfo& col, uint8_t cmd, int64_t end, std::vector<uint8_t>& reply) {
    reply.clear();
    uint8_t req[] = {0xCC, 0x12, cmd};
    if (!Out(h, col, req, 3)) return RogReply::None;
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        std::vector<uint8_t> r;
        if (left <= 0 || !poll::ReadBody(h, left < 400 ? left : 400, r)) break;
        if (r.size() < 8) continue;
        if (r[0] == 0xCC && r[1] == 0xFF && r[2] == 0xAA) return RogReply::Asleep;
        if (r[0] == 0xCC && r[1] == 0x12) {
            if (r[5] == 0xFF && r[6] == 0xAA) return RogReply::Asleep;
            if (r[2] == cmd) { reply = r; return RogReply::Ok; }
        }
    }
    return RogReply::None;
}

void RogPelta(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline, std::vector<std::wstring>& seen) {
    struct Hs { uint16_t pid; const wchar_t* name; uint16_t keyPid; bool cable; };
    const Hs list[] = {{0x1B82, L"ROG Pelta", 0x1B84, true}, {0x1B84, L"ROG Pelta", 0x1B84, false}, {0x1AFA, L"ROG Delta II", 0x1AFA, false}};
    auto named = [&](const wchar_t* name) {
        for (auto& s : seen) if (s == name) return true;
        seen.emplace_back(name);
        return false;
    };
    for (auto& hs : list) {
        if (!Live(deadline) || poll::Taken(claimed, 0x0B05, hs.pid)) continue;
        std::wstring key = L"rog:" + Hex4(hs.keyPid) + L":hs";
        if (HasKey(found, key)) { poll::Claim(claimed, 0x0B05, hs.pid); continue; }
        for (auto& c : Match(all, 0x0B05, hs.pid, [](const HidInfo& col) {
                 return poll::Iface(col.path) == 3 && col.usagePage == 0xFF00 && col.usage == 0x0001 && col.inputLength >= 8 && col.outputLength >= 8;
             })) {
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            int wait = Budget(deadline, 1200);
            if (wait <= 0) { poll::Close(h); return; }
            int64_t end = NowMs() + wait;
            std::vector<uint8_t> r;
            auto res = PeltaQuery(h, c, 0x07, end, r);
            if (res == RogReply::None) { poll::Close(h); continue; }
            if (named(hs.name)) { poll::Claim(claimed, 0x0B05, hs.pid); poll::Close(h); break; }
            std::wstring via = hs.cable ? L"USB cable" : L"2.4 GHz receiver";
            if (res == RogReply::Asleep) Dim(found, claimed, 0x0B05, hs.pid, key);
            else {
                int percent = r.size() > 6 && r[6] <= 100 ? r[6] : -1;
                bool charging = hs.cable;
                std::vector<uint8_t> ch;
                if (PeltaQuery(h, c, 0x08, end, ch) == RogReply::Ok && ch.size() > 5) charging = ch[5] == 1 || hs.cable;
                if (percent < 0) Dim(found, claimed, 0x0B05, hs.pid, key);
                else Put(found, claimed, 0x0B05, hs.pid, key, hs.name, L"headset", percent, charging, via);
            }
            poll::Claim(claimed, 0x0B05, hs.pid);
            poll::Close(h);
            break;
        }
    }
}

void RogCetra(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t pid = 0x1CAC;
    if (poll::Taken(claimed, 0x0B05, pid)) return;
    for (auto& c : Match(all, 0x0B05, pid, [](const HidInfo& col) {
             return poll::Iface(col.path) == 3 && col.usagePage == 0xFF00 && col.usage == 0x0001 && col.inputLength >= 8 && col.outputLength >= 8;
         })) {
        if (!Live(deadline)) return;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        int wait = Budget(deadline, 1200);
        if (wait <= 0) { poll::Close(h); return; }
        std::vector<uint8_t> r;
        auto res = PeltaQuery(h, c, 0x12, NowMs() + wait, r);
        if (res == RogReply::None) { poll::Close(h); continue; }
        auto level = [&](int at) { return res == RogReply::Ok && (int)r.size() > at && r[at] > 0 && r[at] <= 100 ? (int)r[at] : -1; };
        int left = level(5), right = level(6), box = level(7);
        if (left < 0 && right < 0) {
            Dim(found, claimed, 0x0B05, pid, L"rog:1CAC:hs");
            poll::Claim(claimed, 0x0B05, pid);
            poll::Close(h);
            break;
        }
        int percent = left < 0 ? right : right < 0 ? left : (left < right ? left : right);
        std::wstring detail;
        auto part = [&](const wchar_t* label, int v) {
            if (v < 0) return;
            if (!detail.empty()) detail += L", ";
            detail += label;
            detail += std::to_wstring(v);
            detail += L"%";
        };
        part(L"L ", left);
        part(L"R ", right);
        part(L"case ", box);
        Put(found, claimed, 0x0B05, pid, L"rog:1CAC:hs", L"ROG Cetra Open Wireless", L"headset", percent, false, detail.empty() ? L"2.4 GHz receiver" : detail);
        poll::Close(h);
        break;
    }
}

void RogOmni(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline, std::vector<std::wstring>& seen) {
    if (poll::Taken(claimed, 0x0B05, 0x1ACE)) return;
    std::map<std::wstring, std::vector<HidInfo>> groups;
    for (auto& c : Match(all, 0x0B05, 0x1ACE, [](const HidInfo& col) {
             return poll::Iface(col.path) == 2 && col.outputLength >= 12 && (HasI(col.path, L"col01") || HasI(col.path, L"col02") || HasI(col.path, L"col03"));
         })) {
        auto key = OmniKey(c.path);
        if (!key) continue;
        groups[*key].push_back(c);
    }
    bool queried = false;
    auto named = [&](const wchar_t* name) {
        for (auto& s : seen) if (s == name) return true;
        seen.emplace_back(name);
        return false;
    };
    for (auto& [_, group] : groups) {
        if (!Live(deadline)) return;
        std::vector<uint8_t> paired;
        bool got = false;
        for (auto& c : group) {
            if (!HasI(c.path, L"col01")) continue;
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            int wait = Budget(deadline, 500);
            std::vector<uint8_t> r;
            if (wait > 0 && RogQuery(h, c, 0x01, 0xA0, 0x00, NowMs() + wait, r) == RogReply::Ok) {
                paired = r;
                got = true;
                poll::Close(h);
                break;
            }
            poll::Close(h);
        }
        if (!got) continue;
        queried = true;
        for (int at = 5; at + 1 < (int)paired.size(); at += 4) {
            uint16_t pid = (uint16_t)(paired[at] | (paired[at + 1] << 8));
            if (!pid) break;
            for (auto& m : kRog) {
                if (m.pid != pid || m.report == 0 || !m.col) continue;
                for (auto& c : group) {
                    if (!HasI(c.path, m.col)) continue;
                    HANDLE h = INVALID_HANDLE_VALUE;
                    if (!OpenCol(c, h)) continue;
                    int percent = -1;
                    bool charging = false, asleep = false;
                    if (RogRead(h, c, m, deadline, percent, charging, asleep) && !named(m.name) && !asleep)
                        Put(found, claimed, 0, 0, L"rog:" + Hex4(pid) + (m.key ? L":kb" : L":ms"), m.name, m.key ? L"keyboard" : L"mouse", percent, charging, L"ROG Omni Receiver");
                    poll::Close(h);
                    break;
                }
                break;
            }
        }
    }
    if (queried) poll::Claim(claimed, 0x0B05, 0x1ACE);
}

void RogAzothDongle(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline, std::vector<std::wstring>& seen) {
    bool asleep = false;
    for (auto& c : Match(all, 0x0B05, 0x1AD0, [](const HidInfo& col) {
             return poll::Iface(col.path) == 2 && col.outputLength >= 12 && HasI(col.path, L"col02");
         })) {
        if (!Live(deadline)) return;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        int wait = Budget(deadline, 500);
        if (wait <= 0) { poll::Close(h); return; }
        std::vector<uint8_t> r;
        auto res = RogQuery(h, c, 0x02, 0x12, 0x01, NowMs() + wait, r);
        if (res == RogReply::Asleep) asleep = true;
        if (res != RogReply::Ok) { poll::Close(h); continue; }
        gAzothAwake = true;
        bool have = false;
        for (auto& s : seen) if (s == L"ROG Azoth 96 HE") have = true;
        if (!have && r.size() > 9 && r[6] <= 100) {
            seen.emplace_back(L"ROG Azoth 96 HE");
            Put(found, claimed, 0, 0, L"rog:1C10:kb", L"ROG Azoth 96 HE", L"keyboard", r[6], r[9] == 1, L"2.4 GHz receiver");
        }
        poll::Close(h);
        return;
    }
    if (asleep && gAzothAwake) Dim(found, claimed, 0, 0, L"rog:1C10:kb");
}

void Rog(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    if (!Live(deadline)) return;
    std::vector<std::wstring> seen;
    auto named = [&](const wchar_t* name) {
        for (auto& s : seen) if (s == name) return true;
        seen.emplace_back(name);
        return false;
    };
    RogPelta(all, found, claimed, deadline, seen);
    RogCetra(all, found, claimed, deadline);
    RogOmni(all, found, claimed, deadline, seen);
    RogAzothDongle(all, found, claimed, deadline, seen);
    for (auto& m : kRog) {
        if (!Live(deadline) || poll::Taken(claimed, 0x0B05, m.pid)) continue;
        for (auto& c : Match(all, 0x0B05, m.pid, [&](const HidInfo& col) {
                 return col.outputLength >= 12 && col.usagePage >= 0xFF00 && (m.iface < 0 || poll::Iface(col.path) == m.iface) &&
                     (!m.col || HasI(col.path, m.col));
             })) {
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            int percent = -1;
            bool charging = false, asleep = false;
            if (!RogRead(h, c, m, deadline, percent, charging, asleep)) { poll::Close(h); continue; }
            if (m.report != 0 && asleep && !RogAwake[m.pid]) { poll::Close(h); continue; }
            if (m.report != 0 && !asleep) RogAwake[m.pid] = true;
            std::wstring key = L"rog:" + Hex4(m.pid) + (m.key ? L":kb" : L":ms");
            std::wstring via = m.report != 0 ? L"ROG Omni Receiver" : L"2.4 GHz receiver / USB";
            if (asleep) {
                if (!named(m.name)) Dim(found, claimed, 0x0B05, m.pid, key);
                poll::Claim(claimed, 0x0B05, m.pid);
            } else if (!named(m.name)) Put(found, claimed, 0x0B05, m.pid, key, m.name, m.key ? L"keyboard" : L"mouse", percent, charging, via);
            else poll::Claim(claimed, 0x0B05, m.pid);
            poll::Close(h);
            break;
        }
    }
}

// ---- Jabra ----

const uint16_t kJabraDect[] = {
    0x1000, 0x1016, 0x1017, 0x1018, 0x1021, 0x1022, 0x1023, 0x1037, 0x1038, 0x1039, 0x1041, 0x1042,
    0x1043, 0x1110, 0x1112, 0x1113, 0x1118, 0x111A, 0x111B, 0x111D, 0x111E, 0x111F, 0x1120, 0x1121,
    0x1122, 0x1123, 0x1124, 0x1126, 0x1131, 0x1132, 0x1133, 0x1134, 0x1135, 0x1136, 0x1140, 0x1141,
    0x1142, 0x1146, 0x1147, 0x1148, 0x114A, 0x114B, 0x114C, 0x114D, 0x114E, 0x114F, 0x1150, 0x1151,
    0xA700, 0xA701, 0xA702, 0xA703, 0xA704, 0xA705, 0xA706, 0xAE60, 0xAE62, 0xAE63,
};
std::map<uint16_t, uint8_t> JabraAddr;
std::map<uint16_t, int64_t> JabraSkip;
std::map<uint16_t, std::wstring> JabraNames;
uint8_t gJabraSeq = 0x20;

int JabraQuery(HANDLE h, const HidInfo& col, uint8_t dst, uint8_t cls, uint8_t op, int timeoutMs, std::vector<uint8_t>& payload) {
    payload.clear();
    uint8_t seq = gJabraSeq++;
    uint8_t req[] = {0x05, dst, 0x00, seq, 0x46, cls, op};
    if (!Out(h, col, req, 7)) return 0;
    int64_t end = NowMs() + timeoutMs;
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        std::vector<uint8_t> r;
        if (left <= 0 || !poll::ReadBody(h, left < 200 ? left : 200, r)) return 0;
        if (r.size() < 7 || r[0] != 0x05 || r[1] != 0x00 || r[2] != dst || r[3] != seq || (r[4] & 0xC0) != 0xC0) continue;
        if (r[5] == 0xFE) { payload = {r[6]}; return -1; }
        int len = r[4] & 0x3F;
        if (r[5] != cls || r[6] != op || len < 6 || len + 1 > (int)r.size()) continue;
        payload.assign(r.begin() + 7, r.begin() + (len + 1));
        return 1;
    }
    return 0;
}

void Jabra(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    if (!Live(deadline)) return;
    int64_t now = NowMs();
    std::vector<uint16_t> pids;
    for (auto& c : all) if (c.vid == 0x0B0E) {
        bool have = false;
        for (auto p : pids) if (p == c.pid) have = true;
        if (!have) pids.push_back(c.pid);
    }
    for (auto pid : pids) {
        if (!Live(deadline) || std::binary_search(std::begin(kJabraDect), std::end(kJabraDect), pid)) continue;
        if (JabraSkip.count(pid) && now < JabraSkip[pid]) continue;
        auto colls = Match(all, 0x0B0E, pid, [](const HidInfo& c) {
            return c.usagePage == 0xFF00 && (c.usage == 0x05 || c.usage == 0x01) && c.outputLength >= 64 && c.inputLength >= 64;
        });
        std::sort(colls.begin(), colls.end(), [](const HidInfo& a, const HidInfo& b) { return (a.usage == 0x05) > (b.usage == 0x05); });
        bool reported = false, probed = false, skippable = true, allNak = true;
        for (auto& c : colls) {
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            bool known = JabraAddr.count(pid) != 0;
            uint8_t addrKnown = known ? JabraAddr[pid] : 0;
            bool dongle = known ? addrKnown == 0x04 : HasI(c.product, L"Link");
            uint8_t order[2];
            int norder = 0;
            if (known) order[norder++] = addrKnown;
            else if (dongle) { order[norder++] = 0x04; order[norder++] = 0x08; }
            else { order[norder++] = 0x08; order[norder++] = 0x04; }
            if (dongle || norder == 1) skippable = false;
            uint8_t address = 0;
            bool offline = false;
            std::vector<uint8_t> p;
            for (int i = 0; i < norder; i++) {
                int rep = JabraQuery(h, c, order[i], 0x12, 0x02, (std::min)(700, Budget(deadline, 700)), p);
                if (rep == 1 && p.size() >= 2) { address = order[i]; break; }
                if (rep < 0 && order[i] == 0x04 && (dongle || (!p.empty() && p[0] == 0xF3))) { address = order[i]; offline = true; break; }
                if (rep >= 0) allNak = false;
            }
            if (!address) { JabraAddr.erase(pid); probed = true; poll::Close(h); continue; }
            JabraAddr[pid] = address;
            std::wstring via = address == 0x04 ? L"Jabra Link dongle" : L"USB cable";
            std::wstring key = L"jabra:" + Hex4(pid);
            if (!offline) {
                int percent = p.size() > 1 && p[1] <= 100 ? p[1] : -1;
                bool charging = !p.empty() && (p[0] & 1) != 0;
                if (!JabraNames.count(pid)) {
                    std::wstring n = L"Jabra headset";
                    std::vector<uint8_t> name;
                    if (JabraQuery(h, c, address, 0x02, 0x00, (std::min)(400, Budget(deadline, 400)), name) == 1 &&
                        name.size() > 1 && name[0] > 0 && name[0] + 1 <= (int)name.size()) {
                        auto text = Trim(Widen((const char*)name.data() + 1, name[0]));
                        if (!text.empty()) n = text;
                    }
                    JabraNames[pid] = n;
                }
                Put(found, claimed, 0x0B0E, pid, key, JabraNames[pid], L"headset", percent, charging, via);
            } else {
                std::wstring n = JabraNames.count(pid) ? JabraNames[pid] : L"Jabra headset";
                JabraNames.erase(pid);
                Down(found, claimed, 0x0B0E, pid, key, n, L"headset", via);
            }
            reported = true;
            poll::Close(h);
            break;
        }
        if (!reported && probed && skippable) JabraSkip[pid] = allNak ? INT64_MAX : now + 5 * 60000;
    }
}

// ---- Razer headsets ----

struct RazerCacheItem { int64_t at; std::wstring key, name, via; int percent; bool charging; };
std::map<uint16_t, RazerCacheItem> RazerCache;
uint8_t gHsSeq = 0;

std::vector<uint8_t> HsFrame(uint8_t cmd, uint8_t seq) {
    std::vector<uint8_t> b(64);
    b[0] = 0x02; b[2] = seq; b[6] = 0x04; b[9] = 0x80; b[10] = cmd;
    uint8_t sum = 0;
    for (int i = 0; i < 62; i++) sum ^= b[i];
    b[62] = sum;
    return b;
}

int HsQuery(HANDLE h, const HidInfo& col, uint8_t cmd, bool chroma, int64_t deadline) {
    uint8_t seq = chroma ? 0x60 : (uint8_t)(0x60 | (gHsSeq++ & 0x1F));
    auto frame = HsFrame(cmd, seq);
    if (!chroma) {
        frame[2] = seq;
        uint8_t sum = 0;
        for (int i = 0; i < 62; i++) sum ^= frame[i];
        frame[62] = sum;
    }
    if (!Out(h, col, frame.data(), (int)frame.size())) return -1;
    int64_t end = NowMs() + Budget(deadline, 650);
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        std::vector<uint8_t> r;
        if (left <= 0 || !poll::ReadBody(h, left, r) || r.size() < 64) break;
        if (r[0] != 0x02 || r[2] != seq || r[10] != cmd || r[12] < 1) continue;
        uint8_t sum = 0;
        for (int i = 1; i < 62; i++) sum ^= r[i];
        if (sum != r[62]) continue;
        if (chroma && (r[1] != 0x02 || r[3] || r[4] || r[5] || r[6] != 0x05 || r[7] || r[8] != 0x80 || r[9] != 0x80 || r[11] != 0x01 || r[12] != 0x01))
            continue;
        return r[13];
    }
    return -1;
}

void BlackSharkHyper(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t pid = 0x0565;
    if (poll::Taken(claimed, 0x1532, pid)) return;
    auto colls = Match(all, 0x1532, pid, [](const HidInfo& c) {
        return (c.usagePage == 0xFF14 || c.usagePage == 0xFF00) && c.usage == 1 && c.outputLength >= 64 && c.inputLength >= 64;
    });
    for (uint16_t page : {uint16_t(0xFF14), uint16_t(0xFF00)})
        for (auto& c : colls) {
            if (c.usagePage != page || !Live(deadline)) continue;
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            int level = HsQuery(h, c, 0x21, false, deadline);
            if (level < 0 || level > 100) { poll::Close(h); continue; }
            int charging = HsQuery(h, c, 0x2A, false, deadline);
            Put(found, claimed, 0x1532, pid, L"blackshark:0565", L"Razer BlackShark V2 HyperSpeed", L"headset", level, charging > 0, L"2.4 GHz receiver");
            poll::Close(h);
            return;
        }
}

void BarracudaChroma(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t pid = 0x0574;
    if (poll::Taken(claimed, 0x1532, pid)) return;
    for (auto& c : Match(all, 0x1532, pid, [](const HidInfo& col) {
             return poll::Iface(col.path) == 3 && col.usagePage == 0xFF14 && col.usage == 1 && col.outputLength >= 64 && col.inputLength >= 64;
         })) {
        if (!Live(deadline)) return;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        int level = HsQuery(h, c, 0x21, true, deadline);
        if (level < 0 || level > 100) { poll::Close(h); continue; }
        int charge = HsQuery(h, c, 0x2A, true, deadline);
        Put(found, claimed, 0x1532, pid, L"barracuda:0574", L"Razer Barracuda X Chroma", L"headset", level, charge == 1, L"2.4 GHz receiver");
        poll::Close(h);
        return;
    }
}

void Avnera(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline, uint16_t pid, const wchar_t* name, const wchar_t* key, int iface) {
    if (poll::Taken(claimed, 0x1532, pid)) return;
    const uint8_t fresh[] = {0xFF, 0x0F, 0x05, 0xFE, 0x12, 0x04, 0x1F, 0x08, 0x05};
    const uint8_t stale[] = {0xFF, 0x01, 0x00, 0xFE, 0x12, 0x04, 0x1F, 0x08, 0x05};
    for (auto& c : Match(all, 0x1532, pid, [&](const HidInfo& col) {
             return poll::Iface(col.path) == iface && col.usagePage == 0xFF00 && col.usage == 1 && col.featureLength == 64;
         })) {
        if (!Live(deadline)) return;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        auto boot = Fit({0xFF, 0x0A, 0x00, 0xFD, 0x04, 0x12, 0xF1, 0x02, 0x05}, 64);
        if (!poll::SetFeature(h, boot.data(), (int)boot.size())) { poll::Close(h); continue; }
        bool done = false;
        for (int read = 0; read < 5 && !done; read++) {
            int nap = Budget(deadline, 100);
            if (nap <= 0) { poll::Close(h); return; }
            Nap(nap);
            std::vector<uint8_t> r;
            if (!poll::GetFeature(h, 0xFF, 64, r) || r.size() < 15) continue;
            bool ok = memcmp(r.data(), fresh, 9) == 0;
            bool off = read == 4 && memcmp(r.data(), stale, 9) == 0;
            if (!ok && !off) continue;
            int mv = ok ? (r[12] << 8) | r[13] : 0;
            if (!mv) { Down(found, claimed, 0x1532, pid, key, name, L"headset", L"2.4 GHz receiver"); done = true; break; }
            bool charging = r[11] == 0x09;
            bool full = r[11] == 0x06;
            if (!charging && r[14] <= 100) Put(found, claimed, 0x1532, pid, key, name, L"headset", r[14], charging, L"2.4 GHz receiver", full);
            else { poll::Claim(claimed, 0x1532, pid); Dim(found, claimed, 0x1532, pid, key); }
            done = true;
        }
        poll::Close(h);
        if (done) return;
    }
}

std::vector<uint8_t> PaFrame(uint8_t total, uint8_t inner, uint8_t type, uint8_t cmd, uint8_t flag) {
    std::vector<uint8_t> b(64);
    b[0] = 0x02; b[1] = 0x80; b[2] = total; b[5] = 'P'; b[6] = 'A'; b[7] = inner; b[9] = type; b[10] = cmd; b[11] = flag;
    return b;
}

int PaQuery(HANDLE h, const HidInfo& col, uint8_t cmd, int64_t deadline) {
    auto wake = PaFrame(0x07, 0x0E, 0x02, 0xE1, 1);
    poll::Write(h, wake.data(), 64, 64);
    int nap = Budget(deadline, 35);
    if (nap > 0) Nap(nap);
    int value = -1;
    for (int attempt = 0; attempt < 3 && value < 0 && Live(deadline); attempt++) {
        poll::Write(h, wake.data(), 64, 64);
        nap = Budget(deadline, 35);
        if (nap > 0) Nap(nap);
        auto ask = PaFrame(0x08, 0x08, 0x03, cmd, 0);
        if (!Out(h, col, ask.data(), 64)) break;
        int64_t end = NowMs() + Budget(deadline, 150);
        while (NowMs() < end) {
            int left = (int)(end - NowMs());
            std::vector<uint8_t> r;
            if (left <= 0 || !poll::ReadBody(h, left, r)) break;
            if (r.size() >= 16 && r[0] == 0x02 && r[12] == cmd && r[13] == 0x01 && r[14] >= 1) { value = r[15]; break; }
        }
    }
    auto off = PaFrame(0x07, 0x0E, 0x02, 0xE1, 0);
    poll::Write(h, off.data(), 64, 64);
    return value;
}

void BlackShark2023(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (uint16_t pid : {uint16_t(0x0555), uint16_t(0x0A49)}) {
        if (!Live(deadline) || poll::Taken(claimed, 0x1532, pid)) continue;
        for (auto& c : Match(all, 0x1532, pid, [](const HidInfo& col) {
                 return col.usagePage == 0xFF00 && col.outputLength >= 64 && col.inputLength >= 16;
             })) {
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            int level = PaQuery(h, c, 0x21, deadline);
            if (level < 0 || level > 100) { poll::Close(h); continue; }
            int charging = PaQuery(h, c, 0x2A, deadline);
            const wchar_t* name = pid == 0x0A49 ? L"Razer BlackShark V2 Pro (Xbox)" : L"Razer BlackShark V2 Pro (2023)";
            Put(found, claimed, 0x1532, pid, L"blackshark:" + Hex4(pid), name, L"headset", level, charging > 0, L"2.4 GHz receiver");
            poll::Close(h);
            break;
        }
    }
}

struct BarGate {
    bool seen = false, queried = false;
    int64_t notBefore = 0, lastQuery = 0, retryAt = 0;
    int failures = 0;
    void Notice(int64_t now, bool appRunning) { if (seen) return; seen = true; notBefore = appRunning ? now + 15000 : now; }
    bool May(int64_t now) const { return seen && now >= notBefore && now >= retryAt && (!queried || now - lastQuery >= 60000); }
    bool Backing(int64_t now) const { return failures > 0 && now < retryAt; }
    void Begin(int64_t now) { queried = true; lastQuery = now; }
    void Succeeded() { failures = 0; retryAt = 0; }
    void Failed(int64_t now) {
        int shift = failures < 4 ? failures : 4;
        failures++;
        int64_t wait = (2LL * 60000) << shift;
        if (wait > 30LL * 60000) wait = 30LL * 60000;
        retryAt = now + wait;
    }
};
std::map<std::wstring, BarGate> BarGates;
bool gBarPolled = false;

bool BarCommand(HANDLE h, bool macronix, uint8_t& seq, uint8_t group, const uint8_t* body, int bodyLen, int64_t deadline) {
    seq = (uint8_t)(seq % 127 + 1);
    std::vector<uint8_t> payload(4 + bodyLen);
    payload[0] = 0x50; payload[1] = 0x41; payload[2] = group; payload[3] = seq;
    memcpy(payload.data() + 4, body, bodyLen);
    std::vector<uint8_t> f(64);
    if (macronix) {
        f[0] = 0x01; f[1] = 0x80; f[2] = (uint8_t)payload.size();
        memcpy(f.data() + 3, payload.data(), payload.size());
        return poll::Write(h, f.data(), 64, 64);
    }
    f[0] = 0x02; f[1] = 0x80; f[2] = (uint8_t)payload.size();
    memcpy(f.data() + 5, payload.data(), payload.size());
    uint16_t crc = Crc16(f.data(), 64);
    f[3] = (uint8_t)crc; f[4] = (uint8_t)(crc >> 8);
    for (int attempt = 0; attempt < 5 && Live(deadline); attempt++) {
        if (attempt > 0) {
            int nap = Budget(deadline, 50);
            if (nap <= 0) return false;
            Nap(nap);
        }
        std::vector<uint8_t> status;
        if (!poll::Write(h, f.data(), 64, 64) || !poll::GetInput(h, 0x02, 64, status) || status.size() < 2) return false;
        if (status[1] == 'O') return true;
        if (status[1] != 'F') return false;
    }
    return false;
}

bool BarAwait(HANDLE h, bool macronix, std::vector<uint8_t>& stream, const std::function<bool(const std::vector<uint8_t>&)>& match,
    int timeout, int64_t deadline, std::vector<uint8_t>& frame) {
    frame.clear();
    int cap = (int)(deadline - NowMs());
    if (cap < 0) cap = 0;
    int64_t end = NowMs() + (timeout < cap ? timeout : cap);
    while (NowMs() < end) {
        while (stream.size() >= 2) {
            int start = -1;
            for (int i = 0; i + 1 < (int)stream.size(); i++)
                if (stream[i] == 0x50 && stream[i + 1] == 0x49) { start = i; break; }
            if (start < 0) { stream.clear(); break; }
            if (start > 0) stream.erase(stream.begin(), stream.begin() + start);
            if (stream.size() < 10) break;
            int len = 10 + (stream[8] | (stream[9] << 8));
            if (len > 512) { stream.erase(stream.begin()); continue; }
            if ((int)stream.size() < len) break;
            frame.assign(stream.begin(), stream.begin() + len);
            stream.erase(stream.begin(), stream.begin() + len);
            if (match(frame)) return true;
        }
        int left = (int)(end - NowMs());
        std::vector<uint8_t> r;
        if (left <= 0 || !poll::ReadBody(h, left, r) || r.size() < 2) return false;
        if (macronix) {
            if (r.size() >= 3 && r[0] == 0x01 && r[1] == 0x80 && r[2] + 3 <= (int)r.size())
                stream.insert(stream.end(), r.begin() + 3, r.begin() + 3 + r[2]);
        } else if (r[0] == 0x02 && r[1] + 2 <= (int)r.size())
            stream.insert(stream.end(), r.begin() + 2, r.begin() + 2 + r[1]);
    }
    return false;
}

bool QueryBarracudaX(HANDLE h, const HidInfo& col, uint16_t pid, int64_t deadline, int& level, bool& charging) {
    level = -1;
    charging = false;
    bool macronix = pid == 0x0552;
    uint8_t seq = 0;
    if (macronix) {
        auto hello = Fit({0x01, 0x40}, col.outputLength);
        if (!poll::Write(h, hello.data(), (int)hello.size(), col.outputLength > 2 ? col.outputLength : 2)) return false;
        int64_t end = NowMs() + Budget(deadline, 500);
        bool app = false;
        while (NowMs() < end) {
            int left = (int)(end - NowMs());
            std::vector<uint8_t> hi;
            if (left <= 0 || !poll::ReadBody(h, left, hi) || hi.size() < 4) return false;
            if (hi[0] == 0x01 && hi[1] == 0x40) { app = hi[2] == 0x01 && hi[3] == 0x01; break; }
        }
        if (!app) return false;
    }
    std::vector<uint8_t> stream, ack, bat, cable;
    bool remoteSent = false;
    uint8_t onBody[] = {0x02, 0xE1, 1};
    bool on = BarCommand(h, macronix, seq, 0x0E, onBody, 3, deadline);
    if (on) remoteSent = true;
    uint8_t onSeq = seq;
    if (on && BarAwait(h, macronix, stream, [&](const std::vector<uint8_t>& f) {
            return f.size() >= 13 && f[10] == 0x0E && f[11] == (uint8_t)(0x80 | onSeq);
        }, 800, deadline, ack) && ack.size() > 12 && ack[12] == 0) {
        uint8_t get[] = {0x03, 0x21, 0x00, 0x00};
        if (BarCommand(h, macronix, seq, 0x08, get, 4, deadline) &&
            BarAwait(h, macronix, stream, [](const std::vector<uint8_t>& f) {
                return f.size() >= 13 && f[2] == 0x08 && f[10] == 0x21 && f[11] == 0x01;
            }, 1000, deadline, bat) && bat.size() >= 14 && bat[12] >= 1)
            level = bat[13];
        uint8_t chg[] = {0x03, 0x2A, 0x00, 0x00};
        if (level >= 0 && level <= 100 && BarCommand(h, macronix, seq, 0x08, chg, 4, deadline) &&
            BarAwait(h, macronix, stream, [](const std::vector<uint8_t>& f) {
                return f.size() >= 13 && f[2] == 0x08 && f[10] == 0x2A && f[11] == 0x01;
            }, 1000, deadline, cable) && cable.size() >= 14 && cable[12] >= 1)
            charging = cable[13] == 1;
    }
    if (remoteSent) {
        uint8_t off[] = {0x02, 0xE1, 0};
        BarCommand(h, macronix, seq, 0x0E, off, 3, deadline);
    }
    return level >= 0 && level <= 100;
}

void BarracudaX(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    bool appRunning = gBarPolled;
    gBarPolled = true;
    std::vector<std::wstring> paths;
    for (uint16_t pid : {uint16_t(0x054E), uint16_t(0x0550), uint16_t(0x0552)}) {
        if (!Live(deadline) || poll::Taken(claimed, 0x1532, pid)) continue;
        bool present = false;
        for (auto& c : all) if (c.vid == 0x1532 && c.pid == pid) present = true;
        if (!present) continue;
        poll::Claim(claimed, 0x1532, pid);
        uint16_t usage = pid == 0x0552 ? 0 : 1;
        auto colls = Match(all, 0x1532, pid, [&](const HidInfo& c) {
            return c.usagePage == 0xFF00 && c.usage == usage && c.outputLength >= 64 && c.inputLength >= 64;
        });
        if (colls.empty()) continue;
        auto& c = colls[0];
        paths.push_back(c.path);
        auto& gate = BarGates[c.path];
        int64_t now = NowMs();
        gate.Notice(now, appRunning);
        std::wstring key = L"barracuda:" + Hex4(pid);
        if (!gate.May(now)) {
            if (gate.Backing(now)) Dim(found, claimed, 0x1532, pid, key);
            else if (Memory.count(key) && Memory[key].known)
                Put(found, claimed, 0x1532, pid, key, L"Razer Barracuda X (2022)", L"headset", Memory[key].percent, Memory[key].charging, L"2.4 GHz receiver");
            continue;
        }
        gate.Begin(now);
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) { gate.Failed(now); Dim(found, claimed, 0x1532, pid, key); continue; }
        int level = -1;
        bool charging = false;
        if (QueryBarracudaX(h, c, pid, deadline, level, charging)) {
            gate.Succeeded();
            Put(found, claimed, 0x1532, pid, key, L"Razer Barracuda X (2022)", L"headset", level, charging, L"2.4 GHz receiver");
        } else { gate.Failed(now); Dim(found, claimed, 0x1532, pid, key); }
        poll::Close(h);
    }
    for (auto it = BarGates.begin(); it != BarGates.end();) {
        bool keep = false;
        for (auto& p : paths) if (p == it->first) keep = true;
        if (!keep) it = BarGates.erase(it);
        else ++it;
    }
}

uint8_t gV3xTx = 0x40;

bool V3xGet(HANDLE h, uint8_t cmd, int64_t deadline, uint8_t& value) {
    value = 0;
    for (int attempt = 0; attempt < 4 && Live(deadline); attempt++) {
        uint8_t req[64]{};
        req[0] = 0x07; req[2] = ++gV3xTx; req[6] = 0x02; req[7] = 0x07; req[8] = cmd;
        uint8_t crc = 0;
        for (int i = 3; i <= 60; i++) crc ^= req[i];
        req[62] = crc;
        if (!poll::SetFeature(h, req, 64)) return false;
        int nap = Budget(deadline, 60);
        if (nap <= 0) return false;
        Nap(nap);
        std::vector<uint8_t> r;
        if (!poll::GetFeature(h, 0x07, 64, r) || r.size() < 63) continue;
        if (r[2] != gV3xTx || r[7] != 0x07 || r[8] != cmd || r[6] < 2) continue;
        if (r[1] != 0x02 && r[1] != 0x01) return false;
        value = r[10];
        return true;
    }
    return false;
}

void BlackSharkV3X(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (uint16_t pid : {uint16_t(0x057D), uint16_t(0x057C)}) {
        if (!Live(deadline) || poll::Taken(claimed, 0x1532, pid)) continue;
        auto colls = Match(all, 0x1532, pid, [](const HidInfo& c) { return poll::Iface(c.path) == 0 && c.featureLength >= 64; });
        if (colls.empty()) continue;
        std::wstring key = L"blackshark:" + Hex4(pid);
        if (RazerCache.count(pid) && NowMs() - RazerCache[pid].at < 5 * 60000) {
            auto& cache = RazerCache[pid];
            Put(found, claimed, 0x1532, pid, key, cache.name, L"headset", cache.percent, cache.charging, cache.via);
            continue;
        }
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(colls[0], h)) continue;
        uint8_t level = 0, charging = 0;
        if (V3xGet(h, 0x80, deadline, level) && level <= 100) {
            V3xGet(h, 0x84, deadline, charging);
            std::wstring via = pid == 0x057D ? L"2.4 GHz receiver" : L"USB cable";
            RazerCache[pid] = {NowMs(), key, L"Razer BlackShark V3 X", via, level, charging == 1};
            Put(found, claimed, 0x1532, pid, key, L"Razer BlackShark V3 X", L"headset", level, charging == 1, via);
        }
        poll::Close(h);
    }
}

std::vector<uint8_t> V3Packet(uint8_t dir, uint8_t cls) {
    std::vector<uint8_t> b(64);
    b[0] = 0x02; b[2] = 0x60; b[6] = 0x04; b[9] = dir; b[10] = cls;
    uint8_t crc = 0;
    for (int i = 0; i < 62; i++) crc ^= b[i];
    b[62] = crc;
    return b;
}

bool V3Get(HANDLE h, const HidInfo& col, uint8_t cls, int64_t deadline, std::vector<uint8_t>& reply) {
    reply.clear();
    auto pkt = V3Packet(0x80, cls);
    if (!Out(h, col, pkt.data(), 64)) return false;
    int64_t end = NowMs() + Budget(deadline, 600);
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        if (left <= 0 || !poll::ReadBody(h, left, reply)) return false;
        if (reply.size() < 15) return false;
        if (reply[0] == 0x02 && reply[2] == 0x60 && reply[10] == cls) return true;
    }
    return false;
}

void BlackSharkV3(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (uint16_t pid : {uint16_t(0x0576), uint16_t(0x0577), uint16_t(0x0579), uint16_t(0x057A), uint16_t(0x0A4E), uint16_t(0x0A55)}) {
        if (!Live(deadline) || poll::Taken(claimed, 0x1532, pid)) continue;
        auto colls = Match(all, 0x1532, pid, [](const HidInfo& c) { return poll::Iface(c.path) == 5 && c.outputLength >= 64 && c.inputLength >= 15; });
        if (colls.empty()) continue;
        std::wstring key = L"blackshark:" + Hex4(pid);
        const wchar_t* name = (pid == 0x0A4E || pid == 0x0A55) ? L"Razer BlackShark V3 Pro for Xbox"
            : (pid == 0x0576 || pid == 0x0577) ? L"Razer BlackShark V3 Pro" : L"Razer BlackShark V3";
        bool cable = pid == 0x0576 || pid == 0x0579 || pid == 0x0A4E;
        std::wstring via = cable ? L"USB cable" : L"2.4 GHz receiver";
        if (RazerCache.count(pid) && NowMs() - RazerCache[pid].at < 5 * 60000) {
            Put(found, claimed, 0x1532, pid, key, name, L"headset", RazerCache[pid].percent, RazerCache[pid].charging, via);
            continue;
        }
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(colls[0], h)) continue;
        auto a = V3Packet(0x00, 0x02), b = V3Packet(0x00, 0x2A), d = V3Packet(0x80, 0x2A);
        Out(h, colls[0], a.data(), 64);
        Out(h, colls[0], b.data(), 64);
        Out(h, colls[0], d.data(), 64);
        int nap = Budget(deadline, 250);
        if (nap <= 0) { poll::Close(h); return; }
        Nap(nap);
        std::vector<uint8_t> r, ch;
        if (!V3Get(h, colls[0], 0x21, deadline, r) || r.size() < 15 || r[13] > 100) {
            Down(found, claimed, 0x1532, pid, key, name, L"headset", via);
            poll::Close(h);
            continue;
        }
        bool cableCharging = V3Get(h, colls[0], 0x2A, deadline, ch) && ch.size() > 13 && ch[13] == 1;
        bool charging = r[14] != 0 || cableCharging;
        RazerCache[pid] = {NowMs(), key, name, via, r[13], charging};
        Put(found, claimed, 0x1532, pid, key, name, L"headset", r[13], charging, via);
        poll::Close(h);
    }
}

void RazerHeadsets(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    if (!Live(deadline)) return;
    BlackSharkHyper(all, found, claimed, deadline);
    BarracudaChroma(all, found, claimed, deadline);
    BarracudaX(all, found, claimed, deadline);
    Avnera(all, found, claimed, deadline, 0x0528, L"Razer BlackShark V2 Pro (2020)", L"blackshark:0528", 3);
    Avnera(all, found, claimed, deadline, 0x0536, L"Razer Barracuda X (2021)", L"barracuda:0536", 3);
    Avnera(all, found, claimed, deadline, 0x051C, L"Razer Nari", L"razer:nari:051c", 5);
    BlackShark2023(all, found, claimed, deadline);
    BlackSharkV3X(all, found, claimed, deadline);
    BlackSharkV3(all, found, claimed, deadline);
}

bool KrakenStatus(const std::vector<uint8_t>& buf, int& level, bool& charging) {
    level = -1;
    charging = false;
    int i = 0;
    while (i < (int)buf.size()) {
        if (buf[i] != 0x04) { i++; continue; }
        if (i + 2 >= (int)buf.size()) return false;
        int end = i + 3 + buf[i + 2];
        if (end > (int)buf.size()) return false;
        if (end - i >= 14 && buf[i + 1] == 0x0E && buf[i + 2] == 0x1C && buf[i + 3] == 0x01 && buf[i + 4] == 0xF3 && buf[i + 5] == 0xFF &&
            buf[i + 7] == 0x02 && buf[i + 8] == 0x20 && buf[i + 9] == 0x24 && buf[i + 13] <= 100) {
            level = buf[i + 13];
            charging = (buf[i + 10] & 0x04) != 0;
            return true;
        }
        i = end;
    }
    return false;
}

bool SynapseRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return true;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool hit = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            std::wstring name = pe.szExeFile;
            auto dot = name.rfind(L'.');
            if (dot != std::wstring::npos) name.resize(dot);
            if (StartsI(name, L"razer synapse")) hit = true;
        } while (!hit && Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return hit;
}

void KrakenV3Pro(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    if (!Live(deadline) || poll::Taken(claimed, 0x1532, 0x052C)) return;
    bool present = false;
    for (auto& c : all) if (c.vid == 0x1532 && c.pid == 0x052C) present = true;
    if (!present || SynapseRunning()) return;
    for (auto& port : ComPorts(L"VID_1532&PID_052C")) {
        if (!Live(deadline)) return;
        HANDLE handle = INVALID_HANDLE_VALUE;
        if (!ComOpen(port, 9600, 50, 200, 0, 300, false, handle)) continue;
        uint8_t req[28]{};
        req[0] = 0x01; req[1] = 0xF3; req[2] = 0xFF; req[3] = 0x18; req[4] = 0x02; req[5] = 0x20; req[6] = 0x24;
        if (!ComWrite(handle, req, 28)) { ComClose(handle); continue; }
        std::vector<uint8_t> buf;
        int64_t end = NowMs() + Budget(deadline, 700);
        bool foundStatus = false;
        int level = -1;
        bool charging = false;
        while (!foundStatus && NowMs() < end && buf.size() < 4096) {
            auto chunk = ComRead(handle, 128);
            if (!chunk) break;
            if (chunk->empty()) continue;
            buf.insert(buf.end(), chunk->begin(), chunk->end());
            foundStatus = KrakenStatus(buf, level, charging);
        }
        ComClose(handle);
        if (!foundStatus) Down(found, claimed, 0x1532, 0x052C, L"razer:kraken-v3-pro", L"Razer Kraken V3 Pro", L"headset", L"2.4 GHz receiver");
        else Put(found, claimed, 0x1532, 0x052C, L"razer:kraken-v3-pro", L"Razer Kraken V3 Pro", L"headset", level, charging, L"2.4 GHz receiver");
        return;
    }
}

void BarracudaPro(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x1532, pid = 0x053A;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    auto colls = Match(all, vid, pid, [](const HidInfo& c) { return c.usagePage == 0xFF00 && c.outputLength >= 64; });
    if (colls.empty()) return;
    HANDLE h = INVALID_HANDLE_VALUE;
    if (!OpenCol(colls[0], h)) return;
    auto query = [](uint8_t cmd) {
        std::vector<uint8_t> b(64);
        uint8_t head[] = {0x01, 0x80, 0x08, 0x50, 0x41, 0x08, 0x08, 0x03, cmd};
        memcpy(b.data(), head, sizeof(head));
        return b;
    };
    auto remote = [](bool on) {
        std::vector<uint8_t> b(64);
        uint8_t head[] = {0x01, 0x80, 0x07, 0x50, 0x41, 0x0E, 0x08, 0x02, 0xE1, on ? (uint8_t)1 : (uint8_t)0};
        memcpy(b.data(), head, sizeof(head));
        return b;
    };
    auto drain = [&] { std::vector<uint8_t> junk; for (int i = 0; i < 8 && poll::ReadBody(h, 20, junk); i++) {} };
    auto ask = [&](uint8_t cmd) {
        for (int attempt = 0; attempt < 4 && Live(deadline); attempt++) {
            drain();
            auto q = query(cmd);
            if (!poll::Write(h, q.data(), 64, 64)) return -1;
            for (int i = 0; i < 6; i++) {
                std::vector<uint8_t> r;
                if (!poll::ReadBody(h, Budget(deadline, 150), r) || r.size() < 17) continue;
                if (r[13] == cmd && (r[14] == 0x01 || r[14] == 0x02) && r[15] > 0 && r[15] <= 32) return (int)r[16];
            }
        }
        return -1;
    };
    bool on = false;
    for (int attempt = 0; attempt < 3 && !on && Live(deadline); attempt++) {
        drain();
        auto frame = remote(true);
        on = poll::Write(h, frame.data(), 64, 64);
        if (!on) {
            int nap = Budget(deadline, 150 * (attempt + 1));
            if (nap > 0) Nap(nap);
        }
    }
    int level = -1, charging = -1;
    if (on) {
        int nap = Budget(deadline, 50);
        if (nap > 0) Nap(nap);
        level = ask(0x21);
        if (level >= 0) charging = ask(0x2A);
        drain();
        auto off = remote(false);
        poll::Write(h, off.data(), 64, 64);
    }
    if (level < 0 || level > 100) Down(found, claimed, vid, pid, L"barracuda:053A", L"Razer Barracuda Pro", L"headset", L"2.4 GHz receiver");
    else Put(found, claimed, vid, pid, L"barracuda:053A", L"Razer Barracuda Pro", L"headset", level, charging > 0, L"2.4 GHz receiver");
    poll::Close(h);
}

// ---- Logitech G435 / G735 / Centurion ----

const uint8_t kG435Init[] = {0x50, 0x41, 0x06, 0x01, 0x0D, 0x00, 0x25, 0x34, 0x12, 0x5A, 0x5A, 0x01, 0x00, 0x00, 0x00, 0xF0, 0x00, 0x00, 0x00};
const int kG435Mv[] = {4200, 4150, 4100, 4050, 4000, 3950, 3900, 3850, 3800, 3750, 3700, 3650, 3600, 3550, 3500, 3400};
const int kG435Pct[] = {100, 95, 90, 85, 80, 75, 70, 62, 55, 45, 35, 25, 15, 10, 5, 0};

int G435Percent(int mv) {
    if (mv >= kG435Mv[0]) return 100;
    for (int i = 1; i < 16; i++)
        if (mv >= kG435Mv[i])
            return kG435Pct[i] + ((kG435Pct[i - 1] - kG435Pct[i]) * (mv - kG435Mv[i]) + (kG435Mv[i - 1] - kG435Mv[i]) / 2) / (kG435Mv[i - 1] - kG435Mv[i]);
    return 0;
}

std::vector<uint8_t> AdfFrame(uint8_t cmd, const uint8_t* body, int n) {
    std::vector<uint8_t> f(65);
    f[1] = cmd;
    f[2] = (uint8_t)n;
    for (int i = 0; i < n && i + 4 < 64; i++) f[5 + i] = body[i];
    uint16_t crc = Crc16(f.data() + 1, 64);
    f[3] = (uint8_t)crc;
    f[4] = (uint8_t)(crc >> 8);
    return f;
}

int ParseMv(const std::vector<uint8_t>& data) {
    for (int i = 0; i + 8 <= (int)data.size(); i++)
        if (data[i] == 0x00 && data[i + 1] == 0x07 && data[i + 2] == 0x00 && data[i + 3] == 0x06 && data[i + 5] == 0x00) {
            int mv = data[i + 6] | (data[i + 7] << 8);
            if (mv >= 2500 && mv <= 4500) return mv;
        }
    return -1;
}

bool AdfTransact(HANDLE h, const HidInfo& col, uint8_t cmd, const uint8_t* body, int n, int waitMs, int& mv) {
    auto frame = AdfFrame(cmd, body, n);
    if (!Out(h, col, frame.data(), (int)frame.size())) return false;
    int64_t end = NowMs() + waitMs;
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        if (left <= 0) return true;
        std::vector<uint8_t> r;
        if (!poll::ReadBody(h, left, r)) continue;
        int got = ParseMv(r);
        if (mv == INT32_MIN && got >= 0) { mv = got; return true; }
    }
    return true;
}

int G435Millivolts(HANDLE h, const HidInfo& col, int64_t deadline) {
    int ignore = 0;
    uint8_t one[] = {0x01};
    if (Budget(deadline, 50) <= 0 || !AdfTransact(h, col, 0x84, one, 1, Budget(deadline, 50), ignore)) return -1;
    AdfTransact(h, col, 0x85, one, 1, Budget(deadline, 50), ignore);
    AdfTransact(h, col, 0x80, kG435Init, (int)sizeof(kG435Init), Budget(deadline, 450), ignore);
    uint8_t seq = 2;
    auto pa = [&](uint8_t cat, uint8_t len, const uint8_t* payload, int n) {
        std::vector<uint8_t> cmd(5 + n);
        cmd[0] = 0x50; cmd[1] = 0x41; cmd[2] = cat; cmd[3] = seq; cmd[4] = len;
        if (n) memcpy(cmd.data() + 5, payload, n);
        seq = (uint8_t)(seq % 127 + 1);
        return cmd;
    };
    uint8_t e0[] = {0xE0}, e1[] = {0xE1, 0x01}, bat[] = {0x00, 0x31};
    auto send = [&](const std::vector<uint8_t>& cmd, int wait, int& slot) { AdfTransact(h, col, 0x80, cmd.data(), (int)cmd.size(), wait, slot); };
    send(pa(0x0E, 1, e0, 1), Budget(deadline, 120), ignore);
    send(pa(0x0E, 2, e1, 2), Budget(deadline, 120), ignore);
    send(pa(0x0E, 1, e0, 1), Budget(deadline, 120), ignore);
    int mv = INT32_MIN;
    send(pa(0x06, 1, bat, 2), Budget(deadline, 250), mv);
    uint8_t two[] = {0x02};
    int ignore2 = 0;
    AdfTransact(h, col, 0x85, two, 1, 50, ignore2);
    return mv == INT32_MIN ? -1 : mv;
}

void G435Adf(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x046D, pid = 0x0ADF;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    auto colls = Match(all, vid, pid, [](const HidInfo& c) { return c.usagePage == 0xFF00 && c.usage == 1 && c.inputLength == 65 && c.outputLength == 65; });
    if (colls.empty()) return;
    HANDLE h = INVALID_HANDLE_VALUE;
    if (!OpenCol(colls[0], h)) return;
    int mv = G435Millivolts(h, colls[0], deadline);
    if (mv < 0) Down(found, claimed, vid, pid, L"g435:0ADF", L"Logitech G435", L"headset", L"2.4 GHz receiver");
    else Put(found, claimed, vid, pid, L"g435:0ADF", L"Logitech G435", L"headset", G435Percent(mv), false, L"2.4 GHz receiver");
    poll::Close(h);
}

struct AcbGate {
    bool seen = false, charging = false, have = false;
    int64_t next = 0, lastAt = 0, busyUntil = 0;
    int lastMv = -1, peak = 0, percent = 0;
    void Notice(int64_t now, bool appRunning) { if (seen) return; seen = true; next = appRunning ? now + 15000 : now; }
    bool Due(int64_t now) const { return seen && now >= next; }
    void Done(int64_t now, bool ok) { next = now + (ok ? 15LL * 60000 : 5LL * 60000); }
    bool Observe(int mv, int64_t now) {
        bool neighbour = lastMv >= 0 && now - lastAt <= 2LL * 60 * 60 * 1000;
        if (!neighbour) charging = false;
        else if (charging) charging = mv >= peak - 15;
        else if (mv - lastMv >= 30) { charging = true; peak = mv; }
        if (!charging) peak = 0;
        else if (mv > peak) peak = mv;
        lastMv = mv;
        lastAt = now;
        return charging;
    }
};
std::map<std::wstring, AcbGate> AcbGates;
bool gAcbPolled = false;

int AcbAck(HANDLE h, int64_t deadline) {
    int64_t end = NowMs() + Budget(deadline, 800);
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        if (left <= 0) return -1;
        std::vector<uint8_t> r;
        if (!poll::ReadBody(h, left < 100 ? left : 100, r)) continue;
        if (r.size() >= 2 && r[0] == 0x06) return r[1];
    }
    return -1;
}

bool AcbBridge(HANDLE h, const HidInfo& col, const uint8_t* msg, int n, int64_t deadline) {
    if (!Out(h, col, msg, n)) return false;
    return AcbAck(h, deadline) >= 0;
}

int AcbBatteryRaw(const std::vector<uint8_t>& data) {
    for (int i = 0; i + 7 <= (int)data.size(); i++)
        if (data[i] == 0x07 && data[i + 1] == 0x00 && data[i + 2] == 0x06 && (data[i + 3] & 0x80) && data[i + 4] == 0x00)
            return data[i + 5] | (data[i + 6] << 8);
    return -1;
}

int AcbRemote(const std::vector<uint8_t>& data, uint8_t cmd) {
    for (int i = 0; i + 4 <= (int)data.size(); i++)
        if (data[i] == 0x02 && data[i + 1] == 0x00 && data[i + 2] == cmd) return data[i + 3];
    return -1;
}

int AcbQuery(HANDLE h, const HidInfo& col, uint8_t& seq, uint8_t cat, uint8_t len, const uint8_t* payload, int n, int64_t deadline, const std::function<int(const std::vector<uint8_t>&)>& parse) {
    std::vector<uint8_t> pa(5 + n);
    pa[0] = 0x50; pa[1] = 0x41; pa[2] = cat; pa[3] = seq; pa[4] = len;
    if (n) memcpy(pa.data() + 5, payload, n);
    seq = (uint8_t)(seq % 127 + 1);
    std::vector<uint8_t> send(5 + pa.size());
    send[0] = 0x06; send[1] = 0x04; send[2] = 0x03; send[3] = (uint8_t)pa.size(); send[4] = (uint8_t)(pa.size() >> 8);
    memcpy(send.data() + 5, pa.data(), pa.size());
    if (!AcbBridge(h, col, send.data(), (int)send.size(), deadline)) return -1;
    int64_t end = NowMs() + Budget(deadline, 1500);
    while (NowMs() < end) {
        std::vector<uint8_t> r;
        if (!poll::GetFeature(h, 0x06, 64, r)) return -1;
        if (r.size() < 2 || r[1] == 0xFF) {
            int nap = Budget(deadline, 30);
            if (nap <= 0) return -1;
            Nap(nap);
            continue;
        }
        int v = parse(r);
        if (v >= 0) return v;
    }
    return -1;
}

int ReadAcb(HANDLE h, const HidInfo& col, int64_t deadline, bool& off) {
    off = false;
    uint8_t open[] = {0x06, 0x01, 0x03};
    if (!Out(h, col, open, 3)) return -1;
    int mv = -1;
    if (AcbAck(h, deadline) < 0) mv = -1;
    else {
        for (int i = 0; i < 16; i++) {
            std::vector<uint8_t> drain;
            if (!poll::GetFeature(h, 0x06, 64, drain) || drain.size() < 2 || drain[1] == 0xFF) break;
        }
        uint8_t seq = 1;
        uint8_t e3[] = {0xE3};
        int connected = AcbQuery(h, col, seq, 0x0E, 1, e3, 1, deadline, [](const std::vector<uint8_t>& r) { return AcbRemote(r, 0xE3); });
        if (connected == 0) off = true;
        else {
            uint8_t bat[] = {0x00, 0x31};
            mv = AcbQuery(h, col, seq, 0x06, 1, bat, 2, deadline, AcbBatteryRaw);
            if (!(mv >= 2500 && mv <= 4600)) {
                uint8_t e1[] = {0xE1, 0x01};
                AcbQuery(h, col, seq, 0x0E, 2, e1, 2, deadline, [](const std::vector<uint8_t>&) { return 0; });
                mv = AcbQuery(h, col, seq, 0x06, 1, bat, 2, deadline, AcbBatteryRaw);
                if (!(mv >= 2500 && mv <= 4600)) mv = -1;
            }
        }
    }
    uint8_t closeb[] = {0x06, 0x08, 0x03};
    AcbBridge(h, col, closeb, 3, deadline);
    return off ? -1 : mv;
}

const GUID kMeter{0xC02216F6, 0x8C67, 0x4B5B, {0x9D, 0x00, 0xD0, 0x08, 0xE7, 0x3E, 0x00, 0x64}};

bool G435Busy(int64_t deadline) {
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return false;
    IMMDeviceCollection* col = nullptr;
    HRESULT hr = en->EnumAudioEndpoints(eAll, DEVICE_STATE_ACTIVE, &col);
    en->Release();
    if (FAILED(hr) || !col) return false;
    UINT n = 0;
    col->GetCount(&n);
    bool hit = false;
    PROPERTYKEY friendly{{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
    for (UINT i = 0; i < n && !hit; i++) {
        IMMDevice* dev = nullptr;
        if (FAILED(col->Item(i, &dev)) || !dev) continue;
        IPropertyStore* store = nullptr;
        std::wstring name;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store)) && store) {
            PROPVARIANT var{};
            PropVariantInit(&var);
            if (SUCCEEDED(store->GetValue(friendly, &var)) && var.vt == VT_LPWSTR && var.pwszVal) name = var.pwszVal;
            PropVariantClear(&var);
            store->Release();
        }
        if (!Word(name, L"g435")) { dev->Release(); continue; }
        std::wstring low = Lower(name);
        if (low.find(L"hands-free") != std::wstring::npos || low.find(L"bluetooth") != std::wstring::npos) { dev->Release(); continue; }
        IAudioMeterInformation* meter = nullptr;
        dev->Activate(kMeter, CLSCTX_ALL, nullptr, (void**)&meter);
        dev->Release();
        if (!meter) continue;
        for (int sample = 0; sample < 5 && !hit && Live(deadline); sample++) {
            if (sample > 0) {
                int nap = Budget(deadline, 50);
                if (nap <= 0) break;
                Nap(nap);
            }
            float peak = 0;
            if (SUCCEEDED(meter->GetPeakValue(&peak)) && peak > 0.001f) hit = true;
        }
        meter->Release();
    }
    col->Release();
    return hit;
}

bool G435Usb(int64_t deadline) {
    if (!Live(deadline)) return false;
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return false;
    IMMDeviceCollection* col = nullptr;
    if (FAILED(en->EnumAudioEndpoints(eAll, DEVICE_STATE_ACTIVE, &col))) { en->Release(); return false; }
    en->Release();
    UINT n = 0;
    col->GetCount(&n);
    bool hit = false;
    PROPERTYKEY friendly{{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
    for (UINT i = 0; i < n && !hit; i++) {
        IMMDevice* dev = nullptr;
        if (FAILED(col->Item(i, &dev)) || !dev) continue;
        IPropertyStore* store = nullptr;
        std::wstring name;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store)) && store) {
            PROPVARIANT var{};
            PropVariantInit(&var);
            if (SUCCEEDED(store->GetValue(friendly, &var)) && var.vt == VT_LPWSTR && var.pwszVal) name = var.pwszVal;
            PropVariantClear(&var);
            store->Release();
        }
        std::wstring low = Lower(name);
        if (!Word(name, L"g435") || low.find(L"hands-free") != std::wstring::npos || low.find(L"bluetooth") != std::wstring::npos) { dev->Release(); continue; }
        IAudioMeterInformation* meter = nullptr;
        dev->Activate(kMeter, CLSCTX_ALL, nullptr, (void**)&meter);
        dev->Release();
        if (!meter) continue;
        float peak = 0;
        if (SUCCEEDED(meter->GetPeakValue(&peak)) && peak > 0.0001f) hit = true;
        meter->Release();
    }
    col->Release();
    return hit;
}

void G435Acb(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x046D, pid = 0x0ACB;
    bool appRunning = gAcbPolled;
    gAcbPolled = true;
    if (poll::Taken(claimed, vid, pid)) return;
    bool present = false;
    for (auto& c : all) if (c.vid == vid && c.pid == pid) present = true;
    auto colls = Match(all, vid, pid, [](const HidInfo& c) { return c.usagePage == 0xFFC0 && c.usage == 1 && c.featureLength == 64 && c.outputLength >= 64; });
    for (auto it = AcbGates.begin(); it != AcbGates.end();) {
        bool keep = false;
        for (auto& c : colls) if (c.path == it->first) keep = true;
        if (!keep) it = AcbGates.erase(it);
        else ++it;
    }
    if (!present) return;
    poll::Claim(claimed, vid, pid);
    if (colls.empty()) return;
    auto& c = colls[0];
    auto& gate = AcbGates[c.path];
    int64_t now = NowMs();
    gate.Notice(now, appRunning);
    auto report = [&] {
        if (gate.have) Put(found, claimed, vid, pid, L"g435:0ACB", L"Logitech G435", L"headset", gate.percent, gate.charging, L"2.4 GHz receiver");
    };
    if (!gate.Due(now) || now < gate.busyUntil || !Live(deadline)) { report(); return; }
    if (G435Busy(deadline)) { gate.busyUntil = now + 30000; report(); return; }
    HANDLE h = INVALID_HANDLE_VALUE;
    if (!OpenCol(c, h)) { gate.Done(now, false); report(); return; }
    bool off = false;
    int mv = ReadAcb(h, c, deadline, off);
    bool failed = !off && mv < 0;
    gate.Done(NowMs(), !failed);
    if (failed) { poll::Close(h); report(); return; }
    if (off) { Down(found, claimed, vid, pid, L"g435:0ACB", L"Logitech G435", L"headset", L"2.4 GHz receiver"); gate.have = false; poll::Close(h); return; }
    gate.percent = G435Percent(mv);
    gate.charging = gate.Observe(mv, now);
    gate.have = true;
    Put(found, claimed, vid, pid, L"g435:0ACB", L"Logitech G435", L"headset", gate.percent, gate.charging, L"2.4 GHz receiver");
    poll::Close(h);
}

struct G435Est { int lastReal = -1; uint64_t usage = 0, tick = 0; int rate = 0; };
G435Est gG435;
bool gG435Loaded = false;

struct BtLevel { bool connected = false; int percent = -1; };

BtLevel G435Bluetooth() {
    BtLevel best;
    for (auto& id : BtIds()) {
        if (!HasI(id, L"BTHENUM")) continue;
        DEVINST node = 0;
        if (Locate(id, node) != CR_SUCCESS) continue;
        std::wstring name = PropText(node, kFriendly);
        if (!Word(name, L"g435")) continue;
        bool connected = HasI(id, L"BTHENUM\\DEV_") && PropFlag(node, kConnected);
        int pct = -1;
        uint32_t type = 0;
        std::vector<uint8_t> data;
        if (PropBytes(node, kBattery, type, data) && type == 0x03 && !data.empty() && data[0] <= 100) pct = data[0];
        bool hfp = HasI(id, L"{0000111e-0000-1000-8000-00805f9b34fb}");
        if (hfp && pct >= 0) return {connected, pct};
        if (pct >= 0 && best.percent < 0) best = {connected, pct};
        if (connected && best.percent >= 0) best = {true, best.percent};
    }
    return best;
}

void LoadG435() {
    if (!Reg().ready) return;
    HKEY k = nullptr;
    if (Reg().open(HKEY_CURRENT_USER, L"Software\\WirelessBattery\\G435", 0, KEY_READ, &k) != ERROR_SUCCESS) return;
    DWORD type = 0, size = 4, value = 0;
    if (Reg().query(k, L"LastReal", nullptr, &type, (LPBYTE)&value, &size) == ERROR_SUCCESS && type == REG_DWORD && value <= 100) gG435.lastReal = (int)value;
    size = 4;
    if (Reg().query(k, L"UsageSec", nullptr, &type, (LPBYTE)&value, &size) == ERROR_SUCCESS && type == REG_DWORD) gG435.usage = value;
    size = 4;
    if (Reg().query(k, L"RateMilli", nullptr, &type, (LPBYTE)&value, &size) == ERROR_SUCCESS && type == REG_DWORD && value >= 1000 && value <= 50000) gG435.rate = (int)value;
    Reg().close(k);
}

void SaveG435() {
    if (!Reg().ready) return;
    HKEY k = nullptr;
    if (Reg().create(HKEY_CURRENT_USER, L"Software\\WirelessBattery\\G435", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    DWORD real = gG435.lastReal < 0 ? (DWORD)-1 : (DWORD)gG435.lastReal;
    DWORD usage = (DWORD)(gG435.usage > 0x7FFFFFFF ? 0x7FFFFFFF : gG435.usage);
    DWORD rate = (DWORD)gG435.rate;
    Reg().set(k, L"LastReal", 0, REG_DWORD, (const BYTE*)&real, 4);
    Reg().set(k, L"UsageSec", 0, REG_DWORD, (const BYTE*)&usage, 4);
    Reg().set(k, L"RateMilli", 0, REG_DWORD, (const BYTE*)&rate, 4);
    Reg().close(k);
}

void G435Jieli(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x4C4A, pid = 0x4155;
    if (poll::Taken(claimed, vid, pid)) return;
    bool present = false;
    for (auto& c : all) if (c.vid == vid && c.pid == pid) present = true;
    if (!present) return;
    poll::Claim(claimed, vid, pid);
    if (!gG435Loaded) { LoadG435(); gG435Loaded = true; }
    auto bt = G435Bluetooth();
    bool dirty = false;
    if (bt.percent >= 0 && bt.percent <= 100 && bt.percent != gG435.lastReal) {
        if (gG435.lastReal >= 0 && bt.percent < gG435.lastReal && gG435.usage >= 30 * 60) {
            int rate = (int)((gG435.lastReal - bt.percent) * 1000.0 * 3600.0 / gG435.usage);
            if (rate < 1000) rate = 1000;
            if (rate > 50000) rate = 50000;
            gG435.rate = gG435.rate == 0 ? rate : (gG435.rate * 7 + rate * 3) / 10;
        }
        gG435.lastReal = bt.percent;
        gG435.usage = 0;
        dirty = true;
    }
    uint64_t now = (uint64_t)time(nullptr);
    bool inUse = !bt.connected && G435Usb(deadline);
    if (inUse && gG435.tick != 0 && now > gG435.tick) {
        uint64_t delta = now - gG435.tick;
        gG435.usage += delta < 300 ? delta : 300;
        dirty = true;
    }
    if (gG435.tick != now) { gG435.tick = now; dirty = true; }
    if (dirty) SaveG435();
    if (bt.connected || !inUse || gG435.lastReal < 0) return;
    int pct = gG435.rate == 0 ? gG435.lastReal : gG435.lastReal - (int)(gG435.usage / 3600.0 * gG435.rate / 1000.0);
    if (pct < 1) pct = 1;
    if (pct > 100) pct = 100;
    Put(found, claimed, 0, 0, L"g435:jieli", L"Logitech G435", L"headset", pct, false, L"LIGHTSPEED");
}

int G735Call(HANDLE h, int64_t end, uint8_t idx, uint8_t fn, const uint8_t* param, int n, std::vector<uint8_t>& data) {
    data.clear();
    uint8_t head[] = {0xF2, 0x01, 0x05, 0x1E, 0xFA, 0x82, 0x40, 0xCE, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00};
    std::vector<uint8_t> req(sizeof(head) + 2 + n);
    memcpy(req.data(), head, sizeof(head));
    uint8_t fnsw = (uint8_t)((fn << 4) | 0x0B);
    req[16] = idx; req[17] = fnsw;
    if (n) memcpy(req.data() + 18, param, n);
    if (!poll::Write(h, req.data(), (int)req.size(), 271)) return -1;
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        std::vector<uint8_t> r;
        if (left <= 0) return -1;
        if (!ReadBig(h, left, r)) return -1;
        if (r.size() < 20 || r[0] != 0xF2 || r[1] != 0x00) continue;
        if (r[16] == idx && r[17] == fnsw) { data.assign(r.begin() + 18, r.end()); return 1; }
        if (r[16] == 0xFF && r[17] == idx && r[18] == fnsw) return 0;
    }
    return -1;
}

void G735(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x046D, pid = 0x0AD8;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    auto colls = Match(all, vid, pid, [](const HidInfo& c) { return c.usagePage == 0xFF03 && c.usage == 1 && c.inputLength == 271 && c.outputLength == 271; });
    if (colls.empty()) return;
    HANDLE h = INVALID_HANDLE_VALUE;
    if (!OpenCol(colls[0], h)) return;
    int64_t end = NowMs() + Budget(deadline, 1000);
    uint8_t boot[] = {0x01, 0x04};
    std::vector<uint8_t> p;
    uint8_t idx = G735Call(h, end, 0, 0, boot, 2, p) == 1 && !p.empty() ? p[0] : 0;
    if (idx && G735Call(h, end, idx, 0, nullptr, 0, p) == 1 && !p.empty() && p[0] <= 100)
        Put(found, claimed, vid, pid, L"g735:0AD8", L"Logitech G735", L"headset", p[0], p.size() >= 3 && (p[2] == 1 || p[2] == 2), L"2.4 GHz receiver");
    else Down(found, claimed, vid, pid, L"g735:0AD8", L"Logitech G735", L"headset", L"2.4 GHz receiver");
    poll::Close(h);
}

struct CentModel { uint16_t pid; uint8_t prefix[2]; int n; const wchar_t* name; bool legacy; };
const CentModel kCent[] = {
    {0x0AF7, {0x51, 0}, 1, L"Logitech G PRO X 2 LIGHTSPEED", true},
    {0x0B18, {0x50, 0x23}, 2, L"Logitech G522 LIGHTSPEED", false},
    {0x0B35, {0x50, 0x23}, 2, L"Logitech ASTRO A20 X", false},
};
std::map<std::wstring, std::pair<uint8_t, uint8_t>> CentIdx;

std::vector<uint8_t> CentFrame(const uint8_t* pre, int npre, const uint8_t* payload, int n) {
    std::vector<uint8_t> f(64);
    memcpy(f.data(), pre, npre);
    f[npre] = (uint8_t)(n + 1);
    int copy = n < 62 - npre ? n : 62 - npre;
    if (copy > 0) memcpy(f.data() + npre + 2, payload, copy);
    return f;
}

bool CentPayload(const uint8_t* pre, int npre, const std::vector<uint8_t>& r, std::vector<uint8_t>& p) {
    p.clear();
    if ((int)r.size() < npre + 3 || memcmp(r.data(), pre, npre) != 0) return false;
    int len = r[npre];
    if (len <= 1 || len + npre >= (int)r.size()) return false;
    p.assign(r.begin() + npre + 2, r.begin() + npre + 1 + len);
    return true;
}

bool CentDirect(HANDLE h, const uint8_t* pre, int npre, uint8_t index, const uint8_t* param, int n, int64_t end, std::vector<uint8_t>& data) {
    data.clear();
    std::vector<uint8_t> p(2 + n);
    p[0] = index; p[1] = 0x01;
    if (n) memcpy(p.data() + 2, param, n);
    auto frame = CentFrame(pre, npre, p.data(), (int)p.size());
    std::vector<uint8_t> got;
    bool ok = poll::Ask(h, frame.data(), (int)frame.size(), 64, (int)((std::max)(1LL, end - NowMs())), [&](const std::vector<uint8_t>& r) {
        std::vector<uint8_t> pl;
        if (!CentPayload(pre, npre, r, pl) || pl.size() < 2 || pl[0] != index) return false;
        got.assign(pl.begin() + 2, pl.end());
        return true;
    }, data);
    data = got;
    return ok;
}

int CentBridged(HANDLE h, const uint8_t* pre, int npre, uint8_t bridge, uint8_t index, const uint8_t* param, int n, int64_t end, std::vector<uint8_t>& data) {
    data.clear();
    int size = 3 + n;
    std::vector<uint8_t> p(7 + n);
    p[0] = bridge; p[1] = 0x11; p[2] = (uint8_t)((size >> 8) & 0x0F); p[3] = (uint8_t)size; p[4] = 0; p[5] = index; p[6] = 0x01;
    if (n) memcpy(p.data() + 7, param, n);
    auto frame = CentFrame(pre, npre, p.data(), (int)p.size());
    int result = 0;
    bool acked = false;
    std::vector<uint8_t> got, ignored;
    poll::Ask(h, frame.data(), (int)frame.size(), 64, (int)((std::max)(1LL, end - NowMs())), [&](const std::vector<uint8_t>& r) {
        std::vector<uint8_t> pl;
        if (!CentPayload(pre, npre, r, pl)) return false;
        if (pl.size() >= 4 && pl[0] == 0xFF && pl[1] == bridge && pl[2] == 0x11) { result = -1; return true; }
        if (pl.size() < 2 || pl[0] != bridge) return false;
        if (pl[1] == 0x00) { if (pl.size() >= 4 && pl[3] == 0x00) { result = -1; return true; } return false; }
        if ((pl[1] >> 4) != 0x1) return false;
        if ((pl[1] & 0x0F) == 0x01) { acked = true; return false; }
        if ((pl[1] & 0x0F) != 0x00 || pl.size() < 7 || pl[4] != 0x00) return false;
        if (pl[5] == index) { got.assign(pl.begin() + 7, pl.end()); result = 1; return true; }
        if (pl[5] == 0xFF && pl[6] == index) { result = -1; return true; }
        return false;
    }, ignored);
    data = got;
    if (result == 0 && acked) return -1;
    return result;
}

bool CentLegacy(HANDLE h, int64_t end, int& level, bool& charging) {
    level = -1;
    charging = false;
    int skips = 0, got = -1;
    bool charge = false, ok = false;
    uint8_t req[] = {0x51, 0x08, 0x00, 0x03, 0x1A, 0x00, 0x03, 0x00, 0x04, 0x0A};
    std::vector<uint8_t> ignored;
    poll::Ask(h, req, 10, 64, (int)((std::max)(1LL, end - NowMs())), [&](const std::vector<uint8_t>& r) {
        if (r.size() < 2 || r[0] != 0x51) return false;
        if (r[1] == 0x05 && r.size() >= 7 && r[6] == 0x00) return true;
        if (r[1] == 0x03 || r[1] == 0x05) return ++skips >= 4;
        if (r[1] == 0x0B && r.size() >= 13 && r[8] == 0x04 && r[10] <= 100) { got = r[10]; charge = r[12] == 0x02; ok = true; return true; }
        return false;
    }, ignored);
    level = got;
    charging = charge;
    return ok;
}

bool CentRead(HANDLE h, const HidInfo& col, const CentModel& m, int64_t deadline, int& percent, bool& charging, bool& full) {
    percent = -1;
    charging = false;
    full = false;
    auto idx = CentIdx.count(col.path) ? CentIdx[col.path] : std::pair<uint8_t, uint8_t>{0, 0};
    int64_t end = NowMs() + Budget(deadline, 1500);
    if (!idx.first) {
        std::vector<uint8_t> data;
        uint8_t param[] = {0x00, 0x03};
        if (!CentDirect(h, m.prefix, m.n, 0, param, 2, end, data) || data.empty() || data[0] == 0) return false;
        idx.first = data[0];
    }
    if (!idx.second) {
        std::vector<uint8_t> data;
        uint8_t param[] = {0x01, 0x04};
        int bridged = CentBridged(h, m.prefix, m.n, idx.first, 0, param, 2, end, data);
        if (bridged == 1) bridged = !data.empty() && data[0] != 0 ? 1 : 2;
        if (bridged == 2 && m.legacy) {
            if (!CentLegacy(h, end, percent, charging)) return false;
            CentIdx[col.path] = idx;
            return true;
        }
        if (bridged != 1) return false;
        idx.second = data[0];
    }
    std::vector<uint8_t> bat;
    if (CentBridged(h, m.prefix, m.n, idx.first, idx.second, nullptr, 0, end, bat) != 1) {
        idx.second = 0;
        CentIdx[col.path] = idx;
        return false;
    }
    CentIdx[col.path] = idx;
    if (bat.empty() || bat[0] > 100) return false;
    uint8_t state = bat.size() > 2 ? bat[2] : 0;
    percent = bat[0];
    charging = state == 1 || state == 2;
    full = state == 3;
    return true;
}

void G321(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x046D, pid = 0x0B39;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    auto colls = Match(all, vid, pid, [](const HidInfo& c) {
        return poll::Iface(c.path) == 3 && c.usagePage == 0xFF00 && c.usage == 0x0212 && c.featureLength >= 3 && c.inputLength > 14;
    });
    if (colls.empty()) return;
    for (auto& c : colls) {
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        auto feat = Fit({0x24, 0x2B, 0x00}, c.featureLength > 3 ? c.featureLength : 3);
        if (!poll::SetFeature(h, feat.data(), (int)feat.size())) { poll::Close(h); continue; }
        int64_t end = NowMs() + Budget(deadline, 800);
        bool hit = false;
        while (NowMs() < end) {
            int left = (int)(end - NowMs());
            std::vector<uint8_t> r;
            if (left <= 0 || !poll::ReadBody(h, left, r)) break;
            if (r.size() > 14 && r[0] == 0x27 && r[1] == 0x2B && r[2] == 0x00 && r[3] == 0x0B && r[14] <= 100) {
                Put(found, claimed, vid, pid, L"logi-g321:0B39", L"Logitech G321 LIGHTSPEED", L"headset", r[14], false, L"2.4 GHz receiver");
                hit = true;
                break;
            }
        }
        poll::Close(h);
        if (hit) return;
    }
    Down(found, claimed, vid, pid, L"logi-g321:0B39", L"Logitech G321 LIGHTSPEED", L"headset", L"2.4 GHz receiver");
}

void Centurion(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (auto& m : kCent) {
        if (!Live(deadline) || poll::Taken(claimed, 0x046D, m.pid)) continue;
        auto colls = Match(all, 0x046D, m.pid, [](const HidInfo& c) { return c.usagePage == 0xFFA0 && c.usage == 1 && c.inputLength >= 64 && c.outputLength >= 64; });
        if (colls.empty()) continue;
        bool read = false;
        int percent = -1;
        bool charging = false, full = false;
        for (auto& c : colls) {
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            if (CentRead(h, c, m, deadline, percent, charging, full)) { read = true; poll::Close(h); break; }
            poll::Close(h);
        }
        std::wstring key = L"logi-centurion:" + Hex4(m.pid);
        if (read) Put(found, claimed, 0x046D, m.pid, key, m.name, L"headset", percent, charging, L"2.4 GHz receiver", full);
        else Down(found, claimed, 0x046D, m.pid, key, m.name, L"headset", L"2.4 GHz receiver");
    }
    G321(all, found, claimed, deadline);
}

// ---- ASTRO, Audeze, Turtle, AKG, NZXT, Plantronics and the rest of the HID polls ----

enum class AstroFrame { Report, Bare };
std::map<uint16_t, AstroFrame> AstroFraming;
std::map<uint16_t, std::pair<int, bool>> AstroCache;

int AstroOnce(HANDLE h, const HidInfo& col, AstroFrame framing, uint8_t cmd, const uint8_t* payload, int n, int64_t deadline, std::vector<uint8_t>& reply) {
    reply.clear();
    std::vector<uint8_t> frame;
    if (framing == AstroFrame::Bare) frame.push_back(0);
    frame.push_back(0x02);
    frame.push_back(cmd);
    if (n > 0) { frame.push_back((uint8_t)n); frame.insert(frame.end(), payload, payload + n); }
    if (!Out(h, col, frame.data(), (int)frame.size())) return -2;
    int64_t end = NowMs() + Budget(deadline, 500);
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        std::vector<uint8_t> r;
        if (left <= 0 || !poll::ReadBody(h, left, r) || r.size() < 4) break;
        if (r[0] != 0x02) continue;
        if (r[1] == 0x01) return -1;
        if (r[1] == 0x02) { reply = r; return 1; }
    }
    return 0;
}

int AstroAsk(HANDLE h, const HidInfo& col, uint8_t cmd, const uint8_t* payload, int n, int64_t deadline, std::vector<uint8_t>& reply) {
    reply.clear();
    bool known = AstroFraming.count(col.pid) != 0;
    AstroFrame framed = known ? AstroFraming[col.pid] : AstroFrame::Report;
    AstroFrame order[2] = {AstroFrame::Report, AstroFrame::Bare};
    if (known && framed == AstroFrame::Bare) { order[0] = AstroFrame::Bare; order[1] = AstroFrame::Report; }
    int last = 0;
    for (int i = 0; i < 2; i++) {
        last = AstroOnce(h, col, order[i], cmd, payload, n, deadline, reply);
        if (last == 1 || last == -1) { AstroFraming[col.pid] = order[i]; return last; }
        if (known) break;
    }
    return last;
}

bool AstroLegacy(const HidInfo& c, const wchar_t* name, int64_t deadline, std::vector<Device>& found, ClaimSet& claimed) {
    std::wstring key = L"astro:" + Hex4(c.pid);
    HANDLE h = INVALID_HANDLE_VALUE;
    if (!OpenCol(c, h)) {
        if (AstroCache.count(c.pid))
            Put(found, claimed, 0x9886, c.pid, key, name, L"headset", AstroCache[c.pid].first, AstroCache[c.pid].second, L"USB base station");
        else poll::Claim(claimed, 0x9886, c.pid);
        return true;
    }
    std::vector<uint8_t> st, br, g3;
    int status = AstroAsk(h, c, 0x54, nullptr, 0, deadline, st);
    bool have = status == 1 && st.size() > 3;
    uint8_t bits = have ? st[3] : 0;
    bool docked = have && (bits & 1) != 0;
    if (have && (bits & 0x03) == 0) { Down(found, claimed, 0x9886, c.pid, key, name, L"headset", L"USB base station"); poll::Close(h); return true; }
    int bat = AstroAsk(h, c, 0x7C, nullptr, 0, deadline, br);
    uint8_t value = bat == 1 && br.size() > 3 ? br[3] : 0;
    uint8_t one[] = {0x01};
    if (bat == -1 && have && AstroAsk(h, c, 0x72, one, 1, deadline, g3) == 1 && (g3[2] & 0x3F) >= 16 && g3.size() >= 19 &&
        g3[15] == 0x02 && g3[16] == 0x04 && (g3[17] & 0x7F) <= 100) {
        value = g3[17];
        bat = 1;
    }
    if (bat == 1 && (value & 0x7F) <= 100) {
        int pct = value & 0x7F;
        bool charging = (value & 0x80) != 0 || (docked && pct < 100);
        AstroCache[c.pid] = {pct, charging};
        Put(found, claimed, 0x9886, c.pid, key, name, L"headset", pct, charging, docked ? L"docked" : L"USB base station");
        poll::Close(h);
        return true;
    }
    if (bat == -1 && !have) { Down(found, claimed, 0x9886, c.pid, key, name, L"headset", L"USB base station"); poll::Close(h); return true; }
    poll::Close(h);
    return have;
}

void Astro(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    if (!Live(deadline)) return;
    for (auto& c : all) {
        if (c.vid != 0x046D || (c.pid != 0x0B0B && c.pid != 0x0B1C) || poll::Taken(claimed, c.vid, c.pid)) continue;
        if (c.usagePage != 0xFF32 || c.usage != 0x0074 || c.inputLength != 64 || c.outputLength != 64) continue;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        uint8_t request[64]{};
        request[0] = 0x02; request[1] = 0x0C; request[2] = 3; request[4] = 0x06; request[5] = 0x0C;
        if (!poll::Write(h, request, 64, 64)) { poll::Close(h); continue; }
        int64_t end = NowMs() + Budget(deadline, 1000);
        for (int attempt = 0; attempt < 8 && NowMs() < end; attempt++) {
            int left = (int)(end - NowMs());
            std::vector<uint8_t> reply;
            if (left <= 0 || !poll::ReadBody(h, left, reply)) break;
            if (reply.size() < 9 || reply[0] != 0x02 || reply[1] != 0x0C || reply[2] < 6 || reply[2] + 3 > (int)reply.size() ||
                reply[3] != 0 || reply[4] != 0x06 || (reply[5] != 0 && reply[5] != 0x0C) || reply[6] > 100) continue;
            Put(found, claimed, c.vid, c.pid, L"astro:" + Hex4(c.pid), c.pid == 0x0B0B ? L"ASTRO A50 X" : L"ASTRO A50 Gen 5", L"headset", reply[6], reply[8] != 0, L"USB base station");
            break;
        }
        poll::Close(h);
    }
    struct Leg { uint16_t pid; const wchar_t* name; };
    const Leg legacy[] = {
        {0x002C, L"ASTRO A50 Gen 4"}, {0x002D, L"ASTRO A50 Gen 4"}, {0x002A, L"ASTRO A50 Gen 4"},
        {0x0015, L"ASTRO A50 Gen 3"}, {0x0014, L"ASTRO A50 Gen 3"}, {0x0018, L"ASTRO A50 Gen 3"}, {0x001D, L"ASTRO A50 Gen 3"}, {0x0026, L"ASTRO A50 Gen 3"},
        {0x0037, L"ASTRO A20 Wireless"}, {0x0038, L"ASTRO A20 Wireless"}, {0x0039, L"ASTRO A20 Wireless"},
        {0x0043, L"ASTRO A20 Wireless"}, {0x0044, L"ASTRO A20 Wireless"}, {0x0045, L"ASTRO A20 Wireless"},
    };
    for (auto& m : legacy) {
        if (!Live(deadline) || poll::Taken(claimed, 0x9886, m.pid)) continue;
        for (auto& c : Match(all, 0x9886, m.pid, [](const HidInfo& col) {
                 return ((col.usagePage == 0xFF32 || col.usagePage == 0xFF31 || col.usagePage == 0xFF00) && col.inputLength >= 64 && col.outputLength >= 64) ||
                     (col.usagePage == 0 && (poll::Iface(col.path) == 6 || poll::Iface(col.path) == 0));
             }))
            if (AstroLegacy(c, m.name, deadline, found, claimed)) break;
    }
}

std::map<uint16_t, int64_t> AudezeSeen;
std::map<uint16_t, int> AudezeSilent;

int AudezeLevel(const HidInfo& c, int64_t deadline, bool& silent) {
    silent = false;
    HANDLE h = INVALID_HANDLE_VALUE;
    if (!OpenCol(c, h)) return -1;
    uint8_t req[62]{};
    uint8_t q[] = {0x06, 0x07, 0x80, 0x05, 0x5A, 0x03, 0x00, 0xD6, 0x0C};
    memcpy(req, q, sizeof(q));
    if (!poll::Write(h, req, 62, 62)) { poll::Close(h); return -1; }
    int level = -1, frames = 0, empty = 0;
    for (int i = 0; i < 10 && Live(deadline); i++) {
        if (i >= 3 && (level >= 0 || frames == 0)) break;
        int nap = Budget(deadline, 60);
        if (nap <= 0) break;
        Nap(nap);
        std::vector<uint8_t> r;
        if (!poll::GetInput(h, 0x07, 62, r)) continue;
        frames++;
        if (r.size() >= 3 && r[0] == 0x07 && r[1] == 0x00) empty++;
        for (int at = 0; at + 4 < (int)r.size(); at++) {
            if (r[at] != 0xD6 || r[at + 1] != 0x0C || r[at + 2] != 0x00 || r[at + 3] != 0x00 || r[at + 4] > 100) continue;
            if (at >= 3 && r[at - 3] == 0x5B && r[at - 2] == 0x03 && r[at - 1] == 0x00) continue;
            level = r[at + 4];
        }
    }
    silent = level < 0 && frames > 0 && empty == frames;
    poll::Close(h);
    return level;
}

void Audeze(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    struct M { uint16_t pid; bool cable; const wchar_t* name; };
    const M models[] = {{0x4B1A, true, L"Audeze Maxwell"}, {0x4B1E, true, L"Audeze Maxwell"}, {0x4B19, false, L"Audeze Maxwell"},
        {0x4B18, false, L"Audeze Maxwell"}, {0x4B29, false, L"Audeze Maxwell 2"}, {0x4B28, false, L"Audeze Maxwell 2"}};
    for (auto& m : models) {
        if (!Live(deadline) || poll::Taken(claimed, 0x3329, m.pid)) continue;
        auto colls = Match(all, 0x3329, m.pid, [](const HidInfo& c) { return c.usagePage == 0xFF13 && c.usage == 1 && c.inputLength > 0; });
        if (colls.empty()) { AudezeSeen.erase(m.pid); AudezeSilent.erase(m.pid); continue; }
        std::wstring product = Lower(colls[0].product);
        if (!m.cable && product.size() >= 6 && product.compare(product.size() - 6, 6, L"dongle") == 0) {
            poll::Claim(claimed, 0x3329, m.pid);
            AudezeSeen.erase(m.pid);
            AudezeSilent.erase(m.pid);
            continue;
        }
        bool silent = false;
        int level = AudezeLevel(colls[0], deadline, silent);
        int runs = AudezeSilent.count(m.pid) ? AudezeSilent[m.pid] : 0;
        runs = silent ? runs + 1 : 0;
        AudezeSilent[m.pid] = runs;
        int64_t now = NowMs();
        if (!AudezeSeen.count(m.pid)) AudezeSeen[m.pid] = now;
        if (!m.cable && runs >= 2) { poll::Claim(claimed, 0x3329, m.pid); continue; }
        if (level < 0 || (level == 0 && now - AudezeSeen[m.pid] < 90000)) Dim(found, claimed, 0x3329, m.pid, L"audeze:maxwell");
        else Put(found, claimed, 0x3329, m.pid, L"audeze:maxwell", m.name, L"headset", level, m.cable, m.cable ? L"USB cable" : L"2.4 GHz dongle");
        for (auto& o : models) poll::Claim(claimed, 0x3329, o.pid);
        return;
    }
}

int TurtleFind(const std::string& s) {
    if (s.find("\"GSI\"") == std::string::npos) return -1;
    int level = -1;
    const std::string key = "\"240\":\"";
    for (size_t p = s.find(key); p != std::string::npos; p = s.find(key, p + 1)) {
        size_t q = p + key.size();
        int v = 0, digits = 0;
        while (q < s.size() && s[q] >= '0' && s[q] <= '9' && digits < 4) { v = v * 10 + (s[q++] - '0'); digits++; }
        if (digits > 0 && q < s.size() && s[q] == '"' && v <= 100) level = v;
    }
    return level;
}

bool TurtleSend(HANDLE h, const uint8_t* race, int n) {
    std::vector<uint8_t> body(3 + n);
    body[0] = 0x06; body[1] = (uint8_t)n; body[2] = 0;
    memcpy(body.data() + 3, race, n);
    auto fit = Fit(body.data(), (int)body.size(), 62);
    return poll::Write(h, fit.data(), (int)fit.size(), 62);
}

int TurtleLevel(const HidInfo& c, int64_t deadline) {
    HANDLE h = INVALID_HANDLE_VALUE;
    if (!OpenCol(c, h)) return -1;
    std::vector<uint8_t> junk;
    for (int i = 0; i < 5; i++) poll::GetInput(h, 0x07, 62, junk);
    uint8_t a[] = {0x05, 0x5A, 0x02, 0x00, 0x42, 0x99};
    if (!TurtleSend(h, a, 6)) { poll::Close(h); return -1; }
    int nap = Budget(deadline, 300);
    if (nap <= 0) { poll::Close(h); return -1; }
    Nap(nap);
    for (int i = 0; i < 5; i++) poll::GetInput(h, 0x07, 62, junk);
    uint8_t b[] = {0x05, 0x5A, 0x0A, 0x00, 0x02, 0x99, 0x40, 0x01, 0x00, 0x01, 0xB3, 'G', 'S', 'I'};
    if (!TurtleSend(h, b, 14)) { poll::Close(h); return -1; }
    std::string payload;
    int level = -1;
    for (int i = 0; i < 30 && Live(deadline); i++) {
        nap = Budget(deadline, 30);
        if (nap <= 0) break;
        Nap(nap);
        std::vector<uint8_t> r;
        if (!poll::GetInput(h, 0x07, 62, r) || r.size() < 3 || r[0] != 0x07) continue;
        int n = r[1];
        if (n > (int)r.size() - 3) n = (int)r.size() - 3;
        payload.append((const char*)r.data() + 3, n);
        level = TurtleFind(payload);
        if (level >= 0) break;
    }
    poll::Close(h);
    return level;
}

void TurtleBeach(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    struct M { uint16_t pid; bool cable; };
    const M models[] = {{0x2251, false}, {0x2262, false}, {0x2253, true}};
    HidInfo foundCol{};
    bool have = false, cable = false;
    int level = -1;
    for (auto& m : models) {
        if (!Live(deadline) || poll::Taken(claimed, 0x10F5, m.pid)) continue;
        auto colls = Match(all, 0x10F5, m.pid, [](const HidInfo& c) { return c.usagePage == 0xFF13 && c.usage == 1 && c.inputLength > 0 && c.outputLength > 0; });
        if (colls.empty()) continue;
        if (!have) foundCol = colls[0];
        have = true;
        cable = m.cable;
        level = TurtleLevel(colls[0], deadline);
        if (level >= 0) { foundCol = colls[0]; cable = m.cable; break; }
    }
    if (!have) return;
    std::wstring name = foundCol.product;
    if (name.empty()) name = L"Turtle Beach Stealth 700 Gen 3";
    else if (!StartsI(name, L"turtle beach")) name = L"Turtle Beach " + name;
    if (level < 0) Dim(found, claimed, 0x10F5, foundCol.pid, L"turtlebeach:stealth700");
    else Put(found, claimed, 0x10F5, foundCol.pid, L"turtlebeach:stealth700", name, L"headset", level, false, cable ? L"USB cable" : L"2.4 GHz transmitter");
    for (auto& m : models) poll::Claim(claimed, 0x10F5, m.pid);
}

std::vector<uint8_t> AkgRequest() {
    uint8_t payload[] = {0xD6, 0x0C, 0x00};
    uint8_t race[7];
    race[0] = 0x05; race[1] = 0x5A; race[2] = 3; race[3] = 0;
    memcpy(race + 4, payload, 3);
    std::vector<uint8_t> req(62);
    req[0] = 0x06; req[1] = 7; req[2] = 0x80;
    memcpy(req.data() + 3, race, 7);
    return req;
}

int AkgParse(std::vector<uint8_t>& bytes, bool& acked) {
    int level = -1;
    while (!bytes.empty()) {
        if (bytes[0] != 0x05) { bytes.erase(bytes.begin()); continue; }
        if (bytes.size() < 4) return level;
        int len = bytes[2] | (bytes[3] << 8);
        if (len > 256) { bytes.erase(bytes.begin()); continue; }
        if ((int)bytes.size() < 4 + len) return level;
        uint8_t type = bytes[1];
        uint16_t id = len >= 2 ? (uint16_t)(bytes[4] | (bytes[5] << 8)) : 0;
        if (id == 0x0CD6 && type == 0x5B) acked = true;
        if (id == 0x0CD6 && type == 0x5D && acked && len >= 5 && bytes[6] == 0x00 && bytes[8] <= 100) level = bytes[8];
        bytes.erase(bytes.begin(), bytes.begin() + 4 + len);
    }
    return level;
}

void Akg(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x0ECB, pid = 0x20D9;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    auto req = AkgRequest();
    for (auto& c : Match(all, vid, pid, [](const HidInfo& col) {
             return poll::Iface(col.path) == 3 && col.usagePage == 0xFF13 && col.usage == 1 && col.inputLength == 62 && col.outputLength == 62;
         })) {
        if (c.outputLength != (int)req.size()) continue;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        bool hit = false;
        for (int attempt = 0; attempt < 2 && Live(deadline) && !hit; attempt++) {
            for (int i = 0; i < 32; i++) {
                std::vector<uint8_t> d;
                if (!poll::GetInput(h, 0x07, 62, d) || d.size() < 2 || d[1] == 0) break;
            }
            if (!poll::Write(h, req.data(), 62, 62)) break;
            std::vector<uint8_t> stream;
            bool acked = false;
            int64_t end = NowMs() + Budget(deadline, 600);
            while (NowMs() < end) {
                int nap = Budget(deadline, 15);
                if (nap <= 0) break;
                Nap(nap);
                std::vector<uint8_t> r;
                if (!poll::GetInput(h, 0x07, 62, r) || r.size() < 4 || r[0] != 0x07 || r[1] == 0) continue;
                int n = (int)r.size() < 3 + r[1] ? (int)r.size() : 3 + r[1];
                stream.insert(stream.end(), r.begin() + 3, r.begin() + n);
                int level = AkgParse(stream, acked);
                if (level >= 0) { Put(found, claimed, vid, pid, L"akg:20D9", L"AKG N9 Hybrid", L"headset", level, false, L"USB dongle"); hit = true; break; }
            }
        }
        poll::Close(h);
        if (hit) return;
    }
}

void Nzxt(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x1E71;
    bool any = false, have = false, charging = false;
    int percent = -1;
    for (uint16_t pid : {uint16_t(0x2129), uint16_t(0x2101)}) {
        if (!Live(deadline) || poll::Taken(claimed, vid, pid)) continue;
        auto colls = Match(all, vid, pid, [](const HidInfo& c) { return c.usagePage == 0xFFCA && c.usage == 1; });
        if (colls.empty()) continue;
        any = true;
        poll::Claim(claimed, vid, pid);
        for (auto& c : colls) {
            if (have) continue;
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            std::vector<uint8_t> req{0x4E, 0x02, 0x81, 0x00, 0xB0};
            if (c.outputLength == 65) req.insert(req.begin(), 0);
            while ((int)req.size() < (c.outputLength == 65 ? 65 : 64)) req.push_back(0);
            if (poll::Write(h, req.data(), (int)req.size(), (int)req.size())) {
                for (int i = 0; i < 10 && Live(deadline); i++) {
                    std::vector<uint8_t> r;
                    if (!poll::ReadBody(h, Budget(deadline, 150), r)) break;
                    if (r.size() < 27 || r[0] != 0x4E) continue;
                    if (r[1] == 0xE5) continue;
                    if (r[1] != 0x02 || r[2] != 0x97) continue;
                    int level = r[17] | (r[18] << 8);
                    if (level > 100) break;
                    percent = level;
                    charging = (r[22] & 1) != 0;
                    have = true;
                    break;
                }
            }
            poll::Close(h);
        }
    }
    if (!any) return;
    if (have) Put(found, claimed, 0, 0, L"nzxt:2101", L"NZXT Lift Elite", L"mouse", percent, charging, L"2.4 GHz receiver");
    else Dim(found, claimed, 0, 0, L"nzxt:2101");
}

std::vector<uint8_t> PltFrame(uint8_t op, uint8_t grp, uint8_t item, uint8_t addr) {
    std::vector<uint8_t> f(64);
    uint8_t head[] = {0x07, 0x01, 0x01, 0x10, op == 0x02 ? (uint8_t)0x06 : (uint8_t)0x07, addr, 0x00, 0x00, op, grp, item};
    memcpy(f.data(), head, sizeof(head));
    return f;
}

bool PltAwait(HANDLE h, uint8_t op, uint8_t grp, uint8_t item, uint8_t addr, int64_t deadline, std::vector<uint8_t>& r) {
    r.clear();
    for (int i = 0; i < 16 && Live(deadline); i++) {
        if (!poll::ReadBody(h, Budget(deadline, 1000), r) || r.empty()) return false;
        if (r.size() > 10 && r[0] == 0x07 && r[1] == 0x01 && r[2] == 0x01 && r[3] == 0x10 && r[5] == addr && r[9] == grp && r[10] == item && r[8] == op)
            return true;
    }
    return false;
}

void Plantronics(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (uint16_t pid : {uint16_t(0x02EE), uint16_t(0x02F7)}) {
        if (!Live(deadline) || poll::Taken(claimed, 0x047F, pid)) continue;
        for (auto& c : Match(all, 0x047F, pid, [](const HidInfo& col) { return col.usagePage == 0xFFA2 && col.usage == 0x0003; })) {
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            uint8_t boot[] = {0x06, 0x01};
            Out(h, c, boot, 2);
            auto a = PltFrame(0x01, 0x01, 0x02, 0x00);
            Out(h, c, a.data(), (int)a.size());
            std::vector<uint8_t> junk, r;
            PltAwait(h, 0x08, 0x01, 0x02, 0x00, deadline, junk);
            auto b = PltFrame(0x01, 0x01, 0x02, 0x20);
            if (!Out(h, c, b.data(), (int)b.size()) || !PltAwait(h, 0x08, 0x01, 0x02, 0x02, deadline, junk)) { poll::Close(h); continue; }
            auto q = PltFrame(0x02, 0x0A, 0x1A, 0x20);
            if (!Out(h, c, q.data(), (int)q.size()) || !PltAwait(h, 0x03, 0x0A, 0x1A, 0x02, deadline, r) || r.size() < 14) { poll::Close(h); continue; }
            int level = r[11], count = r[12];
            if (count < 2 || level >= count) { poll::Close(h); continue; }
            Put(found, claimed, 0x047F, pid, L"plantronics:" + Hex4(pid), L"Poly / Plantronics headset", L"headset", level * 100 / (count - 1), r[13] != 0, L"BT600 adapter");
            poll::Close(h);
            break;
        }
    }
}

void Show(std::vector<Device>& found, const std::wstring& key, const std::wstring& name, const std::wstring& kind,
    int percent, bool charging, const std::wstring& via) {
    if (name.empty() || percent < 0 || percent > 100 || HasKey(found, key)) return;
    Device d;
    d.key = key;
    d.name = name;
    d.kind = kind;
    d.percent = percent;
    d.charging = charging;
    d.live = true;
    d.via = via;
    found.push_back(d);
}

void Drop(std::vector<Device>& found, const std::wstring& key) {
    found.erase(std::remove_if(found.begin(), found.end(), [&](const Device& d) { return d.key == key; }), found.end());
}

std::wstring Side(int v) { return v < 0 ? L"-" : std::to_wstring(v) + L"%"; }

// ---- Sony INZONE, PULSE, MDR, Nothing ----

uint16_t gInzoneTid = 1;

std::vector<uint8_t> InzoneGet(uint16_t tid) {
    std::vector<uint8_t> p{0x01, 0x00, 0xFC, 8, 0x96, 0xC3, 0x41, 0x04, 0x01, (uint8_t)tid, (uint8_t)(tid >> 8), 0};
    int sum = 0;
    for (int i = 4; i < (int)p.size() - 1; i++) sum += p[i];
    p.back() = (uint8_t)sum;
    return p;
}

bool InzoneEvent(const uint8_t* b, int offset, int n, uint16_t tid, int minPayload, std::vector<uint8_t>& payload) {
    payload.clear();
    if (n < 12) return false;
    const uint8_t* f = b + offset;
    if (f[0] != 0x04 || f[1] != 0xFF || f[3] != 0x00 || f[4] != 0x96 || f[5] != 0xC3 || (f[6] >> 4) != 1) return false;
    int sum = 0;
    for (int i = 3; i < n - 1; i++) sum += f[i];
    if ((uint8_t)sum != f[n - 1]) return false;
    if (f[7] != 0x04 || (uint16_t)(f[9] | (f[10] << 8)) != tid || n - 12 < minPayload) return false;
    if (f[8] != 0x10 && f[8] != 0xA0) return false;
    payload.assign(f + 11, f + n - 1);
    return true;
}

bool NextSerial(std::vector<uint8_t>& buf, uint16_t tid, std::vector<uint8_t>& payload) {
    payload.clear();
    while (!buf.empty()) {
        int total;
        if (buf[0] == 0x04) { if (buf.size() < 3) return false; total = 3 + buf[2]; }
        else if (buf[0] == 0x01) { if (buf.size() < 4) return false; total = 4 + buf[3]; }
        else { buf.erase(buf.begin()); continue; }
        if ((int)buf.size() < total) return false;
        bool ok = buf[0] == 0x04 && InzoneEvent(buf.data(), 0, total, tid, 2, payload);
        buf.erase(buf.begin(), buf.begin() + total);
        if (ok) return true;
    }
    return false;
}

void SonyInzone(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    struct M { uint16_t pid; const wchar_t* name; bool buds; int min; };
    const M models[] = {{0x0FA8, L"Sony INZONE H9 II", false, 2}, {0x0EBF, L"Sony INZONE H5", false, 2}, {0x0EC2, L"Sony INZONE Buds", true, 6}};
    for (auto& m : models) {
        if (!Live(deadline) || poll::Taken(claimed, 0x054C, m.pid)) continue;
        bool added = false, noReply = false;
        for (auto& c : Match(all, 0x054C, m.pid, [](const HidInfo& col) { return col.usagePage == 0xFF04 && col.outputLength >= 64; })) {
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            if (++gInzoneTid <= 1) gInzoneTid = 2;
            uint16_t tid = gInzoneTid;
            auto packet = InzoneGet(tid);
            uint8_t req[64]{};
            req[0] = 0x02;
            req[1] = (uint8_t)packet.size();
            memcpy(req + 2, packet.data(), packet.size());
            if (!poll::Write(h, req, 64, 64)) { poll::Close(h); continue; }
            int64_t end = NowMs() + Budget(deadline, 1500);
            std::vector<uint8_t> payload;
            bool ok = false;
            while (NowMs() < end) {
                int left = (int)(end - NowMs());
                std::vector<uint8_t> r;
                if (left <= 0 || !poll::ReadBody(h, left, r)) { noReply = true; break; }
                if (r.size() < 15 || r[0] != 0x02) continue;
                int len = r[1];
                if (len < 12 || len > 62 || (int)r.size() < len + 2) continue;
                if (!InzoneEvent(r.data(), 2, len, tid, m.min, payload)) continue;
                ok = true;
                break;
            }
            poll::Close(h);
            if (!ok) continue;
            std::wstring key = L"inzone:" + Hex4(m.pid);
            if (m.buds) {
                int left = payload.size() > 1 && payload[1] <= 100 ? payload[1] : -1;
                int right = payload.size() > 3 && payload[3] <= 100 ? payload[3] : -1;
                int box = payload.size() > 5 && payload[5] <= 100 ? payload[5] : -1;
                int percent = left < 0 || right < 0 ? (std::max)(left, right) : (std::min)(left, right);
                if (percent < 0) Down(found, claimed, 0x054C, m.pid, key, m.name, L"headset", L"2.4 GHz receiver");
                else {
                    std::wstring detail = L"L " + Side(left) + L", R " + Side(right);
                    if (box >= 0) detail += L", case " + std::to_wstring(box) + L"%";
                    Put(found, claimed, 0x054C, m.pid, key, m.name, L"headset", percent, false, detail);
                }
            } else if (payload.size() > 1 && payload[1] != 0xFF && payload[1] <= 100)
                Put(found, claimed, 0x054C, m.pid, key, m.name, L"headset", payload[1], payload[0] != 0, L"2.4 GHz receiver");
            else Down(found, claimed, 0x054C, m.pid, key, m.name, L"headset", L"2.4 GHz receiver");
            added = true;
            break;
        }
        if (m.buds && noReply && !added) Down(found, claimed, 0x054C, m.pid, L"inzone:" + Hex4(m.pid), m.name, L"headset", L"2.4 GHz receiver");
    }
    if (!Live(deadline) || poll::Taken(claimed, 0x054C, 0x0E53)) return;
    for (auto& port : ComPorts(L"VID_054C&PID_0E53")) {
        HANDLE handle = INVALID_HANDLE_VALUE;
        if (!ComOpen(port, 460800, 0xFFFFFFFFu, 300, 0xFFFFFFFFu, 1000, true, handle)) continue;
        if (++gInzoneTid <= 1) gInzoneTid = 2;
        auto req = InzoneGet(gInzoneTid);
        bool done = false;
        if (ComWrite(handle, req.data(), (int)req.size())) {
            std::vector<uint8_t> buf;
            int64_t end = NowMs() + Budget(deadline, 1500);
            while (NowMs() < end) {
                auto chunk = ComRead(handle, 256);
                if (!chunk) break;
                if (chunk->empty()) continue;
                buf.insert(buf.end(), chunk->begin(), chunk->end());
                std::vector<uint8_t> payload;
                if (!NextSerial(buf, gInzoneTid, payload)) continue;
                if (payload.size() > 1 && payload[1] != 0xFF && payload[1] <= 100)
                    Put(found, claimed, 0x054C, 0x0E53, L"inzone:0E53", L"Sony INZONE H9 / H7", L"headset", payload[1], payload[0] != 0, L"2.4 GHz receiver");
                else Down(found, claimed, 0x054C, 0x0E53, L"inzone:0E53", L"Sony INZONE H9 / H7", L"headset", L"2.4 GHz receiver");
                done = true;
                break;
            }
        }
        ComClose(handle);
        if (done) return;
    }
}

struct PulseSlot {
    std::mutex mu;
    int level = -1, gen = 0;
    bool charging = false, connected = true;
    std::wstring path;
    int64_t seen = 0;
};
PulseSlot gPulse[3];
struct PulseModel { uint16_t vid, pid; const wchar_t* key; const wchar_t* name; };
const PulseModel kPulse[] = {
    {0x054C, 0x0D5E, L"sony:pulse3d", L"Sony PULSE 3D"},
    {0x12BA, 0x0035, L"sony:gold-wireless", L"Sony Gold Wireless"},
    {0x12BA, 0x0050, L"sony:platinum-wireless", L"Sony Platinum Wireless"},
};

void RememberPulse(PulseSlot& slot, const std::vector<uint8_t>& r) {
    if (r.size() < 8 || r[0] != 0xB0) return;
    std::lock_guard<std::mutex> lock(slot.mu);
    slot.connected = (r[4] & 0x08) != 0;
    slot.charging = r[3] == 0x80;
    if (r[3] <= 100) slot.level = r[3];
}

void PulseListen(int index, int generation, HidInfo col) {
    auto& slot = gPulse[index];
    HANDLE h = INVALID_HANDLE_VALUE;
    if (!OpenCol(col, h)) {
        std::lock_guard<std::mutex> lock(slot.mu);
        if (slot.gen == generation) slot.path.clear();
        return;
    }
    try {
        std::vector<uint8_t> first;
        if (poll::GetInput(h, 0xB0, (std::max)((int)col.inputLength, 8), first)) RememberPulse(slot, first);
        int fails = 0;
        while (fails < 10) {
            bool wanted;
            {
                std::lock_guard<std::mutex> lock(slot.mu);
                wanted = slot.gen == generation && !slot.path.empty() && NowMs() - slot.seen < 120000;
            }
            if (!wanted) break;
            int64_t started = NowMs();
            std::vector<uint8_t> r;
            if (poll::ReadBody(h, 2000, r)) { fails = 0; RememberPulse(slot, r); }
            else if (NowMs() - started < 1000) { fails++; Nap(500); }
            else fails = 0;
        }
    } catch (const std::exception& ex) { LogLine(std::string("pulse3d: ") + ex.what()); }
    catch (...) { LogLine("pulse3d: error"); }
    poll::Close(h);
    std::lock_guard<std::mutex> lock(slot.mu);
    if (slot.gen == generation) slot.path.clear();
}

void Pulse3d(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    (void)deadline;
    for (int i = 0; i < 3; i++) {
        auto& m = kPulse[i];
        auto& slot = gPulse[i];
        if (poll::Taken(claimed, m.vid, m.pid)) { std::lock_guard<std::mutex> lock(slot.mu); slot.path.clear(); continue; }
        auto colls = Match(all, m.vid, m.pid, [](const HidInfo& c) { return c.usagePage == 0xFF01 && c.usage == 0x0020 && c.inputLength >= 8; });
        if (colls.empty()) { std::lock_guard<std::mutex> lock(slot.mu); slot.path.clear(); slot.level = -1; continue; }
        auto col = colls[0];
        int gen = -1;
        {
            std::lock_guard<std::mutex> lock(slot.mu);
            slot.seen = NowMs();
            if (slot.path == col.path) gen = -1;
            else { gen = ++slot.gen; slot.path = col.path; }
        }
        if (gen >= 0) std::thread([i, gen, col] { PulseListen(i, gen, col); }).detach();
        int level; bool charging, connected;
        { std::lock_guard<std::mutex> lock(slot.mu); level = slot.level; charging = slot.charging; connected = slot.connected; }
        if (!connected) Down(found, claimed, m.vid, m.pid, m.key, m.name, L"headset", L"Wireless adapter");
        else if (level >= 0) Put(found, claimed, m.vid, m.pid, m.key, m.name, L"headset", level, charging, L"Wireless adapter");
    }
}

const GUID kMdrV1{0x96cc203e, 0x5068, 0x46ad, {0xb3, 0x2d, 0xe3, 0x16, 0xf5, 0xe0, 0x69, 0xba}};
const GUID kMdrV2{0x956c7b26, 0xd49a, 0x4ba8, {0xb0, 0x3f, 0xb1, 0x7d, 0x39, 0x3c, 0xb6, 0xe2}};
const GUID kNtLink{0xaeac4a03, 0xdff5, 0x498f, {0x84, 0x3a, 0x34, 0x48, 0x7c, 0xf1, 0x33, 0xeb}};
Gate<Device> gSony, gNothing;

std::vector<uint8_t> SonyEncode(uint8_t type, uint8_t seq, const uint8_t* payload, int n) {
    std::vector<uint8_t> raw{type, seq, 0, 0, (uint8_t)(n >> 8), (uint8_t)n};
    raw.insert(raw.end(), payload, payload + n);
    uint8_t sum = 0;
    for (auto b : raw) sum = (uint8_t)(sum + b);
    raw.push_back(sum);
    std::vector<uint8_t> framed{0x3E};
    for (auto b : raw) {
        if (b == 0x3E || b == 0x3C || b == 0x3D) { framed.push_back(0x3D); framed.push_back((uint8_t)(b & 0xEF)); }
        else framed.push_back(b);
    }
    framed.push_back(0x3C);
    return framed;
}

bool SonyTake(std::vector<uint8_t>& buf, uint8_t& type, uint8_t& seq, std::vector<uint8_t>& payload) {
    type = seq = 0;
    payload.clear();
    for (;;) {
        int start = -1;
        for (int i = 0; i < (int)buf.size(); i++) if (buf[i] == 0x3E) { start = i; break; }
        if (start < 0) { buf.clear(); return false; }
        if (start > 0) buf.erase(buf.begin(), buf.begin() + start);
        int end = 1;
        while (end < (int)buf.size() && buf[end] != 0x3C && buf[end] != 0x3E) end++;
        if (end >= (int)buf.size()) return false;
        if (buf[end] == 0x3E) { buf.erase(buf.begin(), buf.begin() + end); continue; }
        std::vector<uint8_t> raw;
        bool bad = false;
        for (int i = 1; i < end; i++) {
            if (buf[i] == 0x3D) { if (++i >= end) { bad = true; break; } raw.push_back((uint8_t)(buf[i] | 0x10)); }
            else raw.push_back(buf[i]);
        }
        buf.erase(buf.begin(), buf.begin() + end + 1);
        if (bad || raw.size() < 7) continue;
        int n = (raw[2] << 24) | (raw[3] << 16) | (raw[4] << 8) | raw[5];
        if (n != (int)raw.size() - 7) continue;
        uint8_t sum = 0;
        for (size_t i = 0; i + 1 < raw.size(); i++) sum = (uint8_t)(sum + raw[i]);
        if (sum != raw.back()) continue;
        type = raw[0];
        seq = raw[1];
        payload.assign(raw.begin() + 6, raw.end() - 1);
        return true;
    }
}

bool SonyAsk(Rf& rf, uint8_t& seq, const uint8_t* payload, int n, uint8_t replyId, int timeout, int64_t deadline, std::vector<uint8_t>& body) {
    body.clear();
    auto framed = SonyEncode(0x0C, seq, payload, n);
    if (!RfSend(rf, framed)) return false;
    std::vector<uint8_t> buf;
    int64_t until = (std::min)(NowMs() + timeout, deadline);
    uint8_t chunk[512];
    while (NowMs() < until && buf.size() < 8192) {
        uint8_t type = 0, got = 0;
        std::vector<uint8_t> msg;
        if (SonyTake(buf, type, got, msg)) {
            if (type == 0x01) { seq = got; continue; }
            if (type != 0x0C) continue;
            auto ack = SonyEncode(0x01, (uint8_t)(1 - got), nullptr, 0);
            RfSend(rf, ack);
            if (!msg.empty() && msg[0] == replyId) { body = msg; return true; }
            continue;
        }
        int left = (int)(until - NowMs());
        if (left <= 0 || !RfPoll(rf, left, false)) return false;
        int gotn = RfRecv(rf, chunk, 512);
        if (gotn <= 0) return false;
        buf.insert(buf.end(), chunk, chunk + gotn);
    }
    return false;
}

bool SonyBattery(std::vector<uint8_t> p, int& level, int& left, int& right, int& box, bool& charging, bool& dual) {
    if (p.size() < 4) return false;
    if (p[0] == 0x23 || p[0] == 0x25) {
        p[0] = 0x11;
        if (p[1] == 0x09) p[1] = 0x01;
        return SonyBattery(p, level, left, right, box, charging, dual);
    }
    if (p[0] != 0x11) return false;
    if (p[1] == 0x00) { level = p[2] <= 100 ? p[2] : -1; charging = p[3] == 1; return level >= 0; }
    if (p[1] == 0x01 && p.size() >= 6) {
        dual = true;
        left = p[2] >= 1 && p[2] <= 100 ? p[2] : -1;
        right = p[4] >= 1 && p[4] <= 100 ? p[4] : -1;
        charging = p[3] == 1 || p[5] == 1;
        level = left >= 0 && right >= 0 ? (std::min)(left, right) : left >= 0 ? left : right;
        return level >= 0;
    }
    if (p[1] == 0x0A) { box = p[2] >= 1 && p[2] <= 100 ? p[2] : -1; return true; }
    return false;
}

bool SonySession(uint64_t addr, const GUID& service, int64_t deadline, int& percent, bool& charging, std::wstring& detail) {
    Rf rf;
    if (!RfConnect(addr, service, 4000, rf)) return false;
    try {
        uint8_t seq = 0;
        int64_t cap = (std::min)(deadline, NowMs() + 4000);
        std::vector<uint8_t> info;
        uint8_t zero[] = {0x00, 0x00};
        bool v2 = SonyAsk(rf, seq, zero, 2, 0x01, 1200, cap, info) && info.size() >= 8;
        uint8_t req = v2 ? 0x22 : 0x10;
        uint8_t rep = v2 ? 0x23 : 0x11;
        int level = -1, left = -1, right = -1, box = -1;
        bool ch = false, dual = false;
        auto dualAsk = [&](uint8_t type) {
            uint8_t q[] = {req, type};
            std::vector<uint8_t> msg;
            if (!SonyAsk(rf, seq, q, 2, rep, 1200, cap, msg) || !SonyBattery(msg, level, left, right, box, ch, dual) || !dual) return false;
            uint8_t boxq[] = {req, 0x0A};
            std::vector<uint8_t> boxMsg;
            if (SonyAsk(rf, seq, boxq, 2, rep, 800, cap, boxMsg)) SonyBattery(boxMsg, level, left, right, box, ch, dual);
            return level >= 0;
        };
        bool ok;
        if (v2) {
            uint8_t oneq[] = {req, 0x00};
            std::vector<uint8_t> one;
            ok = dualAsk(0x01) || dualAsk(0x09) || (SonyAsk(rf, seq, oneq, 2, rep, 1200, cap, one) && SonyBattery(one, level, left, right, box, ch, dual));
        } else {
            uint8_t oneq[] = {req, 0x00};
            std::vector<uint8_t> single;
            if (SonyAsk(rf, seq, oneq, 2, rep, 1200, cap, single) && SonyBattery(single, level, left, right, box, ch, dual) && !dual) ok = true;
            else ok = dualAsk(0x01);
        }
        if (!ok || level < 0) return false;
        percent = level;
        charging = ch;
        if (dual) detail = L"L " + Side(left) + L", R " + Side(right) + (box >= 0 ? L", case " + std::to_wstring(box) + L"%" : L"");
        return true;
    } catch (const std::exception& ex) { LogLine(std::string("sony-mdr: ") + ex.what()); return false; }
    catch (...) { LogLine("sony-mdr: error"); return false; }
}

bool SonyRead(uint64_t addr, int64_t deadline, int& percent, bool& charging, std::wstring& detail) {
    percent = -1;
    charging = false;
    detail.clear();
    return SonySession(addr, kMdrV1, deadline, percent, charging, detail) || SonySession(addr, kMdrV2, deadline, percent, charging, detail);
}

std::vector<BtNode> SonyPaired() {
    std::vector<std::wstring> sony;
    for (auto& id : BtIds()) {
        std::wstring up = id;
        for (auto& c : up) c = towupper(c);
        if (up.find(L"_VID&0002054C_") == std::wstring::npos && up.find(L"_VID&0001054C_") == std::wstring::npos) continue;
        auto tail = up.rfind(L"_C00000000");
        if (tail == std::wstring::npos || tail < 12) continue;
        sony.push_back(up.substr(tail - 12, 12));
    }
    std::vector<BtNode> list;
    for (auto& dev : ConnectedDevs([](const std::wstring&) { return true; })) {
        std::wstring hex = dev.hex;
        for (auto& c : hex) c = towupper(c);
        for (auto& s : sony) if (s == hex) list.push_back(dev);
    }
    return list;
}

void SonyHeadphones(std::vector<Device>& found, int64_t deadline) {
    auto list = SonyPaired();
    std::vector<uint64_t> live;
    for (auto& d : list) live.push_back(d.addr);
    gSony.Keep(live);
    for (auto& h : list) {
        if (!Live(deadline)) return;
        int64_t now = NowMs();
        if (!gSony.May(h.addr, now)) {
            if (auto* last = gSony.Last(h.addr)) Show(found, last->key, last->name, last->kind, last->percent, last->charging, last->via);
            continue;
        }
        int percent = -1;
        bool charging = false;
        std::wstring detail;
        if (!SonyRead(h.addr, deadline, percent, charging, detail)) { gSony.Fail(h.addr, now); continue; }
        Device device;
        device.key = L"sonymdr:" + h.hex;
        device.name = h.name;
        device.kind = L"headset";
        device.percent = percent;
        device.charging = charging;
        device.live = true;
        device.via = detail.empty() ? L"Bluetooth" : detail;
        gSony.Ok(h.addr, now, device);
        Show(found, device.key, device.name, device.kind, device.percent, device.charging, device.via);
    }
}

bool NothingName(const std::wstring& name) {
    auto n = Lower(name);
    if (n.find(L"nothing") != std::wstring::npos && (n.find(L"ear") != std::wstring::npos || n.find(L"buds") != std::wstring::npos)) return true;
    return n.find(L"ear (") != std::wstring::npos || n.find(L"ear 3a") != std::wstring::npos || n.find(L"cmf buds") != std::wstring::npos;
}

bool NothingStatus(const std::vector<uint8_t>& data, int& left, int& right, int& box, bool& charging) {
    left = right = box = -1;
    charging = false;
    bool found = false;
    for (int i = 0; i + 10 <= (int)data.size(); i++) {
        if (data[i] != 0x55 || data[i + 1] != 0x60 || data[i + 2] != 0x01) continue;
        int plen = data[i + 5];
        int total = 8 + plen + 2;
        if (i + total > (int)data.size()) continue;
        uint16_t crc = (uint16_t)(data[i + 8 + plen] | (data[i + 9 + plen] << 8));
        if (Crc16Modbus(data.data() + i, 8 + plen) != crc) continue;
        uint16_t cmd = (uint16_t)(data[i + 3] | (data[i + 4] << 8));
        if (cmd != 0xC007 && cmd != 0xE001) { i += total - 1; continue; }
        if (plen < 1) continue;
        int count = data[i + 8];
        if (1 + count * 2 > plen) continue;
        int l = -1, r = -1, c = -1;
        bool ch = false, any = false;
        for (int k = 0; k < count; k++) {
            uint8_t id = data[i + 9 + k * 2];
            uint8_t st = data[i + 10 + k * 2];
            int pct = st & 0x7F;
            if (pct > 100) continue;
            if (id == 0x02) { l = pct; ch = ch || (st & 0x80); any = true; }
            else if (id == 0x03) { r = pct; ch = ch || (st & 0x80); any = true; }
            else if (id == 0x04) { c = pct; any = true; }
        }
        if (any) { left = l; right = r; box = c; charging = ch; found = true; }
        i += total - 1;
    }
    return found;
}

bool NothingRead(uint64_t addr, int64_t deadline, int& percent, bool& charging, std::wstring& detail) {
    percent = -1;
    charging = false;
    detail.clear();
    Rf rf;
    if (!RfConnect(addr, kNtLink, 3000, rf)) return false;
    try {
        uint8_t query[] = {0x55, 0x60, 0x01, 0x07, 0xC0, 0x00, 0x00, 0x01, 0x00, 0x00};
        uint16_t crc = Crc16Modbus(query, 8);
        query[8] = (uint8_t)crc;
        query[9] = (uint8_t)(crc >> 8);
        if (!RfSend(rf, query, 10)) return false;
        std::vector<uint8_t> buf;
        uint8_t chunk[512];
        int64_t end = (std::min)(deadline, NowMs() + 2000);
        while (NowMs() < end && buf.size() < 4096) {
            int left = (int)(end - NowMs());
            if (left <= 0 || !RfPoll(rf, left, false)) break;
            int n = RfRecv(rf, chunk, 512);
            if (n <= 0) break;
            buf.insert(buf.end(), chunk, chunk + n);
            int leftL = -1, right = -1, box = -1;
            bool ch = false;
            if (!NothingStatus(buf, leftL, right, box, ch)) continue;
            percent = leftL >= 0 && right >= 0 ? (std::min)(leftL, right) : leftL >= 0 ? leftL : right;
            if (percent < 0) return false;
            charging = ch;
            detail = L"L " + Side(leftL) + L", R " + Side(right);
            if (box >= 0) detail += L", case " + std::to_wstring(box) + L"%";
            return true;
        }
        return false;
    } catch (const std::exception& ex) { LogLine(std::string("nothing: ") + ex.what()); return false; }
    catch (...) { LogLine("nothing: error"); return false; }
}

void NothingEar(std::vector<Device>& found, int64_t deadline) {
    auto list = ConnectedDevs(NothingName);
    std::vector<uint64_t> live;
    for (auto& d : list) live.push_back(d.addr);
    gNothing.Keep(live);
    for (auto& bud : list) {
        if (!Live(deadline)) return;
        int64_t now = NowMs();
        if (!gNothing.May(bud.addr, now)) {
            if (auto* last = gNothing.Last(bud.addr)) Show(found, last->key, last->name, last->kind, last->percent, last->charging, last->via);
            continue;
        }
        int percent = -1;
        bool charging = false;
        std::wstring detail;
        if (!NothingRead(bud.addr, deadline, percent, charging, detail)) { gNothing.Fail(bud.addr, now); continue; }
        Device device;
        device.key = L"nothingear:" + bud.hex;
        device.name = bud.name;
        device.kind = L"headset";
        device.percent = percent;
        device.charging = charging;
        device.live = true;
        device.via = detail;
        gNothing.Ok(bud.addr, now, device);
        Show(found, device.key, device.name, device.kind, device.percent, device.charging, device.via);
    }
}

const GUID kSpp{0x00001101, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};
const GUID kFastPair{0xdf21fe2c, 0x2515, 0x4fdb, {0x88, 0x86, 0xf1, 0x2c, 0x4d, 0x67, 0x92, 0x7c}};
const GUID kMotoA{0xfc9d9fe0, 0x4899, 0x11ee, {0xbe, 0x56, 0x02, 0x42, 0xac, 0x12, 0x00, 0x02}};
const GUID kMotoB{0x00009fe0, 0x4899, 0x11ee, {0xbe, 0x56, 0x02, 0x42, 0xac, 0x12, 0x00, 0x02}};
Gate<Device> gSound, gMoto;

struct SoundCache { int max = 0, off = 0, pct = -1, left = -1, right = -1; bool known = false, dual = false, ch = false; };
std::map<uint64_t, SoundCache> gSoundCache;

struct SoundDev { std::wstring name, hex; uint64_t addr = 0; std::vector<GUID> services; };

bool SoundVendor(const GUID& g) {
    uint8_t b[16];
    memcpy(b, &g, 16);
    return b[0] == 0x31 && b[1] == 0x2D && b[2] == 0xF1 && b[3] == 0x0C && b[4] == 0xC3 && b[5] == 0xFA && b[6] == 0x53 && b[7] == 0x45 &&
        b[8] == 0xBD && b[9] == 0x80 && b[10] == 0xD6 && b[11] == 0x83 && b[12] == 0x2E && (b[13] & 0xF0) == 0x70;
}

bool SoundName(const std::wstring& name) {
    auto n = Lower(name);
    const wchar_t* hints[] = {L"soundcore", L"anker", L"life q20", L"life q30", L"life q35", L"life tune", L"life p3", L"life a3", L"life dot",
        L"life note", L"space q45", L"space one", L"space a40", L"liberty ", L"sport x10", L"sport x20", L"aerofit", L"aeroclip", L"vr p10", L"sleep a10", L"sleep a20"};
    for (auto h : hints) if (n.find(h) != std::wstring::npos) return true;
    return false;
}

std::vector<SoundDev> SoundcoreDevs() {
    std::map<uint64_t, std::vector<GUID>> vendor;
    for (auto& id : BtIds()) {
        DEVINST node = 0;
        GUID svc{};
        if (Locate(id, node) != CR_SUCCESS || !PropGuid(node, kBtSvc, svc) || !SoundVendor(svc)) continue;
        std::wstring hex = PropText(node, kBtAddr);
        auto z = hex.find(L'\0');
        if (z != std::wstring::npos) hex.resize(z);
        wchar_t* end = nullptr;
        uint64_t addr = wcstoull(hex.c_str(), &end, 16);
        if (!end || *end || !addr) continue;
        vendor[addr].push_back(svc);
    }
    std::vector<SoundDev> devs;
    for (auto& dev : ConnectedDevs([](const std::wstring&) { return true; })) {
        auto it = vendor.find(dev.addr);
        bool has = it != vendor.end();
        if (!has && !SoundName(dev.name)) continue;
        SoundDev s{dev.name, dev.hex, dev.addr, has ? it->second : std::vector<GUID>{}};
        s.services.push_back(kFastPair);
        s.services.push_back(kSpp);
        devs.push_back(std::move(s));
    }
    return devs;
}

void SoundScale(const std::string& code, int& max, int& off, bool& known) {
    if (code == "3005" || code == "3062" || code == "3388" || code == "3876" || code == "3957") { max = 10; off = 1; known = true; return; }
    if (code == "3959") { max = 10; off = 0; known = true; return; }
    if (code == "3954") { max = 100; off = 0; known = true; return; }
    if (code.size() == 4 && code[0] == '3' && code[1] >= '0' && code[1] <= '9' && code[2] >= '0' && code[2] <= '9' && code[3] >= '0' && code[3] <= '9') { max = 5; off = 0; known = true; return; }
    max = 0; off = 0; known = false;
}

void SoundScaleName(const std::wstring& name, int& max, int& off, bool& known) {
    auto n = Lower(name);
    if (n.find(L"space one pro") != std::wstring::npos || n.find(L"liberty 5") != std::wstring::npos || n.find(L"aeroclip") != std::wstring::npos) { max = 10; off = 1; known = true; return; }
    if (n.find(L"liberty 4 pro") != std::wstring::npos) { max = 100; off = 0; known = true; return; }
    if (n.find(L"p30i") != std::wstring::npos || n.find(L"r50i nc") != std::wstring::npos) { max = 10; off = 0; known = true; return; }
    max = 0; off = 0; known = false;
}

int SoundRaw(uint8_t raw, int max, int off, bool known) {
    if (raw == 0xFF) return -1;
    if (known) {
        int val = (int)raw + off;
        if (val < 0 || max <= 0) return -1;
        int pct = val * 100 / max;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        return pct;
    }
    if (raw <= 5) return raw * 20;
    if (raw <= 10) return raw * 10;
    if (raw <= 100) return raw;
    return -1;
}

bool SoundPacket(const std::vector<uint8_t>& buf, uint8_t g, uint8_t id, std::vector<uint8_t>& body) {
    body.clear();
    bool found = false;
    if (buf.size() < 10) return false;
    for (int i = 0; i + 10 <= (int)buf.size(); i++) {
        if (buf[i] != 0x09 || buf[i + 1] != 0xFF || buf[i + 2] || buf[i + 3] || buf[i + 4] != 0x01) continue;
        int total = buf[i + 7] | (buf[i + 8] << 8);
        if (total < 10 || total > 1024 || i + total > (int)buf.size()) continue;
        uint8_t sum = 0;
        for (int k = 0; k < total - 1; k++) sum = (uint8_t)(sum + buf[i + k]);
        if (sum != buf[i + total - 1]) continue;
        if (buf[i + 5] == g && buf[i + 6] == id) { body.assign(buf.begin() + i + 9, buf.begin() + i + total - 1); found = true; }
        i += total - 1;
    }
    return found;
}

bool SoundExchange(Rf& rf, uint8_t g, uint8_t id, int timeout, int64_t deadline, std::vector<uint8_t>& body) {
    body.clear();
    uint8_t pkt[] = {0x08, 0xEE, 0x00, 0x00, 0x00, g, id, 0x0A, 0x00, 0x00};
    uint8_t sum = 0;
    for (int i = 0; i < 9; i++) sum = (uint8_t)(sum + pkt[i]);
    pkt[9] = sum;
    if (!RfSend(rf, pkt, 10)) return false;
    std::vector<uint8_t> buf;
    uint8_t chunk[512];
    int64_t end = (std::min)(deadline, NowMs() + timeout);
    while (buf.size() < 4096 && NowMs() < end) {
        int left = (int)(end - NowMs());
        if (left <= 0 || !RfPoll(rf, left < 300 ? left : 300, false)) break;
        int n = RfRecv(rf, chunk, 512);
        if (n <= 0) break;
        buf.insert(buf.end(), chunk, chunk + n);
        if (SoundPacket(buf, g, id, body)) return true;
    }
    return false;
}

bool DigitB(uint8_t c) { return c >= '0' && c <= '9'; }
bool UpperB(uint8_t c) { return DigitB(c) || (c >= 'A' && c <= 'Z'); }
bool SoundSerial(const std::vector<uint8_t>& body, int pos) {
    if (pos + 16 > (int)body.size() || body[pos] != '3' || !DigitB(body[pos + 1]) || !DigitB(body[pos + 2]) || !DigitB(body[pos + 3])) return false;
    for (int j = 4; j < 16; j++) if (!UpperB(body[pos + j])) return false;
    return true;
}
bool SoundFw(const std::vector<uint8_t>& body, int pos) {
    return pos + 5 <= (int)body.size() && DigitB(body[pos]) && DigitB(body[pos + 1]) && body[pos + 2] == '.' && DigitB(body[pos + 3]) && DigitB(body[pos + 4]);
}

std::string SoundModel(const std::vector<uint8_t>& body) {
    for (int i = 0; i + 21 <= (int)body.size(); i++) {
        if (!SoundFw(body, i)) continue;
        int sn = i + 5;
        if (SoundFw(body, sn)) sn += 5;
        if (SoundSerial(body, sn)) return std::string((const char*)body.data() + sn, 4);
    }
    for (int i = 0; i + 16 <= (int)body.size(); i++) {
        if (i > 0 && (DigitB(body[i - 1]) || body[i - 1] == '.')) continue;
        if (SoundSerial(body, i)) return std::string((const char*)body.data() + i, 4);
    }
    return "";
}

bool FastPairBattery(const std::vector<uint8_t>& data, int& percent, bool& charging, bool& dual, int& left, int& right) {
    percent = left = right = -1;
    charging = dual = false;
    int i = 0;
    bool found = false;
    while (i + 4 <= (int)data.size()) {
        int len = (data[i + 2] << 8) | data[i + 3];
        if (i + 4 + len > (int)data.size()) break;
        if (data[i] == 0x03 && data[i + 1] == 0x03) {
            if (len == 1) {
                uint8_t b = data[i + 4];
                charging = (b & 0x80) != 0;
                int val = b & 0x7F;
                if (val <= 100) { percent = val; found = true; }
            } else if (len >= 2) {
                dual = true;
                int pL = (data[i + 4] & 0x7F) <= 100 ? data[i + 4] & 0x7F : -1;
                int pR = (data[i + 5] & 0x7F) <= 100 ? data[i + 5] & 0x7F : -1;
                left = pL; right = pR;
                charging = (pL >= 0 && (data[i + 4] & 0x80)) || (pR >= 0 && (data[i + 5] & 0x80));
                percent = pL >= 0 && pR >= 0 ? (std::min)(pL, pR) : pL >= 0 ? pL : pR;
                found = percent >= 0;
            }
        }
        i += 4 + len;
    }
    return found;
}

bool SoundLevels(const std::vector<uint8_t>& body, int max, int off, bool known, int& percent, bool& dual, int& left, int& right) {
    percent = left = right = -1;
    dual = false;
    if (body.empty()) return false;
    if (body.size() == 1) { percent = SoundRaw(body[0], max, off, known); return percent >= 0; }
    left = SoundRaw(body[0], max, off, known);
    right = SoundRaw(body[1], max, off, known);
    if (left < 0 && right < 0) return false;
    dual = true;
    percent = left >= 0 && right >= 0 ? (std::min)(left, right) : left >= 0 ? left : right;
    return true;
}

bool SoundDualCode(const std::string& code) { return code.size() == 4 && (code[1] == '9' || code == "3031" || code == "3330" || code == "3388" || code == "3876"); }

bool SoundQuery(const SoundDev& dev, const GUID& service, int64_t deadline, SoundCache& cache, int& percent, bool& charging, bool& dual, int& left, int& right) {
    percent = left = right = -1;
    charging = dual = false;
    Rf rf;
    if (!RfConnect(dev.addr, service, 2500, rf)) return false;
    try {
        if (memcmp(&service, &kFastPair, sizeof(GUID)) == 0) {
            std::vector<uint8_t> buf;
            uint8_t chunk[256];
            int64_t end = (std::min)(deadline, NowMs() + 3000);
            while (NowMs() < end) {
                int leftMs = (int)(end - NowMs());
                if (leftMs <= 0 || !RfPoll(rf, leftMs < 300 ? leftMs : 300, false)) continue;
                int n = RfRecv(rf, chunk, 256);
                if (n <= 0) break;
                buf.insert(buf.end(), chunk, chunk + n);
                if (FastPairBattery(buf, percent, charging, dual, left, right)) return percent >= 0;
            }
            return false;
        }
        if (!cache.known) {
            SoundScaleName(dev.name, cache.max, cache.off, cache.known);
            std::vector<uint8_t> sn;
            if (SoundExchange(rf, 0x01, 0x05, 600, deadline, sn)) {
                auto code = SoundModel(sn);
                if (code.size() == 4) {
                    SoundScale(code, cache.max, cache.off, cache.known);
                    cache.dual = SoundDualCode(code);
                }
            }
        }
        std::vector<uint8_t> lvl;
        if (SoundExchange(rf, 0x01, 0x03, 1000, deadline, lvl) && SoundLevels(lvl, cache.max, cache.off, cache.known, percent, dual, left, right)) {
            std::vector<uint8_t> ch;
            if (SoundExchange(rf, 0x01, 0x04, 800, deadline, ch)) {
                if (ch.size() == 1) charging = ch[0] == 1;
                else if (ch.size() >= 2) charging = (left >= 0 && ch[0] == 1) || (right >= 0 && ch[1] == 1);
            }
            return true;
        }
        std::vector<uint8_t> state;
        if (!SoundExchange(rf, 0x01, 0x01, 1200, deadline, state)) return false;
        auto again = SoundModel(state);
        if (again.size() == 4) {
            SoundScale(again, cache.max, cache.off, cache.known);
            cache.dual = SoundDualCode(again);
        }
        if (cache.dual) {
            if (state.size() < 6) return false;
            left = SoundRaw(state[2], cache.max, cache.off, cache.known);
            right = SoundRaw(state[3], cache.max, cache.off, cache.known);
            if (left < 0 && right < 0) return false;
            dual = true;
            percent = left >= 0 && right >= 0 ? (std::min)(left, right) : left >= 0 ? left : right;
            charging = (left >= 0 && state[4] == 1) || (right >= 0 && state[5] == 1);
            return true;
        }
        if (state.size() < 2) return false;
        percent = SoundRaw(state[0], cache.max, cache.off, cache.known);
        charging = state[1] == 1;
        return percent >= 0;
    } catch (const std::exception& ex) { LogLine(std::string("soundcore: ") + ex.what()); return false; }
    catch (...) { LogLine("soundcore: error"); return false; }
}

void Soundcore(std::vector<Device>& found, int64_t deadline) {
    auto list = SoundcoreDevs();
    std::vector<uint64_t> live;
    for (auto& d : list) live.push_back(d.addr);
    gSound.Keep(live);
    for (auto& dev : list) {
        if (!Live(deadline)) return;
        int64_t now = NowMs();
        SoundCache cache = gSoundCache.count(dev.addr) ? gSoundCache[dev.addr] : SoundCache{};
        bool ok = false;
        int percent = -1, left = -1, right = -1;
        bool charging = false, dual = false;
        if (gSound.May(dev.addr, now)) {
            for (auto& svc : dev.services)
                if (SoundQuery(dev, svc, deadline, cache, percent, charging, dual, left, right)) { ok = true; break; }
            if (ok && percent >= 0) {
                Device mark;
                mark.key = L"soundcore:" + dev.hex;
                mark.percent = percent;
                gSound.Ok(dev.addr, now, mark);
            } else gSound.Fail(dev.addr, now);
        }
        if (ok && percent >= 0) { cache.dual = dual; cache.pct = percent; cache.ch = charging; cache.left = left; cache.right = right; }
        else if (cache.pct >= 0) { percent = cache.pct; charging = cache.ch; dual = cache.dual; left = cache.left; right = cache.right; ok = true; }
        gSoundCache[dev.addr] = cache;
        if (!ok || percent < 0) continue;
        std::wstring via = dual ? L"L " + Side(left) + L", R " + Side(right) : L"Bluetooth";
        Show(found, L"soundcore:" + dev.hex, dev.name, L"headset", percent, charging, via);
    }
}

uint16_t gMotoSeq = 1;

void MotoLevel(uint8_t b, int& level) {
    if (b == 0xFF) return;
    level = (b & 0x7F) > 100 ? 100 : b & 0x7F;
}

bool MotoBattery(const std::vector<uint8_t>& stream, int& left, int& right, int& box, bool& charging) {
    left = right = box = -1;
    charging = false;
    for (int i = 0; i + 4 <= (int)stream.size(); i++) {
        if (stream[i] != 'H' || stream[i + 1] != 'E' || stream[i + 2] != 'A' || stream[i + 3] != 'D') continue;
        if (i + 6 > (int)stream.size()) return false;
        int len = stream[i + 4] | (stream[i + 5] << 8);
        if (i + 14 + len > (int)stream.size()) return false;
        if (stream[i + 10 + len] != 'T' || stream[i + 11 + len] != 'A' || stream[i + 12 + len] != 'I' || stream[i + 13 + len] != 'L') continue;
        if (len < 8) { i += 13 + len; continue; }
        int op = (stream[i + 6] << 8) | stream[i + 7];
        int plen = stream[i + 10] | (stream[i + 11] << 8);
        if ((op == 5 || op == 9) && plen >= 3 && 8 + plen <= len) {
            MotoLevel(stream[i + 14], left);
            MotoLevel(stream[i + 15], right);
            MotoLevel(stream[i + 16], box);
            charging = (left >= 0 && (stream[i + 14] & 0x80)) || (right >= 0 && (stream[i + 15] & 0x80));
            if (left >= 0 || right >= 0 || box >= 0) return true;
        }
        i += 13 + len;
    }
    return false;
}

bool MotoRead(uint64_t addr, int64_t deadline, int& percent, bool& charging, std::wstring& detail) {
    percent = -1;
    charging = false;
    detail.clear();
    const GUID svcs[] = {kMotoA, kMotoB};
    for (auto& svc : svcs) {
        Rf rf;
        if (!RfConnect(addr, svc, 2500, rf)) continue;
        try {
            uint16_t seq = gMotoSeq++;
            uint8_t frame[] = {0x00, 0x05, 0x80, 0x00, 0x00, 0x00, (uint8_t)seq, (uint8_t)(seq >> 8)};
            std::vector<uint8_t> packet{'H', 'E', 'A', 'D', (uint8_t)sizeof(frame), (uint8_t)(sizeof(frame) >> 8)};
            packet.insert(packet.end(), frame, frame + sizeof(frame));
            uint32_t crc = Crc32(packet.data(), (int)packet.size());
            for (int i = 0; i < 4; i++) packet.push_back((uint8_t)(crc >> (8 * i)));
            packet.insert(packet.end(), {'T', 'A', 'I', 'L'});
            if (!RfPoll(rf, 1000, true) || !RfSend(rf, packet)) continue;
            std::vector<uint8_t> buf;
            uint8_t chunk[512];
            int64_t end = (std::min)(deadline, NowMs() + 2000);
            while (NowMs() < end && buf.size() < 8192) {
                int left = (int)(end - NowMs());
                if (left <= 0 || !RfPoll(rf, left, false)) break;
                int n = RfRecv(rf, chunk, 512);
                if (n <= 0) break;
                buf.insert(buf.end(), chunk, chunk + n);
                int l = -1, r = -1, box = -1;
                bool ch = false;
                if (!MotoBattery(buf, l, r, box, ch)) continue;
                percent = l >= 0 && r >= 0 ? (std::min)(l, r) : l >= 0 ? l : r;
                if (percent < 0 && box < 0) continue;
                if (percent < 0) percent = box;
                charging = ch;
                detail = L"L " + Side(l) + L", R " + Side(r);
                if (box >= 0) detail += L", case " + std::to_wstring(box) + L"%";
                return percent >= 0;
            }
        } catch (const std::exception& ex) { LogLine(std::string("moto: ") + ex.what()); }
        catch (...) { LogLine("moto: error"); }
    }
    return false;
}

void MotoBuds(std::vector<Device>& found, int64_t deadline) {
    std::vector<uint64_t> with;
    for (auto& id : BtIds()) {
        DEVINST node = 0;
        GUID svc{};
        if (Locate(id, node) != CR_SUCCESS || !PropGuid(node, kBtSvc, svc)) continue;
        if (memcmp(&svc, &kMotoA, sizeof(GUID)) && memcmp(&svc, &kMotoB, sizeof(GUID))) continue;
        std::wstring hex = PropText(node, kBtAddr);
        wchar_t* end = nullptr;
        uint64_t addr = wcstoull(hex.c_str(), &end, 16);
        if (end && !*end && addr) with.push_back(addr);
    }
    auto named = ConnectedDevs([](const std::wstring& name) {
        auto n = Lower(name);
        return n.find(L"moto buds") != std::wstring::npos && n.find(L"bose") == std::wstring::npos;
    });
    std::vector<BtNode> list;
    for (auto& d : named) {
        bool has = false;
        for (auto a : with) if (a == d.addr) has = true;
        if (has || HasI(d.name, L"moto buds")) list.push_back(d);
    }
    std::vector<uint64_t> live;
    for (auto& d : list) live.push_back(d.addr);
    gMoto.Keep(live);
    for (auto& bud : list) {
        if (!Live(deadline)) return;
        int64_t now = NowMs();
        if (!gMoto.May(bud.addr, now)) {
            if (auto* last = gMoto.Last(bud.addr)) Show(found, last->key, last->name, last->kind, last->percent, last->charging, last->via);
            continue;
        }
        int percent = -1;
        bool charging = false;
        std::wstring detail;
        if (!MotoRead(bud.addr, deadline, percent, charging, detail)) { gMoto.Fail(bud.addr, now); continue; }
        Device device;
        device.key = L"moto:" + bud.hex;
        device.name = bud.name;
        device.kind = L"headset";
        device.percent = percent;
        device.charging = charging;
        device.live = true;
        device.via = detail;
        gMoto.Ok(bud.addr, now, device);
        Show(found, device.key, device.name, device.kind, device.percent, device.charging, device.via);
    }
}

bool MoonQuery(HANDLE h, const HidInfo& col, uint8_t cmd, int payload, int64_t deadline, std::vector<uint8_t>& r) {
    r.clear();
    uint8_t req[] = {0x4B, 0x80, cmd, 0x00};
    if (!Out(h, col, req, 4)) return false;
    int64_t end = NowMs() + Budget(deadline, 400);
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        if (left <= 0 || !poll::ReadBody(h, left, r)) return false;
        if ((int)r.size() >= 4 + payload && r[0] == 0x4B && r[1] == 0x80 && r[2] == cmd && r[3] >= payload && (int)r.size() >= 4 + r[3]) return true;
    }
    return false;
}

void Moondrop(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x35D8, pid = 0x0133;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    bool foundCol = false, unlinked = false, cable = false;
    for (auto& c : Match(all, vid, pid, [](const HidInfo& col) { return col.usagePage == 0x000C && col.usage == 0x0001; })) {
        if (c.outputLength < 4 || c.inputLength < 10) {
            cable = cable || (poll::Iface(c.path) == 3 && !HasI(c.path, L"&col"));
            continue;
        }
        foundCol = true;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        std::vector<uint8_t> link, bat;
        if (MoonQuery(h, c, 0x31, 1, deadline, link) && link.size() > 4 && link[4] == 0) unlinked = true;
        else if (MoonQuery(h, c, 0x27, 6, deadline, bat) && bat.size() > 9 && bat[8] != 0 && bat[9] <= 100) {
            Put(found, claimed, vid, pid, L"moondrop:0133", L"MOONDROP GM01 Pro", L"headset", bat[9], false, L"2.4 GHz receiver");
            poll::Close(h);
            return;
        }
        poll::Close(h);
    }
    if (cable) Down(found, claimed, vid, pid, L"moondrop:0133", L"MOONDROP GM01 Pro", L"headset", L"USB cable");
    else if (unlinked) Down(found, claimed, vid, pid, L"moondrop:0133", L"MOONDROP GM01 Pro", L"headset", L"2.4 GHz receiver");
    else if (foundCol) poll::Claim(claimed, vid, pid);
}

uint8_t gDarkSeq = 0;

bool DarkReply(const std::vector<uint8_t>& r, uint8_t seq, int& percent, bool& charging) {
    percent = -1;
    charging = false;
    if (r.size() < 11 || r[0] != 0xFE || r[1] != seq || r[2] != 0x10 || r[3] || r[4] != 2 || r[5] || r[6] > 1) return false;
    int len = r[7] | (r[8] << 8);
    if (len > 53 || len + 11 > (int)r.size()) return false;
    int end = 9 + len;
    if (Crc16(r.data(), end, 0xFFFF) != (uint16_t)((r[end] << 8) | r[end + 1])) return false;
    int value = -1;
    for (int i = 9; i < end;) {
        if (end - i < 2) return false;
        uint8_t type = r[i++], size = r[i++];
        if (size > end - i) return false;
        if (type == 1) { if (size != 1 || value >= 0 || (r[i] & 0x7F) > 100) return false; value = r[i]; }
        i += size;
    }
    if (value < 0) return false;
    percent = value & 0x7F;
    charging = (value & 0x80) != 0;
    return true;
}

void Darkrim(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x3654, pid = 0x6901;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    for (auto& c : Match(all, vid, pid, [](const HidInfo& col) {
             return poll::Iface(col.path) == 3 && col.usagePage == 0xFF02 && col.usage == 2 && col.inputLength == 65 && col.outputLength == 65;
         })) {
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        uint8_t seq = gDarkSeq = (uint8_t)(gDarkSeq % 15 + 1);
        uint8_t body[] = {0xFE, seq, 0x10, 0, 1, 0, 1, 2, 0, 1, 0};
        uint16_t crc = Crc16(body, (int)sizeof(body), 0xFFFF);
        uint8_t req[65]{};
        memcpy(req + 1, body, sizeof(body));
        req[12] = (uint8_t)(crc >> 8);
        req[13] = (uint8_t)crc;
        bool hit = false;
        if (poll::Write(h, req, 65, 65)) {
            int64_t end = NowMs() + Budget(deadline, 800);
            while (NowMs() < end) {
                int left = (int)(end - NowMs());
                std::vector<uint8_t> r;
                int percent = -1;
                bool charging = false;
                if (left <= 0 || !poll::ReadBody(h, left, r)) break;
                if (!DarkReply(r, seq, percent, charging)) continue;
                Put(found, claimed, vid, pid, L"darkrim:SHADOW", L"DARKRIM SHADOW", L"headset", percent, charging, L"2.4 GHz receiver");
                hit = true;
                break;
            }
        }
        poll::Close(h);
        if (hit) return;
    }
}

bool AlienBattery(const std::vector<uint8_t>& r, int& percent, bool& charging) {
    percent = -1;
    charging = false;
    if (r.size() < 14 || r[0] != 0x07 || r[1] != 0xC0 || r[2] != 0x0A || r[3] != 0x09) return false;
    uint8_t x = 0;
    for (int i = 3; i <= 12; i++) x ^= r[i];
    if (x != r[13] || r[6] == 0) return false;
    int pct = r[8] == 1 ? r[11] : r[6];
    if (pct > 100) return false;
    percent = pct;
    charging = r[7] == 1;
    return true;
}

void Alienware(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x413C, pid = 0xA515;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    for (auto& c : Match(all, vid, pid, [](const HidInfo& col) {
             return poll::Iface(col.path) == 5 && col.usagePage == 0xFF13 && col.usage == 1 && col.inputLength == 62 && col.outputLength == 62;
         })) {
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        uint8_t req[62]{};
        req[0] = 0x06; req[1] = 0xC0; req[2] = 0x0A;
        int64_t end = NowMs() + Budget(deadline, 600);
        bool stop = false;
        for (int attempt = 0; attempt < 3 && NowMs() < end && !stop; attempt++) {
            poll::Write(h, req, 62, 62);
            std::vector<uint8_t> early;
            int pct = -1;
            bool ch = false;
            if (poll::ReadBody(h, 20, early) && AlienBattery(early, pct, ch)) {
                Put(found, claimed, vid, pid, L"alienware:A515", L"Alienware AW920H", L"headset", pct, ch, L"2.4 GHz dongle");
                poll::Close(h);
                return;
            }
            int64_t attemptEnd = (std::min)(end, NowMs() + 180);
            while (NowMs() < attemptEnd) {
                int nap = Budget(deadline, 15);
                if (nap <= 0) break;
                Nap(nap);
                std::vector<uint8_t> r;
                if (poll::GetInput(h, 0x07, 62, r) && AlienBattery(r, pct, ch)) {
                    Put(found, claimed, vid, pid, L"alienware:A515", L"Alienware AW920H", L"headset", pct, ch, L"2.4 GHz dongle");
                    poll::Close(h);
                    return;
                }
            }
        }
        poll::Claim(claimed, vid, pid);
        poll::Close(h);
        break;
    }
}

bool MaonoLevel(const std::vector<uint8_t>& reply, int& percent) {
    percent = -1;
    if (reply.size() < 11 || reply[0] != 0xC4) return false;
    int length = reply[1];
    if (length < 11 || length > (int)reply.size() || reply[2] || reply[3] || reply[4] != 0x04) return false;
    int bodyEnd = length - 2;
    if ((bodyEnd - 5) % 4) return false;
    int sum = 0;
    for (int i = 0; i < bodyEnd; i++) sum += reply[i];
    if ((uint16_t)((0x10000 - (sum & 0xFFFF)) & 0xFFFF) != (uint16_t)(reply[bodyEnd] | (reply[bodyEnd + 1] << 8))) return false;
    for (int offset = 5; offset < bodyEnd; offset += 4) {
        if ((uint16_t)(reply[offset] | (reply[offset + 1] << 8)) != 0x0042) continue;
        int value = reply[offset + 2] | (reply[offset + 3] << 8);
        if (value > 100) return false;
        percent = value;
        return true;
    }
    return false;
}

void Maono(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x352F, pid = 0x040E;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    auto colls = Match(all, vid, pid, [](const HidInfo& c) {
        return poll::Iface(c.path) == 3 && c.usagePage == 0x000C && c.usage == 1 && c.inputLength == 64 && c.outputLength == 64 && c.featureLength == 0;
    });
    if (colls.empty()) return;
    poll::Claim(claimed, vid, pid);
    for (auto& c : colls) {
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        uint8_t request[64]{};
        request[0] = 0xC4; request[1] = 9; request[4] = 0x04; request[5] = 0x42;
        int sum = 0;
        for (int i = 0; i < 7; i++) sum += request[i];
        uint16_t checksum = (uint16_t)((0x10000 - (sum & 0xFFFF)) & 0xFFFF);
        request[7] = (uint8_t)checksum;
        request[8] = (uint8_t)(checksum >> 8);
        bool hit = false;
        if (poll::Write(h, request, 64, 64)) {
            int64_t end = NowMs() + Budget(deadline, 1000);
            for (int n = 0; n < 128 && NowMs() < end; n++) {
                int left = (int)(end - NowMs());
                std::vector<uint8_t> reply;
                int percent = -1;
                if (left <= 0 || !poll::ReadBody(h, left, reply)) break;
                if (MaonoLevel(reply, percent)) {
                    Put(found, claimed, vid, pid, L"maono:pd200w", L"MAONO PD200W", L"headset", percent, false, L"2.4 GHz receiver");
                    hit = true;
                    break;
                }
            }
        }
        poll::Close(h);
        if (hit) return;
    }
}

void SteelElite(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x1038, pid = 0x2244;
    if (Live(deadline) && !poll::Taken(claimed, vid, pid)) {
        auto colls = Match(all, vid, pid, [](const HidInfo& c) { return poll::Iface(c.path) == 3 && (c.inputLength > 0 || c.outputLength > 0); });
        std::sort(colls.begin(), colls.end(), [](const HidInfo& a, const HidInfo& b) {
            auto rank = [](uint16_t p) { return p == 0xFFC0 ? 0 : p >= 0xFF00 ? 1 : 2; };
            return rank(a.usagePage) < rank(b.usagePage);
        });
        std::vector<std::pair<HidInfo, HANDLE>> open;
        for (auto& c : colls) {
            HANDLE h = INVALID_HANDLE_VALUE;
            if (OpenCol(c, h)) open.push_back({c, h});
        }
        bool sent = false;
        for (auto& item : open)
            if (item.first.usagePage >= 0xFF00 && item.first.outputLength > 0) {
                uint8_t req[64]{};
                req[0] = 0x01; req[1] = 0xB0;
                if (poll::Write(item.second, req, 64, 64)) { sent = true; break; }
            }
        if (sent) {
            int level = -1, power = -1;
            bool charging = false;
            int64_t end = NowMs() + Budget(deadline, 1000);
            while (NowMs() < end && (level < 0 || power < 0)) {
                for (auto& item : open) {
                    std::vector<uint8_t> r;
                    if (!poll::ReadBody(item.second, 30, r) || r.size() < 5) continue;
                    if (r[0] == 0x01 && r[1] == 0xB0 && r.size() > 15) { if (r[6] <= 100) level = r[6]; charging = r[15] == 0x02; power = r[14]; }
                    else if (r[0] == 0x07 && r[1] == 0xB7 && r[2] <= 100) { level = r[2]; charging = r[4] == 0x02; }
                    else if (r[0] == 0x07 && r[1] == 0xB5) power = r[4];
                }
                if (power == 0x01) break;
            }
            if (power != 0x01 && level >= 0)
                Put(found, claimed, vid, pid, L"steelseries:2244", L"SteelSeries Arctis Nova Elite", L"headset", level, charging || power == 0x02, L"Base station");
        }
        for (auto& item : open) poll::Close(item.second);
    }
    for (uint16_t omni : {uint16_t(0x2290), uint16_t(0x2270)}) {
        if (!Live(deadline) || poll::Taken(claimed, vid, omni)) continue;
        for (auto& c : Match(all, vid, omni, [](const HidInfo& col) { return col.usagePage == 0xFFC0 && col.usage == 1 && col.outputLength > 0; })) {
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            uint8_t req[64]{};
            req[0] = 0x01; req[1] = 0xB0;
            bool done = false;
            if (poll::Write(h, req, 64, 64)) {
                int64_t end = NowMs() + Budget(deadline, 1000);
                std::vector<uint8_t> r;
                bool got = false;
                while (NowMs() < end) {
                    int left = (int)(end - NowMs());
                    if (left <= 0 || !poll::ReadBody(h, left, r)) break;
                    if (r.size() >= 17 && r[0] == 0x01 && r[1] == 0xB0) { got = true; break; }
                }
                if (got) {
                    bool connected = r[14] == 0x08 && r[15] != 0x01;
                    std::wstring key = L"steelseries:" + Hex4(omni);
                    if (!connected) { Down(found, claimed, vid, omni, key, L"SteelSeries Arctis Nova Pro Omni", L"headset", L"Base station"); done = true; }
                    else {
                        int pct = r[6] >= 99 ? 100 : r[6];
                        if (pct >= 0 && pct <= 100) {
                            Put(found, claimed, vid, omni, key, L"SteelSeries Arctis Nova Pro Omni", L"headset", pct, r[15] == 0x02, L"Base station");
                            done = true;
                        }
                    }
                }
            }
            poll::Close(h);
            if (done) break;
        }
    }
}

const int kRocMv[] = {4080, 4040, 4000, 3960, 3920, 3900, 3880, 3840, 3820, 3800, 3780, 3760, 3740, 3720, 3700, 3680, 3660, 3640, 3600, 3500};
const int kRocPct[] = {100, 97, 92, 86, 78, 74, 70, 66, 63, 60, 53, 45, 34, 26, 20, 15, 11, 7, 3, 0};

int RocPercent(int mv) {
    if (mv >= kRocMv[0]) return kRocPct[0];
    if (mv <= kRocMv[19]) return kRocPct[19];
    for (int i = 0; i + 1 < 20; i++)
        if (mv <= kRocMv[i] && mv >= kRocMv[i + 1])
            return kRocPct[i + 1] + (mv - kRocMv[i + 1]) * (kRocPct[i] - kRocPct[i + 1]) / (kRocMv[i] - kRocMv[i + 1]);
    return 0;
}

void KonePro(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    struct L { uint16_t pid, page; int iface; bool cable; };
    const L links[] = {{0x2C8E, 0xFF00, -1, false}, {0x2C92, 0xFF13, 1, true}};
    for (auto& l : links) {
        if (!Live(deadline) || poll::Taken(claimed, 0x1E7D, l.pid)) continue;
        auto colls = Match(all, 0x1E7D, l.pid, [&](const HidInfo& c) {
            return c.usagePage == l.page && (l.iface < 0 || poll::Iface(c.path) == l.iface) && c.inputLength == 65 && c.outputLength == 65;
        });
        if (colls.empty()) continue;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(colls[0], h)) continue;
        bool connected = false;
        int percent = -1;
        uint8_t req[] = {0x00, 0x90, 0x0A};
        if (Out(h, colls[0], req, 3)) {
            int64_t end = NowMs() + Budget(deadline, 600);
            while (NowMs() < end) {
                int left = (int)(end - NowMs());
                std::vector<uint8_t> r;
                if (left <= 0 || !poll::ReadBody(h, left, r)) break;
                if (r.size() >= 6 && r[0] == 0x90 && r[1] == 0x0A && r[2] == 0x04 && r[5] >= 1 && r[5] <= 100) { percent = r[5]; connected = true; break; }
            }
        }
        poll::Close(h);
        if (!connected && l.cable) continue;
        auto* existing = FindKey(found, L"roccat:kone-pro-air");
        if (existing) {
            if (connected) {
                Drop(found, L"roccat:kone-pro-air");
                Put(found, claimed, 0x1E7D, l.pid, L"roccat:kone-pro-air", L"ROCCAT Kone Pro Air", L"mouse", percent, l.cable, l.cable ? L"USB cable" : L"2.4 GHz receiver");
            } else poll::Claim(claimed, 0x1E7D, l.pid);
        } else if (connected) Put(found, claimed, 0x1E7D, l.pid, L"roccat:kone-pro-air", L"ROCCAT Kone Pro Air", L"mouse", percent, l.cable, l.cable ? L"USB cable" : L"2.4 GHz receiver");
        else Down(found, claimed, 0x1E7D, l.pid, L"roccat:kone-pro-air", L"ROCCAT Kone Pro Air", L"mouse", L"2.4 GHz receiver");
    }
}

bool XpRead(HANDLE h, uint8_t target, uint8_t cmd, uint8_t op, int64_t deadline, std::vector<uint8_t>& reply) {
    reply.clear();
    uint8_t req[30]{};
    req[0] = 0x06; req[1] = target; req[2] = cmd; req[3] = op;
    if (!poll::SetFeature(h, req, 30)) return false;
    int nap = Budget(deadline, 90);
    if (nap <= 0) return false;
    Nap(nap);
    return poll::GetFeature(h, 0x06, 30, reply) && reply.size() >= 5 && reply[0] == 0x06;
}

void KoneXp(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    struct L { uint16_t pid; uint8_t target; bool cable; };
    const L links[] = {{0x2CB2, 0, true}, {0x2CB6, 1, false}};
    for (auto& l : links) {
        if (!Live(deadline) || poll::Taken(claimed, 0x1E7D, l.pid)) continue;
        auto colls = Match(all, 0x1E7D, l.pid, [](const HidInfo& c) { return poll::Iface(c.path) == 2 && c.usagePage == 0xFF03 && c.usage == 0xFF00 && c.featureLength == 30; });
        if (colls.empty()) continue;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(colls[0], h)) continue;
        bool skip = false;
        if (!l.cable) {
            bool linked = false, answered = true;
            for (uint8_t op : {uint8_t(0x04), uint8_t(0x05)}) {
                answered = false;
                std::vector<uint8_t> reply;
                for (int attempt = 0; attempt < 20 && Live(deadline); attempt++) {
                    if (!XpRead(h, 0, 0x00, op, deadline, reply)) { answered = false; break; }
                    if (reply.size() > 3 && reply[3] != 0) { answered = true; break; }
                    int nap = Budget(deadline, 50);
                    if (nap <= 0) break;
                    Nap(nap);
                }
                if (!answered || reply.size() < 4 || reply[3] != 0x08) { answered = false; break; }
                if (op == 0x05) linked = reply.size() > 13 && reply[13] == 0x01;
            }
            if (!answered || !linked) skip = true;
        }
        std::vector<uint8_t> bat;
        if (!skip && XpRead(h, l.target, 0x44, 0x07, deadline, bat) && bat.size() >= 8 && bat[2] == 0x44 && bat[3] == 0x08 && bat[6] <= 1 && bat[7] <= 100) {
            auto* existing = FindKey(found, L"roccat:kone-xp-air");
            if (existing && !l.cable && existing->charging) poll::Claim(claimed, 0x1E7D, l.pid);
            else {
                if (existing) Drop(found, L"roccat:kone-xp-air");
                Put(found, claimed, 0x1E7D, l.pid, L"roccat:kone-xp-air", L"ROCCAT Kone XP Air", L"mouse", bat[7], bat[6] == 0 || l.cable, l.cable ? L"USB cable" : L"2.4 GHz receiver");
            }
        }
        poll::Close(h);
    }
}

void Roccat(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    KonePro(all, found, claimed, deadline);
    KoneXp(all, found, claimed, deadline);
    const uint16_t vid = 0x1E7D, pid = 0x3A3F;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    auto colls = Match(all, vid, pid, [](const HidInfo& c) { return c.usagePage == 0xFF00 && c.usage == 1 && c.inputLength >= 64 && c.outputLength >= 64; });
    if (colls.empty()) return;
    HANDLE h = INVALID_HANDLE_VALUE;
    if (!OpenCol(colls[0], h)) { Down(found, claimed, vid, pid, L"roccat:3A3F", L"ROCCAT Syn Max Air", L"headset", L"2.4 GHz receiver"); return; }
    uint8_t req[] = {0x00, 0x8A, 0x07, 0x06, 0x01};
    if (!Out(h, colls[0], req, 5)) { Down(found, claimed, vid, pid, L"roccat:3A3F", L"ROCCAT Syn Max Air", L"headset", L"2.4 GHz receiver"); poll::Close(h); return; }
    int64_t end = NowMs() + Budget(deadline, 1500);
    bool reported = false;
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        std::vector<uint8_t> r;
        if (left <= 0 || !poll::ReadBody(h, left, r) || r.empty()) break;
        if (r[0] != 0x8A) continue;
        if (r.size() < 10 || r[1] != 0x83 || r[2] != 0x06) break;
        int mv = r[6] | (r[7] << 8);
        bool charging = r.size() > 10 && r[10] == 0x01;
        if (charging && mv >= 4180) Put(found, claimed, vid, pid, L"roccat:3A3F", L"ROCCAT Syn Max Air", L"headset", 100, true, L"2.4 GHz receiver", true);
        else if (!charging) Put(found, claimed, vid, pid, L"roccat:3A3F", L"ROCCAT Syn Max Air", L"headset", RocPercent(mv), false, std::to_wstring(mv) + L" mV");
        else Dim(found, claimed, vid, pid, L"roccat:3A3F");
        reported = true;
        break;
    }
    if (!reported) Down(found, claimed, vid, pid, L"roccat:3A3F", L"ROCCAT Syn Max Air", L"headset", L"2.4 GHz receiver");
    poll::Close(h);
}

const uint8_t kNibble[] = {0x0, 0xA, 0x6, 0xF, 0x1, 0xC, 0x2, 0x9, 0xE, 0x3, 0x7, 0xD, 0x4, 0xB, 0x5, 0x8};
uint8_t DecN(uint8_t x) { uint8_t hi = 0; for (uint8_t i = 0; i < 16; i++) if (kNibble[i] == (x >> 4)) hi = i; return (uint8_t)((hi << 4) | ((x & 0x0F) ^ 0x08)); }
uint8_t EncN(uint8_t x) { return (uint8_t)((kNibble[x >> 4] << 4) | ((x & 0x0F) ^ 0x08)); }

void Beitong(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    std::vector<uint16_t> pids;
    for (auto& c : all) if (c.vid == 0x20BC) {
        bool seen = false;
        for (auto p : pids) if (p == c.pid) seen = true;
        if (!seen) pids.push_back(c.pid);
    }
    for (auto pid : pids) {
        const wchar_t* name = pid == 0x5128 ? L"BEITONG KP20" : pid == 0x515C ? L"BEITONG KP40D" : pid == 0x5130 ? L"BEITONG KP70" : nullptr;
        if (!name || !Live(deadline) || poll::Taken(claimed, 0x20BC, pid)) continue;
        bool plain = pid == 0x5130;
        for (auto& c : Match(all, 0x20BC, pid, [](const HidInfo& col) { return col.usagePage == 0x00FF && col.usage == 0x0003 && col.outputLength >= 3 && col.inputLength >= 5; })) {
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            uint8_t cmd = plain ? 0x15 : EncN(0x15);
            uint8_t req[] = {0x02, cmd};
            bool hit = false;
            std::vector<uint8_t> r;
            if (Out(h, c, req, 2)) {
                int64_t end = NowMs() + Budget(deadline, 800);
                while (!hit && NowMs() < end) {
                    if (!poll::ReadBody(h, Budget(deadline, 200), r) || r.size() < 5) continue;
                    uint8_t sub = plain ? r[1] : DecN(r[1]);
                    bool any = false;
                    if (plain) for (size_t i = 2; i < r.size(); i++) if (r[i]) any = true;
                    hit = r[0] == 0x02 && sub == 0x15 && (!plain || any);
                }
            }
            if (hit) {
                uint8_t level = plain ? r[2] : DecN(r[2]);
                if (level <= 100) {
                    uint8_t charge = plain ? r[4] : DecN(r[4]);
                    if (pid == 0x515C || plain) charge = (uint8_t)(charge & 0x0F);
                    Put(found, claimed, 0x20BC, pid, L"beitong:" + Hex4(pid), name, L"gamepad", level, charge == 1, L"2.4 GHz receiver");
                    poll::Close(h);
                    break;
                }
            }
            poll::Close(h);
        }
    }
}

void Sapjoy(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (uint16_t pid : {uint16_t(0x100E), uint16_t(0x103E), uint16_t(0x1050)}) {
        if (!Live(deadline) || poll::Taken(claimed, 0x3537, pid)) continue;
        bool next = false;
        for (auto& c : Match(all, 0x3537, pid, [](const HidInfo& col) { return col.usagePage == 0xFFA0 && col.outputLength == 32 && col.inputLength == 64 && col.featureLength == 0; })) {
            if (next) break;
            HANDLE h = INVALID_HANDLE_VALUE;
            if (!OpenCol(c, h)) continue;
            uint8_t req[32]{};
            req[0] = 0x07; req[1] = 0x03; req[2] = 0x0A; req[3] = 0x01;
            if (poll::Write(h, req, 32, 32)) {
                int64_t end = NowMs() + Budget(deadline, 900);
                while (NowMs() < end) {
                    int left = (int)(end - NowMs());
                    std::vector<uint8_t> r;
                    if (left <= 0 || !poll::ReadBody(h, left < 200 ? left : 200, r)) break;
                    if (r.size() < 15 || r[0] != 0x06 || r[2] != 0x0A || r[3] != 0x01 || r[1] < 14 || r[1] + 1 > (int)r.size()) continue;
                    bool blank0 = true, blankF = true;
                    for (int i = 0; i < 6; i++) { if (r[7 + i]) blank0 = false; if (r[7 + i] != 0xFF) blankF = false; }
                    std::wstring mac;
                    for (int i = 0; i < 6; i++) { wchar_t b[4]; swprintf(b, 4, L"%02X", r[7 + i]); mac += b; }
                    std::wstring key = (blank0 || blankF) ? L"gamesir:" + Hex4(pid) : L"gamesir:sapjoy:" + mac;
                    std::wstring name = c.product.empty() ? L"GameSir controller" : c.product;
                    bool charging = r[13] == 0xFF;
                    int percent = charging ? -1 : r[13] > 100 ? 100 : r[13];
                    if (HasKey(found, key)) poll::Claim(claimed, 0x3537, pid);
                    else if (percent >= 0) Put(found, claimed, 0x3537, pid, key, name, L"gamepad", percent, false, pid == 0x100E ? L"USB cable" : L"2.4 GHz receiver");
                    else { poll::Claim(claimed, 0x3537, pid); Dim(found, claimed, 0x3537, pid, key); }
                    next = true;
                    break;
                }
            }
            poll::Close(h);
        }
    }
}

void Steam(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    ClaimSet prior = claimed;
    for (auto& c : all) {
        if (!Live(deadline) || c.vid != 0x28DE || c.usagePage != 0xFF00 || c.inputLength < 15) continue;
        const wchar_t* via = c.pid == 0x1142 || c.pid == 0x1304 || c.pid == 0x1305 ? L"Wireless adapter" : c.pid == 0x1302 ? L"USB cable" : c.pid == 0x1303 ? L"Bluetooth" : nullptr;
        if (!via || prior.count(ClaimId(c.vid, c.pid))) continue;
        if (c.pid == 0x1304 && c.usage != 0x01) continue;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        bool legacy = c.pid == 0x1142, puck = c.pid == 0x1304, got = false;
        int percent = -1;
        bool charging = false;
        int64_t end = NowMs() + Budget(deadline, 5000);
        bool received = false;
        while (NowMs() < end) {
            int wait = puck && !received ? 250 : 100;
            int left = (int)(end - NowMs());
            std::vector<uint8_t> report;
            if (left <= 0) break;
            if (!poll::ReadBody(h, left < wait ? left : wait, report)) { if (puck && !received) break; continue; }
            received = true;
            if (report.size() < 15) continue;
            if (legacy) {
                if (report[0] != 0x01 || report[1] || report[2] != 0x04 || report[3] != 11 || report[14] > 100) continue;
                percent = report[14];
            } else {
                if (report[0] != 0x43 || report[2] > 100) continue;
                percent = report[2];
                charging = report[1] == 2;
            }
            got = true;
            break;
        }
        if (got) {
            uint32_t hash = 2166136261u;
            for (wchar_t ch : c.path) { hash ^= (uint32_t)ch; hash *= 16777619u; }
            std::wstring name = c.product;
            if (legacy || puck || c.pid == 0x1305 || name.empty()) name = L"Steam Controller";
            Put(found, claimed, c.vid, c.pid, L"steam:" + Hex4(c.pid) + L":" + std::to_wstring(hash), name, L"gamepad", percent, charging, via);
        }
        poll::Close(h);
    }
}

void PlayStationLink(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x054C, pid = 0x0ECC;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    for (auto& c : Match(all, vid, pid, [](const HidInfo& col) { return col.usagePage == 0xFF01 && col.usage == 0x0020 && col.featureLength >= 64; })) {
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        std::vector<uint8_t> link, name, status;
        if (!poll::GetFeature(h, 0x82, 64, link) || link.size() < 2) { poll::Close(h); continue; }
        if (!link[1] || !poll::GetFeature(h, 0xA0, 64, name) || !poll::GetFeature(h, 0xB0, 64, status) || status.size() <= 55 || status[0] != 0xB0) {
            Down(found, claimed, vid, pid, L"pslink:0ECC", L"PULSE Explore", L"headset", L"PlayStation Link adapter");
            poll::Close(h);
            return;
        }
        std::string ascii;
        for (size_t i = 1; i < name.size() && name[i] >= 0x20 && name[i] < 0x7F; i++) ascii.push_back((char)name[i]);
        if (ascii != "PULSE Explore") { poll::Close(h); return; }
        int left = ((status[55] & 0x0F) * 100 + 7) / 15;
        int right = ((status[55] >> 4) * 100 + 7) / 15;
        Put(found, claimed, vid, pid, L"pslink:0ECC", L"PULSE Explore", L"headset", (std::min)(left, right), false, L"L " + std::to_wstring(left) + L"%, R " + std::to_wstring(right) + L"%");
        poll::Close(h);
        return;
    }
}

void Ml903(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    const uint16_t vid = 0x369B, pid = 0x0024;
    if (!Live(deadline) || poll::Taken(claimed, vid, pid)) return;
    for (auto& c : Match(all, vid, pid, [](const HidInfo& col) { return col.usagePage == 0xFFA0 && col.usage == 2 && col.inputLength == 64 && col.outputLength == 64; })) {
        HANDLE h = INVALID_HANDLE_VALUE;
        if (!OpenCol(c, h)) continue;
        uint8_t request[64]{};
        request[0] = 0xA0; request[1] = 0x02;
        if (!poll::Write(h, request, 64, 64)) { poll::Close(h); continue; }
        std::vector<uint8_t> reply;
        if (!poll::ReadBody(h, Budget(deadline, 1000), reply) || reply.size() != 64 || reply[0] != 0xA1 || reply[1] != 0x02 || reply[20] != 0x02 || reply[21] != 0x25 || reply[22] > 100) {
            Dim(found, claimed, vid, pid, L"thunderobot:ml903:nearlink");
            poll::Claim(claimed, vid, pid);
            poll::Close(h);
            return;
        }
        Put(found, claimed, vid, pid, L"thunderobot:ml903:nearlink", L"Thunderobot ML903", L"mouse", reply[22], false, L"NearLink receiver");
        poll::Close(h);
        return;
    }
}

struct J {
    enum Kind { Nil, Str, Bool, Arr, Obj } kind = Nil;
    std::string s;
    bool b = false;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;
    const J* get(const char* k) const {
        if (kind != Obj) return nullptr;
        for (auto& p : o) if (p.first == k) return &p.second;
        return nullptr;
    }
};

void Utf8(std::string& o, uint32_t cp) {
    if (cp < 0x80) o.push_back((char)cp);
    else if (cp < 0x800) { o.push_back((char)(0xC0 | (cp >> 6))); o.push_back((char)(0x80 | (cp & 0x3F))); }
    else if (cp < 0x10000) { o.push_back((char)(0xE0 | (cp >> 12))); o.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); o.push_back((char)(0x80 | (cp & 0x3F))); }
    else { o.push_back((char)(0xF0 | (cp >> 18))); o.push_back((char)(0x80 | ((cp >> 12) & 0x3F))); o.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); o.push_back((char)(0x80 | (cp & 0x3F))); }
}

bool JString(const std::string& t, size_t& i, std::string& out) {
    out.clear();
    if (i >= t.size() || t[i] != '"') return false;
    ++i;
    while (i < t.size()) {
        unsigned char c = (unsigned char)t[i++];
        if (c == '"') return true;
        if (c != '\\') { out.push_back((char)c); continue; }
        if (i >= t.size()) return false;
        char e = t[i++];
        if (e == '"' || e == '\\' || e == '/') out.push_back(e);
        else if (e == 'b') out.push_back('\b');
        else if (e == 'f') out.push_back('\f');
        else if (e == 'n') out.push_back('\n');
        else if (e == 'r') out.push_back('\r');
        else if (e == 't') out.push_back('\t');
        else if (e == 'u') {
            if (i + 4 > t.size()) return false;
            uint32_t cp = 0;
            for (int k = 0; k < 4; k++) {
                char h = t[i++];
                cp <<= 4;
                if (h >= '0' && h <= '9') cp += h - '0';
                else if (h >= 'a' && h <= 'f') cp += h - 'a' + 10;
                else if (h >= 'A' && h <= 'F') cp += h - 'A' + 10;
                else return false;
            }
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= t.size() && t[i] == '\\' && t[i + 1] == 'u') {
                size_t save = i;
                i += 2;
                uint32_t lo = 0;
                bool ok = true;
                for (int k = 0; k < 4; k++) {
                    char h = t[i++];
                    lo <<= 4;
                    if (h >= '0' && h <= '9') lo += h - '0';
                    else if (h >= 'a' && h <= 'f') lo += h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') lo += h - 'A' + 10;
                    else ok = false;
                }
                if (ok && lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                else i = save;
            }
            Utf8(out, cp);
        } else return false;
    }
    return false;
}

void JSkip(const std::string& t, size_t& i) { while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == '\r' || t[i] == '\n')) i++; }

bool JValue(const std::string& t, size_t& i, J& o, int depth);

bool JValue(const std::string& t, size_t& i, J& o, int depth) {
    if (depth > 32) return false;
    JSkip(t, i);
    if (i >= t.size()) return false;
    if (t[i] == '"') { o.kind = J::Str; return JString(t, i, o.s); }
    if (t[i] == '{') {
        o.kind = J::Obj;
        ++i;
        JSkip(t, i);
        if (i < t.size() && t[i] == '}') { ++i; return true; }
        while (i < t.size()) {
            JSkip(t, i);
            std::string key;
            if (!JString(t, i, key)) return false;
            JSkip(t, i);
            if (i >= t.size() || t[i] != ':') return false;
            ++i;
            J child;
            if (!JValue(t, i, child, depth + 1)) return false;
            o.o.push_back({key, std::move(child)});
            JSkip(t, i);
            if (i < t.size() && t[i] == ',') { ++i; continue; }
            if (i < t.size() && t[i] == '}') { ++i; return true; }
            return false;
        }
        return false;
    }
    if (t[i] == '[') {
        o.kind = J::Arr;
        ++i;
        JSkip(t, i);
        if (i < t.size() && t[i] == ']') { ++i; return true; }
        while (i < t.size()) {
            J child;
            if (!JValue(t, i, child, depth + 1)) return false;
            o.a.push_back(std::move(child));
            JSkip(t, i);
            if (i < t.size() && t[i] == ',') { ++i; continue; }
            if (i < t.size() && t[i] == ']') { ++i; return true; }
            return false;
        }
        return false;
    }
    if (t.compare(i, 4, "true") == 0) { o.kind = J::Bool; o.b = true; i += 4; return true; }
    if (t.compare(i, 5, "false") == 0) { o.kind = J::Bool; o.b = false; i += 5; return true; }
    if (t.compare(i, 4, "null") == 0) { o.kind = J::Nil; i += 4; return true; }
    if (t[i] == '-' || (t[i] >= '0' && t[i] <= '9')) {
        while (i < t.size() && (t[i] == '-' || t[i] == '+' || t[i] == '.' || t[i] == 'e' || t[i] == 'E' || (t[i] >= '0' && t[i] <= '9'))) i++;
        o.kind = J::Nil;
        return true;
    }
    return false;
}

int PhoneTip(const std::wstring& tooltip, bool ja, bool& charging) {
    charging = false;
    std::wstring prefix = ja ? L"\u30D0\u30C3\u30C6\u30EA\u30FC \u6B8B\u91CF " : L"Battery ";
    if (tooltip.rfind(prefix, 0) != 0) return -1;
    size_t start = prefix.size(), end = start;
    while (end < tooltip.size() && tooltip[end] >= L'0' && tooltip[end] <= L'9' && end - start < 3) end++;
    if (end == start || end >= tooltip.size() || tooltip[end] != L'%') return -1;
    int level = 0;
    for (size_t i = start; i < end; i++) level = level * 10 + (tooltip[i] - L'0');
    if (level > 100) return -1;
    std::wstring rest = tooltip.substr(end + 1);
    if (!ja) {
        if (rest != L" remaining" && rest != L" remaining, charging") return -1;
        charging = rest == L" remaining, charging";
    } else if (!rest.empty()) return -1;
    return level;
}

void PhoneWalk(const J& el, bool ja, int& percent, bool& charging, bool& ambiguous) {
    if (el.kind == J::Arr) { for (auto& c : el.a) PhoneWalk(c, ja, percent, charging, ambiguous); return; }
    if (el.kind != J::Obj) return;
    if (auto* type = el.get("type")) {
        if (type->kind == J::Str) {
            auto& t = type->s;
            if (t != "AdaptiveCard" && t != "Container" && t != "ColumnSet" && t != "Column" && t != "TextBlock" && t != "Image") return;
        }
    }
    if (auto* tip = el.get("tooltip")) {
        if (tip->kind == J::Str) {
            std::wstring tooltip = Widen(tip->s);
            bool tipJa = tooltip.rfind(L"\u30D0\u30C3\u30C6\u30EA\u30FC \u6B8B\u91CF ", 0) == 0;
            bool ch = false;
            int n = tipJa == ja ? PhoneTip(tooltip, ja, ch) : -1;
            const J* tx = el.get("text");
            bool labelOk = !tx || tx->kind != J::Str;
            if (!labelOk) labelOk = Widen(tx->s) == std::to_wstring(n) + L"%";
            if (n >= 0 && labelOk) {
                if (percent >= 0 && (percent != n || charging != ch)) ambiguous = true;
                percent = n;
                charging = ch;
            }
        }
    }
    for (const char* field : {"body", "items", "columns"})
        if (auto* child = el.get(field)) PhoneWalk(*child, ja, percent, charging, ambiguous);
}

bool PhoneParse(const std::string& json, std::wstring& name, int& percent, bool& charging) {
    name.clear();
    percent = -1;
    charging = false;
    J root;
    size_t i = 0;
    if (json.size() >= 3 && (unsigned char)json[0] == 0xEF) i = 3;
    if (!JValue(json, i, root, 0) || root.kind != J::Obj) return false;
    auto* speak = root.get("speak");
    if (!speak || speak->kind != J::Str) return false;
    std::wstring text = Widen(speak->s);
    const wchar_t* suffixes[] = {L" - Connected to your PC", L" - PC \u306B\u63A5\u7D9A\u3057\u307E\u3057\u305F"};
    bool matched = false;
    for (auto suffix : suffixes) {
        size_t n = wcslen(suffix);
        if (text.size() > n && text.compare(text.size() - n, n, suffix) == 0) { name = text.substr(0, text.size() - n); matched = !name.empty(); break; }
    }
    if (!matched) return false;
    bool ja = false;
    {
        const wchar_t* jp = L" - PC \u306B\u63A5\u7D9A\u3057\u307E\u3057\u305F";
        size_t n = wcslen(jp);
        ja = text.size() >= n && text.compare(text.size() - n, n, jp) == 0;
    }
    bool ambiguous = false;
    PhoneWalk(root, ja, percent, charging, ambiguous);
    return !ambiguous && percent >= 0;
}

void PhoneLink(std::vector<Device>& found) {
    wchar_t local[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    std::wstring path = std::wstring(local) + L"\\Packages\\Microsoft.YourPhone_8wekyb3d8bbwe\\LocalState\\StartMenu\\StartMenuCompanion.json";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) return;
    uint64_t size = ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    if (!size || size >= 4 * 1024 * 1024) return;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    std::string json(size, '\0');
    DWORD read = 0;
    BOOL ok = ReadFile(h, json.data(), (DWORD)size, &read, nullptr);
    CloseHandle(h);
    if (!ok || read != size) return;
    std::wstring name;
    int percent = -1;
    bool charging = false;
    if (!PhoneParse(json, name, percent, charging)) return;
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER a, b;
    a.LowPart = now.dwLowDateTime; a.HighPart = now.dwHighDateTime;
    b.LowPart = info.ftLastWriteTime.dwLowDateTime; b.HighPart = info.ftLastWriteTime.dwHighDateTime;
    bool stale = a.QuadPart > b.QuadPart && a.QuadPart - b.QuadPart > 3LL * 3600 * 10000000;
    if (HasKey(found, L"phonelink")) return;
    Device d;
    d.key = L"phonelink";
    d.name = name;
    d.kind = L"bluetooth";
    d.percent = percent;
    d.charging = charging;
    d.live = !stale;
    d.via = L"Phone Link";
    found.push_back(d);
}

// ---- BLE: Marshall, GameSir Cyclone, Armor X, JBL Flip 7 ----

template <class T>
T BleVt(void* obj, int index) { return reinterpret_cast<T>((*reinterpret_cast<void***>(obj))[index]); }
void BleRelease(void* obj) { if (obj) BleVt<ULONG(STDMETHODCALLTYPE*)(void*)>(obj, 2)(obj); }

struct BleRt {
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
    BleRt() {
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
BleRt& Ble() { static BleRt rt; return rt; }

std::wstring BleHstr(HSTRING h) {
    if (!h || !Ble().raw) return L"";
    uint32_t n = 0;
    const wchar_t* p = Ble().raw(h, &n);
    return p ? std::wstring(p, n) : L"";
}

const GUID kBufAccess{0x905a0fef, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
const GUID kRecvHandler{0x90eb4eca, 0xd465, 0x5ea0, {0xa6, 0x1c, 0x03, 0x3c, 0x8c, 0x5e, 0xce, 0xf2}};
const GUID kArgs2{0x12d9c87b, 0x0399, 0x5f0e, {0xa3, 0x48, 0x53, 0xb0, 0x2b, 0x6b, 0x16, 0x2e}};
const GUID kLeDev{0x781aee18, 0x7733, 0x4ce4, {0xad, 0xd0, 0x91, 0xf4, 0x1c, 0x67, 0xb5, 0x92}};
const GUID kAgile{0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};

std::vector<uint8_t> BleBuf(void* buffer) {
    std::vector<uint8_t> out;
    if (!buffer) return out;
    uint32_t len = 0;
    if (FAILED(BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, uint32_t*)>(buffer, 7)(buffer, &len)) || !len || len > 4096) return out;
    void* access = nullptr;
    if (FAILED(BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, const GUID&, void**)>(buffer, 0)(buffer, kBufAccess, &access)) || !access) return out;
    uint8_t* raw = nullptr;
    if (SUCCEEDED(BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, uint8_t**)>(access, 3)(access, &raw)) && raw) out.assign(raw, raw + len);
    BleRelease(access);
    return out;
}

struct BleHandler {
    void* lpVtbl;
    volatile long refs;
    void (*cb)(void* args, void* ctx);
    void* ctx;
};
HRESULT STDMETHODCALLTYPE BleQi(BleHandler* self, const GUID& iid, void** out) {
    if (!out) return E_POINTER;
    if (iid == IID_IUnknown || iid == kRecvHandler || iid == kAgile) { *out = self; InterlockedIncrement(&self->refs); return S_OK; }
    *out = nullptr;
    return E_NOINTERFACE;
}
ULONG STDMETHODCALLTYPE BleAdd(BleHandler* self) { return InterlockedIncrement(&self->refs); }
ULONG STDMETHODCALLTYPE BleRel(BleHandler* self) { ULONG n = InterlockedDecrement(&self->refs); if (!n) delete self; return n; }
HRESULT STDMETHODCALLTYPE BleInvoke(BleHandler* self, void*, void* args) { if (self->cb) self->cb(args, self->ctx); return S_OK; }
using BleFn = void*;
BleFn kBleVt[] = {(BleFn)BleQi, (BleFn)BleAdd, (BleFn)BleRel, (BleFn)BleInvoke};
BleHandler* MakeBle(void (*cb)(void*, void*), void* ctx) {
    auto* h = new BleHandler();
    h->lpVtbl = kBleVt;
    h->refs = 1;
    h->cb = cb;
    h->ctx = ctx;
    return h;
}

struct BleWatch {
    IInspectable* obj = nullptr;
    int64_t token = 0;
    BleHandler* handler = nullptr;
    ~BleWatch() { Stop(); Off(); BleRelease(obj); BleRelease(handler); }
    bool Open(int mode) {
        if (!Ble().ready) return false;
        HSTRING name = Ble().Str(L"Windows.Devices.Bluetooth.Advertisement.BluetoothLEAdvertisementWatcher");
        HRESULT hr = Ble().activate(name, &obj);
        Ble().del(name);
        if (FAILED(hr) || !obj) return false;
        BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, int)>(obj, 12)(obj, mode);
        return true;
    }
    void Mode(int mode) { if (obj) BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, int)>(obj, 12)(obj, mode); }
    void Start() { if (obj) BleVt<HRESULT(STDMETHODCALLTYPE*)(void*)>(obj, 17)(obj); }
    void Stop() { if (obj && Status() == 1) BleVt<HRESULT(STDMETHODCALLTYPE*)(void*)>(obj, 18)(obj); }
    int Status() { int s = 0; if (obj) BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, int*)>(obj, 10)(obj, &s); return s; }
    void On(void (*cb)(void*, void*), void* ctx) {
        handler = MakeBle(cb, ctx);
        if (obj) BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, void*, int64_t*)>(obj, 19)(obj, handler, &token);
    }
    void Off() { if (obj && token) BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, int64_t)>(obj, 20)(obj, token); token = 0; }
};

struct BleAd {
    uint64_t address = 0;
    int16_t rssi = -127;
    int addrType = -1;
    std::wstring local;
    struct Sec { uint16_t company = 0; uint8_t type = 0; std::vector<uint8_t> data; bool man = false; };
    std::vector<Sec> sections;
};

void BleEach(void* vec, const std::function<void(void*)>& each) {
    if (!vec) return;
    uint32_t n = 0;
    if (FAILED(BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, uint32_t*)>(vec, 7)(vec, &n))) { BleRelease(vec); return; }
    for (uint32_t i = 0; i < n && i < 64; i++) {
        void* item = nullptr;
        if (SUCCEEDED(BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, uint32_t, void**)>(vec, 6)(vec, i, &item)) && item) each(item);
        BleRelease(item);
    }
    BleRelease(vec);
}

BleAd BleDecode(void* args) {
    BleAd ad;
    if (!args) return ad;
    BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, int16_t*)>(args, 6)(args, &ad.rssi);
    BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, uint64_t*)>(args, 7)(args, &ad.address);
    void* args2 = nullptr;
    if (SUCCEEDED(BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, const GUID&, void**)>(args, 0)(args, kArgs2, &args2)) && args2) {
        int type = 2;
        BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, int*)>(args2, 6)(args2, &type);
        ad.addrType = type == 0 ? 0 : type == 1 ? 1 : -1;
        BleRelease(args2);
    }
    void* advert = nullptr;
    if (FAILED(BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, void**)>(args, 10)(args, &advert)) || !advert) return ad;
    HSTRING name = nullptr;
    if (SUCCEEDED(BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, HSTRING*)>(advert, 8)(advert, &name))) { ad.local = BleHstr(name); if (name) Ble().del(name); }
    void* mans = nullptr;
    if (SUCCEEDED(BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, void**)>(advert, 11)(advert, &mans))) {
        BleEach(mans, [&](void* item) {
            BleAd::Sec s;
            s.man = true;
            BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, uint16_t*)>(item, 6)(item, &s.company);
            void* buf = nullptr;
            if (SUCCEEDED(BleVt<HRESULT(STDMETHODCALLTYPE*)(void*, void**)>(item, 8)(item, &buf))) s.data = BleBuf(buf);
            BleRelease(buf);
            ad.sections.push_back(std::move(s));
        });
    }
    BleRelease(advert);
    return ad;
}

void NapPump(int ms) {
    int64_t end = NowMs() + ms;
    while (NowMs() < end) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        int left = (int)(end - NowMs());
        if (left <= 0) break;
        Sleep(left < 15 ? left : 15);
    }
}

std::mutex gBleMu;
BleWatch* gBleWatch = nullptr;
std::atomic<uint64_t> gArmorAddr{0};

void OnArmorAd(void* args, void*) {
    auto ad = BleDecode(args);
    if (ad.address && HasI(ad.local, L"ARMOR-X")) gArmorAddr.store(ad.address);
}

void EnsureBle(bool active) {
    std::lock_guard<std::mutex> lock(gBleMu);
    if (!gBleWatch) {
        gBleWatch = new BleWatch();
        if (!gBleWatch->Open(active ? 1 : 0)) return;
        gBleWatch->On(OnArmorAd, nullptr);
    } else if (active) gBleWatch->Mode(1);
    else if (gBleWatch->Status() != 1) gBleWatch->Mode(0);
    if (gBleWatch->Status() != 1) gBleWatch->Start();
}

struct GattApi {
    using ServicesFn = HRESULT(WINAPI*)(HANDLE, USHORT, PBTH_LE_GATT_SERVICE, USHORT*, ULONG);
    using CharsFn = HRESULT(WINAPI*)(HANDLE, PBTH_LE_GATT_SERVICE, USHORT, PBTH_LE_GATT_CHARACTERISTIC, USHORT*, ULONG);
    using DescsFn = HRESULT(WINAPI*)(HANDLE, PBTH_LE_GATT_CHARACTERISTIC, USHORT, PBTH_LE_GATT_DESCRIPTOR, USHORT*, ULONG);
    using GetValFn = HRESULT(WINAPI*)(HANDLE, PBTH_LE_GATT_CHARACTERISTIC, ULONG, PBTH_LE_GATT_CHARACTERISTIC_VALUE, USHORT*, ULONG);
    using SetValFn = HRESULT(WINAPI*)(HANDLE, PBTH_LE_GATT_CHARACTERISTIC, PBTH_LE_GATT_CHARACTERISTIC_VALUE, BTH_LE_GATT_RELIABLE_WRITE_CONTEXT, ULONG);
    using SetDescFn = HRESULT(WINAPI*)(HANDLE, PBTH_LE_GATT_DESCRIPTOR, PBTH_LE_GATT_DESCRIPTOR_VALUE, ULONG);
    using RegFn = HRESULT(WINAPI*)(HANDLE, BTH_LE_GATT_EVENT_TYPE, PVOID, PFNBLUETOOTH_GATT_EVENT_CALLBACK, PVOID, BLUETOOTH_GATT_EVENT_HANDLE*, ULONG);
    using UnregFn = HRESULT(WINAPI*)(BLUETOOTH_GATT_EVENT_HANDLE, ULONG);
    ServicesFn services = nullptr;
    CharsFn chars = nullptr;
    DescsFn descs = nullptr;
    GetValFn getv = nullptr;
    SetValFn setv = nullptr;
    SetDescFn setd = nullptr;
    RegFn reg = nullptr;
    UnregFn unreg = nullptr;
    bool ready = false;
    GattApi() {
        HMODULE lib = LoadLibraryW(L"BluetoothApis.dll");
        if (!lib) return;
        services = (ServicesFn)GetProcAddress(lib, "BluetoothGATTGetServices");
        chars = (CharsFn)GetProcAddress(lib, "BluetoothGATTGetCharacteristics");
        descs = (DescsFn)GetProcAddress(lib, "BluetoothGATTGetDescriptors");
        getv = (GetValFn)GetProcAddress(lib, "BluetoothGATTGetCharacteristicValue");
        setv = (SetValFn)GetProcAddress(lib, "BluetoothGATTSetCharacteristicValue");
        setd = (SetDescFn)GetProcAddress(lib, "BluetoothGATTSetDescriptorValue");
        reg = (RegFn)GetProcAddress(lib, "BluetoothGATTRegisterEvent");
        unreg = (UnregFn)GetProcAddress(lib, "BluetoothGATTUnregisterEvent");
        ready = services && chars && descs && getv && setv && setd && reg && unreg;
    }
};
GattApi& Gatt() { static GattApi g; return g; }

HANDLE OpenLe(uint64_t addr) {
    wchar_t hex[16];
    swprintf(hex, 16, L"%012llX", (unsigned long long)addr);
    GUID cls = kLeDev;
    HDEVINFO list = SetupDiGetClassDevsW(&cls, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (list == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
    SP_DEVICE_INTERFACE_DATA ifd{};
    ifd.cbSize = sizeof(ifd);
    HANDLE found = INVALID_HANDLE_VALUE;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(list, nullptr, &cls, i, &ifd); ++i) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(list, &ifd, nullptr, 0, &need, nullptr);
        if (need < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        std::vector<uint8_t> buf(need);
        auto* detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)buf.data();
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(list, &ifd, detail, need, nullptr, nullptr)) continue;
        if (!HasI(detail->DevicePath, hex)) continue;
        found = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (found != INVALID_HANDLE_VALUE) break;
    }
    SetupDiDestroyDeviceInfoList(list);
    return found;
}

HANDLE OpenLeRetry(uint64_t addr) {
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 10 && h == INVALID_HANDLE_VALUE; i++) {
        if (i) Nap(500);
        h = OpenLe(addr);
    }
    return h;
}

BTH_LE_UUID UuidShort(uint16_t v) { BTH_LE_UUID id{}; id.IsShortUuid = TRUE; id.Value.ShortUuid = v; return id; }
BTH_LE_UUID UuidLong(const GUID& g) { BTH_LE_UUID id{}; id.IsShortUuid = FALSE; id.Value.LongUuid = g; return id; }

bool UuidEq(BTH_LE_UUID a, BTH_LE_UUID b) {
    const GUID base{0x00000000, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};
    auto widen = [&](BTH_LE_UUID u) {
        if (!u.IsShortUuid) return u.Value.LongUuid;
        GUID g = base;
        g.Data1 = u.Value.ShortUuid;
        return g;
    };
    GUID ga = widen(a), gb = widen(b);
    return memcmp(&ga, &gb, sizeof(GUID)) == 0;
}

bool FindChar(HANDLE h, const BTH_LE_UUID& svc, const BTH_LE_UUID& ch, BTH_LE_GATT_CHARACTERISTIC& out) {
    auto& g = Gatt();
    USHORT count = 0;
    g.services(h, 0, nullptr, &count, BLUETOOTH_GATT_FLAG_NONE);
    if (!count || count > 64) return false;
    std::vector<BTH_LE_GATT_SERVICE> services(count);
    USHORT got = 0;
    if (FAILED(g.services(h, count, services.data(), &got, BLUETOOTH_GATT_FLAG_NONE)) || !got) return false;
    for (USHORT i = 0; i < got; i++) {
        if (!UuidEq(services[i].ServiceUuid, svc)) continue;
        USHORT nc = 0;
        g.chars(h, &services[i], 0, nullptr, &nc, BLUETOOTH_GATT_FLAG_NONE);
        if (!nc || nc > 64) continue;
        std::vector<BTH_LE_GATT_CHARACTERISTIC> chars(nc);
        USHORT ng = 0;
        if (FAILED(g.chars(h, &services[i], nc, chars.data(), &ng, BLUETOOTH_GATT_FLAG_NONE))) continue;
        for (USHORT k = 0; k < ng; k++) if (UuidEq(chars[k].CharacteristicUuid, ch)) { out = chars[k]; return true; }
    }
    return false;
}

int LeRead(HANDLE h, BTH_LE_GATT_CHARACTERISTIC& ch) {
    USHORT need = 0;
    Gatt().getv(h, &ch, 0, nullptr, &need, BLUETOOTH_GATT_FLAG_FORCE_READ_FROM_DEVICE);
    if (need < sizeof(ULONG) + 1 || need > 512) return -1;
    std::vector<uint8_t> buf(need);
    auto* val = (PBTH_LE_GATT_CHARACTERISTIC_VALUE)buf.data();
    USHORT size = 0;
    if (FAILED(Gatt().getv(h, &ch, need, val, &size, BLUETOOTH_GATT_FLAG_FORCE_READ_FROM_DEVICE))) return -1;
    if (val->DataSize < 1 || val->Data[0] > 100) return -1;
    return val->Data[0];
}

int LeLevel(uint64_t addr, bool settle) {
    if (!Gatt().ready || !addr) return -1;
    HANDLE h = OpenLeRetry(addr);
    if (h == INVALID_HANDLE_VALUE) return -1;
    BTH_LE_GATT_CHARACTERISTIC ch{};
    int level = -1;
    if (FindChar(h, UuidShort(0x180F), UuidShort(0x2A19), ch)) {
        level = LeRead(h, ch);
        if (settle && level >= 0) { Nap(2500); level = LeRead(h, ch); }
    }
    CloseHandle(h);
    return level;
}

bool LeWrite(HANDLE h, BTH_LE_GATT_CHARACTERISTIC& ch, const uint8_t* data, int n, bool without) {
    std::vector<uint8_t> buf(sizeof(ULONG) + n);
    auto* val = (PBTH_LE_GATT_CHARACTERISTIC_VALUE)buf.data();
    val->DataSize = n;
    memcpy(val->Data, data, n);
    return SUCCEEDED(Gatt().setv(h, &ch, val, 0, without ? BLUETOOTH_GATT_FLAG_WRITE_WITHOUT_RESPONSE : BLUETOOTH_GATT_FLAG_NONE));
}

bool LeSubscribe(HANDLE h, BTH_LE_GATT_CHARACTERISTIC& ch, bool on) {
    USHORT count = 0;
    Gatt().descs(h, &ch, 0, nullptr, &count, BLUETOOTH_GATT_FLAG_NONE);
    if (!count || count > 16) return false;
    std::vector<BTH_LE_GATT_DESCRIPTOR> descs(count);
    USHORT got = 0;
    if (FAILED(Gatt().descs(h, &ch, count, descs.data(), &got, BLUETOOTH_GATT_FLAG_NONE))) return false;
    for (USHORT i = 0; i < got; i++) {
        if (descs[i].DescriptorType != ClientCharacteristicConfiguration) continue;
        alignas(8) uint8_t raw[sizeof(BTH_LE_GATT_DESCRIPTOR_VALUE) + 8]{};
        auto* dv = (PBTH_LE_GATT_DESCRIPTOR_VALUE)raw;
        dv->DescriptorType = ClientCharacteristicConfiguration;
        dv->ClientCharacteristicConfiguration.IsSubscribeToNotification = on ? TRUE : FALSE;
        dv->DataSize = 0;
        return SUCCEEDED(Gatt().setd(h, &descs[i], dv, BLUETOOTH_GATT_FLAG_NONE));
    }
    return false;
}

struct GattNote {
    std::mutex mu;
    std::vector<uint8_t> bytes;
    bool got = false;
    std::function<void(const std::vector<uint8_t>&)> feed;
};

void CALLBACK OnGatt(BTH_LE_GATT_EVENT_TYPE, PVOID param, PVOID ctx) {
    auto* ev = (BLUETOOTH_GATT_VALUE_CHANGED_EVENT*)param;
    auto* note = (GattNote*)ctx;
    if (!ev || !ev->CharacteristicValue || !ev->CharacteristicValue->DataSize || !note) return;
    std::vector<uint8_t> bytes(ev->CharacteristicValue->Data, ev->CharacteristicValue->Data + ev->CharacteristicValue->DataSize);
    std::lock_guard<std::mutex> lock(note->mu);
    note->bytes = bytes;
    note->got = true;
    if (note->feed) note->feed(bytes);
}

bool LeNotify(HANDLE h, BTH_LE_GATT_CHARACTERISTIC& ch, GattNote& note, BLUETOOTH_GATT_EVENT_HANDLE& ev) {
    if (!ch.IsNotifiable || !LeSubscribe(h, ch, true)) return false;
    struct Reg { USHORT n; BTH_LE_GATT_CHARACTERISTIC ch; } reg{1, ch};
    if (FAILED(Gatt().reg(h, CharacteristicValueChangedEvent, &reg, OnGatt, &note, &ev, BLUETOOTH_GATT_FLAG_NONE))) {
        LeSubscribe(h, ch, false);
        return false;
    }
    return true;
}

struct BleSlot { int64_t attempt = 0, ok = 0; int percent = -1; bool charging = false, running = false; };
std::mutex gMarshallMu;
std::map<uint64_t, BleSlot> gMarshall;

bool MarshallStream(uint64_t addr, uint64_t& le) {
    le = 0;
    Rf rf;
    if (!RfConnect(addr, kFastPair, 3000, rf)) return false;
    try {
        std::vector<uint8_t> buf;
        uint8_t chunk[512];
        bool model = false;
        uint32_t modelId = 0;
        int64_t end = NowMs() + 2000;
        while (!(model && le) && buf.size() < 4096 && NowMs() < end) {
            int left = (int)(end - NowMs());
            if (left <= 0 || !RfPoll(rf, left, false)) break;
            int n = RfRecv(rf, chunk, 512);
            if (n <= 0) break;
            buf.insert(buf.end(), chunk, chunk + n);
            int pos = 0;
            while ((int)buf.size() - pos >= 4) {
                int len = (buf[pos + 2] << 8) | buf[pos + 3];
                if ((int)buf.size() - pos - 4 < len) break;
                if (buf[pos] == 0x03 && buf[pos + 1] == 0x01 && len == 3) { modelId = (uint32_t)((buf[pos + 4] << 16) | (buf[pos + 5] << 8) | buf[pos + 6]); model = true; }
                else if (buf[pos] == 0x03 && buf[pos + 1] == 0x02 && len == 6) {
                    uint64_t a = 0;
                    for (int i = 0; i < 6; i++) a = (a << 8) | buf[pos + 4 + i];
                    if (a) le = a;
                }
                pos += 4 + len;
            }
            if (pos > 0) buf.erase(buf.begin(), buf.begin() + pos);
        }
        return model && modelId == 0x15AE46 && le;
    } catch (const std::exception& ex) { LogLine(std::string("marshall: ") + ex.what()); return false; }
    catch (...) { LogLine("marshall: error"); return false; }
}

void MarshallQuery(std::vector<BtNode> due) {
    EnsureBle(false);
    for (auto& sp : due) {
        int level = -1;
        try {
            uint64_t le = 0;
            if (MarshallStream(sp.addr, le) && le) level = LeLevel(le, true);
        } catch (const std::exception& ex) { LogLine(std::string("marshall: ") + ex.what()); }
        catch (...) { LogLine("marshall: error"); }
        if (level < 0) continue;
        std::lock_guard<std::mutex> lock(gMarshallMu);
        auto& slot = gMarshall[sp.addr];
        slot.percent = level;
        slot.ok = NowMs();
    }
}

std::vector<BtNode> MarshallSpeakers() {
    std::vector<std::wstring> streams;
    std::wstring prefix = L"BTHENUM\\{DF21FE2C-2515-4FDB-8886-F12C4D67927C}";
    for (auto& id : BtIds()) if (StartsI(id, prefix.c_str())) streams.push_back(id);
    std::vector<BtNode> list;
    for (auto& dev : ConnectedDevs([](const std::wstring& name) { return StartsI(name, L"emberton"); })) {
        std::wstring token = L"&" + dev.hex + L"_";
        for (auto& node : streams) if (HasI(node, token.c_str())) { list.push_back(dev); break; }
    }
    return list;
}

void Marshall(std::vector<Device>& found, int64_t deadline) {
    auto speakers = MarshallSpeakers();
    if (speakers.empty()) return;
    EnsureBle(false);
    std::shared_ptr<std::atomic<bool>> firstDone;
    bool waitFirst = false;
    {
        std::lock_guard<std::mutex> lock(gMarshallMu);
        bool idle = true;
        for (auto& s : gMarshall) if (s.second.running) idle = false;
        if (idle) {
            std::vector<BtNode> due;
            bool isFirst = false;
            int64_t now = NowMs();
            for (auto& sp : speakers) {
                auto& slot = gMarshall[sp.addr];
                int64_t wait = slot.ok && slot.ok >= slot.attempt ? 120000 : 60000;
                if (slot.attempt && now - slot.attempt < wait) continue;
                isFirst = isFirst || slot.attempt == 0;
                slot.attempt = now;
                slot.running = true;
                due.push_back(sp);
            }
            if (!due.empty()) {
                if (isFirst) { firstDone = std::make_shared<std::atomic<bool>>(false); waitFirst = true; }
                auto flag = firstDone;
                std::thread([due, flag] {
                    MarshallQuery(due);
                    std::lock_guard<std::mutex> lock(gMarshallMu);
                    for (auto& sp : due) {
                        auto it = gMarshall.find(sp.addr);
                        if (it != gMarshall.end()) it->second.running = false;
                    }
                    if (flag) flag->store(true);
                }).detach();
            }
        }
    }
    if (waitFirst && firstDone) {
        int64_t end = NowMs() + Budget(deadline, 4000);
        while (!firstDone->load() && NowMs() < end) NapPump(30);
    }
    int64_t stamp = NowMs();
    std::lock_guard<std::mutex> lock(gMarshallMu);
    for (auto& sp : speakers) {
        auto it = gMarshall.find(sp.addr);
        if (it == gMarshall.end() || !it->second.ok || stamp - it->second.ok >= 6 * 60000 || it->second.percent < 0) continue;
        std::wstring hex = sp.hex;
        for (auto& c : hex) c = towupper(c);
        Show(found, L"marshall:" + hex, sp.name, L"headset", it->second.percent, false, L"Bluetooth");
    }
}

struct GamePad { std::wstring addr; uint64_t address = 0; };
std::mutex gGameSirMu;
BleSlot gGameSir;
std::wstring gGameSirAddr;
int gGameSirKept = -1;

std::wstring ParentName(DEVINST child) {
    DEVINST parent = 0;
    if (CM_Get_Parent(&parent, child, 0) != CR_SUCCESS) return L"";
    wchar_t id[512];
    if (CM_Get_Device_IDW(parent, id, 512, 0) != CR_SUCCESS) return L"";
    DEVINST node = 0;
    if (Locate(id, node) != CR_SUCCESS) return L"";
    std::wstring name = PropText(node, kFriendly);
    return name.empty() ? PropText(node, kDesc) : name;
}

std::vector<GamePad> GameSirPads() {
    std::vector<GamePad> pads;
    GUID svc = UuidLong(GUID{0x00008650, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}}).Value.LongUuid;
    HDEVINFO list = SetupDiGetClassDevsW(&svc, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (list == INVALID_HANDLE_VALUE) return pads;
    SP_DEVICE_INTERFACE_DATA ifd{};
    ifd.cbSize = sizeof(ifd);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(list, nullptr, &svc, i, &ifd); ++i) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(list, &ifd, nullptr, 0, &need, nullptr);
        if (need < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        std::vector<uint8_t> buf(need + sizeof(SP_DEVINFO_DATA));
        auto* detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)buf.data();
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA dd{};
        dd.cbSize = sizeof(dd);
        if (!SetupDiGetDeviceInterfaceDetailW(list, &ifd, detail, need, nullptr, &dd)) continue;
        if (!StartsI(ParentName(dd.DevInst), L"GameSir-Cyclone")) continue;
        wchar_t inst[512];
        if (!SetupDiGetDeviceInstanceIdW(list, &dd, inst, 512, nullptr)) continue;
        std::wstring s = inst;
        auto slash = s.find(L'\\');
        if (slash != std::wstring::npos) slash = s.find(L'\\', slash + 1);
        std::wstring mid = slash == std::wstring::npos ? s : s.substr(0, slash);
        auto us = mid.rfind(L'_');
        if (us == std::wstring::npos || mid.size() - us - 1 != 12) continue;
        std::wstring addr = mid.substr(us + 1);
        wchar_t* end = nullptr;
        uint64_t address = wcstoull(addr.c_str(), &end, 16);
        if (!end || *end || !address) continue;
        pads.push_back({addr, address});
    }
    SetupDiDestroyDeviceInfoList(list);
    return pads;
}

bool GameSirParse(std::vector<uint8_t> packet, int& percent, bool& charging) {
    percent = -1;
    charging = false;
    if (packet.size() == 20 && packet[0] == 0xC9) packet.erase(packet.begin());
    if (packet.size() != 19) return false;
    uint8_t v = packet[18];
    if (v == 0xFF) { charging = true; return true; }
    if (v > 100) return false;
    percent = v;
    return true;
}

bool GameSirOnce(uint64_t addr) {
    if (!Gatt().ready) return false;
    HANDLE h = OpenLe(addr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = false;
    BLUETOOTH_GATT_EVENT_HANDLE ev = nullptr;
    GattNote note;
    BTH_LE_GATT_CHARACTERISTIC ch{};
    bool sub = false;
    try {
        if (FindChar(h, UuidShort(0x8650), UuidShort(0x865F), ch) && ch.IsNotifiable && LeNotify(h, ch, note, ev)) {
        sub = true;
        uint8_t cmd[] = {0x01, 0x01};
        if (LeWrite(h, ch, cmd, 2, ch.IsWritableWithoutResponse)) {
        int64_t end = NowMs() + 3000;
        std::vector<uint8_t> packet;
        bool got = false;
        while (NowMs() < end) {
            { std::lock_guard<std::mutex> lock(note.mu); if (note.got) { packet = note.bytes; got = true; } }
            int percent = -1; bool charging = false;
            if (got && GameSirParse(packet, percent, charging)) {
                std::lock_guard<std::mutex> lock(gGameSirMu);
                if (percent >= 0) gGameSirKept = percent;
                else if (charging && gGameSirKept >= 0) percent = gGameSirKept;
                if (percent >= 0) { gGameSir.percent = percent; gGameSir.charging = charging; }
                else if (charging) gGameSir.charging = true;
                ok = percent >= 0 || charging;
                break;
            }
            Nap(30);
        }
        }
        }
    } catch (const std::exception& ex) { LogLine(std::string("gamesir-ble: ") + ex.what()); }
    catch (...) { LogLine("gamesir-ble: error"); }
    if (sub) LeSubscribe(h, ch, false);
    if (ev && Gatt().unreg) Gatt().unreg(ev, 0);
    CloseHandle(h);
    return ok;
}

void GameSirRound(uint64_t addr) {
    if (!GameSirOnce(addr)) { Nap(1500); if (!GameSirOnce(addr)) return; }
    std::lock_guard<std::mutex> lock(gGameSirMu);
    gGameSir.ok = NowMs();
}

void GameSirBle(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    auto pads = GameSirPads();
    if (pads.empty()) return;
    auto pad = pads[0];
    bool dongle = false;
    for (auto& c : all) if (c.vid == 0x3537 && c.pid == 0x1015) dongle = true;
    std::shared_ptr<std::atomic<bool>> firstDone;
    bool waitFirst = false;
    {
        std::lock_guard<std::mutex> lock(gGameSirMu);
        if (!HasI(pad.addr, gGameSirAddr.c_str()) && pad.addr != gGameSirAddr) {
            gGameSirAddr = pad.addr;
            gGameSir.ok = gGameSir.attempt = 0;
            gGameSir.percent = -1;
            gGameSirKept = -1;
        }
        int64_t now = NowMs();
        int64_t wait = gGameSir.ok && gGameSir.ok >= gGameSir.attempt ? 120000 : 60000;
        if (!gGameSir.running && (!gGameSir.attempt || now - gGameSir.attempt >= wait)) {
            bool isFirst = gGameSir.attempt == 0;
            gGameSir.attempt = now;
            gGameSir.running = true;
            if (isFirst) { firstDone = std::make_shared<std::atomic<bool>>(false); waitFirst = true; }
            auto flag = firstDone;
            uint64_t addr = pad.address;
            std::thread([addr, flag] {
                try { GameSirRound(addr); }
                catch (const std::exception& ex) { LogLine(std::string("gamesir-ble: ") + ex.what()); }
                catch (...) { LogLine("gamesir-ble: error"); }
                std::lock_guard<std::mutex> lock(gGameSirMu);
                gGameSir.running = false;
                if (flag) flag->store(true);
            }).detach();
        }
    }
    if (waitFirst && firstDone) {
        int64_t end = NowMs() + Budget(deadline, 4000);
        while (!firstDone->load() && NowMs() < end) NapPump(30);
    }
    if (dongle) poll::Claim(claimed, 0x3537, 0x1015);
    std::lock_guard<std::mutex> lock(gGameSirMu);
    if (!gGameSir.ok || NowMs() - gGameSir.ok >= 6 * 60000 || gGameSir.percent < 0) return;
    Put(found, claimed, 0, 0, L"gamesir-ble:" + pad.addr, L"GameSir Cyclone Pro", L"gamepad", gGameSir.percent, gGameSir.charging, dongle ? L"2.4 GHz receiver" : L"Bluetooth LE");
}

struct ArmorTrend {
    std::deque<int> raw, smooth;
    int Add(int percent, bool& charging) {
        raw.push_back(percent);
        while (raw.size() > 5) raw.pop_front();
        auto v = std::vector<int>(raw.begin(), raw.end());
        std::sort(v.begin(), v.end());
        int n = (int)v.size();
        int level = n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2] + 1) / 2;
        smooth.push_back(level);
        while (smooth.size() > 4) smooth.pop_front();
        charging = level < 99 && smooth.size() == 4 && smooth.back() - smooth.front() >= 2;
        return level;
    }
};
std::mutex gArmorMu;
ArmorTrend gArmorSmooth;
BleSlot gArmor;

void ArmorX(std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    (void)deadline;
    if (!UsbHas(L"VID_045E&PID_0B12")) return;
    EnsureBle(true);
    uint64_t addr = gArmorAddr.load();
    if (!addr) return;
    poll::Claim(claimed, 0x045E, 0x0B12);
    std::lock_guard<std::mutex> lock(gArmorMu);
    int64_t now = NowMs();
    if (!gArmor.running && (!gArmor.attempt || now - gArmor.attempt >= 60000)) {
        gArmor.attempt = now;
        gArmor.running = true;
        std::thread([addr] {
            try {
                int raw = LeLevel(addr, false);
                if (raw < 0) raw = LeLevel(addr, false);
                if (raw < 0) {
                    std::lock_guard<std::mutex> lock(gArmorMu);
                    gArmor.running = false;
                    return;
                }
                std::lock_guard<std::mutex> lock(gArmorMu);
                bool charging = false;
                gArmor.percent = gArmorSmooth.Add(raw, charging);
                gArmor.charging = charging;
                gArmor.ok = NowMs();
                gArmor.running = false;
            } catch (const std::exception& ex) { LogLine(std::string("armorx: ") + ex.what()); std::lock_guard<std::mutex> lock(gArmorMu); gArmor.running = false; }
            catch (...) { LogLine("armorx: error"); std::lock_guard<std::mutex> lock(gArmorMu); gArmor.running = false; }
        }).detach();
    }
    if (!gArmor.ok || NowMs() - gArmor.ok >= 10 * 60000 || gArmor.percent < 0) return;
    Put(found, claimed, 0, 0, L"armorx", L"Armor X Pro", L"gamepad", gArmor.percent, gArmor.charging, L"Bluetooth");
}

const GUID kJblSvc{0x65786365, 0x6c70, 0x6f69, {0x6e, 0x74, 0x2e, 0x63, 0x6f, 0x6d, 0x00, 0x00}};
const GUID kJblRx{0x65786365, 0x6c70, 0x6f69, {0x6e, 0x74, 0x2e, 0x63, 0x6f, 0x6d, 0x00, 0x01}};
const GUID kJblTx{0x65786365, 0x6c70, 0x6f69, {0x6e, 0x74, 0x2e, 0x63, 0x6f, 0x6d, 0x00, 0x02}};

struct JblInfo {
    int percent = -1;
    bool charging = false;
    uint16_t pid = 0;
    uint64_t address = 0;
    std::vector<uint8_t> pending;
    void Feed(const std::vector<uint8_t>& data) {
        if (data.empty() || data.size() > 4096) return;
        if (pending.size() + data.size() > 8192) pending.clear();
        pending.insert(pending.end(), data.begin(), data.end());
        for (;;) {
            int start = -1;
            for (int i = 0; i < (int)pending.size(); i++) if (pending[i] == 0xAA) { start = i; break; }
            if (start < 0) { pending.clear(); return; }
            if (start > 0) pending.erase(pending.begin(), pending.begin() + start);
            if (pending.size() < 3) return;
            uint8_t cmd = pending[1];
            bool longLen = cmd == 0x92 || (cmd >= 0x96 && cmd <= 0x99);
            int header = longLen ? 4 : 3;
            if ((int)pending.size() < header) return;
            int len = longLen ? (pending[2] << 8) + pending[3] : pending[2];
            if (len > 4096) { pending.erase(pending.begin()); continue; }
            if ((int)pending.size() < header + len) return;
            if (cmd == 0x12 && len >= 3 && pending[header] == 0) {
                uint8_t kind = pending[header + 1];
                if (kind == 0x44 && len == 3 && (pending[header + 2] & 0x7F) <= 100) { percent = pending[header + 2] & 0x7F; charging = (pending[header + 2] & 0x80) != 0; }
                else if (kind == 0x42 && len == 4) pid = (uint16_t)((pending[header + 2] << 8) | pending[header + 3]);
                else if (kind == 0x48 && len == 8) {
                    uint64_t a = 0;
                    for (int i = 2; i < 8; i++) a = (a << 8) | pending[header + i];
                    address = a;
                }
            }
            pending.erase(pending.begin(), pending.begin() + header + len);
        }
    }
};

struct JblCand { uint64_t addr = 0; int type = -1; int16_t rssi = -127; };
uint64_t Rev6(uint64_t n) { uint64_t o = 0; for (int i = 0; i < 6; i++) { o = (o << 8) | (n & 255); n >>= 8; } return o; }
bool JblAccept(const JblInfo& info, uint64_t cand, uint64_t classic) {
    return info.pid == 0x2107 && info.percent >= 0 && (cand == classic || info.address == classic || Rev6(info.address) == classic);
}

std::mutex gJblScanMu;
std::map<uint64_t, JblCand> gJblScan;

void OnJblAd(void* args, void*) {
    auto ad = BleDecode(args);
    for (auto& s : ad.sections) {
        if (!s.man || s.company != 0x0057 || s.data.size() < 2 || s.data[0] != 0x07 || s.data[1] != 0x21 || !ad.address) continue;
        std::lock_guard<std::mutex> lock(gJblScanMu);
        gJblScan[ad.address] = JblCand{ad.address, ad.addrType, ad.rssi};
    }
}

std::vector<JblCand> JblScan() {
    {
        std::lock_guard<std::mutex> lock(gJblScanMu);
        gJblScan.clear();
    }
    BleWatch watch;
    if (watch.Open(1)) {
        watch.On(OnJblAd, nullptr);
        watch.Start();
        NapPump(2500);
        watch.Stop();
    }
    std::vector<JblCand> list;
    { std::lock_guard<std::mutex> lock(gJblScanMu); for (auto& it : gJblScan) list.push_back(it.second); }
    std::sort(list.begin(), list.end(), [](const JblCand& a, const JblCand& b) { return a.rssi > b.rssi; });
    return list;
}

struct JblHit { bool ok = false; Device device; };

JblHit JblQuery(const JblCand& cand, uint64_t classic, const std::wstring& name, const std::wstring& key, int64_t deadline) {
    JblHit hit;
    if (!Gatt().ready || NowMs() >= deadline) return hit;
    HANDLE h = OpenLe(cand.addr);
    if (h == INVALID_HANDLE_VALUE || NowMs() >= deadline) { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); return hit; }
    BTH_LE_GATT_CHARACTERISTIC rx{}, tx{};
    BLUETOOTH_GATT_EVENT_HANDLE ev = nullptr;
    bool sub = false;
    GattNote note;
    JblInfo info;
    note.feed = [&](const std::vector<uint8_t>& bytes) { info.Feed(bytes); };
    try {
        if (!FindChar(h, UuidLong(kJblSvc), UuidLong(kJblRx), rx) || !FindChar(h, UuidLong(kJblSvc), UuidLong(kJblTx), tx)) { CloseHandle(h); return hit; }
        if (!rx.IsNotifiable || (!tx.IsWritable && !tx.IsWritableWithoutResponse)) { CloseHandle(h); return hit; }
        if (!LeNotify(h, rx, note, ev)) { CloseHandle(h); return hit; }
        sub = true;
        uint8_t cmd[] = {0xAA, 0x11, 0x00};
        if (LeWrite(h, tx, cmd, 3, tx.IsWritable ? false : true))
        while (NowMs() < deadline) {
            bool accept = false;
            { std::lock_guard<std::mutex> lock(note.mu); accept = JblAccept(info, cand.addr, classic); }
            if (accept) {
                hit.ok = true;
                hit.device.key = key;
                hit.device.name = name;
                hit.device.kind = L"headset";
                hit.device.percent = info.percent;
                hit.device.charging = info.charging;
                hit.device.live = true;
                hit.device.via = L"Bluetooth LE";
                break;
            }
            Nap(30);
        }
    } catch (const std::exception& ex) { LogLine(std::string("jbl: ") + ex.what()); }
    catch (...) { LogLine("jbl: error"); }
    if (sub) LeSubscribe(h, rx, false);
    if (ev && Gatt().unreg) Gatt().unreg(ev, 0);
    CloseHandle(h);
    return hit;
}

std::mutex gJblMu;
std::vector<Device> gJblCache;
int64_t gJblAt = 0;
std::atomic<int> gJblStarted{0};
std::map<std::wstring, JblCand> gJblKnown;

std::vector<Device> JblRefresh() {
    auto speakers = ConnectedDevs([](const std::wstring& name) { return HasI(name, L"jbl flip 7"); });
    std::vector<Device> next;
    if (speakers.empty()) { gJblKnown.clear(); return next; }
    for (auto& speaker : speakers) {
        std::wstring hex = speaker.hex;
        for (auto& c : hex) c = towupper(c);
        std::wstring key = L"jbl-speaker:" + hex;
        auto known = gJblKnown.find(key);
        if (known != gJblKnown.end()) {
            auto cached = JblQuery(known->second, speaker.addr, speaker.name, key, NowMs() + 4000);
            if (cached.ok) { next.push_back(cached.device); continue; }
            gJblKnown.erase(key);
        }
        auto list = JblScan();
        bool have = false;
        for (auto& c : list) if (c.addr == speaker.addr) have = true;
        if (!have) list.push_back(JblCand{speaker.addr, -1, -127});
        int64_t end = NowMs() + 10000;
        for (auto& cand : list) {
            if (NowMs() >= end) break;
            auto got = JblQuery(cand, speaker.addr, speaker.name, key, end);
            if (!got.ok) continue;
            gJblKnown[key] = cand;
            next.push_back(got.device);
            break;
        }
    }
    return next;
}

void JblLoop() {
    while (true) {
        try {
            auto next = JblRefresh();
            std::lock_guard<std::mutex> lock(gJblMu);
            gJblCache = next;
            gJblAt = NowMs();
        } catch (const std::exception& ex) { LogLine(std::string("jbl: ") + ex.what()); }
        catch (...) { LogLine("jbl: error"); }
        Nap(60000);
    }
}

void JblSpeaker(std::vector<Device>& found, int64_t deadline) {
    (void)deadline;
    if (gJblStarted.exchange(1) == 0) std::thread(JblLoop).detach();
    std::lock_guard<std::mutex> lock(gJblMu);
    if (!gJblAt || NowMs() - gJblAt >= 5 * 60000) return;
    for (auto& device : gJblCache)
        if (!HasKey(found, device.key)) found.push_back(device);
}

std::wstring TrimName(std::wstring name) {
    while (!name.empty() && iswspace(name.front())) name.erase(name.begin());
    while (!name.empty() && iswspace(name.back())) name.pop_back();
    return name;
}

bool SameName(const std::wstring& got, const wchar_t* want) {
    return TrimName(got) == want;
}

void AulaListen(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    if (poll::Taken(claimed, 0x38A6, 0x0030)) return;
    for (auto& col : Match(all, 0x38A6, 0x0030, [](const HidInfo& c) {
            return poll::Iface(c.path) == 3 && c.usagePage == 0xFFAB && c.usage == 0 && c.inputLength >= 64;
        })) {
        if (!Live(deadline)) return;
        HANDLE handle = poll::Open(col, true);
        if (handle == INVALID_HANDLE_VALUE) continue;
        bool hit = false;
        int64_t end = NowMs() + Budget(deadline, 800);
        while (NowMs() < end) {
            std::vector<uint8_t> body;
            int left = (int)(end - NowMs());
            if (left <= 0 || !poll::ReadBody(handle, left < 200 ? left : 200, body)) break;
            if (body.size() < 9 || body[0] != 0xAB || body[1] != 0x47 || body[2] != 0x4D || body[3] != 0x86 || body[6] > 100)
                continue;
            std::wstring name = TrimName(col.product);
            if (name.empty()) name = L"AULA G9";
            bool full = body[8] == 3;
            bool charging = body[8] == 1;
            Put(found, claimed, 0x38A6, 0x0030, L"aula-hs:0030", name, L"headset", body[6], charging, L"2.4 GHz", full);
            hit = true;
            break;
        }
        poll::Close(handle);
        if (hit) return;
    }
}

void AulaQuery(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    struct Row { uint16_t vid, pid; const wchar_t* product; bool iface0; const wchar_t* fallback; };
    const Row rows[] = {
        {0x38A6, 0x0001, L"AULA-A7Pro", true, L"AULA A7 Pro"},
        {0x38A6, 0x001A, nullptr, true, L"AULA G7 Pro"},
        {0x38A6, 0x0025, nullptr, true, L"AULA G7"},
        {0x38A6, 0x0027, nullptr, true, L"AULA G7 Max"},
        {0x38A6, 0x0029, nullptr, true, L"AULA G7L"},
        {0x4C4A, 0x4155, L"AULA-G7Pro", false, L"AULA G7 Pro"},
    };
    for (auto& row : rows) {
        if (!Live(deadline) || poll::Taken(claimed, row.vid, row.pid)) continue;
        for (auto& col : Match(all, row.vid, row.pid, [&](const HidInfo& c) {
                if (c.usagePage != 0xFF90 || c.usage != 1 || c.inputLength < 64 || c.outputLength < 64) return false;
                if (row.iface0 && poll::Iface(c.path) != 0) return false;
                if (row.product && !SameName(c.product, row.product)) return false;
                return true;
            })) {
            HANDLE handle = poll::Open(col, true);
            if (handle == INVALID_HANDLE_VALUE) continue;
            uint8_t req[64]{};
            req[0] = 0x55;
            req[1] = 0x65;
            req[2] = 0x01;
            bool wrote = poll::Write(handle, req, 64, col.outputLength > 64 ? col.outputLength : 64);
            std::vector<uint8_t> body;
            bool hit = false;
            if (wrote) {
                int64_t end = NowMs() + Budget(deadline, 750);
                while (NowMs() < end) {
                    int left = (int)(end - NowMs());
                    if (left <= 0 || !poll::ReadBody(handle, left < 200 ? left : 200, body)) break;
                    if (body.size() < 4 || body[0] != 0x55 || body[1] != 0x65 || body[2] > 100) continue;
                    if (body[3] != 0x00 && body[3] != 0x02) continue;
                    hit = true;
                    break;
                }
            }
            poll::Close(handle);
            if (!hit) continue;
            bool external = body[3] == 0x00;
            bool charging = external && body[2] < 100;
            bool full = external && body[2] == 100;
            std::wstring name = TrimName(col.product);
            if (name.empty()) name = row.fallback;
            wchar_t key[24];
            swprintf(key, 24, L"aula-hs:%04X", row.pid);
            Put(found, claimed, row.vid, row.pid, key, name, L"headset", body[2], charging, L"2.4 GHz", full);
            break;
        }
    }
}

std::wstring BleKind(const std::wstring& name) {
    std::wstring low = name;
    for (auto& c : low) c = towlower(c);
    if (low.find(L"head") != std::wstring::npos || low.find(L"ear") != std::wstring::npos || low.find(L"bud") != std::wstring::npos || low.find(L"耳机") != std::wstring::npos)
        return L"headset";
    if (low.find(L"key") != std::wstring::npos || low.find(L"键盘") != std::wstring::npos) return L"keyboard";
    if (low.find(L"mouse") != std::wstring::npos || low.find(L"鼠标") != std::wstring::npos) return L"mouse";
    if (low.find(L"pad") != std::wstring::npos || low.find(L"手柄") != std::wstring::npos) return L"gamepad";
    return L"bluetooth";
}

std::vector<Device> BleScan(int64_t deadline) {
    std::vector<Device> found;
    ULONG length = 0;
    if (CM_Get_Device_ID_List_SizeW(&length, L"BTHLE", CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS || length <= 1) return found;
    std::vector<wchar_t> buf(length);
    if (CM_Get_Device_ID_ListW(L"BTHLE", buf.data(), length, CM_GETIDLIST_FILTER_ENUMERATOR) != CR_SUCCESS) return found;
    const wchar_t prefix[] = L"BTHLE\\DEV_";
    const size_t plen = sizeof(prefix) / sizeof(wchar_t) - 1;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) {
        if (!Live(deadline)) break;
        std::wstring id = p;
        if (id.size() < plen + 12) continue;
        bool head = true;
        for (size_t i = 0; i < plen; i++)
            if (towlower(id[i]) != towlower(prefix[i])) head = false;
        if (!head) continue;
        std::wstring hex = id.substr(plen, 12);
        bool hexOk = true;
        for (wchar_t c : hex)
            if (!iswxdigit(c)) hexOk = false;
        if (!hexOk) continue;
        wchar_t* end = nullptr;
        uint64_t addr = wcstoull(hex.c_str(), &end, 16);
        if (!end || *end || !addr) continue;
        DEVINST node = 0;
        if (Locate(id, node) != CR_SUCCESS || !PropFlag(node, kConnected)) continue;
        std::wstring name = PropText(node, kFriendly);
        if (name.empty()) name = PropText(node, kDesc);
        if (name.empty()) continue;
        HANDLE handle = OpenLe(addr);
        if (handle == INVALID_HANDLE_VALUE) continue;
        BTH_LE_GATT_CHARACTERISTIC ch{};
        int level = -1;
        if (FindChar(handle, UuidShort(0x180F), UuidShort(0x2A19), ch)) level = LeRead(handle, ch);
        CloseHandle(handle);
        if (level < 1 || level > 100) continue;
        for (auto& c : hex) c = towupper(c);
        Device device;
        device.key = L"bt-" + hex;
        device.name = name;
        device.kind = BleKind(name);
        device.percent = level;
        device.live = true;
        device.via = L"蓝牙";
        found.push_back(device);
    }
    return found;
}

uint16_t HuaweiCrc(const uint8_t* p, int n) {
    uint16_t crc = 0;
    for (int i = 0; i < n; i++) {
        crc ^= (uint16_t)p[i] << 8;
        for (int bit = 0; bit < 8; bit++) crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    return crc;
}

bool HuaweiFrame(const std::vector<uint8_t>& data, int& left, int& right, int& box, bool& charging) {
    left = right = box = -1;
    charging = false;
    for (int i = 0; i + 8 <= (int)data.size(); i++) {
        if (data[i] != 0x5A) continue;
        int size = ((data[i + 1] << 8) | data[i + 2]) + 5;
        if (size < 8 || size > 4096 || i + size > (int)data.size()) continue;
        const uint8_t* p = data.data() + i;
        if (p[3] != 0 || p[4] != 1 || (p[5] != 8 && p[5] != 0x27)) continue;
        if (HuaweiCrc(p, size - 2) != ((p[size - 2] << 8) | p[size - 1])) continue;
        int lv[3] = {-1, -1, -1};
        bool ch[3] = {};
        bool split = false;
        for (int k = 6; k + 2 <= size - 2;) {
            int type = p[k++], len = p[k++];
            if (len > size - 2 - k) break;
            if (type == 2 && len == 3) {
                split = true;
                for (int j = 0; j < 3; j++) lv[j] = p[k + j] >= 1 && p[k + j] <= 100 ? p[k + j] : -1;
            }
            if (type == 3 && len == 3)
                for (int j = 0; j < 3; j++) ch[j] = p[k + j] == 1;
            k += len;
        }
        if (!split || (lv[0] < 0 && lv[1] < 0 && lv[2] < 0)) continue;
        left = lv[0];
        right = lv[1];
        box = lv[2];
        charging = ch[0] || ch[1] || ch[2];
        return true;
    }
    return false;
}

Gate<Device> gHuawei;

void HuaweiFreeBuds(std::vector<Device>& found, int64_t deadline) {
    auto list = ConnectedDevs([](const std::wstring& name) {
        auto n = Lower(name);
        return n == L"huawei freebuds 6" || n == L"freebuds 6" || n.find(L"freebuds 6") != std::wstring::npos;
    });
    std::vector<uint64_t> live;
    for (auto& d : list) live.push_back(d.addr);
    gHuawei.Keep(live);
    for (auto& bud : list) {
        if (!Live(deadline)) return;
        int64_t now = NowMs();
        if (!gHuawei.May(bud.addr, now)) {
            if (auto* last = gHuawei.Last(bud.addr)) Show(found, last->key, last->name, last->kind, last->percent, last->charging, last->via);
            continue;
        }
        Rf rf;
        if (!RfConnect(bud.addr, kSpp, 3000, rf)) { gHuawei.Fail(bud.addr, now); continue; }
        uint8_t query[14] = {0x5A, 0, 9, 0, 1, 8, 1, 0, 2, 0, 3, 0, 0, 0};
        uint16_t crc = HuaweiCrc(query, 12);
        query[12] = (uint8_t)(crc >> 8);
        query[13] = (uint8_t)crc;
        if (!RfSend(rf, query, 14)) { gHuawei.Fail(bud.addr, now); continue; }
        std::vector<uint8_t> buf;
        uint8_t chunk[512];
        int64_t end = (std::min)(deadline, NowMs() + 2000);
        bool got = false;
        int left = -1, right = -1, box = -1;
        bool charging = false;
        while (NowMs() < end && buf.size() < 4096) {
            int wait = (int)(end - NowMs());
            if (wait <= 0 || !RfPoll(rf, wait, false)) break;
            int n = RfRecv(rf, chunk, 512);
            if (n <= 0) break;
            buf.insert(buf.end(), chunk, chunk + n);
            if (HuaweiFrame(buf, left, right, box, charging)) { got = true; break; }
        }
        if (!got) { gHuawei.Fail(bud.addr, now); continue; }
        int percent = left >= 0 && right >= 0 ? (std::min)(left, right) : left >= 0 ? left : right;
        if (percent < 0) { gHuawei.Fail(bud.addr, now); continue; }
        Device device;
        device.key = L"huawei:" + bud.hex;
        device.name = bud.name;
        device.kind = L"headset";
        device.percent = percent;
        device.charging = charging;
        device.live = true;
        device.via = L"L " + Side(left) + L", R " + Side(right);
        if (box >= 0) device.via += L", case " + std::to_wstring(box) + L"%";
        gHuawei.Ok(bud.addr, now, device);
        Show(found, device.key, device.name, device.kind, device.percent, device.charging, device.via);
    }
}

bool FractalState(HANDLE handle, int outLen, uint8_t type, std::vector<uint8_t>& reply, int64_t deadline) {
    uint8_t req[3] = {0x02, type, 0x21};
    if (!poll::Write(handle, req, 3, outLen > 3 ? outLen : 3)) return false;
    int64_t end = NowMs() + Budget(deadline, 1000);
    while (NowMs() < end) {
        int left = (int)(end - NowMs());
        if (left <= 0 || !poll::ReadBody(handle, left < 250 ? left : 250, reply)) return false;
        if (reply.size() >= 24 && reply[0] == 0x02 && reply[1] == type && reply[2] == 0x21) return true;
    }
    return false;
}

void Fractal(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    for (uint16_t pid : { (uint16_t)0x0001, (uint16_t)0x2001 }) {
        if (!Live(deadline) || poll::Taken(claimed, 0x36BC, pid)) continue;
        bool cable = pid == 0x2001;
        for (auto& col : Match(all, 0x36BC, pid, [](const HidInfo& c) {
                return c.usagePage == 0xFF00 && c.usage == 1 && c.outputLength >= 4 && c.inputLength >= 24;
            })) {
            HANDLE handle = poll::Open(col, true);
            if (handle == INVALID_HANDLE_VALUE) continue;
            std::vector<uint8_t> reply;
            bool ok = true;
            if (!cable) {
                ok = FractalState(handle, col.outputLength, 0x11, reply, deadline) && reply.size() > 4 && reply[4] == 1;
            }
            if (ok && FractalState(handle, col.outputLength, 0xF1, reply, deadline) && reply.size() > 23 && reply[15] <= 100) {
                Put(found, claimed, 0x36BC, pid, L"fractal:scape", L"Fractal Scape", L"headset", reply[15], reply[23] == 1,
                    cable ? L"USB" : L"2.4 GHz");
            }
            poll::Close(handle);
            break;
        }
    }
}

}  // namespace

void AudioPoll(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline) {
    Each("fractal", [&] { Fractal(all, found, claimed, deadline); });
    Each("aula-hs", [&] { AulaListen(all, found, claimed, deadline); AulaQuery(all, found, claimed, deadline); });
    Each("rog", [&] { Rog(all, found, claimed, deadline); });
    Each("jabra", [&] { Jabra(all, found, claimed, deadline); });
    Each("razer-hs", [&] { RazerHeadsets(all, found, claimed, deadline); });
    Each("kraken", [&] { KrakenV3Pro(all, found, claimed, deadline); });
    Each("barracuda-pro", [&] { BarracudaPro(all, found, claimed, deadline); });
    Each("g435", [&] { G435Adf(all, found, claimed, deadline); });
    Each("g435-acb", [&] { G435Acb(all, found, claimed, deadline); });
    Each("g435-jieli", [&] { G435Jieli(all, found, claimed, deadline); });
    Each("g735", [&] { G735(all, found, claimed, deadline); });
    Each("centurion", [&] { Centurion(all, found, claimed, deadline); });
    Each("astro", [&] { Astro(all, found, claimed, deadline); });
    Each("audeze", [&] { Audeze(all, found, claimed, deadline); });
    Each("turtle", [&] { TurtleBeach(all, found, claimed, deadline); });
    Each("akg", [&] { Akg(all, found, claimed, deadline); });
    Each("nzxt", [&] { Nzxt(all, found, claimed, deadline); });
    Each("plantronics", [&] { Plantronics(all, found, claimed, deadline); });
    Each("inzone", [&] { SonyInzone(all, found, claimed, deadline); });
    Each("pulse3d", [&] { Pulse3d(all, found, claimed, deadline); });
    Each("sony-mdr", [&] { SonyHeadphones(found, deadline); });
    Each("nothing", [&] { NothingEar(found, deadline); });
    Each("huawei", [&] { HuaweiFreeBuds(found, deadline); });
    Each("soundcore", [&] { Soundcore(found, deadline); });
    Each("marshall", [&] { Marshall(found, deadline); });
    Each("moondrop", [&] { Moondrop(all, found, claimed, deadline); });
    Each("darkrim", [&] { Darkrim(all, found, claimed, deadline); });
    Each("alienware", [&] { Alienware(all, found, claimed, deadline); });
    Each("maono", [&] { Maono(all, found, claimed, deadline); });
    Each("nova-elite", [&] { SteelElite(all, found, claimed, deadline); });
    Each("roccat", [&] { Roccat(all, found, claimed, deadline); });
    Each("beitong", [&] { Beitong(all, found, claimed, deadline); });
    Each("sapjoy", [&] { Sapjoy(all, found, claimed, deadline); });
    Each("gamesir-ble", [&] { GameSirBle(all, found, claimed, deadline); });
    Each("armorx", [&] { ArmorX(found, claimed, deadline); });
    Each("steam", [&] { Steam(all, found, claimed, deadline); });
    Each("ps-link", [&] { PlayStationLink(all, found, claimed, deadline); });
    Each("phonelink", [&] { PhoneLink(found); });
    Each("ml903", [&] { Ml903(all, found, claimed, deadline); });
    Each("jbl-speaker", [&] { JblSpeaker(found, deadline); });
    Each("moto", [&] { MotoBuds(found, deadline); });
}

std::vector<Device> ReadBleBattery(int64_t deadline) {
    if (deadline < NowMs() + 1500) deadline = NowMs() + 2500;
    try { return BleScan(deadline); }
    catch (...) { LogLine(L"ble scan failed"); }
    return {};
}
