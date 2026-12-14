namespace TaskbarBattery;

sealed class DeviceView
{
    public string Key { get; init; } = "";
    public string Name { get; init; } = "";
    public string Kind { get; init; } = "";
    public int? Percent { get; init; }
    public bool Charging { get; init; }
    public bool Full { get; init; }
    public bool Live { get; init; }
    public bool Offline { get; init; }
    public string Via { get; init; } = "";
}

static class Snapshot
{
    static readonly object Gate = new();
    static List<DeviceView> _hid = [];
    static List<DeviceView> _xbox = [];
    static List<DeviceView> _bluetooth = [];

    public static void SetHid(List<DeviceView> devices)
    {
        lock (Gate)
        {
            _hid = devices;
            Publish();
        }
    }

    public static void SetXbox(List<DeviceView> devices)
    {
        lock (Gate)
        {
            _xbox = devices;
            Publish();
        }
    }

    public static void SetBluetooth(List<DeviceView> devices)
    {
        lock (Gate)
        {
            var known = _hid.Concat(_xbox).ToList();
            _bluetooth = devices.Where(device => !known.Any(other => Overlap(other.Name, device.Name))).ToList();
            Publish();
        }
    }

    static bool Overlap(string left, string right) =>
        left.Length >= 3 && right.Length >= 3 &&
        (left.Contains(right, StringComparison.OrdinalIgnoreCase) || right.Contains(left, StringComparison.OrdinalIgnoreCase));

    static readonly Dictionary<string, DeviceView> Seen = new();

    public static List<DeviceView> Copy()
    {
        lock (Gate) return [.._hid, .._xbox, .._bluetooth];
    }

    public static List<DeviceView> ForStrip()
    {
        var cur = Copy();
        lock (Gate)
        {
            foreach (var device in cur)
                if (device.Key.Length > 0) Seen[device.Key] = device;
        }
        var hidden = new HashSet<string>(Settings.Current.Hidden ?? [], StringComparer.Ordinal);
        var list = new List<DeviceView>();
        foreach (var device in cur)
        {
            if (hidden.Contains(device.Key)) continue;
            list.Add(Alias(device));
        }
        if (!Settings.Current.ShowDisconnected) return list;
        foreach (var old in Seen.Values)
        {
            if (hidden.Contains(old.Key) || cur.Any(c => c.Key == old.Key)) continue;
            list.Add(Alias(new DeviceView
            {
                Key = old.Key,
                Name = old.Name,
                Kind = old.Kind,
                Percent = old.Percent,
                Live = false,
                Offline = true,
                Via = old.Via,
            }));
        }
        return list;
    }

    static DeviceView Alias(DeviceView device)
    {
        string name = Settings.NameOf(device);
        if (name == device.Name) return device;
        return new DeviceView
        {
            Key = device.Key,
            Name = name,
            Kind = device.Kind,
            Percent = device.Percent,
            Charging = device.Charging,
            Full = device.Full,
            Live = device.Live,
            Offline = device.Offline,
            Via = device.Via,
        };
    }

    static void Publish()
    {
        try
        {
            Directory.CreateDirectory(Paths.Dir);
            var json = System.Text.Json.JsonSerializer.Serialize(Copy(), JsonOpts);
            var tmp = Paths.Status + ".tmp";
            File.WriteAllText(tmp, json);
            File.Move(tmp, Paths.Status, true);
        }
        catch (Exception ex)
        {
            Log.Write("status: " + ex.Message);
        }
    }

    static readonly System.Text.Json.JsonSerializerOptions JsonOpts = new() { WriteIndented = true };
}

static class DeviceGlyph
{
    public static char For(DeviceView device) => device.Kind switch
    {
        "mouse" => '\uE962',
        "keyboard" => '\uE765',
        "headset" => '\uE7F6',
        "bluetooth" => '\uE702',
        _ => '\uE7FC',
    };
}

static class Paths
{
    public static string Dir => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "TaskbarBattery");
    public static string LogFile => Path.Combine(Dir, "taskbar-battery.log");
    public static string Status => Path.Combine(Dir, "status.json");
    public static string Config => Path.Combine(Dir, "config.json");
    public static string HistoryFile => Path.Combine(Dir, "battery_history.tsv");
}

static class Log
{
    static readonly object Gate = new();

    public static void Write(string line)
    {
        try
        {
            Directory.CreateDirectory(Paths.Dir);
            var text = DateTime.Now.ToString("HH:mm:ss") + " " + line + Environment.NewLine;
            lock (Gate) File.AppendAllText(Paths.LogFile, text);
        }
        catch { /* logging must not take the poller down */ }
    }
}
