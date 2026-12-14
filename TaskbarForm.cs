using System.Runtime.InteropServices;
using Microsoft.Win32;

namespace TaskbarBattery;

// Layered child of Shell_TrayWnd, sitting just left of the notification area.
// Same arrangement as BatteryHub's default strip: "[icon] 92%  [icon] 70%⚡".
sealed class TaskbarStrip : IDisposable
{
    const char GlyphMouse = '\uE962';
    const char GlyphGamepad = '\uE7FC';
    const char GlyphBolt = '\uE945';
    const char GlyphCheck = '\uE73E';
    const char GlyphPrev = '\uE892';
    const char GlyphNext = '\uE893';
    const char GlyphPlay = '\uE768';
    const char GlyphPause = '\uE769';
    const char GlyphMic = '\uE720';
    const int WM_MOUSEMOVE = 0x0200;
    const int WM_LBUTTONDOWN = 0x0201;
    const int WM_LBUTTONUP = 0x0202;
    const int WM_RBUTTONUP = 0x0205;
    const int WM_MOUSEWHEEL = 0x020A;
    const int WM_HOTKEY = 0x0312;

    readonly System.Windows.Forms.Timer _timer = new() { Interval = 400 };
    readonly Func<IntPtr> _resolve;
    readonly bool _primary;
    readonly List<Hit> _hits = [];
    static readonly Dictionary<IntPtr, TaskbarStrip> Windows = new();
    static readonly WndProcDelegate ClassProc = Dispatch;
    static IntPtr _className;
    static bool _registered;
    List<DeviceView> _devices = [];
    bool _dark = true;
    bool _screen;
    bool _down;
    bool _drag;
    int _dpi = 96;
    int _origin;
    int? _dragAlong;
    Point _press;
    IntPtr _hwnd;
    public IntPtr Handle => _hwnd;

    public TaskbarStrip(Func<IntPtr> resolve, bool primary)
    {
        _resolve = resolve;
        _primary = primary;
        var inst = GetModuleHandle(IntPtr.Zero);
        if (!_registered)
        {
            _className = Marshal.StringToHGlobalUni("TaskbarBatteryStrip");
            var wc = new WNDCLASSEX
            {
                cbSize = (uint)Marshal.SizeOf<WNDCLASSEX>(),
                lpfnWndProc = Marshal.GetFunctionPointerForDelegate(ClassProc),
                hInstance = inst,
                hCursor = LoadCursor(IntPtr.Zero, (IntPtr)32512),
                lpszClassName = _className,
            };
            RegisterClassEx(ref wc);
            _registered = true;
        }
        var taskbar = _resolve();
        // Win11 refuses a cross-process WS_CHILD create on Shell_TrayWnd (NULL, last-error 0).
        // Create the layered popup, then SetParent — same z-order as BatteryHub's taskbar child.
        _hwnd = CreateWindowEx(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            "TaskbarBatteryStrip", "", unchecked((int)WS_POPUP), 0, 0, 1, 1,
            IntPtr.Zero, IntPtr.Zero, inst, IntPtr.Zero);
        if (_hwnd != IntPtr.Zero && taskbar != IntPtr.Zero && SetParent(_hwnd, taskbar) != IntPtr.Zero)
        {
            long style = GetWindowLongPtr(_hwnd, GWL_STYLE).ToInt64();
            style = (style & ~WS_POPUP) | WS_CHILD | WS_CLIPSIBLINGS;
            SetWindowLongPtr(_hwnd, GWL_STYLE, (IntPtr)style);
        }
        else _screen = _hwnd != IntPtr.Zero;
        if (_hwnd != IntPtr.Zero) Windows[_hwnd] = this;
        if (primary) Hotkeys.Attach(_hwnd);
        _timer.Tick += (_, _) =>
        {
            try { RefreshStrip(); }
            catch (Exception ex) { Log.Write("draw: " + ex.Message); }
        };
        _timer.Start();
    }

