using System;
using System.IO;
using System.Threading.Tasks;
using System.Windows.Media.Imaging;
using Windows.Media.Control;

namespace PillNotch.Services
{
    public sealed class NotchMediaState
    {
        public bool HasSession { get; init; }
        public string Title { get; init; } = "Tidak ada media";
        public string Artist { get; init; } = string.Empty;
        public string AlbumTitle { get; init; } = string.Empty;
        public string SourceAppId { get; init; } = string.Empty;
        public bool IsPlaying { get; init; }
        public BitmapImage? AlbumArt { get; init; }
        public TimeSpan Position { get; init; } = TimeSpan.Zero;
        public TimeSpan Duration { get; init; } = TimeSpan.Zero;
        public DateTimeOffset PositionUpdatedAtUtc { get; init; } = DateTimeOffset.MinValue;

        public TimeSpan GetEstimatedPosition()
        {
            if (!HasSession) return TimeSpan.Zero;
            if (!IsPlaying || PositionUpdatedAtUtc == DateTimeOffset.MinValue)
            {
                return ClampPosition(Position);
            }

            var elapsed = DateTimeOffset.UtcNow - PositionUpdatedAtUtc;
            if (elapsed < TimeSpan.Zero || elapsed > TimeSpan.FromHours(4))
            {
                elapsed = TimeSpan.Zero;
            }

            return ClampPosition(Position + elapsed);
        }

        private TimeSpan ClampPosition(TimeSpan pos)
        {
            if (pos < TimeSpan.Zero) return TimeSpan.Zero;
            if (Duration > TimeSpan.Zero && pos > Duration) return Duration;
            return pos;
        }
    }

    public sealed class MediaControlService : IDisposable
    {
        private GlobalSystemMediaTransportControlsSessionManager? _manager;
        private GlobalSystemMediaTransportControlsSession? _currentSession;
        private readonly object _sessionLock = new();
        private readonly object _stateLock = new();
        private readonly object _traceLock = new();
        private bool _disposed;
        private long _refreshGeneration;

        private static readonly string SeekTraceLogPath =
            Path.Combine(Path.GetTempPath(), "pillnotch_seek_trace.log");

        // Post-seek anchor guards against browser SMTC resetting Timeline.Position to 0:00 / rejecting COM ack on seek
        private bool _hasSeekAnchor;
        private string _seekTrackSignature = string.Empty;
        private string _seekTitleNormalized = string.Empty;
        private TimeSpan _seekTargetPosition = TimeSpan.Zero;
        private TimeSpan _accumulatedPlayAfterSeek = TimeSpan.Zero;
        private DateTimeOffset _seekOriginalAtUtc = DateTimeOffset.MinValue;
        private DateTimeOffset _seekAnchorSetAtUtc = DateTimeOffset.MinValue;
        private TimeSpan _preSeekRawPosition = TimeSpan.Zero;
        private DateTimeOffset _preSeekRawUpdatedTime = DateTimeOffset.MinValue;
        private TimeSpan _lastRawSmTcPosition = TimeSpan.Zero;
        private TimeSpan _lastRawSmTcDuration = TimeSpan.Zero;
        private DateTimeOffset _lastRawSmTcUpdatedTime = DateTimeOffset.MinValue;

        public event Action<NotchMediaState>? MediaStateChanged;

        public NotchMediaState CurrentState { get; private set; } = new();

        public void LogSeekTrace(string message)
        {
            try
            {
                lock (_traceLock)
                {
                    if (File.Exists(SeekTraceLogPath))
                    {
                        var info = new FileInfo(SeekTraceLogPath);
                        if (info.Length > 64 * 1024)
                        {
                            File.WriteAllText(SeekTraceLogPath, $"[{DateTimeOffset.Now:O}] [TRACE ROTATED]\r\n");
                        }
                    }

                    File.AppendAllText(SeekTraceLogPath, $"[{DateTimeOffset.Now:O}] {message}\r\n");
                }
            }
            catch
            {
                // Ignore trace IO errors.
            }
        }

