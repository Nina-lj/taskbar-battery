namespace TaskbarBattery;

static class Prompt
{
    public static string? Ask(string title, string initial)
    {
        using var form = new Form
        {
            Text = title,
            FormBorderStyle = FormBorderStyle.FixedDialog,
            StartPosition = FormStartPosition.CenterScreen,
            MinimizeBox = false,
            MaximizeBox = false,
            ClientSize = new Size(360, 118),
            ShowInTaskbar = false,
        };
        var hint = new Label { Text = "留空则恢复原来的名字", Left = 12, Top = 10, Width = 336 };
        var box = new TextBox { Left = 12, Top = 32, Width = 336, Text = initial };
        var ok = new Button { Text = "确定", DialogResult = DialogResult.OK, Left = 188, Top = 72, Width = 75 };
        var cancel = new Button { Text = "取消", DialogResult = DialogResult.Cancel, Left = 272, Top = 72, Width = 75 };
        form.Controls.AddRange([hint, box, ok, cancel]);
        form.AcceptButton = ok;
        form.CancelButton = cancel;
        return form.ShowDialog() == DialogResult.OK ? box.Text.Trim() : null;
    }
}

sealed class HistoryForm : Form
{
    const int GapHours = 4;
    readonly List<(Rectangle Rect, string Id)> _hits = [];
    readonly System.Windows.Forms.Timer _tick = new() { Interval = 15000 };
    int _days = 1;
    string _key = "";
    string _name = "";
    string _hover = "";

    HistoryForm()
    {
        Text = "电量历史";
        Font = new Font("Segoe UI", 10);
        StartPosition = FormStartPosition.CenterScreen;
        FormBorderStyle = FormBorderStyle.Sizable;
        MinimumSize = new Size(S(880), S(640));
        ClientSize = new Size(S(980), S(700));
        SetStyle(ControlStyles.OptimizedDoubleBuffer | ControlStyles.AllPaintingInWmPaint | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        DoubleBuffered = true;
        _tick.Tick += (_, _) => Invalidate();
        _tick.Start();
        FormClosed += (_, _) => _tick.Stop();
    }

    int S(int n) => Math.Max(1, (int)Math.Round(n * DeviceDpi / 96.0));

    public static void Open(string? key)
    {
        var form = Application.OpenForms.OfType<HistoryForm>().FirstOrDefault() ?? new HistoryForm();
        form.SelectDevice(key);
        form.Show();
        form.Activate();
    }

    void SelectDevice(string? key)
    {
        var devices = Snapshot.Copy();
        _key = string.IsNullOrEmpty(key) ? devices.FirstOrDefault()?.Key ?? "" : key;
        var match = devices.FirstOrDefault(d => d.Key == _key);
        _name = match == null ? _key : Settings.NameOf(match);
        Invalidate();
    }

    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        int dark = LightTheme() ? 0 : 1;
        if (DwmSetWindowAttribute(Handle, 20, ref dark, 4) != 0)
            DwmSetWindowAttribute(Handle, 19, ref dark, 4);
        BackColor = Theme().Bg;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        string hover = _hits.FirstOrDefault(h => h.Rect.Contains(e.Location)).Id ?? "";
        if (hover == _hover) return;
        _hover = hover;
        Cursor = hover.Length > 0 ? Cursors.Hand : Cursors.Default;
        Invalidate();
    }

    protected override void OnMouseLeave(EventArgs e)
    {
        _hover = "";
        Cursor = Cursors.Default;
        Invalidate();
    }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        var hit = _hits.FirstOrDefault(h => h.Rect.Contains(e.Location)).Id;
        if (hit is "1" or "7" or "30") _days = int.Parse(hit);
        else if (hit == "clear" && _key.Length > 0 &&
                 MessageBox.Show(this, "清除这台设备的电量记录？", "电量历史", MessageBoxButtons.YesNo, MessageBoxIcon.Question) == DialogResult.Yes)
            History.Clear(_key);
        else if (hit == "dash")
        {
            Close();
            DashboardForm.Open();
            return;
        }
        else return;
        Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
        g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.ClearTypeGridFit;
        var p = Theme();
        g.Clear(p.Bg);
        _hits.Clear();
        int w = ClientSize.Width;
        int margin = S(24);
        using var ui = new Font("Segoe UI", 10, FontStyle.Regular, GraphicsUnit.Point);
        using var title = new Font("Segoe UI", 17, FontStyle.Bold, GraphicsUnit.Point);
        using var value = new Font("Segoe UI", 16, FontStyle.Bold, GraphicsUnit.Point);
        using var icon = new Font(Os.IconFont, 11, FontStyle.Regular, GraphicsUnit.Point);

