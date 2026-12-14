#include "app.h"

#include <mmdeviceapi.h>
#include <endpointvolume.h>

namespace {

template <class T>
void Rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

bool Endpoint(EDataFlow flow, IAudioEndpointVolume*& vol) {
    vol = nullptr;
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return false;
    IMMDevice* dev = nullptr;
    HRESULT hr = en->GetDefaultAudioEndpoint(flow, eConsole, &dev);
    Rel(en);
    if (FAILED(hr)) return false;
    hr = dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&vol);
    Rel(dev);
    return SUCCEEDED(hr) && vol;
}

}  // namespace

void MasterBump(float delta) {
    IAudioEndpointVolume* vol = nullptr;
    if (!Endpoint(eRender, vol)) return;
    float level = 0;
    vol->GetMasterVolumeLevelScalar(&level);
    level += delta;
    if (level < 0) level = 0;
    if (level > 1) level = 1;
    vol->SetMasterVolumeLevelScalar(level, nullptr);
    Rel(vol);
}

static void Toggle(EDataFlow flow) {
    IAudioEndpointVolume* vol = nullptr;
    if (!Endpoint(flow, vol)) return;
    BOOL mute = FALSE;
    vol->GetMute(&mute);
    vol->SetMute(!mute, nullptr);
    Rel(vol);
}

void ToggleMic() { Toggle(eCapture); }
void ToggleSpeakers() { Toggle(eRender); }

bool MicMuted() {
    IAudioEndpointVolume* vol = nullptr;
    if (!Endpoint(eCapture, vol)) return false;
    BOOL mute = FALSE;
    vol->GetMute(&mute);
    Rel(vol);
    return mute == TRUE;
}

void HotkeyAttach(HWND hwnd) {
    UnregisterHotKey(hwnd, 1);
    UnregisterHotKey(hwnd, 2);
    if (!Cfg().micHotkeys) return;
    const UINT mod = MOD_CONTROL | MOD_ALT | MOD_SHIFT;
    if (!RegisterHotKey(hwnd, 1, mod, 'M')) LogLine(L"hotkey mic failed");
    if (!RegisterHotKey(hwnd, 2, mod, 'D')) LogLine(L"hotkey deafen failed");
}

void HotkeyHandle(WPARAM id) {
    if (id == 1) ToggleMic();
    else if (id == 2) ToggleSpeakers();
}
