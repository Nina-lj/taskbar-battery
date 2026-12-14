using System.Runtime.InteropServices;

namespace TaskbarBattery;

static class TrayMenu
{
    const int CloseMenu = 0x8001;
    const int WhMouseLl = 14;
    static readonly HookProc HookCallback = OnMouse;
    static ContextMenuStrip? _menu;
    static OwnerWindow? _owner;
    static IntPtr _hook;
    static int _epoch;

    public static void Show(Point screen)
    {
        if (_menu == null)
        {
            _menu = new ContextMenuStrip();
            _owner = new OwnerWindow();
            _menu.Opened += (_, _) => InstallHook();
            _menu.Closed += (_, _) => RemoveHook();
        }
        _epoch++;
        _owner!.Foreground();
        _menu.Items.Clear();
        foreach (var device in Snapshot.Copy())
            _menu.Items.Add(DeviceMenu(device));
        if (_menu.Items.Count > 0) _menu.Items.Add(new ToolStripSeparator());
        _menu.Items.Add(DisplayMenu());
        _menu.Items.Add(AlertMenu());
        _menu.Items.Add(PollMenu());
        _menu.Items.Add(IdleMenu());

        var refresh = new ToolStripMenuItem("立刻刷新");
        refresh.Click += (_, _) => PollClock.Kick();
        _menu.Items.Add(refresh);

        var history = new ToolStripMenuItem("电量历史...");
        history.Click += (_, _) => HistoryForm.Open(null);
        _menu.Items.Add(history);

        var dash = new ToolStripMenuItem("设备面板...");
        dash.Click += (_, _) => DashboardForm.Open();
        _menu.Items.Add(dash);

        var mixer = new ToolStripMenuItem("应用音量...");
        mixer.Click += (_, _) => MixerForm.Open();
        _menu.Items.Add(mixer);

        var record = new ToolStripMenuItem("记录电量历史") { Checked = Settings.Current.RecordHistory };
        record.Click += (_, _) => Settings.Update(s => s.RecordHistory = !s.RecordHistory);
        _menu.Items.Add(record);

        var clear = new ToolStripMenuItem("清除全部电量历史");
        clear.Click += (_, _) => History.Clear(null);
        _menu.Items.Add(clear);

        var hotkeys = new ToolStripMenuItem("麦克风快捷键  Ctrl+Alt+Shift+M / D") { Checked = Settings.Current.MicHotkeys };
        hotkeys.Click += (_, _) => Settings.Update(s => s.MicHotkeys = !s.MicHotkeys);
        _menu.Items.Add(hotkeys);

        var place = new ToolStripMenuItem("恢复到通知区左侧");
        place.Click += (_, _) => Settings.Update(s => s.Along = -1);
        _menu.Items.Add(place);

        var startup = new ToolStripMenuItem("开机启动") { Checked = Startup.Enabled };
        startup.Click += (_, _) =>
        {
            Startup.Set(!Startup.Enabled);
            startup.Checked = Startup.Enabled;
        };
        _menu.Items.Add(startup);

        var exit = new ToolStripMenuItem("退出");
        exit.Click += (_, _) => Application.Exit();
        _menu.Items.Add(exit);
        _menu.Show(screen);
        PostMessage(_owner!.Handle, 0, IntPtr.Zero, IntPtr.Zero);
    }

    static void InstallHook()
    {
        if (_hook != IntPtr.Zero) return;
        _hook = SetWindowsHookEx(WhMouseLl, HookCallback, IntPtr.Zero, 0);
    }

    static void RemoveHook()
    {
        if (_hook == IntPtr.Zero) return;
        UnhookWindowsHookEx(_hook);
        _hook = IntPtr.Zero;
    }

    static IntPtr OnMouse(int code, IntPtr wParam, IntPtr lParam)
    {
        if (code >= 0 && _menu is { Visible: true } && _owner != null)
        {
            int msg = (int)wParam;
            if (msg is 0x0201 or 0x0204 or 0x0207 or 0x00A1 or 0x00A4 or 0x00A7)
            {
                var info = Marshal.PtrToStructure<MsLlHook>(lParam);
                if (!Hits(_menu, new Point(info.Pt.X, info.Pt.Y)))
                    PostMessage(_owner.Handle, CloseMenu, _epoch, IntPtr.Zero);
            }
        }
        return CallNextHookEx(_hook, code, wParam, lParam);
    }

    static bool Hits(ToolStripDropDown menu, Point point)
    {
        if (menu.Visible && menu.RectangleToScreen(menu.ClientRectangle).Contains(point)) return true;
        foreach (ToolStripItem item in menu.Items)
            if (item is ToolStripMenuItem { HasDropDownItems: true } entry && entry.DropDown.Visible && Hits(entry.DropDown, point))
                return true;
        return false;
    }

    sealed class OwnerWindow : NativeWindow
    {
        public OwnerWindow()
        {
            CreateHandle(new CreateParams
            {
                Caption = "TaskbarBattery.MenuOwner",
                Style = unchecked((int)0x80000000),
                ExStyle = 0x80,
                X = -32000,
                Y = -32000,
                Width = 1,
                Height = 1,
            });
        }

