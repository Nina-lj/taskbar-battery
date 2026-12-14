using System.Runtime.InteropServices;
using System.Text.Json;
using Microsoft.Win32;

namespace TaskbarBattery;

static class Program
{
    [STAThread]
    static void Main(string[] args)
    {
        Directory.CreateDirectory(Paths.Dir);
        Settings.Load();
        Settings.Changed += Hotkeys.Apply;
        if (args.Any(a => a.Equals("--once", StringComparison.OrdinalIgnoreCase)))
        {
            AttachConsole(-1);
            XboxReader.Arm();
            Thread.Sleep(500);
            var sora = SoraV3Reader.Read();
            List<DeviceView> devices;
            if (HubBattery.Available)
            {
                devices = HubBattery.Merge(sora, HubBattery.Read());
                Snapshot.SetHid(devices);
                Snapshot.SetXbox([]);
                Snapshot.SetBluetooth([]);
            }
            else
            {
                var pads = DualSenseWatcher.Read();
                var xbox = XboxReader.Read();
                var vendors = VendorBattery.Read();
                var bluetooth = BluetoothBattery.Read();
                devices = [..sora, ..pads, ..xbox, ..vendors, ..bluetooth];
                Snapshot.SetHid(sora.Concat(pads).Concat(vendors).ToList());
                Snapshot.SetXbox(xbox);
                Snapshot.SetBluetooth(bluetooth);
            }
            Console.Out.WriteLine(JsonSerializer.Serialize(devices, new JsonSerializerOptions { WriteIndented = true }));
            return;
        }

        using var mutex = new Mutex(true, @"Local\TaskbarBattery.Single", out bool first);
        if (!first) return;
        ApplicationConfiguration.Initialize();
        XboxReader.Arm();
        Startup.Ensure();
        Application.Run(new TrayContext());
    }

    [DllImport("kernel32.dll")] static extern bool AttachConsole(int pid);

    internal static Icon AppIcon()
    {
        using var stream = typeof(Program).Assembly.GetManifestResourceStream("TaskbarBattery.app.ico");
        if (stream == null) return SystemIcons.Application;
        var bytes = new byte[stream.Length];
        stream.ReadExactly(bytes);
        return new Icon(new MemoryStream(bytes));
    }
}

static class Startup
{
    const string Name = "TaskbarBattery";
    const string Run = @"Software\Microsoft\Windows\CurrentVersion\Run";

    public static bool Enabled
    {
        get
        {
            using var key = Registry.CurrentUser.OpenSubKey(Run);
            return key?.GetValue(Name) is string;
        }
    }

    public static void Ensure()
    {
        if (!Enabled) Set(true);
    }

    public static void Set(bool on)
    {
        using var key = Registry.CurrentUser.OpenSubKey(Run, true);
        if (key == null) return;
        if (!on) key.DeleteValue(Name, false);
        else key.SetValue(Name, $"\"{Environment.ProcessPath}\"");
    }
}

sealed class TrayContext : ApplicationContext
{
    readonly StripHost _host = new();
    readonly Icon _appIcon = Program.AppIcon();
    readonly NotifyIcon _icon;
    readonly System.Windows.Forms.Timer _ui = new() { Interval = 1000 };
    int _hidBusy;
    int _btBusy;
    List<DeviceView> _sora = [];

    public TrayContext()
    {
        _icon = new NotifyIcon
        {
            Icon = _appIcon,
            Visible = true,
            Text = "任务栏电量",
        };
        Toasts.ShowTip = (title, body) => _icon.ShowBalloonTip(4000, title, body, ToolTipIcon.Info);
        _icon.MouseUp += (_, e) =>
        {
            if (e.Button == MouseButtons.Right) _host.ShowMenu();
            else HistoryForm.Open(null);
        };
        _ui.Tick += (_, _) => UiTick();
        _ui.Start();
        _host.Sync();
        PollHid();
        PollXbox();
        PollBluetooth();
    }

    void UiTick()
    {
        _host.Sync();
        if (PollClock.Due())
        {
            PollHid();
            PollXbox();
            PollBluetooth();
        }
        var all = Snapshot.Copy();
        var shown = Snapshot.ForStrip();
        History.Observe(all);
        Alerts.Observe(all);
        IdleWatch.Check(all);
        if (Settings.Current.NowPlaying) _ = NowPlaying.PollAsync();
        TrayIcons.Sync(shown, Settings.Current.Style is "tray" or "trayicon");
        string tip = string.Join("  ", shown.Select(d =>
        {
            string level = d.Percent is int n ? n + "%" : "—";
            return d.Via.Contains(',') ? $"{d.Name} {level} ({d.Via})" : $"{d.Name} {level}";
        }));
        _icon.Text = tip.Length == 0 ? "任务栏电量" : tip.Length > 120 ? tip[..120] : tip;
    }

    void PollHid()
    {
        if (Interlocked.Exchange(ref _hidBusy, 1) == 1) return;
        ThreadPool.QueueUserWorkItem(_ =>
        {
            try
            {
                _sora = SoraV3Reader.Read();
                if (HubBattery.Available)
                {
                    Snapshot.SetHid(HubBattery.Merge(_sora, HubBattery.Read()));
                    Snapshot.SetXbox([]);
                    Snapshot.SetBluetooth([]);
                }
                else
                {
                    var list = new List<DeviceView>(_sora);
                    list.AddRange(DualSenseWatcher.Read());
                    list.AddRange(VendorBattery.Read());
                    Snapshot.SetHid(list);
                }
            }
            catch (Exception ex)
            {
                Log.Write("poll: " + ex);
            }
            finally
            {
                Interlocked.Exchange(ref _hidBusy, 0);
            }
        });
    }

    void PollXbox()
    {
        if (HubBattery.Available) return;
        try { Snapshot.SetXbox(XboxReader.Read()); }
        catch (Exception ex) { Log.Write("xbox: " + ex.Message); }
    }

    void PollBluetooth()
    {
        if (HubBattery.Available) return;
        if (Interlocked.Exchange(ref _btBusy, 1) == 1) return;
        ThreadPool.QueueUserWorkItem(_ =>
        {
            try { Snapshot.SetBluetooth(BluetoothBattery.Read()); }
            catch (Exception ex) { Log.Write("bt: " + ex.Message); }
            finally { Interlocked.Exchange(ref _btBusy, 0); }
        });
    }

    protected override void ExitThreadCore()
    {
        _ui.Stop();
        TrayIcons.Clear();
        _icon.Visible = false;
        _icon.Dispose();
        if (!ReferenceEquals(_appIcon, SystemIcons.Application)) _appIcon.Dispose();
        _host.Dispose();
        base.ExitThreadCore();
    }
}
