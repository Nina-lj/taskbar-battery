using System.Diagnostics;
using System.Text;
using System.Text.Json;

namespace TaskbarBattery;

// BatteryHub 1.1.4's own poll (every vendor driver), via `BatteryHub.exe --json`.
static class HubBattery
{
    public static bool Available => Exe() != null;

    public static List<DeviceView> Read()
    {
        string? exe = Exe();
        if (exe == null) return [];
        try
        {
            using var proc = new Process();
            proc.StartInfo = new ProcessStartInfo
            {
                FileName = exe,
                Arguments = "--json",
                WorkingDirectory = Path.GetDirectoryName(exe)!,
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                StandardOutputEncoding = Encoding.UTF8,
            };
            proc.Start();
            var stdout = proc.StandardOutput.ReadToEndAsync();
            var stderr = proc.StandardError.ReadToEndAsync();
            if (!proc.WaitForExit(30000))
            {
                try { proc.Kill(true); } catch { /* already gone */ }
                Log.Write("hub: timeout");
                return [];
            }
            string err = stderr.GetAwaiter().GetResult();
            if (proc.ExitCode != 0 && err.Length > 0) Log.Write("hub: " + err.Trim());
            return Parse(stdout.GetAwaiter().GetResult());
        }
        catch (Exception ex)
        {
            Log.Write("hub: " + ex.Message);
            return [];
        }
    }

    public static List<DeviceView> Merge(IEnumerable<DeviceView> keep, IEnumerable<DeviceView> extra)
    {
        var list = keep.ToList();
        foreach (var device in extra)
        {
            if (list.Any(have => have.Key == device.Key || Overlap(have.Name, device.Name))) continue;
            list.Add(device);
        }
        return list;
    }

    static bool Overlap(string left, string right) =>
        left.Length >= 3 && right.Length >= 3 &&
        (left.Contains(right, StringComparison.OrdinalIgnoreCase) || right.Contains(left, StringComparison.OrdinalIgnoreCase));

    static List<DeviceView> Parse(string json)
    {
        var found = new List<DeviceView>();
        if (string.IsNullOrWhiteSpace(json)) return found;
        using var doc = JsonDocument.Parse(json);
        foreach (var item in doc.RootElement.EnumerateArray())
        {
            bool connected = Bool(item, "connected", true);
            bool asleep = Bool(item, "asleep");
            bool charging = Bool(item, "charging");
            int raw = Int(item, "percent", -1);
            int? percent = raw is >= 0 and <= 100 ? raw : Coarse(Str(item, "level"));
            if (!connected && percent == null) continue;
            string kind = Str(item, "kind") switch
            {
                "mouse" => "mouse",
                "keyboard" => "keyboard",
                "headset" or "speaker" or "microphone" => "headset",
                "gamepad" => "gamepad",
                _ => "bluetooth",
            };
            string detail = Str(item, "detail");
            found.Add(new DeviceView
            {
                Key = "hub-" + Str(item, "key"),
                Name = Str(item, "name"),
                Kind = kind,
                Percent = percent,
                Charging = charging,
                Full = charging && percent >= 100,
                Live = connected && !asleep && percent != null,
                Offline = !connected,
                Via = detail.Length > 0 ? detail : Str(item, "via"),
            });
        }
        return found;
    }

    static int? Coarse(string level) => level.ToLowerInvariant() switch
    {
        "full" => 100,
        "good" => 60,
        "low" => 20,
        "critical" => 5,
        _ => null,
    };

    static string Str(JsonElement item, string name) =>
        item.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.String ? value.GetString() ?? "" : "";

    static int Int(JsonElement item, string name, int fallback) =>
        item.TryGetProperty(name, out var value) && value.TryGetInt32(out int n) ? n : fallback;

    static bool Bool(JsonElement item, string name, bool fallback = false) =>
        item.TryGetProperty(name, out var value) && value.ValueKind is JsonValueKind.True or JsonValueKind.False ? value.GetBoolean() : fallback;

    static string? Exe()
    {
        string beside = Path.Combine(AppContext.BaseDirectory, "BatteryHub.exe");
        if (File.Exists(beside)) return beside;
        string native = Path.Combine(AppContext.BaseDirectory, "native", "BatteryHub.exe");
        return File.Exists(native) ? native : null;
    }
}
