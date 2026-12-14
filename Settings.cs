using System.Text.Json;

namespace TaskbarBattery;

sealed class AppSettings
{
    public bool DualsenseBluetoothBattery { get; set; } = true;
    public string Style { get; set; } = "icon";
    public bool DimSleeping { get; set; } = true;
    public bool ShowPercentSign { get; set; } = true;
    public bool BrandColors { get; set; } = true;
    public bool TextBackdrop { get; set; }
    public int PollSeconds { get; set; } = 15;
    public bool ShowDisconnected { get; set; }
    public int Along { get; set; } = -1;
    public string Monitor { get; set; } = "main";
    public List<string> Hidden { get; set; } = [];
    public Dictionary<string, string> Aliases { get; set; } = new();
    public int DefaultAlert { get; set; } = 20;
    public bool AlertAgain { get; set; } = true;
    public bool NotifyFull { get; set; } = true;
    public Dictionary<string, int> AlertThresholds { get; set; } = new();
    public bool RecordHistory { get; set; } = true;
    public int IdleDisconnectMinutes { get; set; }
    public List<string> NeverIdle { get; set; } = [];
    public bool NowPlaying { get; set; }
    public bool MicInWidget { get; set; }
    public bool MicHotkeys { get; set; }
}

static class Settings
{
    static readonly object Gate = new();
    static readonly JsonSerializerOptions Opt = new()
    {
        WriteIndented = true,
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
    };

    public static AppSettings Current { get; private set; } = new();
    public static event Action? Changed;

    public static void Load()
    {
        lock (Gate)
        {
            try
            {
                if (File.Exists(Paths.Config))
                    Current = JsonSerializer.Deserialize<AppSettings>(File.ReadAllText(Paths.Config), Opt) ?? new();
                else
                    Write();
            }
            catch (Exception ex)
            {
                Log.Write("config: " + ex.Message);
                Current = new();
            }
            Current.Hidden ??= [];
            Current.Aliases ??= new();
            Current.AlertThresholds ??= new();
            Current.NeverIdle ??= [];
            if (string.IsNullOrWhiteSpace(Current.Style)) Current.Style = "icon";
            if (Current.PollSeconds < 5) Current.PollSeconds = 15;
            if (string.IsNullOrWhiteSpace(Current.Monitor)) Current.Monitor = "main";
        }
    }

    public static void Update(Action<AppSettings> edit)
    {
        Action? changed;
        lock (Gate)
        {
            edit(Current);
            Write();
            changed = Changed;
        }
        changed?.Invoke();
    }

    static void Write()
    {
        Directory.CreateDirectory(Paths.Dir);
        File.WriteAllText(Paths.Config, JsonSerializer.Serialize(Current, Opt));
    }

    public static string NameOf(DeviceView device)
    {
        if (Current.Aliases.TryGetValue(device.Key, out var name) && !string.IsNullOrWhiteSpace(name))
            return name;
        return device.Name;
    }

    public static int AlertFor(string key) =>
        Current.AlertThresholds.TryGetValue(key, out var n) ? n : Current.DefaultAlert;
}
