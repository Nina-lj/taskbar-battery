using System.Runtime.InteropServices;
using System.Text.RegularExpressions;

namespace TaskbarBattery;

// Paired Bluetooth devices whose battery Windows already stored.
// 2.4 GHz dongles and devices that never report a level are not here.
static class BluetoothBattery
{
    static readonly string[] Enumerators = ["BTHENUM", "BTHLEDEVICE", "BTHLE", "BTHHFENUM"];
    static readonly DEVPROPKEY Battery = new(new Guid("104ea319-6ee2-4701-bd47-8ddbf425bbe5"), 2);
    static readonly DEVPROPKEY Friendly = new(new Guid("a45c254e-df1c-4efd-8020-67d146a850e0"), 14);
    static readonly DEVPROPKEY Description = new(new Guid("a45c254e-df1c-4efd-8020-67d146a850e0"), 2);
    static readonly DEVPROPKEY Present = new(new Guid("540b947e-8b40-45bc-a8a2-6a0b894cbda2"), 5);

    public static List<DeviceView> Read()
    {
        var found = new Dictionary<string, DeviceView>(StringComparer.OrdinalIgnoreCase);
        foreach (string enumerator in Enumerators)
        {
            foreach (string id in InstanceIds(enumerator))
            {
                if (CM_Locate_DevNode(out uint node, id, 0) != 0) continue;
                if (!TryLevel(node, out int percent, out bool live, out string name)) continue;
                if (Skip(name)) continue;
                string key = KeyOf(id);
                found[key] = new DeviceView
                {
                    Key = key,
                    Name = name,
                    Kind = KindOf(name),
                    Percent = percent,
                    Live = live,
                    Via = "蓝牙",
                };
            }
        }
        return found.Values.ToList();
    }

    static bool TryLevel(uint node, out int percent, out bool live, out string name)
    {
        percent = 0;
        live = false;
        name = "";
        if (!LevelAt(node, out percent))
        {
            if (CM_Get_Parent(out uint parent, node, 0) == 0 && LevelAt(parent, out percent))
                node = parent;
            else if (!LevelOnChild(node, out percent, out node))
                return false;
        }
        if (percent is < 0 or > 100) return false;
        name = Text(node, Friendly);
        if (name.Length == 0) name = Text(node, Description);
        if (name.Length == 0) return false;
        live = !Flag(node, Present, out bool present) || present;
        return true;
    }

    static bool LevelOnChild(uint node, out int percent, out uint where)
    {
        percent = 0;
        where = node;
        if (CM_Get_Child(out uint child, node, 0) != 0) return false;
        for (int i = 0; i < 16; i++)
        {
            if (LevelAt(child, out percent))
            {
                where = child;
                return true;
            }
            if (CM_Get_Sibling(out child, child, 0) != 0) return false;
        }
        return false;
    }

    static bool LevelAt(uint node, out int percent)
    {
        percent = 0;
        if (!Value(node, Battery, out uint type, out byte[] data) || data.Length == 0) return false;
        int raw = type switch
        {
            0x5 when data.Length >= 2 => BitConverter.ToUInt16(data, 0),
            0x7 when data.Length >= 4 => BitConverter.ToInt32(data, 0),
            _ => data[0],
        };
        if (raw is < 0 or > 100) return false;
        percent = raw;
        return true;
    }

    static string KindOf(string name)
    {
        if (Has(name, "headphone", "headset", "earbud", "airpod", "buds", "耳机")) return "headset";
        if (Has(name, "keyboard", "键盘")) return "keyboard";
        if (Has(name, "mouse", "鼠标")) return "mouse";
        if (Has(name, "controller", "gamepad", "手柄")) return "gamepad";
        return "bluetooth";
    }

    static bool Has(string name, params string[] words) =>
        words.Any(word => name.Contains(word, StringComparison.OrdinalIgnoreCase));

