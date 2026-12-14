using System.Collections.Concurrent;
using System.Runtime.InteropServices;

namespace TaskbarBattery;

static class Activity
{
    static readonly ConcurrentDictionary<string, DateTime> Last = new();

    public static void See(string key) => Last.TryAdd(key, DateTime.UtcNow);
    public static void Touch(string key) => Last[key] = DateTime.UtcNow;

    public static TimeSpan Idle(string key) =>
        Last.TryGetValue(key, out var at) ? DateTime.UtcNow - at : TimeSpan.Zero;
}

static class Hotkeys
{
    const int Mod = 0x0001 | 0x0002 | 0x0004;
    static IntPtr _hwnd;

    public static void Attach(IntPtr hwnd)
    {
        if (hwnd == IntPtr.Zero) return;
        if (hwnd == _hwnd)
        {
            Apply();
            return;
        }
        Detach();
        _hwnd = hwnd;
        Apply();
    }

    public static void Apply()
    {
        if (_hwnd == IntPtr.Zero) return;
        UnregisterHotKey(_hwnd, 1);
        UnregisterHotKey(_hwnd, 2);
        if (!Settings.Current.MicHotkeys) return;
        if (!RegisterHotKey(_hwnd, 1, Mod, 0x4D)) Log.Write("hotkey mic failed");
        if (!RegisterHotKey(_hwnd, 2, Mod, 0x44)) Log.Write("hotkey deafen failed");
    }

    public static void Detach()
    {
        if (_hwnd == IntPtr.Zero) return;
        UnregisterHotKey(_hwnd, 1);
        UnregisterHotKey(_hwnd, 2);
        _hwnd = IntPtr.Zero;
    }

    public static void Handle(IntPtr id)
    {
        if ((int)id == 1) Audio.ToggleMic();
        else if ((int)id == 2) Audio.ToggleSpeakers();
    }

    [DllImport("user32.dll")] static extern bool RegisterHotKey(IntPtr hwnd, int id, int mod, int vk);
    [DllImport("user32.dll")] static extern bool UnregisterHotKey(IntPtr hwnd, int id);
}

static class IdleWatch
{
    public static void Check(IReadOnlyList<DeviceView> devices)
    {
        int minutes = Settings.Current.IdleDisconnectMinutes;
        if (minutes <= 0) return;
        var never = new HashSet<string>(Settings.Current.NeverIdle ?? [], StringComparer.Ordinal);
        foreach (var device in devices)
        {
            if (device.Kind is not ("dualsense" or "xbox") || !device.Live || never.Contains(device.Key))
                continue;
            if (device.Kind == "dualsense" && !device.Via.Contains("Bluetooth", StringComparison.OrdinalIgnoreCase))
                continue;
            if (Activity.Idle(device.Key) < TimeSpan.FromMinutes(minutes)) continue;
            string match = device.Kind == "dualsense" ? "DualSense" : "Xbox";
            if (!BluetoothLink.Disconnect(match)) continue;
            Activity.Touch(device.Key);
            Toasts.Show("手柄已断开", $"{Settings.NameOf(device)} 空闲 {minutes} 分钟");
            Log.Write("idle disconnect " + device.Key);
        }
    }
}

static class BluetoothLink
{
    public static bool Disconnect(string namePart)
    {
        var radioParams = new BLUETOOTH_FIND_RADIO_PARAMS { dwSize = Marshal.SizeOf<BLUETOOTH_FIND_RADIO_PARAMS>() };
        IntPtr find = BluetoothFindFirstRadio(ref radioParams, out var radio);
        if (find == IntPtr.Zero) return false;
        bool any = false;
        try
        {
            bool more = true;
            while (more && radio != IntPtr.Zero)
            {
                any |= DisconnectOn(radio, namePart);
                CloseHandle(radio);
                more = BluetoothFindNextRadio(find, out radio);
            }
        }
        catch (Exception ex)
        {
            Log.Write("bt: " + ex.Message);
        }
        finally
        {
            BluetoothFindRadioClose(find);
        }
        return any;
    }

