using System.Runtime.InteropServices;

namespace TaskbarBattery;

static class Os
{
    public static bool Windows11 { get; } = Build() >= 22000;

    // Fluent Icons ship with Windows 11. The same private-use codepoints exist in MDL2 on Windows 10.
    public static string IconFont { get; } = Windows11 ? "Segoe Fluent Icons" : "Segoe MDL2 Assets";

    static int Build()
    {
        var info = new OsVersion { dwOSVersionInfoSize = Marshal.SizeOf<OsVersion>() };
        RtlGetVersion(ref info);
        return info.dwBuildNumber;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct OsVersion
    {
        public int dwOSVersionInfoSize;
        public int dwMajorVersion;
        public int dwMinorVersion;
        public int dwBuildNumber;
        public int dwPlatformId;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string szCSDVersion;
    }

    [DllImport("ntdll.dll")]
    static extern int RtlGetVersion(ref OsVersion info);
}