        public void Foreground()
        {
            IntPtr fg = GetForegroundWindow();
            uint other = GetWindowThreadProcessId(fg, out _);
            uint ours = GetCurrentThreadId();
            bool attached = other != 0 && other != ours && AttachThreadInput(ours, other, true);
            SetForegroundWindow(Handle);
            if (attached) AttachThreadInput(ours, other, false);
        }

        protected override void WndProc(ref Message m)
        {
            if (m.Msg == CloseMenu && m.WParam == _epoch && _menu is { Visible: true })
                _menu.Close();
            base.WndProc(ref m);
        }
    }

    delegate IntPtr HookProc(int code, IntPtr wParam, IntPtr lParam);

    [StructLayout(LayoutKind.Sequential)]
    struct WinPoint
    {
        public int X, Y;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct MsLlHook
    {
        public WinPoint Pt;
        public uint MouseData, Flags, Time;
        public IntPtr Extra;
    }

    [DllImport("user32.dll", SetLastError = true)]
    static extern IntPtr SetWindowsHookEx(int id, HookProc proc, IntPtr module, uint thread);
    [DllImport("user32.dll")] static extern bool UnhookWindowsHookEx(IntPtr hook);
    [DllImport("user32.dll")] static extern IntPtr CallNextHookEx(IntPtr hook, int code, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] static extern bool AttachThreadInput(uint attach, uint attachTo, bool on);
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] static extern bool PostMessage(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam);

    static ToolStripMenuItem DeviceMenu(DeviceView device)
    {
        string key = device.Key;
        string level = device.Percent is int n ? n + "%" : "—";
        string charge = device.Charging ? "  充电" : "";
        var item = new ToolStripMenuItem($"{Settings.NameOf(device)}    {level}{charge}    {device.Via}");
        bool shown = !(Settings.Current.Hidden ?? []).Contains(key);
        var visible = new ToolStripMenuItem("在任务栏显示") { Checked = shown };
        visible.Click += (_, _) => Settings.Update(s =>
        {
            if (s.Hidden.Contains(key)) s.Hidden.Remove(key);
            else s.Hidden.Add(key);
        });
        var rename = new ToolStripMenuItem("重命名...");
        rename.Click += (_, _) =>
        {
            string? name = Prompt.Ask("重命名", Settings.NameOf(device));
            if (name == null) return;
            Settings.Update(s =>
            {
                if (name.Length == 0) s.Aliases.Remove(key);
                else s.Aliases[key] = name.Length > 64 ? name[..64] : name;
            });
        };
        var history = new ToolStripMenuItem("电量历史...");
        history.Click += (_, _) => HistoryForm.Open(key);
        var dash = new ToolStripMenuItem("在面板中查看");
        dash.Click += (_, _) => DashboardForm.Open();
        var never = new ToolStripMenuItem("空闲时不断开") { Checked = (Settings.Current.NeverIdle ?? []).Contains(key) };
        never.Click += (_, _) => Settings.Update(s =>
        {
            if (s.NeverIdle.Contains(key)) s.NeverIdle.Remove(key);
            else s.NeverIdle.Add(key);
        });
        item.DropDownItems.Add(visible);
        item.DropDownItems.Add(rename);
        item.DropDownItems.Add(AlertFor(key));
        item.DropDownItems.Add(history);
        item.DropDownItems.Add(dash);
        if (device.Kind is "dualsense" or "xbox") item.DropDownItems.Add(never);
        return item;
    }

    static ToolStripMenuItem AlertFor(string key)
    {
        var menu = new ToolStripMenuItem("低电量通知");
        int current = Settings.Current.AlertThresholds.TryGetValue(key, out var custom) ? custom : -1;
        menu.DropDownItems.Add(AlertChoice(key, "使用默认", -1, current < 0));
        menu.DropDownItems.Add(AlertChoice(key, "关闭", 0, current == 0));
        foreach (var level in new[] { 5, 10, 15, 20, 25, 30, 35, 40 })
            menu.DropDownItems.Add(AlertChoice(key, level + "%", level, current == level));
        return menu;
    }

    static ToolStripMenuItem AlertChoice(string key, string label, int value, bool check)
    {
        var item = new ToolStripMenuItem(label) { Checked = check };
        item.Click += (_, _) => Settings.Update(s =>
        {
            if (value < 0) s.AlertThresholds.Remove(key);
            else s.AlertThresholds[key] = value;
        });
        return item;
    }

