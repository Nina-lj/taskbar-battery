#include "app.h"

namespace {

struct Prop {
    GUID fmtid;
    uint32_t pid;
};

Prop Battery{ {0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}}, 2 };
Prop Friendly{ {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14 };
Prop Description{ {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2 };
Prop Present{ {0x540b947e, 0x8b40, 0x45bc, {0xa8, 0xa2, 0x6a, 0x0b, 0x89, 0x4c, 0xbd, 0xa2}}, 5 };

using ListSize = int(__stdcall*)(uint32_t*, const wchar_t*, uint32_t);
using ListGet = int(__stdcall*)(const wchar_t*, wchar_t*, uint32_t, uint32_t);
using Locate = int(__stdcall*)(uint32_t*, const wchar_t*, uint32_t);
using ParentFn = int(__stdcall*)(uint32_t*, uint32_t, uint32_t);
using ChildFn = int(__stdcall*)(uint32_t*, uint32_t, uint32_t);
using PropFn = int(__stdcall*)(uint32_t, Prop*, uint32_t*, void*, uint32_t*, uint32_t);

HMODULE Lib() {
    static HMODULE m = LoadLibraryW(L"cfgmgr32.dll");
    return m;
}

bool Value(uint32_t node, Prop key, uint32_t& type, std::vector<uint8_t>& data) {
    auto fn = (PropFn)GetProcAddress(Lib(), "CM_Get_DevNode_PropertyW");
    if (!fn) return false;
    type = 0;
    uint32_t size = 0;
    fn(node, &key, &type, nullptr, &size, 0);
    if (size == 0 || size > 1024) return false;
    data.resize(size);
    return fn(node, &key, &type, data.data(), &size, 0) == 0 && size;
}

bool LevelAt(uint32_t node, int& percent) {
    uint32_t type = 0;
    std::vector<uint8_t> data;
    if (!Value(node, Battery, type, data) || data.empty()) return false;
    int raw = data[0];
    if (type == 0x5 && data.size() >= 2) raw = data[0] | (data[1] << 8);
    if (type == 0x7 && data.size() >= 4) raw = (int)(data[0] | (data[1] << 8) | (data[2] << 16) | (data[3] << 24));
    if (raw < 0 || raw > 100) return false;
    percent = raw;
    return true;
}

std::wstring Text(uint32_t node, Prop key) {
    uint32_t type = 0;
    std::vector<uint8_t> data;
    if (!Value(node, key, type, data) || type != 0x12 || data.size() < 2) return L"";
    size_t bytes = data.size() - (data.size() % 2);
    std::wstring text((wchar_t*)data.data(), bytes / 2);
    auto end = text.find(L'\0');
    if (end != std::wstring::npos) text.resize(end);
    return text;
}

bool Has(const std::wstring& name, std::initializer_list<const wchar_t*> words) {
    std::wstring low = name;
    for (auto& c : low) c = towlower(c);
    for (auto* w : words) {
        std::wstring t = w;
        for (auto& c : t) c = towlower(c);
        if (low.find(t) != std::wstring::npos) return true;
    }
    return false;
}

std::wstring KindOf(const std::wstring& name) {
    if (Has(name, {L"headphone", L"headset", L"earbud", L"airpod", L"buds", L"耳机"})) return L"headset";
    if (Has(name, {L"keyboard", L"键盘"})) return L"keyboard";
    if (Has(name, {L"mouse", L"鼠标"})) return L"mouse";
    if (Has(name, {L"controller", L"gamepad", L"手柄"})) return L"gamepad";
    return L"bluetooth";
}

bool HexDigit(wchar_t c) {
    return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'F') || (c >= L'a' && c <= L'f');
}

std::wstring KeyOf(const std::wstring& id) {
    auto mark = id.rfind(L'_');
    if (mark != std::wstring::npos && mark + 13 <= id.size()) {
        std::wstring hex = id.substr(mark + 1, 12);
        bool hexOk = true;
        for (wchar_t c : hex)
            if (!HexDigit(c)) hexOk = false;
        wchar_t after = mark + 13 < id.size() ? id[mark + 13] : 0;
        if (hexOk && (after == 0 || after == L'\\' || after == L'&')) {
            for (auto& c : hex) c = towupper(c);
            return L"bt-" + hex;
        }
    }
    auto at = id.find(L"DEV_");
    if (at != std::wstring::npos && at + 4 + 12 <= id.size()) {
        std::wstring hex = id.substr(at + 4, 12);
        for (auto& c : hex) c = towupper(c);
        return L"bt-" + hex;
    }
    uint32_t hash = 2166136261u;
    for (wchar_t c : id) { hash ^= c; hash *= 16777619u; }
    wchar_t buf[16];
    swprintf(buf, 16, L"bt-%08X", hash);
    return buf;
}

std::vector<std::wstring> Ids(const wchar_t* enumerator) {
    std::vector<std::wstring> out;
    auto sizeFn = (ListSize)GetProcAddress(Lib(), "CM_Get_Device_ID_List_SizeW");
    auto getFn = (ListGet)GetProcAddress(Lib(), "CM_Get_Device_ID_ListW");
    if (!sizeFn || !getFn) return out;
    uint32_t length = 0;
    if (sizeFn(&length, enumerator, 1) != 0 || length <= 1) return out;
    std::vector<wchar_t> buf(length);
    if (getFn(enumerator, buf.data(), length, 1) != 0) return out;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) out.emplace_back(p);
    return out;
}

}  // namespace

std::vector<Device> ReadBluetoothDevices() {
    auto locate = (Locate)GetProcAddress(Lib(), "CM_Locate_DevNodeW");
    auto parent = (ParentFn)GetProcAddress(Lib(), "CM_Get_Parent");
    auto child = (ChildFn)GetProcAddress(Lib(), "CM_Get_Child");
    auto sibling = (ChildFn)GetProcAddress(Lib(), "CM_Get_Sibling");
    std::vector<Device> found;
    if (!locate) return found;
    const wchar_t* enums[] = {L"BTHENUM", L"BTHLEDEVICE", L"BTHLE", L"BTHHFENUM"};
    for (auto* enumerator : enums) {
        for (auto& id : Ids(enumerator)) {
            uint32_t node = 0;
            if (locate(&node, id.c_str(), 0) != 0) continue;
            int percent = 0;
            uint32_t where = node;
            if (!LevelAt(node, percent)) {
                uint32_t up = 0;
                if (parent && parent(&up, node, 0) == 0 && LevelAt(up, percent)) where = up;
                else {
                    bool hit = false;
                    uint32_t c = 0;
                    if (child && child(&c, node, 0) == 0) {
                        for (int i = 0; i < 16; i++) {
                            if (LevelAt(c, percent)) { where = c; hit = true; break; }
                            if (!sibling || sibling(&c, c, 0) != 0) break;
                        }
                    }
                    if (!hit) continue;
                }
            }
            std::wstring name = Text(where, Friendly);
            if (name.empty()) name = Text(where, Description);
            if (name.empty() || Has(name, {L"enumerator", L"radio", L"adapter", L"rfcomm"})) continue;
            if (name == L"bluetooth" || name == L"蓝牙") continue;
            std::wstring key = KeyOf(id);
            bool dup = false;
            for (auto& have : found) if (have.key == key) dup = true;
            if (dup) continue;
            Device d;
            d.key = key;
            d.name = name;
            d.kind = KindOf(name);
            d.percent = percent;
            d.live = true;
            d.via = L"蓝牙";
            found.push_back(d);
        }
    }
    return found;
}
