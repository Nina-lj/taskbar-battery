using System.Text.RegularExpressions;

namespace TaskbarBattery;

// Read-only battery queries for devices Windows does not cache a level for.
// Layouts: Logitech HID++ (Solaar), Razer (OpenRazer), SteelSeries (HeadsetControl, rivalcfg),
// Corsair (HeadsetControl, ckb-next), HyperX (HeadsetControl), Glorious (glorious-ctl).
static class VendorBattery
{
    public static List<DeviceView> Read()
    {
        var all = HidDevices.Enumerate();
        var found = new List<DeviceView>();
        var claimed = new HashSet<(ushort Vid, ushort Pid)>();
        var deadline = Environment.TickCount64 + 12000;
        Try("logi", () => ReadLogitech(all, found, claimed, deadline));
        Try("razer", () => ReadRazer(all, found, claimed, deadline));
        Try("glorious", () => ReadGlorious(all, found, claimed, deadline));
        Try("steel", () => ReadSteelSeries(all, found, claimed, deadline));
        Try("corsair", () => ReadCorsair(all, found, claimed, deadline));
        Try("hyperx", () => ReadHyperX(all, found, claimed, deadline));
        Try("hid", () => ReadStandard(all, found, claimed, deadline));
        return found;
    }

    static void Try(string name, Action read)
    {
        try { read(); }
        catch (Exception ex) { Log.Write(name + ": " + ex.Message); }
    }

    static void Add(List<DeviceView> found, DeviceView device) 
    {
        if (device.Percent is < 0 or > 100) return;
        if (found.Any(other => other.Key == device.Key)) return;
        found.Add(device);
    }

    static string KindOf(string name)
    {
        if (Has(name, "headphone", "headset", "earbud", "airpod", "buds", "耳机", "arctis", "cloud", "void", "virtuoso")) return "headset";
        if (Has(name, "keyboard", "键盘")) return "keyboard";
        if (Has(name, "mouse", "鼠标")) return "mouse";
        if (Has(name, "controller", "gamepad", "手柄")) return "gamepad";
        return "bluetooth";
    }

    static bool Has(string name, params string[] words) =>
        words.Any(word => name.Contains(word, StringComparison.OrdinalIgnoreCase));

    static int Clamp(int n) => Math.Clamp(n, 0, 100);

    static int Map(int value, int min, int max)
    {
        if (max <= min) return Clamp(value);
        return Clamp((value - min) * 100 / (max - min));
    }

    static int Iface(string path)
    {
        var match = Regex.Match(path, @"mi_(\d+)", RegexOptions.IgnoreCase);
        return match.Success ? int.Parse(match.Groups[1].Value) : 0;
    }

    static string Physical(string path)
    {
        var text = path.ToLowerInvariant();
        int a = text.IndexOf('#');
        int b = a < 0 ? -1 : text.IndexOf('#', a + 1);
        int end = b < 0 ? -1 : text.IndexOf('#', b + 1);
        if (end < 0) return text;
        var hw = text.Substring(a + 1, b - a - 1);
        var inst = text.Substring(b + 1, end - b - 1);
        int col = hw.IndexOf("&col", StringComparison.Ordinal);
        if (col >= 0 && col + 6 <= hw.Length) hw = hw.Remove(col, 6);
        int amp = inst.LastIndexOf('&');
        if (amp >= 0) inst = inst.Remove(amp);
        return hw + "#" + inst;
    }

    sealed class Link : IDisposable
    {
        IntPtr _handle = new(-1);
        readonly byte[] _scratch = new byte[128];
        public bool Ok => _handle != new IntPtr(-1);

        public bool Open(HidInfo info, bool overlapped)
        {
            _handle = HidDevices.Open(info.Path, overlapped);
            return Ok;
        }

        public void Drain() => HidDevices.Flush(_handle, _scratch);

        public bool Write(byte[] request, int outputLength)
        {
            var buffer = request;
            if (outputLength > request.Length)
            {
                buffer = new byte[outputLength];
                Buffer.BlockCopy(request, 0, buffer, 0, request.Length);
            }
            HidDevices.Flush(_handle, _scratch);
            return HidDevices.WriteReport(_handle, buffer);
        }

        public bool Read(byte[] buffer, int timeoutMs) => HidDevices.ReadReport(_handle, buffer, timeoutMs, out _);
        public bool SetFeature(byte[] buffer) => HidDevices.SetFeature(_handle, buffer);
        public bool GetFeature(byte[] buffer) => HidDevices.GetFeature(_handle, buffer);

        public byte[]? Ask(byte[] request, int outputLength, int timeoutMs, Func<byte[], bool> match)
        {
            if (!Write(request, outputLength)) return null;
            var buffer = new byte[Math.Max(outputLength, 96)];
            long end = Environment.TickCount64 + timeoutMs;
            while (Environment.TickCount64 < end)
            {
                int left = (int)(end - Environment.TickCount64);
                if (left <= 0 || !Read(buffer, Math.Min(left, 200))) continue;
                if (match(buffer)) return buffer;
            }
            return null;
        }

        public void Dispose() => HidDevices.Close(_handle);
    }

    // ---- Logitech HID++ ------------------------------------------------------------------------

    static void ReadLogitech(List<HidInfo> all, List<DeviceView> found, HashSet<(ushort, ushort)> claimed, long deadline)
    {
        foreach (var pid in all.Where(c => c.Vid == 0x046D).Select(c => c.Pid).Distinct())
        {
            if (Environment.TickCount64 > deadline) return;
            bool passthrough = pid == 0xC54F;
            var cols = all.Where(c => c.Vid == 0x046D && c.Pid == pid).ToList();
            var shorts = cols.Where(c => c.OutputLength == 7 && ((c.UsagePage == 0xFF00 && c.Usage == 0x0001) || (passthrough && c.UsagePage == 0xFF43 && c.Usage == 0x0301))).ToList();
            var longs = cols.Where(c => c.OutputLength == 20 && ((c.UsagePage == 0xFF00 && c.Usage == 0x0002) || (c.UsagePage == 0xFF43 && (c.Usage == 0x0202 || (passthrough && c.Usage == 0x0302))))).ToList();
            var groups = shorts.Concat(longs).Select(c => Physical(c.Path)).Distinct().ToList();
            bool any = false;
            for (int g = 0; g < groups.Count; g++)
            {
                var groupShort = shorts.Where(c => Physical(c.Path) == groups[g]).ToList();
                var groupLong = longs.Where(c => Physical(c.Path) == groups[g]).ToList();
                if (PollLogitech(pid, groupShort, groupLong, g == 0 ? "" : "#" + (g + 1), passthrough, found)) any = true;
            }
            if (any) claimed.Add((0x046D, pid));
        }
    }