    static IntPtr ExplorerTaskbar()
    {
        IntPtr found = IntPtr.Zero;
        for (var t = IntPtr.Zero; ;)
        {
            t = FindWindowEx(IntPtr.Zero, t, "Shell_TrayWnd", null);
            if (t == IntPtr.Zero) break;
            if (FindWindowEx(t, IntPtr.Zero, "TrayNotifyWnd", null) != IntPtr.Zero) return t;
            found = t;
        }
        return found;
    }

    public void Dispose()
    {
        _timer.Stop();
        if (_hwnd != IntPtr.Zero)
        {
            Windows.Remove(_hwnd);
            DestroyWindow(_hwnd);
        }
        _hwnd = IntPtr.Zero;
    }

    static IntPtr Dispatch(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam) =>
        Windows.TryGetValue(hwnd, out var strip) ? strip.Proc(hwnd, msg, wParam, lParam) : DefWindowProc(hwnd, msg, wParam, lParam);

    IntPtr Proc(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam)
    {
        try
        {
        if (msg == WM_RBUTTONUP) ShowMenu();
        else if (msg == WM_HOTKEY) Hotkeys.Handle(wParam);
        else if (msg == WM_MOUSEWHEEL) Audio.BumpMaster(((short)(((long)wParam >> 16) & 0xFFFF)) > 0 ? 0.02f : -0.02f);
        else if (msg == WM_LBUTTONDOWN)
        {
            _down = true;
            _drag = false;
            _press = PointOf(lParam);
            SetCapture(hwnd);
        }
        else if (msg == WM_MOUSEMOVE)
        {
            var point = PointOf(lParam);
            if (_down && (Math.Abs(point.X - _press.X) > 5 || Math.Abs(point.Y - _press.Y) > 5))
            {
                _drag = true;
                bool vertical = Vertical(_resolve());
                _dragAlong = _origin + (vertical ? point.Y - _press.Y : point.X - _press.X);
            }
        }
        else if (msg == WM_LBUTTONUP)
        {
            ReleaseCapture();
            if (_drag && _dragAlong is int along) Settings.Update(s => s.Along = along);
            else if (!_drag) Activate(HitTest(_press));
            _down = false;
            _drag = false;
            _dragAlong = null;
        }
        return DefWindowProc(hwnd, msg, wParam, lParam);
        }
        catch (Exception ex)
        {
            Log.Write("wnd: " + ex.Message);
            return DefWindowProc(hwnd, msg, wParam, lParam);
        }
    }

    public void ShowMenu() => TrayMenu.Show(Cursor.Position);