        public async Task InitializeAsync()
        {
            try
            {
                _manager = await GlobalSystemMediaTransportControlsSessionManager.RequestAsync();
                _manager.CurrentSessionChanged += Manager_CurrentSessionChanged;
                AttachToSession(_manager.GetCurrentSession());
                await RefreshMediaStateAsync();
            }
            catch
            {
                PublishState(new NotchMediaState());
            }
        }

        private async void Manager_CurrentSessionChanged(
            GlobalSystemMediaTransportControlsSessionManager sender,
            CurrentSessionChangedEventArgs args)
        {
            if (_disposed) return;
            try
            {
                var next = sender.GetCurrentSession();
                LogSeekTrace($"CurrentSessionChanged -> {(next == null ? "<null>" : next.SourceAppUserModelId)}");
                AttachToSession(next);
                await RefreshMediaStateAsync();
            }
            catch
            {
                // Ignore transient WinRT session errors.
            }
        }

        private void AttachToSession(GlobalSystemMediaTransportControlsSession? session)
        {
            lock (_sessionLock)
            {
                if (_currentSession != null)
                {
                    _currentSession.MediaPropertiesChanged -= Session_MediaPropertiesChanged;
                    _currentSession.PlaybackInfoChanged -= Session_PlaybackInfoChanged;
                    _currentSession.TimelinePropertiesChanged -= Session_TimelinePropertiesChanged;
                }

                _currentSession = session;

                if (_currentSession != null)
                {
                    _currentSession.MediaPropertiesChanged += Session_MediaPropertiesChanged;
                    _currentSession.PlaybackInfoChanged += Session_PlaybackInfoChanged;
                    _currentSession.TimelinePropertiesChanged += Session_TimelinePropertiesChanged;
                }
            }
        }

        private async void Session_MediaPropertiesChanged(
            GlobalSystemMediaTransportControlsSession sender,
            MediaPropertiesChangedEventArgs args)
        {
            if (_disposed) return;
            await RefreshMediaStateAsync("MediaPropsChanged");
        }

        private async void Session_PlaybackInfoChanged(
            GlobalSystemMediaTransportControlsSession sender,
            PlaybackInfoChangedEventArgs args)
        {
            if (_disposed) return;
            await RefreshMediaStateAsync("PlaybackInfoChanged");
        }

        private void Session_TimelinePropertiesChanged(
            GlobalSystemMediaTransportControlsSession sender,
            TimelinePropertiesChangedEventArgs args)
        {
            if (_disposed) return;
            try
            {
                var timeline = sender.GetTimelineProperties();
                if (timeline == null) return;

                NotchMediaState updated;
                string? traceLine = null;
                lock (_stateLock)
                {
                    if (!CurrentState.HasSession) return;

                    var rawPos = timeline.Position < TimeSpan.Zero ? TimeSpan.Zero : timeline.Position;
                    var rawDuration = timeline.EndTime > TimeSpan.Zero ? timeline.EndTime : TimeSpan.Zero;
                    var duration = rawDuration > TimeSpan.Zero ? rawDuration : CurrentState.Duration;
                    var resolvedUpdatedAt = ResolveTimelineTimestamp(timeline.LastUpdatedTime);

                    var (effPos, effUpdatedAt, decision) = ResolveEffectiveTimelineLocked(
                        CurrentState.Title,
                        CurrentState.Artist,
                        CurrentState.IsPlaying,
                        rawPos,
                        rawDuration,
                        timeline.LastUpdatedTime,
                        resolvedUpdatedAt,
                        duration);

                    if (_hasSeekAnchor || (DateTimeOffset.UtcNow - _seekOriginalAtUtc) < TimeSpan.FromSeconds(15))
                    {
                        traceLine = $"TimelineChanged rawPos={rawPos:c} rawDur={rawDuration:c} rawUpd={timeline.LastUpdatedTime:O} -> effPos={effPos:c} dur={duration:c} anchor={_hasSeekAnchor} ({decision})";
                    }

                    updated = new NotchMediaState
                    {
                        HasSession = CurrentState.HasSession,
                        Title = CurrentState.Title,
                        Artist = CurrentState.Artist,
                        AlbumTitle = CurrentState.AlbumTitle,
                        SourceAppId = CurrentState.SourceAppId,
                        IsPlaying = CurrentState.IsPlaying,
                        AlbumArt = CurrentState.AlbumArt,
                        Position = effPos,
                        Duration = duration,
                        PositionUpdatedAtUtc = effUpdatedAt
                    };
                    CurrentState = updated;
                }

                if (traceLine != null) LogSeekTrace(traceLine);
                MediaStateChanged?.Invoke(updated);
            }
            catch
            {
                // Ignore transient WinRT timeline errors.
            }
        }

