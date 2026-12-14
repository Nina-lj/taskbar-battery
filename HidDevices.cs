using System.Runtime.InteropServices;

namespace TaskbarBattery;

sealed class HidInfo
{
    public required string Path { get; init; }
    public ushort Vid { get; init; }
    public ushort Pid { get; init; }
    public ushort UsagePage { get; init; }
    public ushort Usage { get; init; }
    public ushort InputLength { get; init; }
    public ushort FeatureLength { get; init; }
    public bool Bluetooth => Path.Contains("bth", StringComparison.OrdinalIgnoreCase)
        || Path.Contains("{00001124", StringComparison.OrdinalIgnoreCase);
}

static class HidDevices
{
    public static List<string> PathsContaining(string token)
    {
        var found = new List<string>();
        Native.HidD_GetHidGuid(out var guid);
        var set = Native.SetupDiGetClassDevs(ref guid, null, IntPtr.Zero, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set == Invalid) return found;
        try
        {
            var data = new SP_DEVICE_INTERFACE_DATA { cbSize = Marshal.SizeOf<SP_DEVICE_INTERFACE_DATA>() };
            for (uint i = 0; Native.SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref guid, i, ref data); i++)
            {
                var path = DetailPath(set, ref data);
                if (path != null && path.Contains(token, StringComparison.OrdinalIgnoreCase)) found.Add(path);
            }
        }
        finally
        {
            Native.SetupDiDestroyDeviceInfoList(set);
        }
        return found;
    }

    public static List<HidInfo> Enumerate(ushort vid)
    {
        var found = new List<HidInfo>();
        Native.HidD_GetHidGuid(out var guid);
        var set = Native.SetupDiGetClassDevs(ref guid, null, IntPtr.Zero, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set == Invalid) return found;
        try
        {
            var data = new SP_DEVICE_INTERFACE_DATA { cbSize = Marshal.SizeOf<SP_DEVICE_INTERFACE_DATA>() };
            for (uint i = 0; Native.SetupDiEnumDeviceInterfaces(set, IntPtr.Zero, ref guid, i, ref data); i++)
            {
                var path = DetailPath(set, ref data);
                if (path == null || !MatchesVid(path, vid)) continue;
                if (!TryCaps(path, out var info)) continue;
                if (info.Vid == vid) found.Add(info);
            }
        }
        finally
        {
            Native.SetupDiDestroyDeviceInfoList(set);
        }
        return found;
    }

    // USB interfaces look like vid_054c. Bluetooth HID uses vid&0002054c.
    static bool MatchesVid(string path, ushort vid)
    {
        var hex = vid.ToString("x4");
        return path.Contains($"vid_{hex}", StringComparison.OrdinalIgnoreCase)
            || path.Contains($"vid&0002{hex}", StringComparison.OrdinalIgnoreCase);
    }

    public static IntPtr Open(string path, bool overlapped)
    {
        uint flags = overlapped ? FILE_FLAG_OVERLAPPED : 0;
        var handle = Native.CreateFile(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            IntPtr.Zero, OPEN_EXISTING, flags, IntPtr.Zero);
        if (handle != Invalid) return handle;
        return Native.CreateFile(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            IntPtr.Zero, OPEN_EXISTING, flags, IntPtr.Zero);
    }

    public static void Close(IntPtr handle)
    {
        if (handle != IntPtr.Zero && handle != Invalid) Native.CloseHandle(handle);
    }

    static bool TryCaps(string path, out HidInfo info)
    {
        info = null!;
        var handle = Open(path, false);
        if (handle == Invalid) return false;
        try
        {
            var attr = new HIDD_ATTRIBUTES { Size = Marshal.SizeOf<HIDD_ATTRIBUTES>() };
            if (!Native.HidD_GetAttributes(handle, ref attr)) return false;
            if (!Native.HidD_GetPreparsedData(handle, out var preparsed)) return false;
            try
            {
                var caps = new HIDP_CAPS();
                if (Native.HidP_GetCaps(preparsed, ref caps) != HIDP_STATUS_SUCCESS) return false;
                info = new HidInfo
                {
                    Path = path,
                    Vid = attr.VendorId,
                    Pid = attr.ProductId,
                    UsagePage = caps.UsagePage,
                    Usage = caps.Usage,
                    InputLength = caps.InputReportByteLength,
                    FeatureLength = caps.FeatureReportByteLength,
                };
                return true;
            }
            finally
            {
                Native.HidD_FreePreparsedData(preparsed);
            }
        }
        finally
        {
            Close(handle);
        }
    }

    static string? DetailPath(IntPtr set, ref SP_DEVICE_INTERFACE_DATA data)
    {
        Native.SetupDiGetDeviceInterfaceDetail(set, ref data, IntPtr.Zero, 0, out var required, IntPtr.Zero);
        if (required < 8) return null;
        var buf = Marshal.AllocHGlobal((int)required);
        try
        {
            Marshal.WriteInt32(buf, IntPtr.Size == 8 ? 8 : 6);
            if (!Native.SetupDiGetDeviceInterfaceDetail(set, ref data, buf, required, out _, IntPtr.Zero)) return null;
            return Marshal.PtrToStringUni(buf + 4);
        }
        finally
        {
            Marshal.FreeHGlobal(buf);
        }
    }

    const uint DIGCF_PRESENT = 0x2;
    const uint DIGCF_DEVICEINTERFACE = 0x10;
    const uint GENERIC_READ = 0x80000000;
    const uint GENERIC_WRITE = 0x40000000;
    const uint FILE_SHARE_READ = 1;
    const uint FILE_SHARE_WRITE = 2;
    const uint OPEN_EXISTING = 3;
    const uint FILE_FLAG_OVERLAPPED = 0x40000000;
    const int HIDP_STATUS_SUCCESS = 0x00110000;
    static readonly IntPtr Invalid = new(-1);

    [StructLayout(LayoutKind.Sequential)]
    struct SP_DEVICE_INTERFACE_DATA
    {
        public int cbSize;
        public Guid InterfaceClassGuid;
        public int Flags;
        public IntPtr Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct HIDD_ATTRIBUTES
    {
        public int Size;
        public ushort VendorId;
        public ushort ProductId;
        public ushort VersionNumber;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct HIDP_CAPS
    {
        public ushort Usage;
        public ushort UsagePage;
        public ushort InputReportByteLength;
        public ushort OutputReportByteLength;
        public ushort FeatureReportByteLength;
        ushort R0, R1, R2, R3, R4, R5, R6, R7, R8, R9, R10, R11, R12, R13, R14, R15, R16;
        ushort NumberLinkCollectionNodes;
        ushort NumberInputButtonCaps;
        ushort NumberInputValueCaps;
        ushort NumberInputDataIndices;
        ushort NumberOutputButtonCaps;
        ushort NumberOutputValueCaps;
        ushort NumberOutputDataIndices;
        ushort NumberFeatureButtonCaps;
        ushort NumberFeatureValueCaps;
        ushort NumberFeatureDataIndices;
    }

    static class Native
    {
        [DllImport("hid.dll")] public static extern void HidD_GetHidGuid(out Guid guid);
        [DllImport("hid.dll", SetLastError = true)] public static extern bool HidD_GetAttributes(IntPtr h, ref HIDD_ATTRIBUTES a);
        [DllImport("hid.dll", SetLastError = true)] public static extern bool HidD_GetPreparsedData(IntPtr h, out IntPtr data);
        [DllImport("hid.dll")] public static extern bool HidD_FreePreparsedData(IntPtr data);
        [DllImport("hid.dll")] public static extern int HidP_GetCaps(IntPtr data, ref HIDP_CAPS caps);
        [DllImport("hid.dll", SetLastError = true)] public static extern bool HidD_SetFeature(IntPtr h, byte[] b, int len);
        [DllImport("hid.dll", SetLastError = true)] public static extern bool HidD_GetFeature(IntPtr h, byte[] b, int len);
        [DllImport("hid.dll", SetLastError = true)] public static extern bool HidD_SetNumInputBuffers(IntPtr h, uint n);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern IntPtr SetupDiGetClassDevs(ref Guid cls, string? enumerator, IntPtr hwnd, uint flags);
        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern bool SetupDiEnumDeviceInterfaces(IntPtr set, IntPtr dev, ref Guid cls, uint index, ref SP_DEVICE_INTERFACE_DATA data);
        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr set, ref SP_DEVICE_INTERFACE_DATA data, IntPtr detail, uint size, out uint required, IntPtr devInfo);
        [DllImport("setupapi.dll", SetLastError = true)]
        public static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern IntPtr CreateFile(string name, uint access, uint share, IntPtr sec, uint disp, uint flags, IntPtr template);
        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool CloseHandle(IntPtr h);
        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool ReadFile(IntPtr h, byte[] buf, int n, out int read, ref OVERLAPPED ov);
        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool GetOverlappedResult(IntPtr h, ref OVERLAPPED ov, out int read, bool wait);
        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern bool CancelIoEx(IntPtr h, IntPtr ov);
        [DllImport("kernel32.dll", SetLastError = true)]
        public static extern IntPtr CreateEvent(IntPtr attrs, bool manual, bool initial, string? name);
        [DllImport("kernel32.dll")]
        public static extern uint WaitForSingleObject(IntPtr h, uint ms);
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct OVERLAPPED
    {
        public IntPtr Internal;
        public IntPtr InternalHigh;
        public uint Offset;
        public uint OffsetHigh;
        public IntPtr EventHandle;
    }

    public static bool ReadReport(IntPtr handle, byte[] buffer, int timeoutMs, out int read)
    {
        read = 0;
        Array.Clear(buffer);
        var ev = Native.CreateEvent(IntPtr.Zero, true, false, null);
        if (ev == IntPtr.Zero) return false;
        var ov = new OVERLAPPED { EventHandle = ev };
        bool ok = Native.ReadFile(handle, buffer, buffer.Length, out read, ref ov);
        if (!ok && Marshal.GetLastWin32Error() == 997)
        {
            if (Native.WaitForSingleObject(ev, (uint)timeoutMs) != 0)
            {
                Native.CancelIoEx(handle, IntPtr.Zero);
                Native.WaitForSingleObject(ev, 1000);
                Native.CloseHandle(ev);
                read = 0;
                return false;
            }
            ok = Native.GetOverlappedResult(handle, ref ov, out read, false);
        }
        Native.CloseHandle(ev);
        return ok && read > 0;
    }

    public static bool SetFeature(IntPtr handle, byte[] buffer) => Native.HidD_SetFeature(handle, buffer, buffer.Length);
    public static bool GetFeature(IntPtr handle, byte[] buffer) => Native.HidD_GetFeature(handle, buffer, buffer.Length);
    public static void SetInputBuffers(IntPtr handle, uint n) => Native.HidD_SetNumInputBuffers(handle, n);
}