    static bool DisconnectOn(IntPtr radio, string namePart)
    {
        var search = new BLUETOOTH_DEVICE_SEARCH_PARAMS
        {
            dwSize = Marshal.SizeOf<BLUETOOTH_DEVICE_SEARCH_PARAMS>(),
            fReturnConnected = true,
            hRadio = radio,
        };
        var info = new BLUETOOTH_DEVICE_INFO { dwSize = Marshal.SizeOf<BLUETOOTH_DEVICE_INFO>() };
        IntPtr found = BluetoothFindFirstDevice(ref search, ref info);
        if (found == IntPtr.Zero) return false;
        bool any = false;
        try
        {
            do
            {
                if (info.fConnected && info.szName.Contains(namePart, StringComparison.OrdinalIgnoreCase))
                {
                    ulong address = info.Address;
                    if (DeviceIoControl(radio, 0x41000c, ref address, 8, IntPtr.Zero, 0, out _, IntPtr.Zero))
                        any = true;
                    else
                        Log.Write("bt disconnect failed win32=" + Marshal.GetLastWin32Error());
                }
            }
            while (BluetoothFindNextDevice(found, ref info));
        }
        finally
        {
            BluetoothFindDeviceClose(found);
        }
        return any;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct BLUETOOTH_FIND_RADIO_PARAMS
    {
        public int dwSize;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct BLUETOOTH_DEVICE_SEARCH_PARAMS
    {
        public int dwSize;
        [MarshalAs(UnmanagedType.Bool)] public bool fReturnAuthenticated;
        [MarshalAs(UnmanagedType.Bool)] public bool fReturnRemembered;
        [MarshalAs(UnmanagedType.Bool)] public bool fReturnUnknown;
        [MarshalAs(UnmanagedType.Bool)] public bool fReturnConnected;
        [MarshalAs(UnmanagedType.Bool)] public bool fIssueInquiry;
        public byte cTimeoutMultiplier;
        public IntPtr hRadio;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct BLUETOOTH_DEVICE_INFO
    {
        public int dwSize;
        public ulong Address;
        public uint ulClassofDevice;
        [MarshalAs(UnmanagedType.Bool)] public bool fConnected;
        [MarshalAs(UnmanagedType.Bool)] public bool fRemembered;
        [MarshalAs(UnmanagedType.Bool)] public bool fAuthenticated;
        public SYSTEMTIME stLastSeen;
        public SYSTEMTIME stLastUsed;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 248)] public string szName;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct SYSTEMTIME
    {
        public short Year, Month, DayOfWeek, Day, Hour, Minute, Second, Milliseconds;
    }

    [DllImport("bthprops.cpl", SetLastError = true)]
    static extern IntPtr BluetoothFindFirstRadio(ref BLUETOOTH_FIND_RADIO_PARAMS p, out IntPtr radio);
    [DllImport("bthprops.cpl", SetLastError = true)]
    static extern bool BluetoothFindNextRadio(IntPtr find, out IntPtr radio);
    [DllImport("bthprops.cpl")] static extern bool BluetoothFindRadioClose(IntPtr find);
    [DllImport("bthprops.cpl", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr BluetoothFindFirstDevice(ref BLUETOOTH_DEVICE_SEARCH_PARAMS p, ref BLUETOOTH_DEVICE_INFO info);
    [DllImport("bthprops.cpl", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool BluetoothFindNextDevice(IntPtr find, ref BLUETOOTH_DEVICE_INFO info);
    [DllImport("bthprops.cpl")] static extern bool BluetoothFindDeviceClose(IntPtr find);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool DeviceIoControl(IntPtr device, int code, ref ulong input, int inSize, IntPtr output, int outSize, out int returned, IntPtr overlapped);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
}
