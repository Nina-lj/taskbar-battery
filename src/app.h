#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

struct Device {
    std::wstring key, name, kind, via;
    int percent = -1;
    bool charging = false;
    bool full = false;
    bool live = false;
    bool offline = false;
};

struct HidInfo {
    std::wstring path;
    std::wstring product;
    uint16_t vid = 0, pid = 0;
    uint16_t usagePage = 0, usage = 0;
    uint16_t inputLength = 0, outputLength = 0, featureLength = 0;
    uint16_t featureValueCaps = 0, inputValueCaps = 0;
    bool bluetooth = false;
};

using ClaimSet = std::unordered_set<uint32_t>;
inline uint32_t ClaimId(uint16_t vid, uint16_t pid) { return (uint32_t(vid) << 16) | pid; }

namespace hiddev {
std::vector<HidInfo> Enumerate();
std::vector<HidInfo> EnumerateVid(uint16_t vid);
std::vector<std::wstring> PathsContaining(const wchar_t* token);
HANDLE Open(const std::wstring& path, bool overlapped);
void Close(HANDLE handle);
bool ReadReport(HANDLE handle, uint8_t* buf, int cap, int timeoutMs, int& read);
bool WriteReport(HANDLE handle, const uint8_t* buf, int len);
void Flush(HANDLE handle);
bool SetFeature(HANDLE handle, const uint8_t* buf, int len);
bool GetFeature(HANDLE handle, uint8_t* buf, int len);
bool GetInputReport(HANDLE handle, uint8_t* buf, int len);
void SetInputBuffers(HANDLE handle, uint32_t n);
int StandardBattery(const HidInfo& info);
}

namespace poll {
int Iface(const std::wstring& path);
bool Taken(const ClaimSet& claimed, uint16_t vid, uint16_t pid);
void Claim(ClaimSet& claimed, uint16_t vid, uint16_t pid);
void Add(std::vector<Device>& found, ClaimSet& claimed, uint16_t vid, uint16_t pid,
    const std::wstring& key, const std::wstring& name, const std::wstring& kind,
    int percent, bool charging, const std::wstring& via, bool full = false, bool live = true);
HANDLE Open(const HidInfo& col, bool overlapped);
void Close(HANDLE handle);
bool Write(HANDLE handle, const uint8_t* req, int reqLen, int outputLength);
bool ReadBody(HANDLE handle, int timeoutMs, std::vector<uint8_t>& body);
bool Ask(HANDLE handle, const uint8_t* req, int reqLen, int outputLength, int timeoutMs,
    const std::function<bool(const std::vector<uint8_t>&)>& match, std::vector<uint8_t>& body);
bool SetFeature(HANDLE handle, const uint8_t* data, int len);
bool GetFeature(HANDLE handle, uint8_t id, int length, std::vector<uint8_t>& data);
bool GetInput(HANDLE handle, uint8_t id, int length, std::vector<uint8_t>& data);
}

void LogLine(const std::wstring& line);
void LogLine(const std::string& line);
int64_t NowMs();
std::wstring DataDir();
std::wstring ExePath();

struct AppSettings {
    bool dualsenseBluetoothBattery = true;
    std::wstring style = L"icon";
    bool dimSleeping = true;
    bool showPercentSign = true;
    bool brandColors = true;
    bool textBackdrop = false;
    int pollSeconds = 15;
    bool showDisconnected = false;
    int along = -1;
    std::wstring monitor = L"main";
    std::vector<std::wstring> hidden;
    int defaultAlert = 20;
    bool alertAgain = true;
    bool notifyFull = true;
    bool recordHistory = true;
    int idleDisconnectMinutes = 0;
    std::vector<std::wstring> neverIdle;
    bool nowPlaying = false;
    bool micInWidget = false;
    bool micHotkeys = false;
};

AppSettings& Cfg();
void LoadSettings();
void SaveSettings();
std::wstring NameOf(const Device& device);
std::wstring IconOf(const std::wstring& key);
void AliasPut(const std::wstring& key, const std::wstring& name);
void IconPut(const std::wstring& key, const std::wstring& kind);
int AlertFor(const std::wstring& key);
void AlertPut(const std::wstring& key, int percent);
bool AlertCustom(const std::wstring& key);
int64_t UpdateSeen();
void UpdateSeenSet(int64_t unix);

constexpr UINT kSnapshotMsg = WM_APP + 2;
constexpr UINT kUpdateMsg = WM_APP + 3;
void AlertsOnSnapshot();
void UpdateCheck(bool manual);
void UpdateInstall();
void UpdatePump();
bool UpdateReady();
std::wstring UpdateOffer();
bool StartupEnabled();
void StartupSet(bool on);

bool Live(int64_t deadline);
int Budget(int64_t deadline, int want);

void ActivitySee(const std::wstring& key);
void ActivityTouch(const std::wstring& key);
int ActivityIdleSec(const std::wstring& key);

std::vector<Device> ReadSora();
std::vector<Device> ReadDualSense();
std::vector<Device> ReadXbox();
std::vector<Device> ReadBluetoothDevices();
std::vector<Device> ReadBleBattery(int64_t deadline);
void VendorsRead(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline);
void CatalogRun(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline);
void MicePoll(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline);
void AudioPoll(const std::vector<HidInfo>& all, std::vector<Device>& found, ClaimSet& claimed, int64_t deadline);
void MoreRead(std::vector<Device>& found, int64_t deadline);

struct HistoryPoint {
    int64_t at;
    int percent;
    bool charging;
};

void HistoryObserve(const std::vector<Device>& devices);
void HistoryClear();
std::vector<HistoryPoint> HistoryPoints(const std::wstring& key, int64_t since);
int64_t UnixNow();

void MasterBump(float delta);
void ToggleMic();
void ToggleSpeakers();
bool MicMuted();

void HotkeyAttach(HWND hwnd);
void HotkeyHandle(WPARAM id);

std::vector<Device> CollectDevices();
void SetSnapshot(const std::vector<Device>& devices);
int64_t SnapshotAt();
std::vector<Device> CopySnapshot();
std::vector<Device> StripDevices();
void PollNow();

constexpr UINT kDeviceChanged = WM_APP + 20;
constexpr UINT kRadioChanged = WM_APP + 21;
void WatchDevices(DWORD thread);
void WatchRadio();
bool PollBusy();

int OsBuild();
const wchar_t* IconFontName();

void StripOpen();
void StripClose();
HWND StripHwnd();
void StripRepaint();
void ShowMenu(HWND owner, POINT screen);
void ToggleFlyout(const std::wstring& key, RECT anchor);
void HideFlyout();
