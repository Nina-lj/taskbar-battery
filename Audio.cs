using NAudio.CoreAudioApi;

namespace TaskbarBattery;

static class Audio
{
    public static bool? MicMuted()
    {
        try
        {
            using var devices = new MMDeviceEnumerator();
            using var mic = devices.GetDefaultAudioEndpoint(DataFlow.Capture, Role.Multimedia);
            return mic.AudioEndpointVolume.Mute;
        }
        catch
        {
            return null;
        }
    }

    public static void ToggleMic()
    {
        try
        {
            using var devices = new MMDeviceEnumerator();
            using var mic = devices.GetDefaultAudioEndpoint(DataFlow.Capture, Role.Multimedia);
            bool mute = !mic.AudioEndpointVolume.Mute;
            mic.AudioEndpointVolume.Mute = mute;
            Toasts.Show(mute ? "麦克风已静音" : "麦克风已打开", "Ctrl+Alt+Shift+M");
        }
        catch (Exception ex)
        {
            Log.Write("mic: " + ex.Message);
        }
    }

    public static void ToggleSpeakers()
    {
        try
        {
            using var devices = new MMDeviceEnumerator();
            using var speakers = devices.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia);
            bool mute = !speakers.AudioEndpointVolume.Mute;
            speakers.AudioEndpointVolume.Mute = mute;
            Toasts.Show(mute ? "扬声器已静音" : "扬声器已打开", "Ctrl+Alt+Shift+D");
        }
        catch (Exception ex)
        {
            Log.Write("deafen: " + ex.Message);
        }
    }

    public static void BumpMaster(float delta)
    {
        try
        {
            using var devices = new MMDeviceEnumerator();
            using var speakers = devices.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia);
            float level = speakers.AudioEndpointVolume.MasterVolumeLevelScalar;
            speakers.AudioEndpointVolume.MasterVolumeLevelScalar = Math.Clamp(level + delta, 0, 1);
        }
        catch (Exception ex)
        {
            Log.Write("vol: " + ex.Message);
        }
    }
}

sealed class MixerForm : Form
{
    readonly MMDeviceEnumerator _devices = new();
    readonly MMDevice _render;

    public MixerForm()
    {
        Text = "应用音量";
        FormBorderStyle = FormBorderStyle.FixedToolWindow;
        StartPosition = FormStartPosition.CenterScreen;
        ClientSize = new Size(420, 460);
        ShowInTaskbar = false;
        Font = new Font("Segoe UI", 9);
        _render = _devices.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia);
        Build();
        FormClosed += (_, _) =>
        {
            _render.Dispose();
            _devices.Dispose();
        };
    }

    public static void Open()
    {
        try
        {
            var form = Application.OpenForms.OfType<MixerForm>().FirstOrDefault() ?? new MixerForm();
            form.Show();
            form.Activate();
        }
        catch (Exception ex)
        {
            Log.Write("mixer: " + ex.Message);
        }
    }

    void Build()
    {
        int scroll = Controls.OfType<Panel>().FirstOrDefault()?.VerticalScroll.Value ?? 0;
        Controls.Clear();
        var panel = new Panel { Dock = DockStyle.Fill, AutoScroll = true };
        int y = 8;
        y = AddRow(panel, "主音量", _render.AudioEndpointVolume.MasterVolumeLevelScalar, _render.AudioEndpointVolume.Mute, y,
            value => _render.AudioEndpointVolume.MasterVolumeLevelScalar = value,
            mute => _render.AudioEndpointVolume.Mute = mute);
        var sessions = _render.AudioSessionManager.Sessions;
        for (int i = 0; i < sessions.Count; i++)
        {
            var session = sessions[i];
            string name = SessionName(session);
            float volume;
            bool mute;
            try
            {
                volume = session.SimpleAudioVolume.Volume;
                mute = session.SimpleAudioVolume.Mute;
            }
            catch
            {
                continue;
            }
            var held = session;
            y = AddRow(panel, name, volume, mute, y,
                value => { try { held.SimpleAudioVolume.Volume = value; } catch { } },
                muted => { try { held.SimpleAudioVolume.Mute = muted; } catch { } });
        }
        Controls.Add(panel);
        panel.VerticalScroll.Value = Math.Min(scroll, panel.VerticalScroll.Maximum);
    }

    static int AddRow(Control parent, string name, float volume, bool mute, int y, Action<float> setVolume, Action<bool> setMute)
    {
        var label = new Label { Text = name, Left = 12, Top = y, Width = 140, AutoEllipsis = true };
        var bar = new TrackBar
        {
            Left = 156,
            Top = y - 4,
            Width = 180,
            Minimum = 0,
            Maximum = 100,
            Value = (int)Math.Clamp(volume * 100, 0, 100),
            TickFrequency = 25,
        };
        bar.Scroll += (_, _) => setVolume(bar.Value / 100f);
        var muteBox = new CheckBox { Text = "静音", Left = 344, Top = y, Checked = mute, Width = 64 };
        muteBox.CheckedChanged += (_, _) => setMute(muteBox.Checked);
        parent.Controls.Add(label);
        parent.Controls.Add(bar);
        parent.Controls.Add(muteBox);
        return y + 40;
    }

    static string SessionName(AudioSessionControl session)
    {
        try
        {
            uint pid = session.GetProcessID;
            if (pid == 0) return "系统声音";
            return System.Diagnostics.Process.GetProcessById((int)pid).ProcessName;
        }
        catch
        {
            return string.IsNullOrWhiteSpace(session.DisplayName) ? "应用" : session.DisplayName;
        }
    }
}