    static bool PollLogitech(ushort pid, List<HidInfo> shorts, List<HidInfo> longs, string suffix, bool passthrough, List<DeviceView> found)
    {
        if (shorts.Count == 0 && longs.Count == 0) return false;
        using var link = new Hidpp();
        if (!link.Open(shorts.FirstOrDefault(), longs.FirstOrDefault())) return false;
        var sample = longs.FirstOrDefault() ?? shorts[0];
        string product = sample.Product;
        bool receiver = product.Contains("Receiver", StringComparison.OrdinalIgnoreCase);
        string path = sample.Path.ToLowerInvariant();
        bool bluetooth = path.Contains("{00001812-") || path.Contains("{00001124-");
        byte[] indices = passthrough ? [1]
            : bluetooth || (!receiver && link.Ping(0xFF, 400, out var ver) && ver >= 2) ? [(byte)0xFF]
            : [1, 2, 3, 4, 5, 6];
        bool any = false;
        foreach (byte index in indices)
        {
            int ping = link.PingResult(index, index == 0xFF ? 400 : 700, out byte err, out byte proto);
            if (ping == 1 && proto >= 2)
            {
                var device = new DeviceView
                {
                    Key = "logi:" + pid.ToString("X4") + suffix + ":" + index,
                    Name = index == 0xFF && product.Length > 0 ? product : "Logitech 无线设备",
                    Via = index == 0xFF ? "USB / 蓝牙" : "罗技接收器",
                    Live = true,
                };
                link.ReadName(index, device, out string named, out string kind);
                if (named.Length > 0) device = Rename(device, named);
                if (kind.Length > 0) device = Rekind(device, kind);
                if (!link.ReadBattery20(index, pid, out int percent, out bool charging, out bool full)) continue;
                string unit = link.UnitId(index);
                if (unit.Length > 0) device = Rekey(device, "logi:unit:" + unit);
                if (device.Kind.Length == 0 || device.Kind == "bluetooth") device = Rekind(device, KindOf(device.Name));
                Add(found, WithLevel(device, percent, charging, full));
                any = true;
            }
            else if (ping == 0 && err == 0x01 && link.ReadBattery10(index, out int percent, out bool charging))
            {
                Add(found, new DeviceView
                {
                    Key = "logi:" + pid.ToString("X4") + suffix + ":" + index,
                    Name = product.Length > 0 ? product : "Logitech 无线设备",
                    Kind = KindOf(product),
                    Percent = percent,
                    Charging = charging,
                    Live = true,
                    Via = "罗技接收器",
                });
                any = true;
            }
        }
        return any;
    }

    static DeviceView Rename(DeviceView device, string name) => new()
    {
        Key = device.Key, Name = name, Kind = device.Kind, Via = device.Via, Live = true,
    };

    static DeviceView Rekind(DeviceView device, string kind) => new()
    {
        Key = device.Key, Name = device.Name, Kind = kind, Via = device.Via, Live = true,
    };

    static DeviceView Rekey(DeviceView device, string key) => new()
    {
        Key = key, Name = device.Name, Kind = device.Kind, Via = device.Via, Live = true,
    };

    static DeviceView WithLevel(DeviceView device, int percent, bool charging, bool full) => new()
    {
        Key = device.Key,
        Name = device.Name,
        Kind = device.Kind.Length == 0 ? KindOf(device.Name) : device.Kind,
        Percent = percent,
        Charging = charging,
        Full = full,
        Live = true,
        Via = device.Via,
    };

    sealed class Hidpp : IDisposable
    {
        const byte Sw = 0x0D;
        Link? _short;
        Link? _long;

        public bool Open(HidInfo? shortCol, HidInfo? longCol)
        {
            if (shortCol != null)
            {
                _short = new Link();
                if (!_short.Open(shortCol, true)) { _short.Dispose(); _short = null; }
            }
            if (longCol != null)
            {
                _long = new Link();
                if (!_long.Open(longCol, true)) { _long.Dispose(); _long = null; }
            }
            return _short != null || _long != null;
        }

        public bool Ping(byte index, int timeoutMs, out byte proto)
        {
            proto = 0;
            return PingResult(index, timeoutMs, out _, out proto) == 1;
        }

        public int PingResult(byte index, int timeoutMs, out byte err, out byte proto)
        {
            err = 0;
            proto = 0;
            int rc = Request(index, 0x00, (byte)(0x10 | Sw), [0, 0, 0x5A], false, timeoutMs, out var payload, out err);
            if (rc == 1 && payload.Length >= 1) proto = payload[0];
            return rc;
        }

        public bool ReadBattery20(byte index, ushort pid, out int percent, out bool charging, out bool full)
        {
            percent = -1;
            charging = false;
            full = false;
            if (Feature(index, 0x1004) is byte unified && Call(index, unified, 1, [], out var p) && p.Length >= 3)
            {
                int soc = p[0], level = p[1], state = p[2];
                percent = soc is > 0 and <= 100 ? soc : (level & 8) != 0 ? 100 : (level & 4) != 0 ? 60 : (level & 2) != 0 ? 20 : 5;
                charging = state is 1 or 2 or 3;
                full = state == 3;
                return percent is >= 0 and <= 100;
            }
            if (Feature(index, 0x1000) is byte status && Call(index, status, 0, [], out p) && p.Length >= 3)
            {
                int state = p[2];
                charging = state is >= 1 and <= 4;
                full = state == 3;
                percent = p[0] <= 100 ? p[0] : -1;
                if (percent == 0 && state == 3) percent = 100;
                return percent is >= 0 and <= 100;
            }
            if (Feature(index, 0x1001) is byte voltage && Call(index, voltage, 0, [], out p) && p.Length >= 3)
            {
                int mv = (p[0] << 8) | p[1];
                charging = (p[2] & 0x80) != 0;
                if (mv == 0) return false;
                percent = LiIon(mv);
                return true;
            }
            if (Feature(index, 0x1F20) is byte adc && Call(index, adc, 0, [], out p) && p.Length >= 3)
            {
                int mv = (p[0] << 8) | p[1];
                charging = p[2] == 0x03;
                if (mv == 0) return false;
                percent = HeadsetVolts(pid, mv);
                return true;
            }
            return false;
        }