        private static DateTimeOffset ResolveTimelineTimestamp(DateTimeOffset lastUpdatedTime)
        {
            var now = DateTimeOffset.UtcNow;
            if (lastUpdatedTime.Year < 2020 || lastUpdatedTime > now.AddSeconds(10))
            {
                return now;
            }
            return lastUpdatedTime.ToUniversalTime();
        }

        public async Task RefreshMediaStateAsync(string reason = "Refresh")
        {
            long myGen = System.Threading.Interlocked.Increment(ref _refreshGeneration);

            GlobalSystemMediaTransportControlsSession? session;
            lock (_sessionLock)
            {
                session = _currentSession;
            }

            if (session == null)
            {
                bool hadSession;
                lock (_stateLock) hadSession = CurrentState.HasSession;

                if (hadSession)
                {
                    // Guard against brief CurrentSession == null glitches when a browser reloads MSE/MediaSession on seek
                    await Task.Delay(500);
                    if (_disposed || System.Threading.Interlocked.Read(ref _refreshGeneration) != myGen) return;

                    lock (_sessionLock)
                    {
                        session = _currentSession;
                    }
                    if (session == null && _manager != null)
                    {
                        try
                        {
                            var polled = _manager.GetCurrentSession();
                            if (polled != null)
                            {
                                AttachToSession(polled);
                                session = polled;
                            }
                        }
                        catch { }
                    }
                }

                if (session == null)
                {
                    LogSeekTrace($"Refresh({reason}) session=null -> PublishEmpty");
                    PublishState(new NotchMediaState());
                    return;
                }
            }

            try
            {
                var props = await session.TryGetMediaPropertiesAsync();
                if (_disposed || System.Threading.Interlocked.Read(ref _refreshGeneration) != myGen)
                {
                    return;
                }

                var playback = session.GetPlaybackInfo();
                bool isPlaying = playback?.PlaybackStatus == GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing;

                string rawTitle = props?.Title ?? string.Empty;
                string rawArtist = props?.Artist ?? string.Empty;

                BitmapImage? albumArt = null;
                if (props?.Thumbnail != null)
                {
                    albumArt = await LoadThumbnailAsync(props.Thumbnail);
                    if (_disposed || System.Threading.Interlocked.Read(ref _refreshGeneration) != myGen)
                    {
                        return;
                    }
                }

                // Re-read playback & timeline after thumbnail decode so it reflects the latest seek/state
                playback = session.GetPlaybackInfo();
                isPlaying = playback?.PlaybackStatus == GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing;

                DateTimeOffset rawLastUpdated = DateTimeOffset.MinValue;
                TimeSpan position = TimeSpan.Zero;
                TimeSpan rawDuration = TimeSpan.Zero;
                DateTimeOffset updatedAt = DateTimeOffset.UtcNow;
                try
                {
                    var timeline = session.GetTimelineProperties();
                    if (timeline != null)
                    {
                        position = timeline.Position < TimeSpan.Zero ? TimeSpan.Zero : timeline.Position;
                        rawDuration = timeline.EndTime > TimeSpan.Zero ? timeline.EndTime : TimeSpan.Zero;
                        rawLastUpdated = timeline.LastUpdatedTime;
                        updatedAt = ResolveTimelineTimestamp(timeline.LastUpdatedTime);
                    }
                }
                catch { }

                NotchMediaState state;
                string? traceLine = null;
                lock (_stateLock)
                {
                    if (System.Threading.Interlocked.Read(ref _refreshGeneration) != myGen)
                    {
                        return;
                    }

                    // Guard against transient empty SMTC props/artist during seek/buffering
                    string trimmedRawTitle = rawTitle.Trim();
                    bool sameNormalizedTitle = CurrentState.HasSession &&
                                               !string.IsNullOrWhiteSpace(trimmedRawTitle) &&
                                               string.Equals(trimmedRawTitle, CurrentState.Title.Trim(), StringComparison.OrdinalIgnoreCase);

                    string title = !string.IsNullOrWhiteSpace(rawTitle)
                        ? rawTitle
                        : (CurrentState.HasSession ? CurrentState.Title : "Media Aktif");
                    string artist = !string.IsNullOrWhiteSpace(rawArtist)
                        ? rawArtist
                        : ((string.IsNullOrWhiteSpace(rawTitle) || sameNormalizedTitle) && CurrentState.HasSession
                            ? CurrentState.Artist
                            : rawArtist);

                    string trackSig = BuildTrackSignature(title, artist);
                    bool sameTrack = CurrentState.HasSession &&
                                     (string.Equals(trackSig, BuildTrackSignature(CurrentState.Title, CurrentState.Artist), StringComparison.OrdinalIgnoreCase) ||
                                      sameNormalizedTitle);

                    // Preserve known track duration & art if browser clears EndTime to 0:00 on seek
                    TimeSpan duration = rawDuration > TimeSpan.Zero
                        ? rawDuration
                        : (sameTrack ? CurrentState.Duration : TimeSpan.Zero);
                    BitmapImage? resolvedArt = albumArt ?? (sameTrack ? CurrentState.AlbumArt : null);

                    var (effPos, effUpdatedAt, decision) = ResolveEffectiveTimelineLocked(
                        title,
                        artist,
                        isPlaying,
                        position,
                        rawDuration,
                        rawLastUpdated,
                        updatedAt,
                        duration);

                    if (_hasSeekAnchor || (DateTimeOffset.UtcNow - _seekOriginalAtUtc) < TimeSpan.FromSeconds(15))
                    {
                        traceLine = $"Refresh({reason}) rawTitle='{rawTitle}' rawArtist='{rawArtist}' play={isPlaying} rawPos={position:c} rawDur={rawDuration:c} rawUpd={rawLastUpdated:O} -> effPos={effPos:c} dur={duration:c} anchor={_hasSeekAnchor} ({decision})";
                    }

                    state = new NotchMediaState
                    {
                        HasSession = true,
                        Title = title,
                        Artist = artist,
                        AlbumTitle = !string.IsNullOrWhiteSpace(props?.AlbumTitle) ? props!.AlbumTitle : (sameTrack ? CurrentState.AlbumTitle : string.Empty),
                        SourceAppId = session.SourceAppUserModelId ?? string.Empty,
                        IsPlaying = isPlaying,
                        AlbumArt = resolvedArt,
                        Position = effPos,
                        Duration = duration,
                        PositionUpdatedAtUtc = effUpdatedAt
                    };
                    CurrentState = state;
                }

                if (traceLine != null) LogSeekTrace(traceLine);
                MediaStateChanged?.Invoke(state);
            }
            catch (Exception ex)
            {
                LogSeekTrace($"Refresh({reason}) ERR: {ex.GetType().Name}: {ex.Message}");
                bool sessionStillPresent;
                lock (_sessionLock) sessionStillPresent = _currentSession != null;
                if (!sessionStillPresent)
                {
                    PublishState(new NotchMediaState());
                }
            }
        }

