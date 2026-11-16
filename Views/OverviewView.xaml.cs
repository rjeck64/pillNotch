using System;
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using PillNotch.Services;

namespace PillNotch.Views
{
    public sealed class LyricLineDisplayItem : INotifyPropertyChanged
    {
        private static readonly Brush ActiveBrush = Brushes.White;
        private static readonly Brush InactiveBrush = new SolidColorBrush(Color.FromArgb(0x58, 0xFF, 0xFF, 0xFF));

        private bool _isActive;

        public int OriginalIndex { get; init; }
        public TimeSpan Timestamp { get; init; }
        public string Text { get; init; } = string.Empty;
        public bool IsSynced { get; init; }

        public bool IsActive
        {
            get => _isActive;
            set
            {
                if (_isActive == value) return;
                _isActive = value;
                PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(IsActive)));
                PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(LineForeground)));
                PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(LineFontWeight)));
                PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(LineFontSize)));
            }
        }

        public Brush LineForeground => _isActive ? ActiveBrush : InactiveBrush;
        public FontWeight LineFontWeight => _isActive ? FontWeights.SemiBold : FontWeights.Normal;
        public double LineFontSize => _isActive ? 11.5 : 10.0;
        public Cursor RowCursor => IsSynced ? Cursors.Hand : Cursors.Arrow;

        public event PropertyChangedEventHandler? PropertyChanged;
    }

    public partial class OverviewView : UserControl
    {
        private readonly MediaControlService _mediaService;
        private readonly DispatcherTimer _eqAnimTimer;
        private readonly DispatcherTimer _positionTimer;
        private readonly ObservableCollection<LyricLineDisplayItem> _lyricItems = new();

        private TimeSpan _currentPosition = TimeSpan.Zero;
        private TimeSpan _currentDuration = TimeSpan.Zero;
        private DateTimeOffset _positionUpdatedAt = DateTimeOffset.MinValue;
        private bool _isPlaying;
        private int _eqTick;
        private int _activeLyricOriginalIndex = -2;
        private LyricsResult? _currentLyrics;
        private bool _manualLyricsOpen;
        private bool _userClosedCurrentTrack;
        private bool _includeAsianLyricsSources = true;
        private string _viewStyle = "SplitLyrics";

        public event Action? RetryLyricsRequested;

        public bool IsLyricsOpen { get; private set; } = false;
        public bool IsPointerOverLyrics => IsLyricsOpen && LyricsPanelGrid.IsMouseOver;

        public void SetViewStyle(string? style)
        {
            _viewStyle = style switch
            {
                "PlayerFocus" => "PlayerFocus",
                "CompactStrip" => "CompactStrip",
                _ => "SplitLyrics"
            };

            if (_viewStyle != "SplitLyrics")
            {
                IsLyricsOpen = _manualLyricsOpen;
            }
            else if (_currentLyrics?.HasLyrics == true && !_userClosedCurrentTrack)
            {
                IsLyricsOpen = true;
            }

            ApplyLyricsDrawerVisuals();
        }

        public void SetAsianLyricsSourcesEnabled(bool enabled)
        {
            _includeAsianLyricsSources = enabled;
            LyricsSourcesHintText.Text = $"Referensi: {LyricsService.GetSourceReferenceSummary(_includeAsianLyricsSources)}";
        }

        public void NotifyTrackChanged()
        {
            _userClosedCurrentTrack = false;
        }

        public OverviewView(MediaControlService mediaService)
        {
            InitializeComponent();
            _mediaService = mediaService;

            LyricsItemsControl.ItemsSource = _lyricItems;

            _eqAnimTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromMilliseconds(160)
            };
            _eqAnimTimer.Tick += EqAnimTimer_Tick;

            _positionTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromMilliseconds(250)
            };
            _positionTimer.Tick += PositionTimer_Tick;

            ApplyLyricsDrawerVisuals();
            ApplyMediaState(_mediaService.CurrentState);
        }

        public void ApplyMediaState(NotchMediaState state)
        {
            _isPlaying = state.IsPlaying;
            _currentPosition = state.Position;
            _currentDuration = state.Duration;
            _positionUpdatedAt = state.PositionUpdatedAtUtc;

            if (!state.HasSession)
            {
                TrackTitleText.Text = "Tidak ada media";
                TrackArtistText.Text = "Buka Spotify, YouTube, atau VLC";
                UpdatePlayPauseVisual(false);
                AlbumArtImage.Source = null;
                AlbumArtImage.Visibility = Visibility.Collapsed;
                FallbackArtGrid.Visibility = Visibility.Visible;
                PositionText.Text = "0:00";
                DurationText.Text = "0:00";
                TrackProgressBar.Value = 0;
                MiniWaveform.Visibility = Visibility.Collapsed;
                _eqAnimTimer.Stop();
                _positionTimer.Stop();
                return;
            }

            TrackTitleText.Text = string.IsNullOrWhiteSpace(state.Title) ? "Media Aktif" : state.Title;
            TrackArtistText.Text = string.IsNullOrWhiteSpace(state.Artist)
                ? (string.IsNullOrWhiteSpace(state.AlbumTitle) ? "Sedang diputar" : state.AlbumTitle)
                : state.Artist;

            UpdatePlayPauseVisual(state.IsPlaying);

            if (state.AlbumArt != null)
            {
                AlbumArtImage.Source = state.AlbumArt;
                AlbumArtImage.Visibility = Visibility.Visible;
                FallbackArtGrid.Visibility = Visibility.Collapsed;
            }
            else
            {
                AlbumArtImage.Source = null;
                AlbumArtImage.Visibility = Visibility.Collapsed;
                FallbackArtGrid.Visibility = Visibility.Visible;
            }

            var estPos = state.GetEstimatedPosition();
            UpdateTimelineDisplay(estPos);
            UpdateActiveLyricLine(estPos);

            if (state.IsPlaying)
            {
                MiniWaveform.Visibility = IsLyricsOpen ? Visibility.Collapsed : Visibility.Visible;
                if (!_eqAnimTimer.IsEnabled) _eqAnimTimer.Start();
                if (!_positionTimer.IsEnabled) _positionTimer.Start();
            }
            else
            {
                MiniWaveform.Visibility = Visibility.Collapsed;
                _eqAnimTimer.Stop();
                _positionTimer.Stop();
            }
        }

        public void SetLyricsState(LyricsResult? result, bool isLoading)
        {
            _currentLyrics = result;
            _activeLyricOriginalIndex = -2;
            _lyricItems.Clear();

            string sourceSummary = LyricsService.GetSourceReferenceSummary(_includeAsianLyricsSources);
            LyricsSourcesHintText.Text = $"Referensi: {sourceSummary}";

            if (isLoading)
            {
                LyricsAvailableDot.Visibility = Visibility.Collapsed;
                LyricsSourceBadge.Visibility = Visibility.Collapsed;
                RetryLyricsButton.Visibility = Visibility.Collapsed;
                LyricsStatusLabel.Text = "Mencari...";
                LyricsEmptyText.Text = "Mencari lirik lagu...";
                LyricsEmptyPanel.Visibility = Visibility.Visible;

                // Keep closed when idle/empty unless already open or manually activated by the user
                IsLyricsOpen = _manualLyricsOpen || (IsLyricsOpen && !_userClosedCurrentTrack);
                ApplyLyricsDrawerVisuals();
                return;
            }

            if (result == null || !result.HasLyrics)
            {
                LyricsAvailableDot.Visibility = Visibility.Collapsed;
                LyricsSourceBadge.Visibility = Visibility.Collapsed;
                RetryLyricsButton.Visibility = _mediaService.CurrentState.HasSession
                    ? Visibility.Visible
                    : Visibility.Collapsed;
                LyricsStatusLabel.Text = "Tidak tersedia";
                LyricsEmptyText.Text = _mediaService.CurrentState.HasSession
                    ? "Lirik tidak ditemukan."
                    : "Putar lagu untuk melihat lirik.";
                LyricsEmptyPanel.Visibility = Visibility.Visible;

                // Auto-close lyrics drawer when no lyrics exist unless manually pinned open via toggle button
                IsLyricsOpen = _manualLyricsOpen;
                ApplyLyricsDrawerVisuals();
                return;
            }

            LyricsAvailableDot.Visibility = Visibility.Visible;
            LyricsSourceBadge.Visibility = Visibility.Visible;
            LyricsSourceText.Text = result.Source.ToUpperInvariant();
            string sourceInfo = string.IsNullOrWhiteSpace(result.SourceDetail) ? result.Source : result.SourceDetail;
            LyricsSourceBadge.ToolTip = string.IsNullOrWhiteSpace(result.SourceUrl)
                ? $"Sumber: {sourceInfo}"
                : $"Sumber: {sourceInfo}\nKlik untuk buka referensi ({result.SourceUrl})";
            LyricsSourceBadge.Cursor = string.IsNullOrWhiteSpace(result.SourceUrl) ? Cursors.Arrow : Cursors.Hand;

            RetryLyricsButton.Visibility = Visibility.Collapsed;
            LyricsStatusLabel.Text = result.IsSynced ? "Sinkron • klik baris" : "Lirik Teks";
            LyricsEmptyPanel.Visibility = Visibility.Collapsed;

            for (int i = 0; i < result.Lines.Count; i++)
            {
                var line = result.Lines[i];
                if (string.IsNullOrWhiteSpace(line.Text)) continue;

                _lyricItems.Add(new LyricLineDisplayItem
                {
                    OriginalIndex = i,
                    Timestamp = line.Timestamp,
                    Text = line.Text,
                    IsSynced = result.IsSynced,
                    IsActive = !result.IsSynced // Show plain lyrics bright & readable
                });
            }

            if (!_userClosedCurrentTrack && _viewStyle == "SplitLyrics")
            {
                IsLyricsOpen = true;
            }
            ApplyLyricsDrawerVisuals();

            LyricsScrollViewer.ScrollToTop();
            if (result.IsSynced)
            {
                UpdateActiveLyricLine(_mediaService.CurrentState.GetEstimatedPosition());
            }
        }

        public void UpdateActiveLyricLine(TimeSpan estimatedPosition)
        {
            if (_currentLyrics == null || !_currentLyrics.HasLyrics || !_currentLyrics.IsSynced)
            {
                return;
            }

            int activeIdx = _currentLyrics.GetActiveLineIndex(estimatedPosition);
            if (activeIdx == _activeLyricOriginalIndex) return;
            _activeLyricOriginalIndex = activeIdx;

            LyricLineDisplayItem? activeItem = null;
            for (int i = 0; i < _lyricItems.Count; i++)
            {
                var item = _lyricItems[i];
                bool match = item.OriginalIndex == activeIdx;
                item.IsActive = match;
                if (match) activeItem = item;
            }

            if (activeItem != null && IsLyricsOpen)
            {
                ScrollItemToCenter(activeItem);
            }
        }

        private void ScrollItemToCenter(LyricLineDisplayItem targetItem)
        {
            Dispatcher.BeginInvoke(DispatcherPriority.Background, () =>
            {
                try
                {
                    var container = LyricsItemsControl.ItemContainerGenerator.ContainerFromItem(targetItem) as FrameworkElement;
                    if (container == null || LyricsScrollViewer.ViewportHeight <= 0) return;

                    var pt = container.TranslatePoint(new Point(0, 0), LyricsItemsControl);
                    double desiredOffset = pt.Y - (LyricsScrollViewer.ViewportHeight * 0.42) + (container.ActualHeight / 2.0);
                    desiredOffset = Math.Clamp(desiredOffset, 0, LyricsScrollViewer.ScrollableHeight);
                    LyricsScrollViewer.ScrollToVerticalOffset(desiredOffset);
                }
                catch { }
            });
        }

        private void LyricsToggleButton_Click(object sender, RoutedEventArgs e)
        {
            bool nextOpen = !IsLyricsOpen;
            if (nextOpen)
            {
                _manualLyricsOpen = true;
                _userClosedCurrentTrack = false;
            }
            else
            {
                _manualLyricsOpen = false;
                _userClosedCurrentTrack = true;
            }

            IsLyricsOpen = nextOpen;
            ApplyLyricsDrawerVisuals();

            if (IsLyricsOpen && _currentLyrics?.IsSynced == true)
            {
                _activeLyricOriginalIndex = -2;
                UpdateActiveLyricLine(_mediaService.CurrentState.GetEstimatedPosition());
            }
        }

        private void ApplyLyricsDrawerVisuals()
        {
            if (_currentLyrics != null && _currentLyrics.HasLyrics)
            {
                LyricsToggleButton.ToolTip = $"Tutup / Buka Panel Lirik (Sumber: {_currentLyrics.Source})";
            }
            else
            {
                LyricsToggleButton.ToolTip = IsLyricsOpen
                    ? "Tutup Panel Lirik"
                    : "Buka Panel Lirik Manual & Referensi Sumber";
            }

            if (IsLyricsOpen)
            {
                PlayerColumnDef.Width = new GridLength(1.05, GridUnitType.Star);
                LyricsDividerColumnDef.Width = new GridLength(12);
                LyricsColumnDef.Width = new GridLength(1.0, GridUnitType.Star);

                LyricsDivider.Visibility = Visibility.Visible;
                LyricsPanelGrid.Visibility = Visibility.Visible;

                if (_viewStyle == "CompactStrip")
                {
                    ArtBorder.Width = 36;
                    ArtBorder.Height = 36;
                    ArtBorder.CornerRadius = new CornerRadius(7);
                    ArtBorder.Margin = new Thickness(0, 0, 8, 0);
                    TrackTitleText.FontSize = 11;
                    TrackArtistText.FontSize = 9.2;
                }
                else
                {
                    ArtBorder.Width = 44;
                    ArtBorder.Height = 44;
                    ArtBorder.CornerRadius = new CornerRadius(9);
                    ArtBorder.Margin = new Thickness(0, 0, 8, 0);
                    TrackTitleText.FontSize = 12;
                    TrackArtistText.FontSize = 10;
                }
                MiniWaveform.Visibility = Visibility.Collapsed;

                LyricsToggleButton.Background = new SolidColorBrush(Color.FromArgb(0x2E, 0xFF, 0xFF, 0xFF));
                LyricsBubblePath.Fill = Brushes.White;
                LyricsBubblePath.Stroke = Brushes.White;
                LyricsDot1.Fill = Brushes.Black;
                LyricsDot2.Fill = Brushes.Black;
                LyricsDot3.Fill = Brushes.Black;
            }
            else
            {
                PlayerColumnDef.Width = new GridLength(1, GridUnitType.Star);
                LyricsDividerColumnDef.Width = new GridLength(0);
                LyricsColumnDef.Width = new GridLength(0);

                LyricsDivider.Visibility = Visibility.Collapsed;
                LyricsPanelGrid.Visibility = Visibility.Collapsed;

                if (_viewStyle == "CompactStrip")
                {
                    ArtBorder.Width = 38;
                    ArtBorder.Height = 38;
                    ArtBorder.CornerRadius = new CornerRadius(7);
                    ArtBorder.Margin = new Thickness(0, 0, 8, 0);
                    TrackTitleText.FontSize = 11;
                    TrackArtistText.FontSize = 9.2;
                }
                else
                {
                    ArtBorder.Width = 50;
                    ArtBorder.Height = 50;
                    ArtBorder.CornerRadius = new CornerRadius(9);
                    ArtBorder.Margin = new Thickness(0, 0, 10, 0);
                    TrackTitleText.FontSize = 12;
                    TrackArtistText.FontSize = 10;
                }
                MiniWaveform.Visibility = _isPlaying ? Visibility.Visible : Visibility.Collapsed;

                LyricsToggleButton.Background = new SolidColorBrush(Color.FromArgb(0x14, 0xFF, 0xFF, 0xFF));
                LyricsBubblePath.Fill = Brushes.Transparent;
                var softWhite = new SolidColorBrush(Color.FromArgb(0xB8, 0xFF, 0xFF, 0xFF));
                LyricsBubblePath.Stroke = softWhite;
                LyricsDot1.Fill = softWhite;
                LyricsDot2.Fill = softWhite;
                LyricsDot3.Fill = softWhite;
            }
        }

        private void LyricLine_Click(object sender, MouseButtonEventArgs e)
        {
            if (_currentLyrics?.IsSynced != true) return;
            if (sender is FrameworkElement fe && fe.Tag is LyricLineDisplayItem item)
            {
                e.Handled = true;
                _mediaService.LogSeekTrace($"UI LyricLine_Click idx={item.OriginalIndex} ts={item.Timestamp:c} text='{item.Text}'");
                _ = _mediaService.SeekAsync(item.Timestamp);
            }
        }

        private void LyricsSourceBadge_MouseLeftButtonUp(object sender, MouseButtonEventArgs e)
        {
            string? url = _currentLyrics?.SourceUrl;
            if (string.IsNullOrWhiteSpace(url) || !Uri.TryCreate(url, UriKind.Absolute, out var uri)) return;
            if (!string.Equals(uri.Scheme, Uri.UriSchemeHttps, StringComparison.OrdinalIgnoreCase) &&
                !string.Equals(uri.Scheme, Uri.UriSchemeHttp, StringComparison.OrdinalIgnoreCase))
            {
                return;
            }

            e.Handled = true;
            try
            {
                Process.Start(new ProcessStartInfo(uri.AbsoluteUri) { UseShellExecute = true });
            }
            catch { }
        }

        private void RetryLyricsButton_Click(object sender, RoutedEventArgs e)
        {
            RetryLyricsRequested?.Invoke();
        }

        private void UpdatePlayPauseVisual(bool isPlaying)
        {
            PlayIconCanvas.Visibility = isPlaying ? Visibility.Collapsed : Visibility.Visible;
            PauseIconCanvas.Visibility = isPlaying ? Visibility.Visible : Visibility.Collapsed;
        }

        private void UpdateTimelineDisplay(TimeSpan pos)
        {
            PositionText.Text = FormatTime(pos);
            DurationText.Text = FormatTime(_currentDuration);

            if (_currentDuration > TimeSpan.Zero)
            {
                double pct = (pos.TotalSeconds / _currentDuration.TotalSeconds) * 100.0;
                TrackProgressBar.Value = Math.Clamp(pct, 0, 100);
            }
            else
            {
                TrackProgressBar.Value = 0;
            }
        }

        private void PositionTimer_Tick(object? sender, EventArgs e)
        {
            if (!_isPlaying) return;

            TimeSpan est = _mediaService.CurrentState.GetEstimatedPosition();
            if (_positionUpdatedAt == DateTimeOffset.MinValue)
            {
                _currentPosition += TimeSpan.FromMilliseconds(250);
                est = _currentPosition;
            }

            UpdateTimelineDisplay(est);
            UpdateActiveLyricLine(est);
        }

        private void EqAnimTimer_Tick(object? sender, EventArgs e)
        {
            _eqTick++;
            double[] heights = (_eqTick % 4) switch
            {
                0 => new[] { 4.0, 10.0, 6.0, 8.0 },
                1 => new[] { 8.0, 5.0, 11.0, 4.0 },
                2 => new[] { 11.0, 7.0, 4.0, 10.0 },
                _ => new[] { 5.0, 11.0, 8.0, 6.0 }
            };

            WBar1.Height = heights[0];
            WBar2.Height = heights[1];
            WBar3.Height = heights[2];
            WBar4.Height = heights[3];
        }

        private static string FormatTime(TimeSpan ts)
        {
            if (ts <= TimeSpan.Zero) return "0:00";
            int totalMins = (int)ts.TotalMinutes;
            return $"{totalMins}:{ts.Seconds:D2}";
        }

        public void ApplyHardwareSnapshot(HardwareSnapshot snap)
        {
            CpuChipText.Text = snap.CpuTempCelsius.HasValue
                ? $"CPU {snap.CpuPercent:0}% · {snap.CpuTempCelsius:0}°C"
                : $"CPU {snap.CpuPercent:0}%";
            RamChipText.Text = $"RAM {snap.RamPercent:0}%";
        }

        private void PrevButton_Click(object sender, RoutedEventArgs e) => _ = _mediaService.PreviousAsync();
        private void PlayPauseButton_Click(object sender, RoutedEventArgs e) => _ = _mediaService.TogglePlayPauseAsync();
        private void NextButton_Click(object sender, RoutedEventArgs e) => _ = _mediaService.NextAsync();
    }
}
