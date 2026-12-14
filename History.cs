namespace TaskbarBattery;

readonly record struct Sample(DateTime At, string Key, int Percent, bool Charging);

static class History
{
    static readonly object Gate = new();
    static readonly Dictionary<string, Sample> Last = new();
    static bool _loaded;
    static DateTime _pruned;

    public static void Observe(IReadOnlyList<DeviceView> devices)
    {
        if (!Settings.Current.RecordHistory) return;
        lock (Gate)
        {
            Load();
            var now = DateTime.UtcNow;
            foreach (var device in devices)
            {
                if (!device.Live || device.Offline || device.Percent is not int percent) continue;
                Last.TryGetValue(device.Key, out var prev);
                bool flip = prev.At != default && prev.Charging != device.Charging && (now - prev.At).TotalSeconds >= 60;
                bool due = prev.At == default || (now - prev.At).TotalMinutes >= 30;
                if (!due && !flip) continue;
                var sample = new Sample(now, device.Key, percent, device.Charging);
                Last[device.Key] = sample;
                File.AppendAllText(Paths.HistoryFile, $"{now:o}\t{device.Key}\t{percent}\t{(device.Charging ? 1 : 0)}\n");
            }
            if ((now - _pruned).TotalHours >= 6)
            {
                _pruned = now;
                Prune();
            }
        }
    }

    public static List<Sample> Read(string? key, TimeSpan range)
    {
        lock (Gate)
        {
            Load();
            var from = DateTime.UtcNow - range;
            var list = new List<Sample>();
            if (!File.Exists(Paths.HistoryFile)) return list;
            foreach (var line in File.ReadLines(Paths.HistoryFile))
            {
                var parts = line.Split('\t');
                if (parts.Length < 4 || !DateTime.TryParse(parts[0], null, System.Globalization.DateTimeStyles.RoundtripKind, out var at))
                    continue;
                if (at < from) continue;
                if (!string.IsNullOrEmpty(key) && !string.Equals(parts[1], key, StringComparison.Ordinal)) continue;
                if (!int.TryParse(parts[2], out var percent)) continue;
                list.Add(new Sample(at, parts[1], percent, parts[3] == "1"));
            }
            return list;
        }
    }

    public static void Clear(string? key)
    {
        lock (Gate)
        {
            if (string.IsNullOrEmpty(key) || !File.Exists(Paths.HistoryFile))
            {
                if (File.Exists(Paths.HistoryFile)) File.Delete(Paths.HistoryFile);
                Last.Clear();
                return;
            }
            var keep = File.ReadAllLines(Paths.HistoryFile).Where(line =>
            {
                var parts = line.Split('\t');
                return parts.Length > 1 && !string.Equals(parts[1], key, StringComparison.Ordinal);
            });
            File.WriteAllLines(Paths.HistoryFile, keep);
            Last.Remove(key);
        }
    }

    static void Load()
    {
        if (_loaded) return;
        _loaded = true;
        Directory.CreateDirectory(Paths.Dir);
        if (!File.Exists(Paths.HistoryFile)) return;
        foreach (var line in File.ReadLines(Paths.HistoryFile))
        {
            var parts = line.Split('\t');
            if (parts.Length < 4 || !DateTime.TryParse(parts[0], null, System.Globalization.DateTimeStyles.RoundtripKind, out var at))
                continue;
            if (!int.TryParse(parts[2], out var percent)) continue;
            Last[parts[1]] = new Sample(at, parts[1], percent, parts[3] == "1");
        }
    }

    static void Prune()
    {
        if (!File.Exists(Paths.HistoryFile)) return;
        var from = DateTime.UtcNow.AddDays(-30);
        var keep = new List<string>();
        foreach (var line in File.ReadLines(Paths.HistoryFile))
        {
            var parts = line.Split('\t');
            if (parts.Length < 4 || !DateTime.TryParse(parts[0], null, System.Globalization.DateTimeStyles.RoundtripKind, out var at))
                continue;
            if (at >= from) keep.Add(line);
        }
        File.WriteAllLines(Paths.HistoryFile, keep);
    }
}

static class Alerts
{
    static readonly Dictionary<string, bool> CanAlert = new();
    static readonly HashSet<string> FullNotified = [];
    static readonly HashSet<string> Hit10 = [];
    static readonly HashSet<string> Hit5 = [];

    public static void Observe(IReadOnlyList<DeviceView> devices)
    {
        var hidden = new HashSet<string>(Settings.Current.Hidden ?? [], StringComparer.Ordinal);
        foreach (var device in devices)
        {
            if (!device.Live || device.Offline || hidden.Contains(device.Key) || device.Percent is not int percent)
                continue;
            int threshold = Settings.AlertFor(device.Key);
            if (device.Charging)
            {
                CanAlert[device.Key] = true;
                Hit10.Remove(device.Key);
                Hit5.Remove(device.Key);
                if (Settings.Current.NotifyFull && (device.Full || percent >= 100) && FullNotified.Add(device.Key))
                    Toasts.Show(Settings.NameOf(device), "已充满");
                continue;
            }
            FullNotified.Remove(device.Key);
            bool can = !CanAlert.TryGetValue(device.Key, out var armed) || armed;
            if (threshold > 0 && percent > threshold + 10)
            {
                CanAlert[device.Key] = true;
                can = true;
            }
            if (threshold > 0 && percent <= threshold && can)
            {
                CanAlert[device.Key] = false;
                Toasts.Show(Settings.NameOf(device), $"电量 {percent}%");
            }
            if (!Settings.Current.AlertAgain) continue;
            if (threshold > 10 && percent <= 10 && Hit10.Add(device.Key))
                Toasts.Show(Settings.NameOf(device), "电量 10%");
            if (percent <= 5 && Hit5.Add(device.Key))
                Toasts.Show(Settings.NameOf(device), "电量 5%");
        }
    }
}

static class Toasts
{
    public static Action<string, string>? ShowTip;
    public static void Show(string title, string body) => ShowTip?.Invoke(title, body);
}