        var b24 = new Rectangle(margin, S(18), S(150), S(38));
        var b7 = new Rectangle(b24.Right + S(10), b24.Y, S(150), S(38));
        var b30 = new Rectangle(b7.Right + S(10), b24.Y, S(150), S(38));
        var clear = new Rectangle(w - margin - S(192), b24.Y, S(192), S(38));
        var back = new Rectangle(w - margin - S(210), S(74), S(210), S(38));
        DrawButton(g, p, ui, b24, "最近 24 小时", _days == 1, false, "1");
        DrawButton(g, p, ui, b7, "最近 7 天", _days == 7, false, "7");
        DrawButton(g, p, ui, b30, "最近 30 天", _days == 30, false, "30");
        DrawButton(g, p, ui, clear, "清除这台的记录", false, true, "clear");
        DrawButton(g, p, ui, back, "返回设备面板", false, false, "dash", icon);

        DrawText(g, title, $"电量历史   ·   {_name}", new Rectangle(margin, S(70), back.Left - margin - S(12), S(44)), p.Text);

        var samples = History.Read(string.IsNullOrEmpty(_key) ? null : _key, TimeSpan.FromDays(_days));
        var forecast = History.Read(string.IsNullOrEmpty(_key) ? null : _key, TimeSpan.FromDays(30));
        int count = samples.Count;
        int last = count > 0 ? samples[^1].Percent : 0;
        int low = count > 0 ? samples.Min(s => s.Percent) : 0;
        int high = count > 0 ? samples.Max(s => s.Percent) : 0;
        int change = count >= 2 ? samples[^1].Percent - samples[0].Percent : 0;
        string delta = count >= 2 ? $"{change:+0;-0;0} 个百分点" : "—";
        Color deltaColor = count < 2 ? p.Text : change < 0 ? p.Red : change > 0 ? p.Green : p.Text;
        int gap = S(10);
        int cardW = Math.Max(S(80), (w - 2 * margin - 4 * gap) / 5);
        string[] heads = ["最新", "最低", "最高", "变化", "读数"];
        string[] vals = [count > 0 ? last + "%" : "—", count > 0 ? low + "%" : "—", count > 0 ? high + "%" : "—", delta, count.ToString()];
        Color[] colors = [p.Blue, p.Text, p.Text, deltaColor, p.Text];
        for (int i = 0; i < 5; i++)
        {
            var card = new Rectangle(margin + i * (cardW + gap), S(148), cardW, S(76));
            Round(g, card, p.Panel, p.Border, S(12));
            DrawText(g, ui, heads[i], new Rectangle(card.X + S(14), card.Y + S(8), card.Width - S(20), S(22)), p.Muted);
            DrawText(g, value, vals[i], new Rectangle(card.X + S(14), card.Y + S(32), card.Width - S(20), S(34)), colors[i]);
        }

        var eta = new Rectangle(margin, S(237), w - 2 * margin, S(81));
        Round(g, eta, p.Panel, p.Border, S(12));
        DrawText(g, ui, "预计还能用", new Rectangle(eta.X + S(16), eta.Y + S(8), eta.Width / 2, S(22)), p.Muted);
        var (etaValue, etaDetail, etaColor) = Forecast(forecast);
        DrawText(g, value, etaValue, new Rectangle(eta.X + S(16), eta.Y + S(34), eta.Width / 2 - S(20), S(36)), etaColor);
        DrawText(g, ui, etaDetail, new Rectangle(eta.X + eta.Width / 2, eta.Y + S(36), eta.Width / 2 - S(16), S(34)), p.Muted);

