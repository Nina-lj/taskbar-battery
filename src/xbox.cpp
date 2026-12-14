#include "app.h"

namespace {

struct Pad {
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};
struct State {
    DWORD packet;
    Pad pad;
};
struct Battery {
    BYTE type;
    BYTE level;
};

using StateFn = DWORD(WINAPI*)(DWORD, State*);
using BatFn = DWORD(WINAPI*)(DWORD, BYTE, Battery*);

}  // namespace

std::vector<Device> ReadXbox() {
    HMODULE lib = LoadLibraryW(L"xinput1_4.dll");
    if (!lib) return {};
    auto getState = (StateFn)GetProcAddress(lib, "XInputGetState");
    auto getBat = (BatFn)GetProcAddress(lib, "XInputGetBatteryInformation");
    std::vector<Device> list;
    if (getState && getBat) {
        for (DWORD slot = 0; slot < 4; slot++) {
            State state{};
            if (getState(slot, &state) != 0) continue;
            Battery battery{};
            if (getBat(slot, 0, &battery) != 0) continue;
            if (battery.type == 0x00 || battery.type == 0x01 || battery.type == 0xFF) continue;
            int percent = battery.level == 0 ? 10 : battery.level == 1 ? 40 : battery.level == 2 ? 70 : 100;
            Device d;
            d.key = L"xbox-xinput";
            d.name = L"Xbox";
            d.kind = L"xbox";
            d.percent = percent;
            d.live = true;
            d.via = L"XInput";
            ActivitySee(d.key);
            if (state.pad.buttons || state.pad.lt > 50 || state.pad.rt > 50 ||
                abs(state.pad.lx) > 8000 || abs(state.pad.ly) > 8000 || abs(state.pad.rx) > 8000 || abs(state.pad.ry) > 8000)
                ActivityTouch(d.key);
            list.push_back(d);
            break;
        }
    }
    FreeLibrary(lib);
    return list;
}