        public bool ReadBattery10(byte index, out int percent, out bool charging)
        {
            percent = -1;
            charging = false;
            if (Request(index, 0x81, 0x0D, [], true, 400, out var p, out _) == 1 && p.Length >= 3 && p[0] is > 0 and <= 100)
            {
                percent = p[0];
                charging = p[2] is >= 0x21 and <= 0x26;
                return true;
            }
            if (Request(index, 0x81, 0x07, [], true, 400, out p, out _) == 1 && p.Length >= 2 && p[0] > 0)
            {
                int[] steps = [0, 5, 10, 20, 35, 50, 75, 100];
                percent = steps[Math.Min(p[0], (byte)7)];
                charging = p[1] is >= 0x21 and <= 0x26;
                return true;
            }
            return false;
        }

        public void ReadName(byte index, DeviceView device, out string name, out string kind)
        {
            name = "";
            kind = "";
            if (Feature(index, 0x0005) is not byte feature) return;
            if (!Call(index, feature, 0, [], out var p) || p.Length == 0) return;
            int len = p[0];
            var text = new List<byte>();
            while (text.Count < len)
            {
                if (!Call(index, feature, 1, [(byte)text.Count], out p) || p.Length == 0) break;
                int before = text.Count;
                foreach (byte ch in p)
                {
                    if (text.Count >= len || ch == 0) break;
                    text.Add(ch);
                }
                if (text.Count == before) break;
            }
            if (text.Count > 0)
            {
                string raw = System.Text.Encoding.ASCII.GetString(text.ToArray());
                name = raw.StartsWith("Logitech", StringComparison.OrdinalIgnoreCase) || raw.StartsWith("G ", StringComparison.Ordinal) || raw.StartsWith("MX", StringComparison.Ordinal)
                    ? raw : "Logitech " + raw;
            }
            if (Call(index, feature, 2, [], out p) && p.Length > 0)
                kind = p[0] switch
                {
                    0x00 or 0x02 => "keyboard",
                    0x03 or 0x04 or 0x05 => "mouse",
                    0x08 => "headset",
                    0x0B or 0x0C => "gamepad",
                    _ => KindOf(name.Length > 0 ? name : device.Name),
                };
        }

        public string UnitId(byte index)
        {
            if (Feature(index, 0x0003) is not byte feature) return "";
            if (!Call(index, feature, 0, [], out var p) || p.Length < 5) return "";
            if (p[1] == 0 && p[2] == 0 && p[3] == 0 && p[4] == 0) return "";
            return ((p[1] << 8) | p[2]).ToString("X4") + ((p[3] << 8) | p[4]).ToString("X4");
        }

        byte? Feature(byte index, ushort id)
        {
            if (!Call(index, 0, 0, [(byte)(id >> 8), (byte)id], out var p) || p.Length == 0 || p[0] == 0) return null;
            return p[0];
        }

        bool Call(byte index, byte feature, byte fn, byte[] args, out byte[] payload) =>
            Request(index, feature, (byte)((fn << 4) | Sw), args, false, 500, out payload, out _) == 1;

        int Request(byte index, byte b2, byte b3, byte[] args, bool forceShort, int timeoutMs, out byte[] payload, out byte err)
        {
            payload = [];
            err = 0;
            bool useLong = _long != null && !forceShort;
            var link = useLong ? _long : _short;
            if (link == null) return -1;
            var msg = new byte[useLong ? 20 : 7];
            msg[0] = useLong ? (byte)0x11 : (byte)0x10;
            msg[1] = index;
            msg[2] = b2;
            msg[3] = b3;
            for (int i = 0; i < args.Length && 4 + i < msg.Length; i++) msg[4 + i] = args[i];
            _short?.Drain();
            _long?.Drain();
            if (!link.Write(msg, msg.Length)) return -1;
            long end = Environment.TickCount64 + timeoutMs;
            var buf = new byte[64];
            while (Environment.TickCount64 < end)
            {
                foreach (var side in new[] { _long, _short })
                {
                    if (side == null) continue;
                    int left = (int)(end - Environment.TickCount64);
                    if (left <= 0 || !side.Read(buf, Math.Min(left, 20))) continue;
                    if ((buf[0] != 0x10 && buf[0] != 0x11) || buf[1] != index) continue;
                    if (buf[2] == b2 && buf[3] == b3)
                    {
                        payload = buf.Skip(4).ToArray();
                        return 1;
                    }
                    if ((buf[2] == 0xFF || buf[2] == 0x8F) && buf[3] == b2 && buf[4] == b3)
                    {
                        err = buf[5];
                        return 0;
                    }
                }
            }
            return -1;
        }

        public void Dispose()
        {
            _short?.Dispose();
            _long?.Dispose();
        }
    }

    static int LiIon(int mv)
    {
        int[] v = [4186, 4067, 3989, 3922, 3859, 3811, 3778, 3751, 3717, 3671, 3646, 3579, 3500];
        int[] p = [100, 90, 80, 70, 60, 50, 40, 30, 20, 10, 5, 2, 0];
        return Curve(mv, v, p);
    }