        var panel = new Rectangle(margin, S(332), w - 2 * margin, ClientSize.Height - S(332) - S(22));
        if (panel.Height > S(140))
        {
            Round(g, panel, p.Panel, p.Border, S(14));
            DrawText(g, ui, "蓝色是记录的电量，绿色是上升", new Rectangle(panel.X + S(18), panel.Y + S(8), panel.Width - S(30), S(28)), p.Muted);
            var plot = new Rectangle(panel.X + S(78), panel.Y + S(48), panel.Width - S(99), panel.Height - S(114));
            if (plot.Width > S(80) && plot.Height > S(60))
                PaintPlot(g, p, ui, panel, plot, samples);
        }
    }

    void PaintPlot(Graphics g, Palette p, Font ui, Rectangle panel, Rectangle plot, List<Sample> samples)
    {
        using (var brush = new SolidBrush(p.Chart))
            FillRound(g, plot, brush, S(6));
        using var grid = new Pen(p.Grid);
        for (int i = 0; i <= 4; i++)
        {
            int y = plot.Top + plot.Height * i / 4;
            g.DrawLine(grid, plot.Left, y, plot.Right, y);
            DrawText(g, ui, (100 - i * 25) + "%", new Rectangle(panel.Left + S(8), y - S(12), plot.Left - panel.Left - S(16), S(24)), p.Muted, right: true);
            int x = plot.Left + plot.Width * i / 4;
            g.DrawLine(grid, x, plot.Top, x, plot.Bottom);
        }
        if (samples.Count == 0)
        {
            DrawText(g, ui, "这段时间没有记录", plot, p.Muted, center: true);
        }
        else
        {
            var now = DateTime.UtcNow;
            var since = now.AddDays(-_days);
            double span = Math.Max(1, (now - since).TotalSeconds);
            using var blue = new Pen(p.Blue, Math.Max(2, S(2))) { StartCap = System.Drawing.Drawing2D.LineCap.Round, EndCap = System.Drawing.Drawing2D.LineCap.Round };
            using var green = new Pen(p.Green, Math.Max(2, S(2))) { StartCap = System.Drawing.Drawing2D.LineCap.Round, EndCap = System.Drawing.Drawing2D.LineCap.Round };
            int px = 0, py = 0, prev = -1;
            DateTime pt = default;
            for (int i = 0; i < samples.Count; i++)
            {
                var sample = samples[i];
                int x = plot.Left + (int)(plot.Width * Math.Clamp((sample.At - since).TotalSeconds / span, 0, 1));
                int y = plot.Bottom - plot.Height * sample.Percent / 100;
                bool joined = pt != default && (sample.At - pt).TotalHours <= GapHours && Math.Abs(sample.Percent - prev) <= 25;
                bool rising = joined && sample.Percent > prev;
                if (joined) g.DrawLine(rising ? green : blue, px, py, x, y);
                if (i == samples.Count - 1 || samples.Count <= 70 || i % 10 == 0)
                {
                    int r = S(i == samples.Count - 1 ? 4 : 2);
                    using var dot = new SolidBrush(rising ? p.Green : p.Blue);
                    g.FillEllipse(dot, x - r, y - r, r * 2, r * 2);
                }
                px = x; py = y; pt = sample.At; prev = sample.Percent;
            }
        }
        string start = _days == 1 ? "24 小时前" : $"{_days} 天前";
        DrawText(g, ui, start, new Rectangle(plot.Left, plot.Bottom + S(6), S(160), S(24)), p.Muted);
        DrawText(g, ui, "现在", new Rectangle(plot.Right - S(70), plot.Bottom + S(6), S(70), S(24)), p.Muted, right: true);
        DrawText(g, ui, "趋势是估算，缺的采样不会补上。", new Rectangle(plot.Left, plot.Bottom + S(30), plot.Width, S(24)), p.Muted, center: true);
    }

    (string Value, string Detail, Color Color) Forecast(List<Sample> samples)
    {
        var p = Theme();
        var live = Snapshot.Copy().FirstOrDefault(d => d.Key == _key);
        if (live?.Charging == true)
            return ("正在充电", "充电时不算剩余时间。", p.Green);
        if (samples.Count == 0 || (DateTime.UtcNow - samples[^1].At).TotalHours > 6)
            return ("没有最近的读数", "设备连上之后会继续估算。", p.Blue);
        double hours = (samples[^1].At - samples[0].At).TotalHours;
        int drop = samples[0].Percent - samples[^1].Percent;
        int charging = samples.Count(s => s.Charging);
        if (samples.Count < 4 || hours < 2)
            return ("正在收集", "需要 4 次读数、2 小时，并且至少下降 3%。", p.Blue);
        if (drop < 3 || charging * 5 > samples.Count)
            return ("下降还不明显", "要有一段稳定的放电才估算。", p.Blue);
        double perHour = drop / hours;
        double left = samples[^1].Percent / perHour;
        int total = (int)Math.Round(left);
        string text = total >= 24 ? $"约 {total / 24} 天 {total % 24} 小时" : $"约 {total} 小时";
        return (text, $"近期放电 {perHour * 24:0.0} %/天 · {samples.Count} 次读数", p.Blue);
    }

    void DrawButton(Graphics g, Palette p, Font font, Rectangle rect, string label, bool active, bool danger, string id, Font? glyph = null)
    {
        bool hot = _hover == id;
        Color fill = active ? p.BtnActive : hot ? p.BtnDown : p.Panel;
        Color edge = active || hot ? p.Blue : p.Border;
        Color ink = danger ? p.Red : active ? p.Text : p.Muted;
        Round(g, rect, fill, edge, S(12));
        var textRect = rect;
        if (glyph != null)
        {
            DrawText(g, glyph, "\uE72B", new Rectangle(rect.X + S(8), rect.Y, S(22), rect.Height), p.Blue, center: true);
            textRect = new Rectangle(rect.X + S(28), rect.Y, rect.Width - S(34), rect.Height);
        }
        DrawText(g, font, label, textRect, ink, center: true);
        _hits.Add((rect, id));
    }

    static void Round(Graphics g, Rectangle rect, Color fill, Color border, int radius)
    {
        using var brush = new SolidBrush(fill);
        using var pen = new Pen(border);
        FillRound(g, rect, brush, radius);
        using var path = RoundPath(rect, radius);
        g.DrawPath(pen, path);
    }

    static void FillRound(Graphics g, Rectangle rect, Brush brush, int radius)
    {
        using var path = RoundPath(rect, radius);
        g.FillPath(brush, path);
    }

    static System.Drawing.Drawing2D.GraphicsPath RoundPath(Rectangle rect, int radius)
    {
        int d = Math.Max(2, radius * 2);
        var path = new System.Drawing.Drawing2D.GraphicsPath();
        path.AddArc(rect.X, rect.Y, d, d, 180, 90);
        path.AddArc(rect.Right - d, rect.Y, d, d, 270, 90);
        path.AddArc(rect.Right - d, rect.Bottom - d, d, d, 0, 90);
        path.AddArc(rect.X, rect.Bottom - d, d, d, 90, 90);
        path.CloseFigure();
        return path;
    }

    static void DrawText(Graphics g, Font font, string text, Rectangle rect, Color color, bool center = false, bool right = false)
    {
        var format = new StringFormat
        {
            LineAlignment = StringAlignment.Center,
            Trimming = StringTrimming.EllipsisCharacter,
            FormatFlags = StringFormatFlags.NoWrap,
            Alignment = center ? StringAlignment.Center : right ? StringAlignment.Far : StringAlignment.Near,
        };
        using var brush = new SolidBrush(color);
        g.DrawString(text, font, brush, rect, format);
    }

    static bool LightTheme()
    {
        using var key = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
        return key?.GetValue("AppsUseLightTheme") is int light && light != 0;
    }

    static Palette Theme() => LightTheme() ? Light : Dark;

    static readonly Palette Dark = new(
        Color.FromArgb(12, 17, 28), Color.FromArgb(22, 30, 45), Color.FromArgb(15, 23, 37),
        Color.FromArgb(47, 63, 83), Color.FromArgb(42, 55, 74), Color.FromArgb(232, 240, 252),
        Color.FromArgb(165, 182, 202), Color.FromArgb(91, 166, 255), Color.FromArgb(59, 215, 158),
        Color.FromArgb(255, 132, 147), Color.FromArgb(38, 59, 83), Color.FromArgb(31, 67, 112));

    static readonly Palette Light = new(
        Color.FromArgb(243, 245, 248), Color.White, Color.FromArgb(250, 251, 253),
        Color.FromArgb(209, 215, 224), Color.FromArgb(228, 232, 238), Color.FromArgb(24, 32, 44),
        Color.FromArgb(92, 104, 120), Color.FromArgb(0, 103, 192), Color.FromArgb(16, 137, 62),
        Color.FromArgb(196, 43, 28), Color.FromArgb(214, 226, 240), Color.FromArgb(224, 236, 252));

    readonly record struct Palette(
        Color Bg, Color Panel, Color Chart, Color Border, Color Grid, Color Text, Color Muted,
        Color Blue, Color Green, Color Red, Color BtnDown, Color BtnActive);

    [System.Runtime.InteropServices.DllImport("dwmapi.dll")]
    static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);
}

