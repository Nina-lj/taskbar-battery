using System.Text.Json;

namespace TaskbarBattery;

static class DualSenseWatcher
{
    const ushort Vid = 0x054C;
    const ushort DualSense = 0x0CE6;
    static readonly HashSet<string> Enhanced = new(StringComparer.OrdinalIgnoreCase);
    static bool _loggedMiss;

    public static List<DeviceView> Read()
    {
        var cols = HidDevices.Enumerate(Vid)
            .Where(d => d.Pid == DualSense && d.UsagePage == 0x01 && d.Usage == 0x05)
            .OrderByDescending(d => d.InputLength)
            .ToList();
        if (cols.Count == 0)
        {
            if (_loggedMiss) return [];
            _loggedMiss = true;
            var seen = HidDevices.Enumerate(Vid);
            Log.Write("dualsense: no gamepad collection, hid=" + seen.Count);
            foreach (var path in HidDevices.PathsContaining("00001124").Take(8))
                Log.Write("  path " + path);
            foreach (var d in seen)
                Log.Write($"  pid={d.Pid:X4} page={d.UsagePage:X4} usage={d.Usage:X4} in={d.InputLength} bt={d.Bluetooth} {d.Path}");
            return [];
        }
        _loggedMiss = false;

        var col = cols[0];
        bool bluetooth = col.Bluetooth || col.InputLength > 64;
        var handle = HidDevices.Open(col.Path, overlapped: true);
        if (handle == new IntPtr(-1))
        {
            Log.Write("dualsense open failed");
            return [Device("DualSense", null, false, false, false, bluetooth ? "Bluetooth" : "USB")];
        }
        try
        {
            HidDevices.SetInputBuffers(handle, 32);
            if (TryReadLevel(handle, bluetooth, out var percent, out var charging, out var full))
                return [Device("DualSense", percent, charging, full, true, bluetooth ? "Bluetooth" : "USB")];

            if (bluetooth && WantFullReport() && Enhanced.Add(col.Path))
            {
                RequestFullReports(handle);
                if (TryReadLevel(handle, bluetooth, out percent, out charging, out full))
                    return [Device("DualSense", percent, charging, full, true, "Bluetooth")];
            }

            return [Device("DualSense", null, false, false, false, bluetooth ? "Bluetooth" : "USB")];
        }
        finally
        {
            HidDevices.Close(handle);
        }
    }

    static bool TryReadLevel(IntPtr handle, bool bluetooth, out int percent, out bool charging, out bool full)
    {
        percent = 0;
        charging = false;
        full = false;
        var buf = new byte[128];
        for (int i = 0; i < 6; i++)
        {
            if (!HidDevices.ReadReport(handle, buf, 80, out var n)) continue;
            if (!TryParse(buf, n, bluetooth, out percent, out charging, out full)) continue;
            NoteInput(buf, n);
            Activity.See("dualsense");
            Log.Write($"dualsense {percent}% charging={charging} full={full} report=0x{buf[0]:X2} len={n}");
            return true;
        }
        return false;
    }

    // Sticks and buttons only. Gyro bytes sit later in the report and must not count as input.
    static void NoteInput(byte[] buf, int n)
    {
        int o = buf[0] == 0x31 ? 2 : 0;
        if (n < o + 10) return;
        bool stick = false;
        for (int i = 0; i < 4; i++)
            if (Math.Abs(buf[o + 1 + i] - 128) > 24) stick = true;
        int face = buf[o + 8];
        bool buttons = (face & 0x0F) != 8 || (face & 0xF0) != 0 || buf[o + 9] != 0;
        bool triggers = buf[o + 5] > 10 || buf[o + 6] > 10;
        if (stick || buttons || triggers) Activity.Touch("dualsense");
    }

    // USB report 0x01 byte 53, Bluetooth report 0x31 byte 54.
    // Low nibble is 0-10. High nibble 1 = charging, 2 = full and still powered.
    public static bool TryParse(byte[] report, int length, bool bluetooth, out int percent, out bool charging, out bool full)
    {
        percent = 0;
        charging = false;
        full = false;
        if (length < 10) return false;
        int at = report[0] == 0x01 ? 53 : report[0] == 0x31 ? 54 : -1;
        if (at < 0 || length <= at || (bluetooth && report[0] == 0x01)) return false;
        int level = report[at] & 0x0F;
        int state = report[at] >> 4;
        if (level > 10) return false;
        percent = Math.Clamp(level * 10 + 5, 0, 100);
        charging = state is 0x1 or 0x2;
        full = state == 0x2;
        if (full) percent = 100;
        return true;
    }

    static void RequestFullReports(IntPtr handle)
    {
        foreach (var size in new[] { 64, 48, 41 })
        {
            var feature = new byte[size];
            feature[0] = 0x05;
            if (HidDevices.GetFeature(handle, feature))
            {
                Log.Write("dualsense switched to full reports");
                return;
            }
        }
        Log.Write("dualsense feature 0x05 failed");
    }

    static bool WantFullReport() => Settings.Current.DualsenseBluetoothBattery;

    static DeviceView Device(string name, int? percent, bool charging, bool full, bool live, string via) => new()
    {
        Key = "dualsense",
        Name = name,
        Kind = "dualsense",
        Percent = percent,
        Charging = charging,
        Full = full,
        Live = live,
        Via = via,
    };
}