    void RefreshStrip()
    {
        var taskbar = _resolve();
        var cfg = Settings.Current;
        if (_hwnd == IntPtr.Zero || taskbar == IntPtr.Zero || !GetClientRect(taskbar, out var client))
            return;
        if (cfg.Style is "tray" or "trayicon" || (!_primary && cfg.Monitor != "all"))
        {
            ShowWindow(_hwnd, 0);
            return;
        }
        _devices = Snapshot.ForStrip();
        _dark = IsDarkTaskbar();
        _dpi = GetDpiForWindow(taskbar);
        if (_dpi < 96) _dpi = 96;
        bool vertical = Vertical(taskbar);
        int thickness = vertical ? Math.Max(8, client.Right - client.Left) : Math.Max(8, client.Bottom - client.Top);
        if (_screen && GetWindowRect(taskbar, out var screenBar))
            thickness = vertical ? screenBar.Right - screenBar.Left : screenBar.Bottom - screenBar.Top;
        bool media = cfg.NowPlaying && NowPlaying.Current != null;
        bool mic = cfg.MicInWidget;
        if (thickness < 8 || (_devices.Count == 0 && !media && !mic))
        {
            ShowWindow(_hwnd, 0);
            return;
        }

        using var bmp = vertical ? DrawColumn(thickness, out var content) : DrawRow(thickness, out content);
        int left = 0, top = 0;
        int width = vertical ? thickness : content;
        int height = vertical ? content : thickness;
        if (vertical)
        {
            int edge = client.Bottom;
            if (FindTray(taskbar, out var tray))
            {
                var pt = new POINT(tray.Left, tray.Top);
                if (!_screen) ScreenToClient(taskbar, ref pt);
                edge = _screen ? tray.Top : pt.Y;
            }
            top = Place(edge, height);
            if (_screen && GetWindowRect(taskbar, out var bar)) left = bar.Left;
        }
        else
        {
            int edge = client.Right - Scale(160);
            if (FindTray(taskbar, out var tray))
            {
                var pt = new POINT(tray.Left, tray.Top);
                if (!_screen) ScreenToClient(taskbar, ref pt);
                edge = _screen ? tray.Left : pt.X;
            }
            left = Place(edge, width);
            if (_screen && GetWindowRect(taskbar, out var bar)) top = bar.Top;
        }
        _origin = vertical ? top : left;
        SetWindowPos(_hwnd, _screen ? HWND_TOPMOST : HWND_TOP, left, top, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        Present(bmp);
    }

    int Place(int edge, int size)
    {
        int auto = Math.Max(0, edge - size - Scale(2));
        int pos = _dragAlong ?? Settings.Current.Along;
        if (pos < 0) pos = auto;
        return Math.Clamp(pos, 0, auto);
    }

    bool FindTray(IntPtr taskbar, out RECT tray)
    {
        tray = default;
        var notify = FindWindowEx(taskbar, IntPtr.Zero, "TrayNotifyWnd", null);
        return notify != IntPtr.Zero && GetWindowRect(notify, out tray) && tray.Right > tray.Left;
    }

    static bool Vertical(IntPtr taskbar) =>
        GetWindowRect(taskbar, out var rect) && rect.Bottom - rect.Top > rect.Right - rect.Left;

    Bitmap DrawRow(int barH, out int width) => Draw(barH, column: false, out width);
    Bitmap DrawColumn(int barW, out int height) => Draw(barW, column: true, out height);

    Bitmap Draw(int thickness, bool column, out int length)
    {
        _hits.Clear();
        var slots = Measure();
        int gap = Scale(column ? 6 : 14);
        int pad = Scale(8);
        length = pad;
        foreach (var slot in slots) length += column ? slot.Height : slot.Width;
        if (slots.Count > 1) length += gap * (slots.Count - 1);
        length += PrefixLength(column);
        length += pad;

        int bmpW = column ? thickness : Math.Max(1, length);
        int bmpH = column ? Math.Max(1, length) : thickness;
        var bmp = new Bitmap(bmpW, bmpH, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
        using var g = Graphics.FromImage(bmp);
        g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
        g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.AntiAliasGridFit;
        g.Clear(Backdrop());
        using var iconFont = new Font(Os.IconFont, Scale(16), FontStyle.Regular, GraphicsUnit.Pixel);
        using var boltFont = new Font(Os.IconFont, Scale(11), FontStyle.Regular, GraphicsUnit.Pixel);
        using var textFont = TextFont(Scale(13));
        int cursor = pad;
        cursor = DrawPrefix(g, cursor, thickness, column, iconFont, textFont);
        for (int i = 0; i < slots.Count; i++)
        {
            var cell = column
                ? new Rectangle(0, cursor, thickness, slots[i].Height)
                : new Rectangle(cursor, 0, slots[i].Width, thickness);
            DrawSlot(g, slots[i], cell, iconFont, textFont, boltFont);
            _hits.Add(new Hit(cell, "device", slots[i].Device.Key));
            cursor += (column ? slots[i].Height : slots[i].Width) + (i < slots.Count - 1 ? gap : 0);
        }
        return bmp;
    }

    int PrefixLength(bool column)
    {
        int extra = 0;
        if (Settings.Current.NowPlaying && NowPlaying.Current != null) extra += Scale(column ? 28 : 160);
        if (Settings.Current.MicInWidget) extra += Scale(column ? 28 : 48);
        return extra;
    }

    int DrawPrefix(Graphics g, int cursor, int thickness, bool column, Font iconFont, Font textFont)
    {
        var fg = Color.FromArgb(_dark ? 255 : 0, _dark ? 255 : 0, _dark ? 255 : 0);
        if (Settings.Current.NowPlaying && NowPlaying.Current is Track track)
        {
            int w = column ? thickness : Scale(160);
            int h = column ? Scale(28) : thickness;
            var cell = new Rectangle(column ? 0 : cursor, column ? cursor : 0, w, h);
            string title = string.IsNullOrWhiteSpace(track.Title) ? "正在播放" : track.Title;
            if (title.Length > 16) title = title[..16];
            DrawGlyph(g, GlyphPrev.ToString(), iconFont, fg, cell.X + Scale(2), cell.Y + (h - Scale(16)) / 2f);
            DrawGlyph(g, (track.Playing ? GlyphPause : GlyphPlay).ToString(), iconFont, fg, cell.X + Scale(20), cell.Y + (h - Scale(16)) / 2f);
            if (!column)
                using (var brush = new SolidBrush(fg))
                    g.DrawString(title, textFont, brush, cell.X + Scale(40), (h - g.MeasureString(title, textFont).Height) / 2f);
            DrawGlyph(g, GlyphNext.ToString(), iconFont, fg, cell.Right - Scale(20), cell.Y + (h - Scale(16)) / 2f);
            _hits.Add(new Hit(new Rectangle(cell.X, cell.Y, Scale(18), h), "prev", null));
            _hits.Add(new Hit(new Rectangle(cell.X + Scale(18), cell.Y, Scale(18), h), "play", null));
            _hits.Add(new Hit(new Rectangle(cell.Right - Scale(22), cell.Y, Scale(20), h), "next", null));
            cursor += column ? h : w;
        }
        if (Settings.Current.MicInWidget)
        {
            int w = column ? thickness : Scale(48);
            int h = column ? Scale(28) : thickness;
            var cell = new Rectangle(column ? 0 : cursor, column ? cursor : 0, w, h);
            bool? muted = Audio.MicMuted();
            var color = muted == true ? Color.FromArgb(255, 196, 30, 40) : fg;
            DrawGlyph(g, GlyphMic.ToString(), iconFont, color, cell.X + Scale(4), cell.Y + (h - Scale(16)) / 2f);
            if (!column)
                using (var brush = new SolidBrush(color))
                    g.DrawString(muted == true ? "静音" : "开", textFont, brush, cell.X + Scale(22), (h - Scale(16)) / 2f);
            _hits.Add(new Hit(cell, "mic", null));
            cursor += column ? h : w;
        }
        return cursor;
    }

    List<Slot> Measure()
    {
        using var bmp = new Bitmap(1, 1);
        using var g = Graphics.FromImage(bmp);
        using var iconFont = new Font(Os.IconFont, Scale(16), FontStyle.Regular, GraphicsUnit.Pixel);
        using var boltFont = new Font(Os.IconFont, Scale(11), FontStyle.Regular, GraphicsUnit.Pixel);
        using var textFont = TextFont(Scale(13));
        string style = Settings.Current.Style;
        var slots = new List<Slot>();
        foreach (var device in _devices)
        {
            string text = device.Offline ? "×" : device.Percent is int n
                ? n + (Settings.Current.ShowPercentSign ? "%" : "")
                : "?";
            bool markOn = device.Charging;
            string mark = device.Charging && device.Full ? GlyphCheck.ToString() : device.Charging ? GlyphBolt.ToString() : "";
            var icon = g.MeasureString(Glyph(device), iconFont);
            var label = g.MeasureString(text, textFont);
            var bolt = markOn ? g.MeasureString(mark, boltFont) : SizeF.Empty;
            int w = style switch
            {
                "compact" or "bar" => Math.Max((int)Math.Ceiling(icon.Width), style == "bar" ? Scale(28) : (int)Math.Ceiling(label.Width)) + Scale(8),
                "ring" => Scale(34),
                _ => (int)Math.Ceiling(icon.Width) + Scale(5) + (int)Math.Ceiling(label.Width) + (markOn ? Scale(2) + (int)Math.Ceiling(bolt.Width) : 0),
            };
            int h = style == "ring" ? Scale(34) : Scale(40);
            slots.Add(new Slot(device, text, mark, icon, label, bolt, w, h));
        }
        return slots;
    }

    void DrawSlot(Graphics g, Slot slot, Rectangle cell, Font iconFont, Font textFont, Font boltFont)
    {
        var device = slot.Device;
        int alpha = !device.Live && (Settings.Current.DimSleeping || device.Offline) ? 120 : 255;
        bool low = device.Percent is < 20 && !device.Charging;
        Color fg = Color.FromArgb(alpha, _dark ? 255 : 0, _dark ? 255 : 0, _dark ? 255 : 0);
        Color text = low
            ? Color.FromArgb(alpha, _dark ? 255 : 196, _dark ? 90 : 30, _dark ? 90 : 40)
            : fg;
        Color charge = Color.FromArgb(alpha, _dark ? 96 : 0, _dark ? 205 : 120, _dark ? 255 : 212);
        Color full = Color.FromArgb(alpha, _dark ? 108 : 16, _dark ? 203 : 124, _dark ? 95 : 16);
        Color iconColor = Brand(device, alpha, fg);
        string style = Settings.Current.Style;
        if (style == "ring")
        {
            var box = new Rectangle(cell.X + (cell.Width - Scale(26)) / 2, cell.Y + (cell.Height - Scale(26)) / 2, Scale(26), Scale(26));
            using var track = new Pen(Color.FromArgb(50, iconColor), Math.Max(2, Scale(2)));
            using var ink = new Pen(device.Charging ? charge : low ? text : iconColor, Math.Max(2, Scale(2)));
            g.DrawEllipse(track, box);
            if (device.Percent is int pct && pct > 0)
                g.DrawArc(ink, box, -90, 360f * pct / 100f);
            DrawGlyph(g, Glyph(device), iconFont, iconColor, box.X + (box.Width - slot.Icon.Width) / 2f, box.Y + (box.Height - slot.Icon.Height) / 2f);
            return;
        }

        bool stacked = style is "compact" or "bar";
        float iconX = stacked ? cell.X + (cell.Width - slot.Icon.Width) / 2f : cell.X;
        float iconY = stacked ? cell.Y + Scale(4) : cell.Y + (cell.Height - slot.Icon.Height) / 2f;
        DrawGlyph(g, Glyph(device), iconFont, iconColor, iconX, iconY);
        if (style == "bar")
        {
            DrawLevel(g, device, cell.X + Scale(4), cell.Bottom - Scale(8), cell.Width - Scale(8), low, text, charge, iconColor, alpha);
            DrawMark(g, slot, boltFont, cell.Right - slot.Bolt.Width - Scale(2), iconY, charge, full);
            return;
        }

        float tx = stacked ? cell.X + (cell.Width - slot.Label.Width) / 2f : iconX + slot.Icon.Width + Scale(5);
        float ty = stacked ? iconY + slot.Icon.Height : cell.Y + (cell.Height - slot.Label.Height - Scale(5)) / 2f;
        if (Settings.Current.TextBackdrop && !device.Offline)
        {
            var back = new RectangleF(tx - Scale(2), ty - Scale(1), slot.Label.Width + Scale(4), slot.Label.Height + Scale(2));
            using var brush = new SolidBrush(_dark ? Color.FromArgb(150, 0, 0, 0) : Color.FromArgb(170, 255, 255, 255));
            g.FillRectangle(brush, back);
        }
        using (var brush = new SolidBrush(text))
            g.DrawString(slot.Text, textFont, brush, tx, ty);
        if (device.Percent is int)
            DrawLevel(g, device, tx, ty + slot.Label.Height + Scale(1), Math.Max(1, slot.Label.Width), low, text, charge, iconColor, alpha);
        DrawMark(g, slot, boltFont, tx + slot.Label.Width + Scale(2), stacked ? ty : cell.Y + (cell.Height - slot.Bolt.Height) / 2f, charge, full);
    }

    void DrawLevel(Graphics g, DeviceView device, float x, float y, float width, bool low, Color text, Color charge, Color fg, int alpha)
    {
        if (device.Percent is not int pct) return;
        int fill = pct <= 0 ? 0 : Math.Max(1, (pct * (int)width + 50) / 100);
        int h = Math.Max(2, Scale(2));
        var bar = device.Charging ? charge : low ? text : fg;
        using var track = new SolidBrush(Color.FromArgb(45 * alpha / 255, fg));
        using var ink = new SolidBrush(bar);
        g.FillRectangle(track, x, y, width, h);
        if (fill > 0) g.FillRectangle(ink, x, y, fill, h);
    }

    static void DrawMark(Graphics g, Slot slot, Font font, float x, float y, Color charge, Color full)
    {
        if (!slot.Device.Charging || slot.Mark.Length == 0) return;
        using var brush = new SolidBrush(slot.Device.Full ? full : charge);
        g.DrawString(slot.Mark, font, brush, x, y);
    }

    static void DrawGlyph(Graphics g, string glyph, Font font, Color color, float x, float y)
    {
        using var brush = new SolidBrush(color);
        g.DrawString(glyph, font, brush, x, y);
    }

    Color Brand(DeviceView device, int alpha, Color fg)
    {
        if (!Settings.Current.BrandColors) return fg;
        if (device.Kind == "dualsense") return Color.FromArgb(alpha, _dark ? 80 : 0, _dark ? 176 : 112, _dark ? 240 : 200);
        if (device.Kind == "xbox") return Color.FromArgb(alpha, _dark ? 126 : 16, _dark ? 200 : 124, _dark ? 70 : 16);
        return fg;
    }

    Color Backdrop() => Settings.Current.TextBackdrop
        ? Color.FromArgb(1, 0, 0, 0)
        : Color.FromArgb(1, 0, 0, 0);

    Hit? HitTest(Point point)
    {
        foreach (var hit in _hits)
            if (hit.Bounds.Contains(point)) return hit;
        return null;
    }

    static void Activate(Hit? hit)
    {
        if (hit == null) return;
        if (hit.Action == "device" && hit.Key is string key) HistoryForm.Open(key);
        else if (hit.Action == "play") NowPlaying.Toggle();
        else if (hit.Action == "next") NowPlaying.Next();
        else if (hit.Action == "prev") NowPlaying.Prev();
        else if (hit.Action == "mic") Audio.ToggleMic();
    }

    static Point PointOf(IntPtr lParam)
    {
        int packed = (int)lParam;
        return new Point((short)(packed & 0xFFFF), (short)((packed >> 16) & 0xFFFF));
    }

    static string Glyph(DeviceView device) =>
        (device.Kind == "mouse" ? GlyphMouse : GlyphGamepad).ToString();

    static Font TextFont(int px) => new("Segoe UI Variable Text", px, FontStyle.Regular, GraphicsUnit.Pixel);

    void Present(Bitmap bmp)
    {
        var locked = bmp.LockBits(new Rectangle(0, 0, bmp.Width, bmp.Height),
            System.Drawing.Imaging.ImageLockMode.ReadOnly, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
        int srcStride = Math.Abs(locked.Stride);
        var raw = new byte[srcStride * bmp.Height];
        Marshal.Copy(locked.Scan0, raw, 0, raw.Length);
        bmp.UnlockBits(locked);

        IntPtr screen = GetDC(IntPtr.Zero);
        IntPtr mem = CreateCompatibleDC(screen);
        var info = new BITMAPINFO
        {
            bmiHeader = new BITMAPINFOHEADER
            {
                biSize = Marshal.SizeOf<BITMAPINFOHEADER>(),
                biWidth = bmp.Width,
                biHeight = -bmp.Height,
                biPlanes = 1,
                biBitCount = 32,
            }
        };
        IntPtr section = CreateDIBSection(screen, ref info, 0, out var bits, IntPtr.Zero, 0);
        int dstStride = bmp.Width * 4;
        for (int y = 0; y < bmp.Height; y++)
        {
            for (int x = 0; x < bmp.Width; x++)
            {
                int s = y * srcStride + x * 4;
                byte a = raw[s + 3];
                Marshal.WriteByte(bits, y * dstStride + x * 4, (byte)(raw[s] * a / 255));
                Marshal.WriteByte(bits, y * dstStride + x * 4 + 1, (byte)(raw[s + 1] * a / 255));
                Marshal.WriteByte(bits, y * dstStride + x * 4 + 2, (byte)(raw[s + 2] * a / 255));
                Marshal.WriteByte(bits, y * dstStride + x * 4 + 3, a);
            }
        }
        IntPtr old = SelectObject(mem, section);
        var size = new SIZE(bmp.Width, bmp.Height);
        var src = new POINT(0, 0);
        var blend = new BLENDFUNCTION { BlendOp = 0, SourceConstantAlpha = 255, AlphaFormat = 1 };
        UpdateLayeredWindow(_hwnd, screen, IntPtr.Zero, ref size, mem, ref src, 0, ref blend, 2);
        SelectObject(mem, old);
        DeleteObject(section);
        DeleteDC(mem);
        ReleaseDC(IntPtr.Zero, screen);
    }

    int Scale(int n) => Math.Max(1, n * _dpi / 96);

    static bool IsDarkTaskbar()
    {
        using var key = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
        return key?.GetValue("SystemUsesLightTheme") is not int light || light == 0;
    }

    sealed record Slot(DeviceView Device, string Text, string Mark, SizeF Icon, SizeF Label, SizeF Bolt, int Width, int Height);
    sealed record Hit(Rectangle Bounds, string Action, string? Key);

    const int WS_CHILD = 0x40000000;
    const int WS_CLIPSIBLINGS = 0x04000000;
    const long WS_POPUP = 0x80000000;
    const int WS_EX_NOACTIVATE = 0x08000000;
    const int WS_EX_LAYERED = 0x00080000;
    const int WS_EX_TOOLWINDOW = 0x00000080;
    const int WS_EX_TOPMOST = 0x00000008;
    const int GWL_STYLE = -16;
    [UnmanagedFunctionPointer(CallingConvention.Winapi)]
    delegate IntPtr WndProcDelegate(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam);

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct WNDCLASSEX
    {
        public uint cbSize;
        public uint style;
        public IntPtr lpfnWndProc;
        public int cbClsExtra, cbWndExtra;
        public IntPtr hInstance, hIcon, hCursor, hbrBackground;
        public IntPtr lpszMenuName, lpszClassName;
        public IntPtr hIconSm;
    }
    const uint SWP_NOACTIVATE = 0x0010;
    const uint SWP_SHOWWINDOW = 0x0040;
    static readonly IntPtr HWND_TOP = IntPtr.Zero;
    static readonly IntPtr HWND_TOPMOST = new(-1);

    [StructLayout(LayoutKind.Sequential)]
    struct RECT { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    struct POINT
    {
        public int X, Y;
        public POINT(int x, int y) { X = x; Y = y; }
    }

    [StructLayout(LayoutKind.Sequential)]
    struct SIZE { public int CX, CY; public SIZE(int x, int y) { CX = x; CY = y; } }

    [StructLayout(LayoutKind.Sequential)]
    struct BLENDFUNCTION
    {
        public byte BlendOp, BlendFlags, SourceConstantAlpha, AlphaFormat;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct BITMAPINFOHEADER
    {
        public int biSize, biWidth, biHeight;
        public short biPlanes, biBitCount;
        public int biCompression, biSizeImage, biXPelsPerMeter, biYPelsPerMeter, biClrUsed, biClrImportant;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct BITMAPINFO
    {
        public BITMAPINFOHEADER bmiHeader;
    }

    [DllImport("user32.dll", EntryPoint = "RegisterClassExW", ExactSpelling = true, SetLastError = true)]
    static extern ushort RegisterClassEx(ref WNDCLASSEX wc);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "CreateWindowExW", ExactSpelling = true, SetLastError = true)]
    static extern IntPtr CreateWindowEx(int ex, string cls, string name, int style, int x, int y, int w, int h, IntPtr parent, IntPtr menu, IntPtr inst, IntPtr param);
    [DllImport("user32.dll", EntryPoint = "DefWindowProcW", ExactSpelling = true)]
    static extern IntPtr DefWindowProc(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] static extern bool DestroyWindow(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr hwnd, int cmd);
    [DllImport("user32.dll")] static extern IntPtr SetCapture(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool ReleaseCapture();
    [DllImport("user32.dll")] static extern bool IsWindow(IntPtr hwnd);
    [DllImport("user32.dll", SetLastError = true)] static extern IntPtr SetParent(IntPtr child, IntPtr parent);
    [DllImport("user32.dll", EntryPoint = "GetWindowLongPtrW", ExactSpelling = true)]
    static extern IntPtr GetWindowLongPtr(IntPtr hwnd, int index);
    [DllImport("user32.dll", EntryPoint = "SetWindowLongPtrW", ExactSpelling = true)]
    static extern IntPtr SetWindowLongPtr(IntPtr hwnd, int index, IntPtr value);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr GetModuleHandle(IntPtr name);
    [DllImport("kernel32.dll")] static extern void SetLastError(int err);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "LoadCursorW", ExactSpelling = true)]
    static extern IntPtr LoadCursor(IntPtr inst, IntPtr cursor);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindow(string cls, string? name);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string? name);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr hwnd, out RECT rc);
    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr hwnd, out RECT rc);
    [DllImport("user32.dll")] static extern bool ScreenToClient(IntPtr hwnd, ref POINT pt);
    [DllImport("user32.dll")] static extern int GetDpiForWindow(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] static extern IntPtr GetDC(IntPtr hwnd);
    [DllImport("user32.dll")] static extern int ReleaseDC(IntPtr hwnd, IntPtr dc);
    [DllImport("gdi32.dll")] static extern IntPtr CreateCompatibleDC(IntPtr dc);
    [DllImport("gdi32.dll")] static extern bool DeleteDC(IntPtr dc);
    [DllImport("gdi32.dll")] static extern IntPtr SelectObject(IntPtr dc, IntPtr obj);
    [DllImport("gdi32.dll")] static extern bool DeleteObject(IntPtr obj);
    [DllImport("gdi32.dll")] static extern IntPtr CreateDIBSection(IntPtr hdc, ref BITMAPINFO bmi, uint usage, out IntPtr bits, IntPtr section, uint offset);
    [DllImport("user32.dll", SetLastError = true)]
    static extern bool UpdateLayeredWindow(IntPtr hwnd, IntPtr dst, IntPtr dstPt, ref SIZE size, IntPtr src, ref POINT srcPt, uint color, ref BLENDFUNCTION blend, uint flags);