sealed class DashboardForm : Form
{
    readonly ListView _list = new() { Dock = DockStyle.Fill, View = View.Details, FullRowSelect = true, GridLines = true };

    DashboardForm()
    {
        Text = "设备";
        ClientSize = new Size(640, 320);
        StartPosition = FormStartPosition.CenterScreen;
        Font = new Font("Segoe UI", 9);
        _list.Columns.Add("设备", 140);
        _list.Columns.Add("电量", 70);
        _list.Columns.Add("状态", 80);
        _list.Columns.Add("连接", 100);
        _list.Columns.Add("7 天掉电", 200);
        Controls.Add(_list);
        Load += (_, _) => Fill();
    }

    public static void Open()
    {
        var form = Application.OpenForms.OfType<DashboardForm>().FirstOrDefault() ?? new DashboardForm();
        form.Fill();
        form.Show();
        form.Activate();
    }

    void Fill()
    {
        _list.Items.Clear();
        foreach (var device in Snapshot.Copy())
        {
            var week = History.Read(device.Key, TimeSpan.FromDays(7));
            string drain = "—";
            if (week.Count >= 2)
            {
                double hours = (week[^1].At - week[0].At).TotalHours;
                int drop = week[0].Percent - week[^1].Percent;
                if (hours >= 1 && drop > 0) drain = $"约 {drop / hours:0.#}% / 小时";
            }
            string state = device.Offline ? "断开" : device.Charging ? "充电" : device.Live ? "使用中" : "休眠";
            string level = device.Percent is int n ? n + "%" : "—";
            _list.Items.Add(new ListViewItem([Settings.NameOf(device), level, state, device.Via, drain]));
        }
    }
}
