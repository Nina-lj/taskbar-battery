#include "app.h"

#include <cfgmgr32.h>
#include <bluetoothapis.h>

#include <atomic>

namespace {

constexpr GUID kHciEvent{ 0xFC240062, 0x1541, 0x49BE, { 0xB4, 0x63, 0x84, 0xC4, 0xDC, 0xD7, 0xBF, 0x7F } };

DWORD g_thread = 0;
HCMNOTIFICATION g_interfaces = nullptr;
HCMNOTIFICATION g_radioNote = nullptr;
std::atomic<HANDLE> g_radio{ nullptr };

DWORD CALLBACK OnEvent(HCMNOTIFICATION, PVOID, CM_NOTIFY_ACTION action, PCM_NOTIFY_EVENT_DATA data, DWORD) {
    switch (action) {
    case CM_NOTIFY_ACTION_DEVICEINTERFACEARRIVAL:
    case CM_NOTIFY_ACTION_DEVICEINTERFACEREMOVAL:
        PostThreadMessageW(g_thread, kDeviceChanged, 0, 0);
        break;
    case CM_NOTIFY_ACTION_DEVICECUSTOMEVENT:
        if (IsEqualGUID(data->u.DeviceHandle.EventGuid, kHciEvent)) PostThreadMessageW(g_thread, kDeviceChanged, 1, 0);
        break;
    case CM_NOTIFY_ACTION_DEVICEQUERYREMOVE:
    case CM_NOTIFY_ACTION_DEVICEREMOVEPENDING:
    case CM_NOTIFY_ACTION_DEVICEREMOVECOMPLETE:
        if (HANDLE radio = g_radio.exchange(nullptr)) CloseHandle(radio);
        PostThreadMessageW(g_thread, kRadioChanged, 0, 0);
        break;
    default:
        break;
    }
    return ERROR_SUCCESS;
}

}  // namespace

void WatchRadio() {
    if (g_radioNote && !g_radio) {
        CM_Unregister_Notification(g_radioNote);
        g_radioNote = nullptr;
    }
    if (g_radioNote) return;
    BLUETOOTH_FIND_RADIO_PARAMS params{ sizeof(params) };
    HANDLE radio = nullptr;
    HBLUETOOTH_RADIO_FIND find = BluetoothFindFirstRadio(&params, &radio);
    if (!find) return;
    BluetoothFindRadioClose(find);
    CM_NOTIFY_FILTER filter{};
    filter.cbSize = sizeof(filter);
    filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEHANDLE;
    filter.u.DeviceHandle.hTarget = radio;
    g_radio = radio;
    if (CM_Register_Notification(&filter, nullptr, OnEvent, &g_radioNote) != CR_SUCCESS) {
        g_radioNote = nullptr;
        if (HANDLE open = g_radio.exchange(nullptr)) CloseHandle(open);
    }
}

void WatchDevices(DWORD thread) {
    g_thread = thread;
    CM_NOTIFY_FILTER filter{};
    filter.cbSize = sizeof(filter);
    filter.Flags = CM_NOTIFY_FILTER_FLAG_ALL_INTERFACE_CLASSES;
    filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
    if (CM_Register_Notification(&filter, nullptr, OnEvent, &g_interfaces) != CR_SUCCESS) {
        g_interfaces = nullptr;
        LogLine(L"watch: CM_Register_Notification failed");
    }
    WatchRadio();
    LogLine(std::wstring(L"watch: interfaces=") + (g_interfaces ? L"on" : L"off") + L" bluetooth=" + (g_radioNote ? L"on" : L"off"));
}