        private static async Task<BitmapImage?> LoadThumbnailAsync(Windows.Storage.Streams.IRandomAccessStreamReference thumbnailRef)
        {
            try
            {
                using var randomStream = await thumbnailRef.OpenReadAsync();
                using Stream netStream = randomStream.AsStreamForRead();

                var bitmap = new BitmapImage();
                bitmap.BeginInit();
                bitmap.CacheOption = BitmapCacheOption.OnLoad;
                bitmap.StreamSource = netStream;
                bitmap.DecodePixelWidth = 128;
                bitmap.EndInit();
                bitmap.Freeze();
                return bitmap;
            }
            catch
            {
                return null;
            }
        }

        public async Task TogglePlayPauseAsync()
        {
            GlobalSystemMediaTransportControlsSession? session;
            lock (_sessionLock) session = _currentSession;
            if (session == null) return;

            try
            {
                await session.TryTogglePlayPauseAsync();
            }
            catch { }
        }

        public async Task NextAsync()
        {
            GlobalSystemMediaTransportControlsSession? session;
            lock (_sessionLock) session = _currentSession;
            if (session == null) return;

            try
            {
                await session.TrySkipNextAsync();
            }
            catch { }
        }

        public async Task PreviousAsync()
        {
            GlobalSystemMediaTransportControlsSession? session;
            lock (_sessionLock) session = _currentSession;
            if (session == null) return;

            try
            {
                await session.TrySkipPreviousAsync();
            }
            catch { }
        }