    static int HeadsetVolts(ushort pid, int mv)
    {
        int[] defv = [4100, 3850, 3780, 3730, 3650, 3300], defp = [100, 50, 30, 20, 5, 0];
        return pid switch
        {
            0x0AB5 => Curve(mv,
                [4175, 4127, 4086, 4054, 4001, 3968, 3944, 3914, 3875, 3840, 3818, 3800, 3783, 3771, 3759, 3744, 3725, 3695, 3675, 3630, 3341],
                [100, 95, 90, 85, 80, 75, 70, 65, 60, 55, 50, 45, 40, 35, 30, 25, 20, 15, 10, 5, 0]),
            0x0AAA or 0x0ABA => Curve(mv,
                [4102, 4046, 3993, 3950, 3915, 3877, 3838, 3809, 3789, 3772, 3758, 3747, 3736, 3722, 3707, 3687, 3661, 3644, 3548, 3426, 3293],
                [100, 95, 90, 85, 80, 75, 70, 65, 60, 55, 50, 45, 40, 35, 30, 25, 20, 15, 10, 5, 0]),
            _ => Curve(mv, defv, defp),
        };
    }

    static int Curve(int mv, int[] volts, int[] percent)
    {
        if (mv >= volts[0]) return percent[0];
        if (mv <= volts[^1]) return percent[^1];
        for (int i = 1; i < volts.Length; i++)
        {
            if (mv > volts[i])
            {
                int span = volts[i - 1] - volts[i];
                if (span == 0) return percent[i];
                return percent[i - 1] + (percent[i] - percent[i - 1]) * (volts[i - 1] - mv) / span;
            }
        }
        return percent[^1];
    }

    // ---- Razer ----------------------------------------------------------------------------------

    static void ReadRazer(List<HidInfo> all, List<DeviceView> found, HashSet<(ushort, ushort)> claimed, long deadline)
    {
        foreach (var col in all.Where(c => c.Vid == 0x1532 && c.FeatureLength == 91))
        {
            if (Environment.TickCount64 > deadline) return;
            using var link = new Link();
            if (!link.Open(col, false)) continue;
            if (RazerSlots(link, out var slots))
            {
                foreach (var slot in slots)
                {
                    if (!slot.Active || !RazerCommand(link, slot.Tid, 0x07, 0x80, 0x02, out var args)) continue;
                    bool charging = RazerCommand(link, slot.Tid, 0x07, 0x84, 0x02, out var ch) && ch.Length > 1 && ch[1] == 1;
                    Add(found, new DeviceView
                    {
                        Key = "razer:" + slot.Pid.ToString("X4"),
                        Name = slot.Tid == 0x1F ? "Razer 鼠标" : "Razer 键盘",
                        Kind = slot.Tid == 0x1F ? "mouse" : "keyboard",
                        Percent = Clamp((args[1] * 100 + 127) / 255),
                        Charging = charging,
                        Live = true,
                        Via = "雷蛇接收器",
                    });
                }
                claimed.Add((col.Vid, col.Pid));
                continue;
            }
            byte[] tids = [0x1F, 0x3F, 0xFF, 0x08, 0x9F];
            foreach (byte tid in tids)
            {
                if (!RazerCommand(link, tid, 0x07, 0x80, 0x02, out var args) || args.Length < 2) continue;
                bool charging = RazerCommand(link, tid, 0x07, 0x84, 0x02, out var ch) && ch.Length > 1 && ch[1] == 1;
                string name = col.Product.Length > 0 ? col.Product : "Razer 设备";
                Add(found, new DeviceView
                {
                    Key = "razer:" + col.Pid.ToString("X4"),
                    Name = name,
                    Kind = KindOf(name),
                    Percent = Clamp((args[1] * 100 + 127) / 255),
                    Charging = charging,
                    Live = true,
                    Via = "雷蛇接收器",
                });
                claimed.Add((col.Vid, col.Pid));
                break;
            }
        }
    }

    readonly record struct RazerSlot(ushort Pid, byte Tid, bool Active);

    static bool RazerSlots(Link link, out RazerSlot[] slots)
    {
        slots = [];
        if (!RazerCommand(link, 0x1F, 0x00, 0xBF, 0x31, out var args, 0x10) || args.Length < 7 || args[0] != 2) return false;
        if (args[1] > 1 || args[4] > 1) return false;
        ushort a = (ushort)((args[2] << 8) | args[3]);
        ushort b = (ushort)((args[5] << 8) | args[6]);
        if (a == 0 || b == 0 || a == 0xFFFF || b == 0xFFFF || a == b) return false;
        slots = [new RazerSlot(a, 0x1F, args[1] == 1), new RazerSlot(b, 0x9F, args[4] == 1)];
        return true;
    }

    static bool RazerCommand(Link link, byte tid, byte cls, byte id, byte size, out byte[] args, byte first = 0)
    {
        args = [];
        var rep = new byte[91];
        var body = rep.AsSpan(1);
        body[1] = tid;
        body[5] = size;
        body[6] = cls;
        body[7] = id;
        body[8] = first;
        byte crc = 0;
        for (int i = 2; i < 88; i++) crc ^= body[i];
        body[88] = crc;
        for (int attempt = 0; attempt < 6; attempt++)
        {
            if (!link.SetFeature(rep)) return false;
            Thread.Sleep(attempt == 0 ? 15 : 40);
            var resp = new byte[91];
            if (!link.GetFeature(resp)) continue;
            var answer = resp.AsSpan(1);
            byte check = 0;
            for (int i = 2; i < 88; i++) check ^= answer[i];
            if (answer[1] != tid || answer[2] != 0 || answer[3] != 0 || answer[4] != 0 || answer[5] != size || answer[6] != cls || answer[7] != id || answer[88] != check)
                continue;
            if (answer[0] == 0x01) continue;
            if (answer[0] == 0x02)
            {
                args = answer.Slice(8, 80).ToArray();
                return true;
            }
            if (answer[0] is 0x03 or 0x05) return false;
        }
        return false;
    }

    // ---- Glorious / Hitscan / G-Wolves ---------------------------------------------------------

