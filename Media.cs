using Windows.Media.Control;

namespace TaskbarBattery;

sealed record Track(string Title, string Artist, bool Playing);

static class NowPlaying
{
    static int _busy;
    static GlobalSystemMediaTransportControlsSession? _session;
    public static Track? Current { get; private set; }

    public static async Task PollAsync()
    {
        if (Interlocked.Exchange(ref _busy, 1) == 1) return;
        try
        {
            var manager = await GlobalSystemMediaTransportControlsSessionManager.RequestAsync();
            var session = manager.GetCurrentSession();
            _session = session;
            if (session == null)
            {
                Current = null;
                return;
            }
            var props = await session.TryGetMediaPropertiesAsync();
            var playback = session.GetPlaybackInfo();
            bool playing = playback?.PlaybackStatus == GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing;
            Current = new Track(props?.Title ?? "", props?.Artist ?? "", playing);
        }
        catch (Exception ex)
        {
            Log.Write("media: " + ex.Message);
        }
        finally
        {
            Interlocked.Exchange(ref _busy, 0);
        }
    }

    public static void Toggle()
    {
        try { _session?.TryTogglePlayPauseAsync(); }
        catch (Exception ex) { Log.Write("media: " + ex.Message); }
    }

    public static void Next()
    {
        try { _session?.TrySkipNextAsync(); }
        catch (Exception ex) { Log.Write("media: " + ex.Message); }
    }

    public static void Prev()
    {
        try { _session?.TrySkipPreviousAsync(); }
        catch (Exception ex) { Log.Write("media: " + ex.Message); }
    }
}