        public async Task SeekAsync(TimeSpan position)
        {
            GlobalSystemMediaTransportControlsSession? session;
            lock (_sessionLock) session = _currentSession;
            if (session == null)
            {
                LogSeekTrace($"SeekAsync({position:c}) aborted: _currentSession is null");
                return;
            }

            TimeSpan targetPos;
            NotchMediaState optimisticState;
            string traceLine;

            lock (_stateLock)
            {
                if (!CurrentState.HasSession)
                {
                    LogSeekTrace($"SeekAsync({position:c}) aborted: CurrentState.HasSession is false");
                    return;
                }

                // Invalidate any in-flight RefreshMediaStateAsync that started before this seek
                System.Threading.Interlocked.Increment(ref _refreshGeneration);

                targetPos = position < TimeSpan.Zero ? TimeSpan.Zero : position;
                if (CurrentState.Duration > TimeSpan.Zero && targetPos > CurrentState.Duration)
                {
                    targetPos = CurrentState.Duration;
                }

                var now = DateTimeOffset.UtcNow;
                _hasSeekAnchor = true;
                _seekTrackSignature = BuildTrackSignature(CurrentState.Title, CurrentState.Artist);
                _seekTitleNormalized = CurrentState.Title.Trim();
                _seekTargetPosition = targetPos;
                _accumulatedPlayAfterSeek = TimeSpan.Zero;
                _seekOriginalAtUtc = now;
                _seekAnchorSetAtUtc = now;
                _preSeekRawPosition = _lastRawSmTcPosition;
                _preSeekRawUpdatedTime = _lastRawSmTcUpdatedTime;

                traceLine = $"SeekAsync target={targetPos:c} dur={CurrentState.Duration:c} playing={CurrentState.IsPlaying} preRaw={_preSeekRawPosition:c} preUpd={_preSeekRawUpdatedTime:O} track='{_seekTrackSignature}'";

                optimisticState = new NotchMediaState
                {
                    HasSession = CurrentState.HasSession,
                    Title = CurrentState.Title,
                    Artist = CurrentState.Artist,
                    AlbumTitle = CurrentState.AlbumTitle,
                    SourceAppId = CurrentState.SourceAppId,
                    IsPlaying = CurrentState.IsPlaying,
                    AlbumArt = CurrentState.AlbumArt,
                    Position = targetPos,
                    Duration = CurrentState.Duration,
                    PositionUpdatedAtUtc = now
                };
                CurrentState = optimisticState;
            }

            LogSeekTrace(traceLine);
            MediaStateChanged?.Invoke(optimisticState);

            try
            {
                // Some browser SMTC implementations move audio via seekto while still returning false when MaxSeekTime==0;
                // therefore keep the seek anchor active regardless of the COM return boolean.
                long ticks = Math.Max(0L, targetPos.Ticks);
                bool ok = await session.TryChangePlaybackPositionAsync(ticks);
                LogSeekTrace($"TryChangePlaybackPositionAsync({targetPos:c}) -> ok={ok}");
            }
            catch (Exception ex)
            {
                LogSeekTrace($"TryChangePlaybackPositionAsync({targetPos:c}) ERR: {ex.GetType().Name}: {ex.Message}");
            }
        }

