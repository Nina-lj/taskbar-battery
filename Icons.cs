namespace TaskbarBattery;

static class Icons
{
    public static void Mouse(Graphics g, Rectangle r, Color c)
    {
        using var pen = new Pen(c, Math.Max(1.4f, r.Width / 10f));
        pen.StartCap = System.Drawing.Drawing2D.LineCap.Round;
        pen.EndCap = System.Drawing.Drawing2D.LineCap.Round;
        var body = Inflate(r, 0.18f, 0.08f);
        g.DrawEllipse(pen, body);
        float mid = body.Left + body.Width / 2;
        g.DrawLine(pen, mid, body.Top + 2, mid, body.Top + body.Height / 3);
    }

    public static void DualSense(Graphics g, Rectangle r, Color c)
    {
        using var pen = new Pen(c, Math.Max(1.4f, r.Width / 10f));
        using var brush = new SolidBrush(c);
        var body = Inflate(r, 0.08f, 0.22f);
        int radius = Math.Max(3, (int)(body.Height / 2));
        using var path = Round(body, radius);
        g.DrawPath(pen, path);
        float y = body.Top + body.Height / 2;
        int dot = Math.Max(2, r.Width / 7);
        g.FillEllipse(brush, body.Left + body.Width * 0.22f, y - dot, dot * 2, dot * 2);
        g.FillEllipse(brush, body.Right - body.Width * 0.22f - dot * 2, y - dot, dot * 2, dot * 2);
    }

    public static void Xbox(Graphics g, Rectangle r, Color c)
    {
        using var brush = new SolidBrush(c);
        using var pen = new Pen(Color.White, Math.Max(1.6f, r.Width / 8f));
        pen.StartCap = System.Drawing.Drawing2D.LineCap.Round;
        pen.EndCap = System.Drawing.Drawing2D.LineCap.Round;
        var body = Inflate(r, 0.12f, 0.12f);
        g.FillEllipse(brush, body);
        float m = body.Width * 0.28f;
        g.DrawLine(pen, body.Left + m, body.Top + m, body.Right - m, body.Bottom - m);
        g.DrawLine(pen, body.Right - m, body.Top + m, body.Left + m, body.Bottom - m);
    }

    public static void Bolt(Graphics g, Rectangle r, Color c)
    {
        using var brush = new SolidBrush(c);
        float x = r.Left, y = r.Top, w = r.Width, h = r.Height;
        PointF[] pts =
        [
            new(x + w * 0.55f, y),
            new(x + w * 0.15f, y + h * 0.55f),
            new(x + w * 0.48f, y + h * 0.55f),
            new(x + w * 0.38f, y + h),
            new(x + w * 0.88f, y + h * 0.38f),
            new(x + w * 0.52f, y + h * 0.38f),
        ];
        g.FillPolygon(brush, pts);
    }

    static RectangleF Inflate(Rectangle r, float x, float y)
    {
        float dx = r.Width * x, dy = r.Height * y;
        return new RectangleF(r.Left + dx, r.Top + dy, r.Width - dx * 2, r.Height - dy * 2);
    }

    static System.Drawing.Drawing2D.GraphicsPath Round(RectangleF r, int radius)
    {
        int d = radius * 2;
        var path = new System.Drawing.Drawing2D.GraphicsPath();
        path.AddArc(r.Left, r.Top, d, d, 180, 90);
        path.AddArc(r.Right - d, r.Top, d, d, 270, 90);
        path.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90);
        path.AddArc(r.Left, r.Bottom - d, d, d, 90, 90);
        path.CloseFigure();
        return path;
    }
}
