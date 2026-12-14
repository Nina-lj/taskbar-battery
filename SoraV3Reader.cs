namespace TaskbarBattery;

static class SoraV3Reader
{
    const ushort Vid = 0x093A;
    const ushort Receiver = 0xEB02;
    const ushort Cable = 0xE010;
    const byte ReportId = 0x06;
    const byte CmdBattery = 0x12;
    const byte CmdCharging = 0x11;
    const int AsleepKeepSec = 1800;

    static int? _lastPercent;
    static bool _lastCharging;
    static DateTime _lastAt;
    static string _lastVia = "";
    static bool _loaded;

    public static List<DeviceView> Read()
    {
        Load();
        var cols = HidDevices.Enumerate(Vid)
            .Where(d => d.UsagePage == 0xFF01 && d.Usage == 0x0001 && (d.Pid == Cable || d.Pid == Receiver))
            .OrderBy(d => d.Pid == Cable ? 0 : 1)
            .ToList();
        if (cols.Count == 0) return [];

        foreach (var col in cols)
        {
            if (!TryRead(col, out var percent, out var charging)) continue;
            _lastPercent = percent;
            _lastCharging = charging;
            _lastAt = DateTime.UtcNow;
            _lastVia = col.Pid == Cable ? "USB" : "2.4 GHz";
            Save();
            Log.Write($"sora {percent}% charging={charging} via={_lastVia}");
            return [View(percent, charging, true, _lastVia)];
        }

        if (_lastPercent is int kept && (DateTime.UtcNow - _lastAt).TotalSeconds < AsleepKeepSec)
            return [View(kept, false, false, _lastVia)];

        return [View(null, false, false, cols[0].Pid == Cable ? "USB" : "2.4 GHz")];
    }

    static void Load()
    {
        if (_loaded) return;
        _loaded = true;
        try
        {
            var path = Path.Combine(Paths.Dir, "sora.json");
            if (!File.Exists(path))
            {
                RecoverFromLog(path);
                return;
            }
            var cache = System.Text.Json.JsonSerializer.Deserialize<SoraCache>(File.ReadAllText(path));
            if (cache == null) return;
            _lastPercent = cache.Percent;
            _lastCharging = cache.Charging;
            _lastVia = cache.Via ?? "";
            _lastAt = cache.At;
        }
        catch (Exception ex)
        {
            Log.Write("sora cache: " + ex.Message);
        }
    }

    static void RecoverFromLog(string path)
    {
        if (!File.Exists(Paths.LogFile)) return;
        string? last = null;
        foreach (var line in File.ReadLines(Paths.LogFile))
            if (line.Contains("sora ", StringComparison.Ordinal) && line.Contains('%')) last = line;
        if (last == null) return;
        var match = System.Text.RegularExpressions.Regex.Match(last,
            @"^(?<t>\d\d:\d\d:\d\d) sora (?<p>\d+)% charging=(?<c>True|False) via=(?<v>.+)$");
        if (!match.Success) return;
        _lastPercent = int.Parse(match.Groups["p"].Value);
        _lastCharging = match.Groups["c"].Value == "True";
        _lastVia = match.Groups["v"].Value;
        _lastAt = DateTime.Today.Add(TimeSpan.Parse(match.Groups["t"].Value)).ToUniversalTime();
        Save(path);
    }

    static void Save(string? path = null)
    {
        if (_lastPercent is not int percent) return;
        try
        {
            var file = path ?? Path.Combine(Paths.Dir, "sora.json");
            var json = System.Text.Json.JsonSerializer.Serialize(new SoraCache
            {
                Percent = percent,
                Charging = _lastCharging,
                Via = _lastVia,
                At = _lastAt.Kind == DateTimeKind.Utc ? _lastAt : _lastAt.ToUniversalTime(),
            });
            File.WriteAllText(file, json);
        }
        catch (Exception ex)
        {
            Log.Write("sora cache: " + ex.Message);
        }
    }

    sealed class SoraCache
    {
        public int Percent { get; set; }
        public bool Charging { get; set; }
        public string? Via { get; set; }
        public DateTime At { get; set; }
    }

    static DeviceView View(int? percent, bool charging, bool live, string via) => new()
    {
        Key = "sora-v3",
        Name = "Sora V3",
        Kind = "mouse",
        Percent = percent,
        Charging = charging,
        Full = charging && percent == 100,
        Live = live,
        Via = via,
    };

    // Feature report 6, 16 bytes including the report id.
    // [0]=0x06 [1]=command [4]=0x01 (read). Reply value is byte 8 when byte 1 echoes the command.
    static bool TryRead(HidInfo col, out int percent, out bool charging)
    {
        percent = 0;
        charging = false;
        var handle = HidDevices.Open(col.Path, overlapped: false);
        if (handle == new IntPtr(-1))
        {
            Log.Write("sora open failed " + MarshalError());
            return false;
        }
        try
        {
            if (Query(handle, col.FeatureLength, CmdBattery) is not int level || level is < 0 or > 100)
                return false;
            percent = level;
            if (Query(handle, col.FeatureLength, CmdCharging) is int flag)
                charging = flag != 0;
            return true;
        }
        finally
        {
            HidDevices.Close(handle);
        }
    }

    static int? Query(IntPtr handle, int featureLength, byte command)
    {
        int size = featureLength >= 16 && featureLength <= 64 ? featureLength : 16;
        var packet = new byte[size];
        packet[0] = ReportId;
        packet[1] = command;
        packet[4] = 0x01;
        for (int attempt = 0; attempt < 4; attempt++)
        {
            if (!HidDevices.SetFeature(handle, packet)) return null;
            Thread.Sleep(attempt == 0 ? 30 : 60);
            var reply = new byte[size];
            reply[0] = ReportId;
            if (!HidDevices.GetFeature(handle, reply)) continue;
            if (reply.Length >= 9 && reply[0] == ReportId && reply[1] == command)
                return reply[8];
        }
        return null;
    }

    static string MarshalError() => "win32=" + System.Runtime.InteropServices.Marshal.GetLastWin32Error();
}