    static ToolStripMenuItem DisplayMenu()
    {
        var menu = new ToolStripMenuItem("显示");
        menu.DropDownItems.Add(StyleItem("图标", "icon"));
        menu.DropDownItems.Add(StyleItem("图标（紧凑，百分比）", "compact"));
        menu.DropDownItems.Add(StyleItem("图标（紧凑，电量条）", "bar"));
        menu.DropDownItems.Add(StyleItem("环形", "ring"));
        menu.DropDownItems.Add(StyleItem("托盘（百分比）", "tray"));
        menu.DropDownItems.Add(StyleItem("托盘（设备图标）", "trayicon"));
        menu.DropDownItems.Add(new ToolStripSeparator());
        menu.DropDownItems.Add(Toggle("休眠时变淡", s => s.DimSleeping, s => s.DimSleeping = !s.DimSleeping));
        menu.DropDownItems.Add(Toggle("显示百分号", s => s.ShowPercentSign, s => s.ShowPercentSign = !s.ShowPercentSign));
        menu.DropDownItems.Add(Toggle("品牌色", s => s.BrandColors, s => s.BrandColors = !s.BrandColors));
        menu.DropDownItems.Add(Toggle("文字底色", s => s.TextBackdrop, s => s.TextBackdrop = !s.TextBackdrop));
        menu.DropDownItems.Add(Toggle("显示已断开的设备", s => s.ShowDisconnected, s => s.ShowDisconnected = !s.ShowDisconnected));
        menu.DropDownItems.Add(Toggle("任务栏显示正在播放", s => s.NowPlaying, s => s.NowPlaying = !s.NowPlaying));
        menu.DropDownItems.Add(Toggle("任务栏显示麦克风", s => s.MicInWidget, s => s.MicInWidget = !s.MicInWidget));
        menu.DropDownItems.Add(new ToolStripSeparator());
        menu.DropDownItems.Add(MonitorItem("仅主屏幕", "main"));
        menu.DropDownItems.Add(MonitorItem("所有屏幕", "all"));
        return menu;
    }

    static ToolStripMenuItem StyleItem(string label, string style)
    {
        var item = new ToolStripMenuItem(label) { Checked = Settings.Current.Style == style };
        item.Click += (_, _) => Settings.Update(s => s.Style = style);
        return item;
    }

    static ToolStripMenuItem MonitorItem(string label, string monitor)
    {
        var item = new ToolStripMenuItem(label) { Checked = Settings.Current.Monitor == monitor };
        item.Click += (_, _) => Settings.Update(s => s.Monitor = monitor);
        return item;
    }

    static ToolStripMenuItem AlertMenu()
    {
        var menu = new ToolStripMenuItem("低电量提醒");
        foreach (var level in new[] { 0, 5, 10, 15, 20, 25, 30, 35, 40 })
        {
            string label = level == 0 ? "关闭" : "默认 " + level + "%";
            var item = new ToolStripMenuItem(label) { Checked = Settings.Current.DefaultAlert == level };
            int captured = level;
            item.Click += (_, _) => Settings.Update(s => s.DefaultAlert = captured);
            menu.DropDownItems.Add(item);
        }
        menu.DropDownItems.Add(new ToolStripSeparator());
        menu.DropDownItems.Add(Toggle("10% 和 5% 再提醒", s => s.AlertAgain, s => s.AlertAgain = !s.AlertAgain));
        menu.DropDownItems.Add(Toggle("充满时通知", s => s.NotifyFull, s => s.NotifyFull = !s.NotifyFull));
        return menu;
    }

    static ToolStripMenuItem PollMenu()
    {
        var menu = new ToolStripMenuItem("刷新间隔");
        foreach (var seconds in new[] { 5, 15, 30, 60 })
        {
            var item = new ToolStripMenuItem(seconds + " 秒") { Checked = Settings.Current.PollSeconds == seconds };
            int captured = seconds;
            item.Click += (_, _) => Settings.Update(s => s.PollSeconds = captured);
            menu.DropDownItems.Add(item);
        }
        return menu;
    }

    static ToolStripMenuItem IdleMenu()
    {
        var menu = new ToolStripMenuItem("空闲断开蓝牙手柄");
        foreach (var minutes in new[] { 0, 10, 15, 30, 60 })
        {
            string label = minutes == 0 ? "关闭" : minutes + " 分钟";
            var item = new ToolStripMenuItem(label) { Checked = Settings.Current.IdleDisconnectMinutes == minutes };
            int captured = minutes;
            item.Click += (_, _) => Settings.Update(s => s.IdleDisconnectMinutes = captured);
            menu.DropDownItems.Add(item);
        }
        return menu;
    }

    static ToolStripMenuItem Toggle(string label, Func<AppSettings, bool> get, Action<AppSettings> flip)
    {
        var item = new ToolStripMenuItem(label) { Checked = get(Settings.Current) };
        item.Click += (_, _) => Settings.Update(flip);
        return item;
    }
}

static class PollClock
{
    static readonly object Gate = new();
    static DateTime _at;
    static bool _force;

    public static void Kick()
    {
        lock (Gate) _force = true;
    }

    public static bool Due()
    {
        lock (Gate)
        {
            if (_force)
            {
                _force = false;
                _at = DateTime.UtcNow;
                return true;
            }
            int seconds = Math.Clamp(Settings.Current.PollSeconds, 5, 3600);
            if (_at != default && (DateTime.UtcNow - _at).TotalSeconds < seconds) return false;
            _at = DateTime.UtcNow;
            return true;
        }
    }
}