    static bool Skip(string name)
    {
        if (Has(name, "enumerator", "radio", "adapter", "rfcomm")) return true;
        return name.Equals("bluetooth", StringComparison.OrdinalIgnoreCase) || name == "蓝牙";
    }

    static string KeyOf(string id)
    {
        var marked = Regex.Match(id, @"DEV_([0-9A-Fa-f]{12})");
        if (marked.Success) return "bt-" + marked.Groups[1].Value.ToUpperInvariant();
        var hex = Regex.Matches(id, "[0-9A-Fa-f]{12}");
        if (hex.Count > 0) return "bt-" + hex[^1].Value.ToUpperInvariant();
        uint hash = 2166136261;
        foreach (char c in id)
        {
            hash ^= c;
            hash *= 16777619;
        }
        return "bt-" + hash.ToString("X8");
    }

    static string Text(uint node, DEVPROPKEY key)
    {
        if (!Value(node, key, out uint type, out byte[] data) || type != 0x12 || data.Length < 2) return "";
        return EncodingUtf16(data).Trim();
    }

    static string EncodingUtf16(byte[] data)
    {
        int bytes = data.Length - (data.Length % 2);
        string text = System.Text.Encoding.Unicode.GetString(data, 0, bytes);
        int end = text.IndexOf('\0');
        return end >= 0 ? text[..end] : text;
    }

    static bool Flag(uint node, DEVPROPKEY key, out bool on)
    {
        on = false;
        if (!Value(node, key, out _, out byte[] data) || data.Length == 0) return false;
        on = data[0] != 0;
        return true;
    }

    static bool Value(uint node, DEVPROPKEY key, out uint type, out byte[] data)
    {
        type = 0;
        data = [];
        uint size = 0;
        CM_Get_DevNode_Property(node, ref key, out type, IntPtr.Zero, ref size, 0);
        if (size is 0 or > 1024) return false;
        IntPtr buffer = Marshal.AllocHGlobal((int)size);
        try
        {
            int rc = CM_Get_DevNode_Property(node, ref key, out type, buffer, ref size, 0);
            if (rc != 0 || size == 0) return false;
            data = new byte[size];
            Marshal.Copy(buffer, data, 0, (int)size);
            return true;
        }
        finally
        {
            Marshal.FreeHGlobal(buffer);
        }
    }

    static IEnumerable<string> InstanceIds(string enumerator)
    {
        if (CM_Get_Device_ID_List_Size(out uint length, enumerator, 1) != 0 || length <= 1) yield break;
        var buffer = new char[length];
        if (CM_Get_Device_ID_List(enumerator, buffer, length, 1) != 0) yield break;
        foreach (string id in new string(buffer).Split('\0', StringSplitOptions.RemoveEmptyEntries))
            yield return id;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct DEVPROPKEY
    {
        public Guid Fmtid;
        public uint Pid;
        public DEVPROPKEY(Guid fmtid, uint pid) { Fmtid = fmtid; Pid = pid; }
    }

    [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)]
    static extern int CM_Get_Device_ID_List_Size(out uint length, string filter, uint flags);
    [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)]
    static extern int CM_Get_Device_ID_List(string filter, char[] buffer, uint length, uint flags);
    [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)]
    static extern int CM_Locate_DevNode(out uint node, string id, uint flags);
    [DllImport("cfgmgr32.dll")]
    static extern int CM_Get_Parent(out uint parent, uint node, uint flags);
    [DllImport("cfgmgr32.dll")]
    static extern int CM_Get_Child(out uint child, uint node, uint flags);
    [DllImport("cfgmgr32.dll")]
    static extern int CM_Get_Sibling(out uint sibling, uint node, uint flags);
    [DllImport("cfgmgr32.dll", EntryPoint = "CM_Get_DevNode_PropertyW")]
    static extern int CM_Get_DevNode_Property(uint node, ref DEVPROPKEY key, out uint type, IntPtr buffer, ref uint size, uint flags);
}