        private bool IsSameTrackForSeekAnchorLocked(string title, string artist, DateTimeOffset now)
        {
            string sig = BuildTrackSignature(title, artist);
            if (string.Equals(sig, _seekTrackSignature, StringComparison.OrdinalIgnoreCase))
            {
                return true;
            }

            string normTitle = (title ?? string.Empty).Trim();
            if (!string.IsNullOrEmpty(_seekTitleNormalized) &&
                string.Equals(normTitle, _seekTitleNormalized, StringComparison.OrdinalIgnoreCase))
            {
                if (string.IsNullOrWhiteSpace(artist) || (now - _seekOriginalAtUtc) < TimeSpan.FromSeconds(5))
                {
                    return true;
                }
            }

            return false;
        }

        private (TimeSpan pos, DateTimeOffset updatedAt, string decision) ResolveEffectiveTimelineLocked(
            string title,
            string artist,
            bool incomingIsPlaying,
            TimeSpan rawPos,
            TimeSpan rawDuration,
            DateTimeOffset rawLastUpdated,
            DateTimeOffset resolvedUpdatedAt,
            TimeSpan duration)
        {
            var now = DateTimeOffset.UtcNow;
            _lastRawSmTcPosition = rawPos;
            _lastRawSmTcDuration = rawDuration;
            _lastRawSmTcUpdatedTime = rawLastUpdated;

            if (!_hasSeekAnchor || !IsSameTrackForSeekAnchorLocked(title, artist, now))
            {
                bool hadAnchor = _hasSeekAnchor;
                _hasSeekAnchor = false;
                return (rawPos, resolvedUpdatedAt, hadAnchor ? $"track-changed:'{BuildTrackSignature(title, artist)}'!='{_seekTrackSignature}'" : "no-anchor");
            }

            // Advance/freeze the synthetic seek anchor across play/pause toggles
            bool wasPlaying = CurrentState.IsPlaying;
            TimeSpan anchorEstNow = ComputeSeekAnchorPositionLocked(now, wasPlaying, duration);
            if (wasPlaying && _seekAnchorSetAtUtc != DateTimeOffset.MinValue)
            {
                var stepPlay = now - _seekAnchorSetAtUtc;
                if (stepPlay > TimeSpan.Zero && stepPlay < TimeSpan.FromHours(4))
                {
                    _accumulatedPlayAfterSeek += stepPlay;
                }
            }
            if (wasPlaying != incomingIsPlaying)
            {
                _seekTargetPosition = anchorEstNow;
                _seekAnchorSetAtUtc = now;
            }
            else if (!wasPlaying)
            {
                _seekAnchorSetAtUtc = now;
            }
            else
            {
                // Still playing: rebase step anchor smoothly without doubling _accumulatedPlayAfterSeek
                _seekTargetPosition = anchorEstNow;
                _seekAnchorSetAtUtc = now;
            }

            TimeSpan sinceSeek = now - _seekOriginalAtUtc;
            TimeSpan playingElapsed = _accumulatedPlayAfterSeek;

            bool smtcMatchedSeek =
                sinceSeek >= TimeSpan.FromSeconds(4.0) &&
                rawDuration > TimeSpan.Zero &&
                rawLastUpdated > _preSeekRawUpdatedTime &&
                rawPos > TimeSpan.FromSeconds(1.5) &&
                Math.Abs((rawPos - anchorEstNow).TotalSeconds) <= 3.5 &&
                Math.Abs((rawPos - _preSeekRawPosition).TotalSeconds) > 1.0;

            bool songLoopedAfterEnd =
                duration > TimeSpan.FromSeconds(5) &&
                anchorEstNow >= duration - TimeSpan.FromSeconds(2) &&
                rawPos < TimeSpan.FromSeconds(3) &&
                sinceSeek > TimeSpan.FromSeconds(2);

            // Detect genuine manual user scrub inside the player window (not a reset-to-0:00 clock or un-seeked pre-seek drift)
            bool genuineManualScrub =
                sinceSeek > TimeSpan.FromSeconds(5.0) &&
                rawDuration > TimeSpan.Zero &&
                rawLastUpdated > _seekOriginalAtUtc.AddSeconds(4.0) &&
                rawPos > TimeSpan.FromSeconds(3.0) &&
                Math.Abs((rawPos - anchorEstNow).TotalSeconds) > 8.0 &&
                Math.Abs((rawPos - playingElapsed).TotalSeconds) > 5.0 &&
                Math.Abs((rawPos - (_preSeekRawPosition + playingElapsed)).TotalSeconds) > 8.0 &&
                Math.Abs((rawPos - _preSeekRawPosition).TotalSeconds) > 5.0;

            if (smtcMatchedSeek || songLoopedAfterEnd || genuineManualScrub)
            {
                string reason = smtcMatchedSeek ? "smtcMatchedSeek" : (songLoopedAfterEnd ? "songLoopedAfterEnd" : "genuineManualScrub");
                _hasSeekAnchor = false;
                return (rawPos, resolvedUpdatedAt, $"released:{reason}");
            }

            // Browser SMTC sent bogus 0:00 / stale pre-seek position -> keep UI & lyrics locked to real seeked timeline
            return (anchorEstNow, now, "held-anchor");
        }