    public static IntPtr Primary() => ExplorerTaskbar();

    public static List<IntPtr> Taskbars()
    {
        var list = new List<IntPtr>();
        var primary = ExplorerTaskbar();
        if (primary != IntPtr.Zero) list.Add(primary);
        for (var next = IntPtr.Zero; ;)
        {
            next = FindWindowEx(IntPtr.Zero, next, "Shell_SecondaryTrayWnd", null);
            if (next == IntPtr.Zero) break;
            list.Add(next);
        }
        return list;
    }
}

sealed class StripHost : IDisposable
{
    readonly List<TaskbarStrip> _items = [];
    readonly HashSet<IntPtr> _known = [];

    public void Sync()
    {
        var bars = TaskbarStrip.Taskbars();
        for (int i = 0; i < bars.Count; i++)
        {
            var bar = bars[i];
            if (!_known.Add(bar)) continue;
            var captured = bar;
            bool primary = i == 0;
            _items.Add(new TaskbarStrip(() => IsWindow(captured) ? captured : IntPtr.Zero, primary));
        }
    }

    public void ShowMenu() => TrayMenu.Show(Cursor.Position);

    public void Dispose()
    {
        Hotkeys.Detach();
        foreach (var strip in _items) strip.Dispose();
        _items.Clear();
    }

    [DllImport("user32.dll")] static extern bool IsWindow(IntPtr hwnd);
}
