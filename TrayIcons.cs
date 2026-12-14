using System.Runtime.InteropServices;

namespace TaskbarBattery;

static class TrayIcons
{
    static readonly Dictionary<string, NotifyIcon> Icons = new();

    public static void Sync(IReadOnlyList<DeviceView> devices, bool on)
    {
        if (!on)
        {
            Clear();
            return;
        }
        bool percent = Settings.Current.Style == "tray";
        var keep = new HashSet<string>(StringComparer.Ordinal);
        foreach (var device in devices)
        {
            keep.Add(device.Key);
            if (!Icons.TryGetValue(device.Key, out var icon))
            {
                string key = device.Key;
                icon = new NotifyIcon { Visible = true };
                icon.MouseUp += (_, e) =>
                {
                    if (e.Button == MouseButtons.Right) TrayMenu.Show(Cursor.Position);
                    else HistoryForm.Open(key);
                };
                Icons[device.Key] = icon;
            }
            string level = device.Percent is int n ? n + "%" : "—";
            string text = $"{device.Name} {level}";
            icon.Text = text.Length > 120 ? text[..120] : text;
            var previous = icon.Icon;
            icon.Icon = Draw(device, percent);
            if (previous != null) previous.Dispose();
        }
        foreach (var key in Icons.Keys.Where(key => !keep.Contains(key)).ToList())
        {
            Icons[key].Visible = false;
            Icons[key].Dispose();
            Icons.Remove(key);
        }
    }

    public static void Clear()
    {
        foreach (var icon in Icons.Values)
        {
            icon.Visible = false;
            icon.Dispose();
        }
        Icons.Clear();
    }

    static Icon Draw(DeviceView device, bool percent)
    {
        using var bmp = new Bitmap(32, 32, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
        using var g = Graphics.FromImage(bmp);
        g.Clear(Color.Transparent);
        g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
        g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.AntiAliasGridFit;
        if (percent)
        {
            using var font = new Font("Segoe UI", device.Percent is >= 100 ? 8 : 10, FontStyle.Bold, GraphicsUnit.Pixel);
            using var brush = new SolidBrush(Color.White);
            string text = device.Percent is int n ? n.ToString() : "?";
            var size = g.MeasureString(text, font);
            g.DrawString(text, font, brush, (32 - size.Width) / 2, (32 - size.Height) / 2);
        }
        else
        {
            using var font = new Font(Os.IconFont, 18, FontStyle.Regular, GraphicsUnit.Pixel);
            using var brush = new SolidBrush(Color.White);
            char glyph = device.Kind == "mouse" ? '\uE962' : '\uE7FC';
            g.DrawString(glyph.ToString(), font, brush, 6, 4);
            if (device.Percent is int n)
            {
                using var bar = new SolidBrush(device.Charging ? Color.DeepSkyBlue : Color.White);
                g.FillRectangle(bar, 4, 26, Math.Clamp(n, 0, 100) * 24 / 100, 3);
            }
        }
        IntPtr handle = bmp.GetHicon();
        using var raw = Icon.FromHandle(handle);
        var icon = (Icon)raw.Clone();
        DestroyIcon(handle);
        return icon;
    }

    [DllImport("user32.dll")] static extern bool DestroyIcon(IntPtr handle);
}