    static void ReadGlorious(List<HidInfo> all, List<DeviceView> found, HashSet<(ushort, ushort)> claimed, long deadline)
    {
        (ushort Vid, string Prefix, int Delay)[] vendors = [(0x258A, "glorious:", 50), (0x3770, "hitscan:", 200), (0x33E4, "gwolves:", 100), (0x36A7, "wlmouse:", 100)];
        foreach (var vendor in vendors)
        {
            foreach (var col in all.Where(c => c.Vid == vendor.Vid && c.FeatureLength == 65))
            {
                if (Environment.TickCount64 > deadline) return;
                if (vendor.Vid == 0x36A7 && (col.Pid != 0xA874 || col.UsagePage != 0xFFFF)) continue;
                using var link = new Link();
                if (!link.Open(col, false)) continue;
                var report = new byte[65];
                bool awake = false;
                byte percent = 0, charge = 0;
                for (int attempt = 0; attempt < 2; attempt++)
                {
                    Array.Clear(report);
                    report[3] = 0x02;
                    report[4] = 0x02;
                    report[6] = 0x83;
                    if (!link.SetFeature(report)) break;
                    Thread.Sleep(vendor.Delay);
                    Array.Clear(report);
                    if (!link.GetFeature(report) || report[6] != 0x83 || (report[1] & 0xF0) != 0xA0) break;
                    if (report[1] == 0xA0 && attempt == 0) { Thread.Sleep(400); continue; }
                    awake = report[1] == 0xA1 && report[8] <= 100;
                    percent = report[8];
                    charge = report[7];
                    break;
                }
                if (!awake) continue;
                string known = GloriousName(vendor.Vid, col.Pid);
                string name = known.Length > 0 ? known : col.Product.Length > 0 ? col.Product : "无线鼠标";
                Add(found, new DeviceView
                {
                    Key = vendor.Prefix + col.Pid.ToString("X4"),
                    Name = name,
                    Kind = known.Length > 0 ? "mouse" : KindOf(name),
                    Percent = Clamp(percent == 0 ? 1 : percent),
                    Charging = charge == 0x01,
                    Live = true,
                    Via = "2.4 GHz",
                });
                claimed.Add((col.Vid, col.Pid));
            }
        }
    }

    static string GloriousName(ushort vid, ushort pid) => (vid, pid) switch
    {
        (0x258A, 0x2022 or 0x2011) => "Glorious Model O Wireless",
        (0x258A, 0x2023 or 0x2012) => "Glorious Model D Wireless",
        (0x258A, 0x2024 or 0x2013) => "Glorious Model O- Wireless",
        (0x258A, 0x2025 or 0x2014) => "Glorious Model D- Wireless",
        (0x258A, 0x2033) => "Glorious Model O 2 Wireless",
        (0x258A, 0x2034 or 0x2036 or 0x201A) => "Glorious Model D 2 PRO",
        (0x3770, _) => "Hitscan Hyperlight",
        (0x36A7, _) => "WLMouse YING",
        _ => "",
    };

    // ---- SteelSeries ----------------------------------------------------------------------------

    static void ReadSteelSeries(List<HidInfo> all, List<DeviceView> found, HashSet<(ushort, ushort)> claimed, long deadline)
    {
        foreach (var col in all.Where(c => c.Vid == 0x1038 && c.OutputLength > 0))
        {
            if (Environment.TickCount64 > deadline) return;
            if (!SteelPick(col, out var read)) continue;
            using var link = new Link();
            if (!link.Open(col, true)) continue;
            if (!read(link, col, out var device)) continue;
            Add(found, device);
            claimed.Add((col.Vid, col.Pid));
        }
    }

    delegate bool SteelPoll(Link link, HidInfo col, out DeviceView device);

    static bool SteelPick(HidInfo col, out SteelPoll read)
    {
        int iface = Iface(col.Path);
        ushort pid = col.Pid;
        read = null!;
        if (pid is 0x12B3 or 0x12B6 or 0x12D7 && col.UsagePage == 0xFF43 && col.Usage == 0x0202) read = SteelArctis1;
        else if (pid is 0x1260 or 0x12AD or 0x1252 && col.UsagePage == 0xFF43 && col.Usage == 0x0202) read = SteelArctis7;
        else if (pid == 0x12C2 && iface == 0) read = SteelArctis9;
        else if (pid == 0x1290 && iface == 0) read = SteelProWireless;
        else if (pid is 0x12E0 or 0x12E5 or 0x225D && iface == 4) read = SteelNovaPro;
        else if (NovaPid(pid) && col.UsagePage == 0xFFC0 && col.Usage == 0x0001) read = SteelNova;
        else if (Aerox(pid) && iface == 3) read = SteelAerox;
        else if (pid is 0x1830 or 0x1872 or 0x172B or 0x1726 && (iface == 3 || (pid is 0x172B or 0x1726 && iface == 0))) read = SteelRival;
        else return false;
        return true;
    }

    static bool NovaPid(ushort pid) => pid is 0x220E or 0x2212 or 0x2216 or 0x2236 or 0x2269 or 0x226D or 0x2232 or 0x2253 or 0x230A or 0x2317
        or 0x2202 or 0x22A1 or 0x227E or 0x2206 or 0x2258 or 0x229E or 0x22AD or 0x223A or 0x22A9 or 0x227A or 0x22A4 or 0x22A5 or 0x220A or 0x22A7;

    static bool Aerox(ushort pid) => pid is 0x1838 or 0x183A or 0x1878 or 0x187A or 0x1890 or 0x1892 or 0x1852 or 0x1854 or 0x185C or 0x185E
        or 0x1858 or 0x185A or 0x1840 or 0x1842 or 0x1848 or 0x184A or 0x1860;

    static bool SteelArctis1(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        var r = link.Ask([0x06, 0x12], col.OutputLength, 800, b => b.Length >= 4);
        if (r == null || r[2] == 0x01) return false;
        device = Headset("steelseries:" + col.Pid.ToString("X4"), "SteelSeries Arctis 1 Wireless", Clamp(r[3]), false);
        return true;
    }

    static bool SteelArctis7(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        var r = link.Ask([0x06, 0x18], col.OutputLength, 800, b => b.Length >= 3);
        if (r == null || r[2] == 0) return false;
        device = Headset("steelseries:" + col.Pid.ToString("X4"), col.Pid == 0x1252 ? "SteelSeries Arctis Pro" : "SteelSeries Arctis 7", Clamp(r[2]), false);
        return true;
    }

    static bool SteelArctis9(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        var r = link.Ask([0x00, 0x20], col.OutputLength, 800, b => b.Length >= 5);
        if (r == null) return false;
        device = Headset("steelseries:" + col.Pid.ToString("X4"), "SteelSeries Arctis 9", Map(r[3], 0x64, 0x9A), r[4] == 0x01);
        return true;
    }