        private TimeSpan ComputeSeekAnchorPositionLocked(DateTimeOffset now, bool isPlaying, TimeSpan duration)
        {
            TimeSpan est = _seekTargetPosition;
            if (isPlaying && _seekAnchorSetAtUtc != DateTimeOffset.MinValue)
            {
                var elapsed = now - _seekAnchorSetAtUtc;
                if (elapsed > TimeSpan.Zero && elapsed < TimeSpan.FromHours(4))
                {
                    est += elapsed;
                }
            }
            if (est < TimeSpan.Zero) est = TimeSpan.Zero;
            if (duration > TimeSpan.Zero && est > duration) est = duration;
            return est;
        }

        private static string BuildTrackSignature(string title, string artist)
            => $"{title?.Trim()}|{artist?.Trim()}";

        private void PublishState(NotchMediaState state)
        {
            lock (_stateLock)
            {
                if (!state.HasSession)
                {
                    _hasSeekAnchor = false;
                    _seekTrackSignature = string.Empty;
                    _seekTitleNormalized = string.Empty;
                }
                CurrentState = state;
            }
            MediaStateChanged?.Invoke(state);
        }

        public void Dispose()
        {
            _disposed = true;
            if (_manager != null)
            {
                _manager.CurrentSessionChanged -= Manager_CurrentSessionChanged;
            }
            AttachToSession(null);
        }
    }
}