    static bool SteelProWireless(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        var online = link.Ask([0x00, 0x41, 0xAA], col.OutputLength, 800, b => b.Length > 0) ?? link.Ask([0x41, 0xAA], col.OutputLength, 800, b => b.Length > 0);
        if (online == null || online[0] == 0x02) return false;
        var level = link.Ask([0x00, 0x40, 0xAA], col.OutputLength, 800, b => b.Length > 0);
        if (level == null || level[0] > 4) return false;
        device = Headset("steelseries:" + col.Pid.ToString("X4"), "SteelSeries Arctis Pro Wireless", Map(level[0], 0, 4), false);
        return true;
    }

    static bool SteelNovaPro(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        var r = link.Ask([0x06, 0xB0], col.OutputLength, 800, b => b.Length >= 16);
        if (r == null || r[15] == 0x01) return false;
        device = Headset("steelseries:" + col.Pid.ToString("X4"), "SteelSeries Arctis Nova Pro Wireless", Map(r[6], 0, 8), r[15] == 0x02);
        return true;
    }

    static bool SteelNova(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        var r = link.Ask([0x00, 0xB0], col.OutputLength, 800, b => b.Length >= 7);
        if (r == null) return false;
        ushort pid = col.Pid;
        string name = "SteelSeries Arctis Nova 7";
        int percent;
        bool charging = false;
        bool connected = true;
        if (pid is 0x220E or 0x2212 or 0x2216 or 0x2236)
        {
            name = "SteelSeries Arctis 7+";
            connected = r[1] != 0x01;
            percent = Map(r[2], 0, 4);
            charging = r[3] == 0x01;
        }
        else if (pid is 0x2269 or 0x226D or 0x2232 or 0x2253)
        {
            name = pid is 0x2232 or 0x2253 ? "SteelSeries Arctis Nova 5" : "SteelSeries Arctis Nova 3P Wireless";
            connected = r[1] != 0x02;
            percent = Clamp(r[3]);
            charging = r[4] == 0x01;
        }
        else
        {
            bool discrete = pid is 0x2202 or 0x2206 or 0x220A or 0x223A or 0x227A or 0x22A4;
            connected = r[3] != 0x00;
            charging = r[3] is 0x01 or 0x02;
            percent = discrete ? Map(r[2], 0, 4) : Clamp(r[2]);
        }
        if (!connected) return false;
        device = Headset("steelseries:" + pid.ToString("X4"), name, percent, charging);
        return true;
    }

    static bool SteelAerox(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        bool wired = col.Pid is 0x183A or 0x187A or 0x1892 or 0x1854 or 0x185E or 0x185A or 0x1842 or 0x184A;
        bool percentLayout = col.Pid is 0x1890 or 0x1892;
        byte cmd = wired ? (byte)0x92 : (byte)0xD2;
        var r = link.Ask([0x00, cmd], col.OutputLength, 1000, b => b.Length >= (percentLayout ? 3 : 2) && b[0] == cmd);
        if (r == null) return false;
        int percent;
        bool charging;
        if (percentLayout)
        {
            if (r[1] > 0x02 || (!wired && r[1] == 0 && r[2] == 0) || r[2] > 100) return false;
            percent = r[2];
            charging = r[1] != 0;
        }
        else
        {
            int steps = r[1] & 0x7F;
            if (steps is 0 or > 21) return false;
            percent = (steps - 1) * 5;
            charging = (r[1] & 0x80) != 0;
        }
        ushort key = col.Pid switch
        {
            0x183A => 0x1838,
            0x187A => 0x1878,
            0x1892 => 0x1890,
            0x1854 => 0x1852,
            0x185E => 0x185C,
            0x185A => 0x1858,
            0x1842 => 0x1840,
            0x184A => 0x1848,
            _ => col.Pid,
        };
        device = new DeviceView
        {
            Key = "steelseries:" + key.ToString("X4"),
            Name = "SteelSeries Aerox / Prime",
            Kind = "mouse",
            Percent = Clamp(percent),
            Charging = charging,
            Live = true,
            Via = wired ? "USB" : "2.4 GHz",
        };
        return true;
    }

    static bool SteelRival(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        var r = link.Ask([0x00, 0xAA, 0x01], col.OutputLength, 400, b => b.Length >= 3);
        if (r == null) return false;
        bool rival650 = col.Pid is 0x172B or 0x1726;
        device = new DeviceView
        {
            Key = "steelseries:" + (rival650 ? "172B" : col.Pid.ToString("X4")),
            Name = rival650 ? "SteelSeries Rival 650 Wireless" : col.Pid == 0x1872 ? "SteelSeries Rival 3 Wireless Gen 2" : "SteelSeries Rival 3 Wireless",
            Kind = "mouse",
            Percent = Clamp(r[0]),
            Charging = r[2] != 0,
            Live = true,
            Via = col.Pid == 0x172B ? "USB" : "2.4 GHz",
        };
        return true;
    }

    static DeviceView Headset(string key, string name, int percent, bool charging) => new()
    {
        Key = key, Name = name, Kind = "headset", Percent = percent, Charging = charging, Live = true, Via = "2.4 GHz",
    };

    // ---- Corsair --------------------------------------------------------------------------------

    static readonly ushort[] VoidPids = [0x1B1C, 0x1B27, 0x0A14, 0x0A16, 0x0A17, 0x0A1D, 0x0A1A, 0x1B2A, 0x1B23, 0x1B29, 0x0A55, 0x0A51, 0x0A52, 0x0A38, 0x0A4F, 0x0A2B, 0x0A75, 0x0A56];
    static readonly ushort[] BragiPids = [0x2A08, 0x2A02, 0x0A97, 0x0A64, 0x0A62, 0x0A3E, 0x0A3D, 0x2B00, 0x2B22, 0x1BDC, 0x1BA6];

    static void ReadCorsair(List<HidInfo> all, List<DeviceView> found, HashSet<(ushort, ushort)> claimed, long deadline)
    {
        foreach (ushort pid in all.Where(c => c.Vid == 0x1B1C).Select(c => c.Pid).Distinct())
        {
            if (Environment.TickCount64 > deadline) return;
            var cols = all.Where(c => c.Vid == 0x1B1C && c.Pid == pid).ToList();
            if (VoidPids.Contains(pid))
            {
                foreach (var col in cols.Where(c => (c.UsagePage is 0xFFC5 or 0xFF00) && c.OutputLength > 0))
                {
                    using var link = new Link();
                    if (!link.Open(col, true)) continue;
                    var r = link.Ask([0xC9, 0x64], col.OutputLength, 800, b => b.Length >= 5);
                    if (r == null) continue;
                    byte state = r[4];
                    if (state is not (1 or 2 or 4 or 5)) continue;
                    Add(found, new DeviceView
                    {
                        Key = "corsair:" + pid.ToString("X4"),
                        Name = col.Product.Length > 0 ? col.Product : "Corsair 无线耳机",
                        Kind = "headset",
                        Percent = Clamp(r[2] & 0x7F),
                        Charging = state is 4 or 5,
                        Live = true,
                        Via = "2.4 GHz",
                    });
                    claimed.Add((0x1B1C, pid));
                    break;
                }
                continue;
            }
            if (pid is 0x2B2A or 0x2B34)
            {
                foreach (var col in cols.Where(c => c.UsagePage == 0xFF02 && c.Usage == 0x0002 && c.OutputLength >= 17 && c.InputLength >= 17))
                {
                    if (!CorsairCompx(col, out var device)) continue;
                    Add(found, device);
                    claimed.Add((0x1B1C, pid));
                    break;
                }
                continue;
            }
            bool known = BragiPids.Contains(pid);
            foreach (var col in cols.Where(c => (c.OutputLength is 64 or 65) && (c.InputLength is 64 or 65) && (c.UsagePage == 0xFF42 || (known && c.UsagePage >= 0xFF00))))
            {
                if (CorsairBragi(col, found)) claimed.Add((0x1B1C, pid));
            }
        }
    }

    static bool CorsairCompx(HidInfo col, out DeviceView device)
    {
        device = null!;
        using var link = new Link();
        if (!link.Open(col, true)) return false;
        var level = Compx(link, col.OutputLength, 0x04);
        if (level == null || level[6] > 100) return false;
        device = new DeviceView
        {
            Key = "corsair:" + col.Pid.ToString("X4"),
            Name = col.Pid == 0x2B34 ? "Corsair Sabre v2 PRO" : "Corsair Sabre V2 Pro Ultralight",
            Kind = "mouse",
            Percent = level[6],
            Charging = level[7] != 0,
            Live = true,
            Via = "2.4 GHz",
        };
        return true;
    }

    static byte[]? Compx(Link link, int outputLength, byte cmd)
    {
        var req = new byte[17];
        req[0] = 0x08;
        req[1] = cmd;
        int sum = 0;
        for (int i = 0; i < 16; i++) sum += req[i];
        req[16] = (byte)(0x55 - sum);
        return link.Ask(req, outputLength, 500, b => b.Length >= 17 && b[0] == 0x08 && b[1] == cmd);
    }

    static bool CorsairBragi(HidInfo col, List<DeviceView> found)
    {
        using var link = new Link();
        if (!link.Open(col, true)) return false;
        bool numbered = col.OutputLength == 64;
        bool any = false;
        foreach (byte target in new byte[] { 0x09, 0x0A, 0x0B, 0x08 })
        {
            if (!BragiGet(link, col.OutputLength, numbered, target, 0x0F, out uint level) || level > 1000) continue;
            bool charging = BragiGet(link, col.OutputLength, numbered, target, 0x10, out uint charge) && (charge == 1 || charge == 3);
            string name = col.Product.Length > 0 ? col.Product : "Corsair 无线设备";
            Add(found, new DeviceView
            {
                Key = "corsair:" + col.Pid.ToString("X4") + ":" + target,
                Name = name,
                Kind = KindOf(name),
                Percent = Clamp((int)level / 10),
                Charging = charging,
                Full = charge == 3,
                Live = true,
                Via = target == 0x08 ? "USB / 蓝牙" : "海盗船接收器",
            });
            any = true;
            if (target != 0x08) continue;
            break;
        }
        return any;
    }

    static bool BragiGet(Link link, int outputLength, bool numbered, byte target, byte prop, out uint value)
    {
        value = 0;
        if (BragiFrame(link, outputLength, numbered, false, target, prop, out value)) return true;
        return BragiFrame(link, outputLength, numbered, true, target, prop, out value);
    }

    static bool BragiFrame(Link link, int outputLength, bool numbered, bool plain, byte target, byte prop, out uint value)
    {
        value = 0;
        byte[] req = plain ? [0x00, target, 0x02, prop]
            : numbered ? [0x02, target, 0x02, prop]
            : [0x00, 0x02, target, 0x02, prop];
        int origin = plain ? 0 : 1;
        byte source = (byte)(target & 0x07);
        var reply = link.Ask(req, outputLength, 300, b => b.Length >= origin + 7 && b[origin] == source && b[origin + 1] == 0x02 && b[origin + 2] == 0);
        if (reply == null) return false;
        value = reply[origin + 3] | (uint)(reply[origin + 4] << 8) | (uint)(reply[origin + 5] << 16) | (uint)(reply[origin + 6] << 24);
        return true;
    }

    // ---- HyperX ---------------------------------------------------------------------------------

    static void ReadHyperX(List<HidInfo> all, List<DeviceView> found, HashSet<(ushort, ushort)> claimed, long deadline)
    {
        foreach (var col in all.Where(c => c.Vid is 0x03F0 or 0x0951 && c.OutputLength > 0))
        {
            if (Environment.TickCount64 > deadline) return;
            if (claimed.Contains((col.Vid, col.Pid))) continue;
            if (!Hyper(col, out var device)) continue;
            Add(found, device);
            claimed.Add((col.Vid, col.Pid));
        }
    }

    static bool Hyper(HidInfo col, out DeviceView device)
    {
        device = null!;
        using var link = new Link();
        if (!link.Open(col, true)) return false;
        if (col.Vid == 0x03F0 && col.Pid is 0x0FCC or 0x05B7 or 0x0C9D or 0x069F or 0x0995 or 0x0795)
            return HyperCloud3(link, col, out device);
        if (col.Vid == 0x03F0 && col.Pid is 0x06BE or 0x02CC or 0x03C6 && col.OutputLength == 64)
            return HyperCloud3S(link, col, out device);
        if (col.Vid == 0x03F0 && col.Pid is 0x0696 or 0x018B or 0x0C8C && col.UsagePage == 0xFF90)
            return HyperCloud2(link, col, out device);
        if (col.Vid == 0x03F0 && col.Pid == 0x098D)
            return HyperAlpha(link, col, out device);
        if (col.Vid == 0x03F0 && col.Pid is 0x0AB5 or 0x0D97 or 0x0F98 or 0x0DA0 or 0x06BF)
            return HyperHaste(link, col, out device);
        return false;
    }

    static bool HyperCloud3(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        var level = link.Ask([0x66, 0x89], col.OutputLength, 800, b => b.Length >= 5 && b[0] == 0x66 && b[1] == 0x89 && b[4] <= 100);
        if (level == null) return false;
        var charge = link.Ask([0x66, 0x8A], col.OutputLength, 800, b => b.Length >= 3 && b[0] == 0x66 && b[1] == 0x8A);
        bool core = col.Pid is 0x069F or 0x0995 or 0x0795;
        device = Headset("hyperx:" + (col.Pid == 0x0795 ? "0995" : col.Pid.ToString("X4")),
            core ? "HyperX Cloud II Core Wireless" : "HyperX Cloud III Wireless", level[4], charge != null && charge[2] == 1);
        return true;
    }

    static bool HyperCloud3S(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        byte[] Cmd(byte command) => [0x0C, 0x02, 0x03, 0x01, 0x00, command];
        var level = link.Ask(Cmd(0x06), col.OutputLength, 800, b => b.Length >= 7 && b[0] == 0x0C && b[5] == 0x06 && b[6] <= 100);
        if (level == null) return false;
        var charge = link.Ask(Cmd(0x48), col.OutputLength, 800, b => b.Length >= 7 && b[0] == 0x0C && b[5] == 0x48);
        device = Headset("hyperx:" + col.Pid.ToString("X4"), col.Pid == 0x03C6 ? "HyperX Cloud Stinger 3 Wireless" : "HyperX Cloud III S Wireless",
            level[6], charge != null && charge[6] is 1 or 2);
        if (charge != null && charge[6] == 2) device = WithLevel(device, device.Percent ?? 0, true, true);
        return true;
    }

    static bool HyperCloud2(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        var level = link.Ask([0x06, 0xFF, 0xBB, 0x02], col.OutputLength, 800, b => b.Length >= 8 && b[0] == 0x06 && b[3] == 0x02 && b[7] <= 100);
        if (level == null) return false;
        var charge = link.Ask([0x06, 0xFF, 0xBB, 0x03], col.OutputLength, 800, b => b.Length >= 5 && b[0] == 0x06 && b[3] == 0x03);
        device = Headset("hyperx:" + col.Pid.ToString("X4"), "HyperX Cloud II Wireless", level[7], charge != null && charge[4] == 1);
        return true;
    }

    static bool HyperAlpha(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        var level = link.Ask([0x21, 0xBB, 0x0B], col.OutputLength, 800, b => b.Length >= 4 && b[0] == 0x21 && b[2] == 0x0B && b[3] <= 100);
        if (level == null) return false;
        var charge = link.Ask([0x21, 0xBB, 0x0C], col.OutputLength, 800, b => b.Length >= 4 && b[0] == 0x21 && b[2] == 0x0C);
        device = Headset("hyperx:" + col.Pid.ToString("X4"), "HyperX Cloud Alpha Wireless", level[3], charge != null && charge[3] == 1);
        return true;
    }

    static bool HyperHaste(Link link, HidInfo col, out DeviceView device)
    {
        device = null!;
        var level = link.Ask([0x50, 0x02], col.OutputLength, 1000, b => b.Length >= 8 && b[0] == 0x51 && b[1] == 0x02 && b[2] <= 100);
        if (level == null) return false;
        bool wired = col.Pid == 0x0D97;
        string name = col.Pid switch
        {
            0x0AB5 => "HyperX Pulsefire Haste 2 Core Wireless",
            0x0DA0 => "HyperX Pulsefire Haste 2 Mini",
            0x06BF => "HyperX Pulsefire Saga Pro",
            _ => "HyperX Pulsefire Haste 2 Wireless",
        };
        device = new DeviceView
        {
            Key = "hyperx:" + (wired ? "0F98" : col.Pid.ToString("X4")),
            Name = name,
            Kind = "mouse",
            Percent = level[2],
            Charging = level[3] is 0x01 or 0x02,
            Live = true,
            Via = wired ? "USB" : "2.4 GHz",
        };
        return true;
    }

    // ---- generic HID battery usage --------------------------------------------------------------

    static void ReadStandard(List<HidInfo> all, List<DeviceView> found, HashSet<(ushort, ushort)> claimed, long deadline)
    {
        var digitizers = all.Where(c => c.UsagePage == 0x0D).Select(c => (c.Vid, c.Pid)).ToHashSet();
        foreach (var col in all)
        {
            if (Environment.TickCount64 > deadline) return;
            if (claimed.Contains((col.Vid, col.Pid))) continue;
            if (col.Vid == 0x093A) continue;
            if (col.UsagePage is 0x84 or 0x85) continue;
            if (digitizers.Contains((col.Vid, col.Pid))) continue;
            int? percent = HidDevices.StandardBattery(col);
            if (percent is not int level || level is < 1 or > 100) continue;
            string name = col.Product.Length > 0 ? col.Product : "无线设备";
            Add(found, new DeviceView
            {
                Key = "hid:" + col.Vid.ToString("X4") + ":" + col.Pid.ToString("X4"),
                Name = name,
                Kind = KindOf(name),
                Percent = level,
                Live = true,
                Via = "HID",
            });
            claimed.Add((col.Vid, col.Pid));
        }
    }
}
