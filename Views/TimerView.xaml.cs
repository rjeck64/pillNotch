using System;
using System.Globalization;
using System.Media;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;

namespace PillNotch.Views
{
    public partial class TimerView : UserControl
    {
        private static readonly TimeSpan MinCountdown = TimeSpan.Zero;
        private static readonly TimeSpan MaxCountdown = TimeSpan.FromMinutes(180);

        private static readonly Brush DefaultTextBrush = FreezeBrush(Color.FromRgb(0xF9, 0xFA, 0xFB));
        private static readonly Brush MutedZeroBrush = FreezeBrush(Color.FromRgb(0x9C, 0xA3, 0xAF));
        private static readonly Brush FinishedTextBrush = FreezeBrush(Color.FromRgb(0xF8, 0x71, 0x71));

        private static readonly Brush CyanRingBrush = FreezeBrush(Color.FromRgb(0x22, 0xD3, 0xEE));
        private static readonly Brush TrackTealBrush = FreezeBrush(Color.FromRgb(0x1E, 0x4B, 0x5F));
        private static readonly Brush FinishedRingBrush = FreezeBrush(Color.FromRgb(0xF8, 0x71, 0x71));

        private static readonly Brush RingCardIdleBg = FreezeBrush(Color.FromRgb(0x10, 0x2C, 0x39));
        private static readonly Brush RingCardActiveBg = FreezeBrush(Color.FromRgb(0x13, 0x3B, 0x4E));
        private static readonly Brush RingCardFinishedBg = FreezeBrush(Color.FromRgb(0x36, 0x18, 0x1E));
        private static readonly Brush RingCardActiveBorder = FreezeBrush(Color.FromArgb(0x2A, 0x22, 0xD3, 0xEE));
        private static readonly Brush RingCardIdleBorder = FreezeBrush(Color.FromArgb(0x14, 0x22, 0xD3, 0xEE));
        private static readonly Brush RingCardFinishedBorder = FreezeBrush(Color.FromArgb(0x45, 0xF8, 0x71, 0x71));

        private static readonly Brush QuickDefaultBg = FreezeBrush(Color.FromArgb(0x16, 0xFF, 0xFF, 0xFF));
        private static readonly Brush QuickDefaultBorder = FreezeBrush(Color.FromArgb(0x1C, 0xFF, 0xFF, 0xFF));
        private static readonly Brush QuickDefaultText = FreezeBrush(Color.FromRgb(0xCB, 0xD5, 0xE1));
        private static readonly Brush QuickActiveBg = FreezeBrush(Color.FromRgb(0x12, 0x3A, 0x4D));
        private static readonly Brush QuickActiveBorder = FreezeBrush(Color.FromArgb(0x55, 0x22, 0xD3, 0xEE));
        private static readonly Brush QuickActiveText = FreezeBrush(Color.FromRgb(0x22, 0xD3, 0xEE));

        private readonly DispatcherTimer _timer;
        private readonly bool _initialized;
        private bool _isStopwatch;
        private bool _isRunning;
        private bool _isPaused;
        private bool _isFinished;
        private bool _isEditingDuration;
        private string _viewStyle = "Ring";
        private TimeSpan _configuredCountdown = TimeSpan.Zero;
        private TimeSpan _remainingOrElapsed = TimeSpan.Zero;
        private DateTime _lastTickUtc;

        public event Action<bool, string, bool>? TimerStateChanged;

        public bool IsRunning => _isRunning;
        public string FormattedTime => FormatTime(_remainingOrElapsed);
        public bool PlaySoundOnFinish { get; set; } = true;

        public TimerView()
        {
            InitializeComponent();
            _initialized = true;

            _timer = new DispatcherTimer
            {
                Interval = TimeSpan.FromMilliseconds(100)
            };
            _timer.Tick += Timer_Tick;

            ApplyModeVisuals();
            UpdateQuickActionHighlights();
            UpdateDisplay(isFinished: false);
        }

        public void SetViewStyle(string? style)
        {
            _viewStyle = string.Equals(style, "DigitalBar", StringComparison.OrdinalIgnoreCase)
                ? "DigitalBar"
                : "Ring";

            bool isDigital = _viewStyle == "DigitalBar";
            RingGraphicGrid.Visibility = isDigital ? Visibility.Collapsed : Visibility.Visible;
            DigitalProgressTrack.Visibility = isDigital ? Visibility.Visible : Visibility.Collapsed;

            if (isDigital)
            {
                RingCardBorder.Width = 42;
                RingCardBorder.Height = 42;
                RingCardBorder.CornerRadius = new CornerRadius(21);
            }
            else
            {
                RingCardBorder.Width = 60;
                RingCardBorder.Height = 60;
                RingCardBorder.CornerRadius = new CornerRadius(15);
            }

            UpdateCircularRing(_isFinished);
        }

        private static SolidColorBrush FreezeBrush(Color color)
        {
            var brush = new SolidColorBrush(color);
            brush.Freeze();
            return brush;
        }

        private void Timer_Tick(object? sender, EventArgs e)
        {
            var now = DateTime.UtcNow;
            var delta = now - _lastTickUtc;
            _lastTickUtc = now;

            if (_isStopwatch)
            {
                _remainingOrElapsed += delta;
                UpdateDisplay(isFinished: false);
                return;
            }

            _remainingOrElapsed -= delta;
            if (_remainingOrElapsed <= TimeSpan.Zero)
            {
                _remainingOrElapsed = TimeSpan.Zero;
                _isRunning = false;
                _isPaused = false;
                _timer.Stop();
                UpdateDisplay(isFinished: true);
                if (PlaySoundOnFinish)
                {
                    SystemSounds.Exclamation.Play();
                }
            }
            else
            {
                UpdateDisplay(isFinished: false);
            }
        }

        private void UpdateDisplay(bool isFinished)
        {
            _isFinished = isFinished;
            var formatted = FormatTime(_remainingOrElapsed);
            TimeDisplayText.Text = formatted;

            if (isFinished)
            {
                TimeDisplayText.Foreground = FinishedTextBrush;
            }
            else if (!_isStopwatch && _configuredCountdown <= TimeSpan.Zero && _remainingOrElapsed <= TimeSpan.Zero)
            {
                TimeDisplayText.Foreground = MutedZeroBrush;
            }
            else
            {
                TimeDisplayText.Foreground = DefaultTextBrush;
            }

            TimeDisplayText.FontSize = formatted.Length > 5 ? 19.5 : 23.5;

            UpdateControlsVisualState();
            UpdateCircularRing(isFinished);
            TimerStateChanged?.Invoke(_isRunning, formatted, isFinished);
        }

        private void UpdateControlsVisualState()
        {
            if (StartPauseButton == null || ResetButton == null) return;

            PlayIconPath.Visibility = _isRunning ? Visibility.Collapsed : Visibility.Visible;
            PauseIconPanel.Visibility = _isRunning ? Visibility.Visible : Visibility.Collapsed;

            if (_isStopwatch)
            {
                StartPauseButton.IsEnabled = true;
                StartPauseButton.ToolTip = _isRunning ? "Jeda stopwatch" : "Mulai stopwatch";
                ResetButton.IsEnabled = _isRunning || _remainingOrElapsed > TimeSpan.Zero;
                ResetButton.ToolTip = "Reset stopwatch ke 00:00";
                return;
            }

            bool hasDuration = _configuredCountdown > TimeSpan.Zero || _remainingOrElapsed > TimeSpan.Zero;
            StartPauseButton.IsEnabled = hasDuration;
            StartPauseButton.ToolTip = hasDuration
                ? (_isRunning ? "Jeda timer" : "Mulai timer")
                : "Pilih Quick Action atau atur durasi (-/+ / klik angka)";

            ResetButton.IsEnabled = hasDuration || _isFinished;
            ResetButton.ToolTip = "Reset timer (klik lagi saat penuh untuk 00:00)";
            Minus5Button.IsEnabled = hasDuration;
            Minus1Button.IsEnabled = hasDuration;
        }

        private void UpdateCircularRing(bool isFinished)
        {
            if (RingProgressArc == null || RingFullEllipse == null || RingCardBorder == null) return;

            double ratio;
            bool isActiveLook;

            if (_isStopwatch)
            {
                if (!_isRunning && _remainingOrElapsed <= TimeSpan.Zero)
                {
                    ratio = 0.0;
                    isActiveLook = false;
                }
                else
                {
                    double lapSeconds = _remainingOrElapsed.TotalSeconds % 60.0;
                    ratio = lapSeconds < 0.08 && _remainingOrElapsed.TotalSeconds >= 1.0
                        ? 1.0
                        : Math.Clamp(lapSeconds / 60.0, 0.015, 1.0);
                    isActiveLook = _isRunning || _remainingOrElapsed > TimeSpan.Zero;
                }
            }
            else if (isFinished)
            {
                ratio = 0.0;
                isActiveLook = false;
            }
            else if (_configuredCountdown <= TimeSpan.Zero)
            {
                ratio = 0.0;
                isActiveLook = false;
            }
            else
            {
                ratio = Math.Clamp(_remainingOrElapsed.TotalSeconds / _configuredCountdown.TotalSeconds, 0.0, 1.0);
                isActiveLook = true;
            }

            if (isFinished)
            {
                if (_viewStyle == "DigitalBar")
                {
                    RingCardBorder.Background = RingCardFinishedBg;
                    RingCardBorder.BorderBrush = RingCardFinishedBorder;
                    DigitalProgressFill.Background = FinishedRingBrush;
                }
                else
                {
                    RingCardBorder.Background = RingCardFinishedBg;
                    RingCardBorder.BorderBrush = RingCardFinishedBorder;
                }
                RingTrackEllipse.Stroke = FinishedRingBrush;
                RingTrackEllipse.Opacity = 0.35;
            }
            else
            {
                if (_viewStyle == "DigitalBar")
                {
                    RingCardBorder.Background = QuickDefaultBg;
                    RingCardBorder.BorderBrush = QuickDefaultBorder;
                    DigitalProgressFill.Background = CyanRingBrush;
                }
                else
                {
                    RingCardBorder.Background = isActiveLook ? RingCardActiveBg : RingCardIdleBg;
                    RingCardBorder.BorderBrush = isActiveLook ? RingCardActiveBorder : RingCardIdleBorder;
                }
                RingTrackEllipse.Stroke = TrackTealBrush;
                RingTrackEllipse.Opacity = 1.0;
            }

            DigitalProgressFill.Width = Math.Round(158.0 * ratio, 1);

            if (ratio <= 0.001)
            {
                RingFullEllipse.Visibility = Visibility.Collapsed;
                RingProgressArc.Visibility = Visibility.Collapsed;
                return;
            }

            if (ratio >= 0.999)
            {
                RingFullEllipse.Stroke = CyanRingBrush;
                RingFullEllipse.Visibility = Visibility.Visible;
                RingProgressArc.Visibility = Visibility.Collapsed;
                return;
            }

            RingFullEllipse.Visibility = Visibility.Collapsed;
            RingProgressArc.Visibility = Visibility.Visible;
            RingProgressArc.Stroke = CyanRingBrush;

            // Match reference image:
            // Timer counts down leaving gap clockwise from 12 o'clock (remaining sweeps clockwise up to 12 o'clock)
            // Stopwatch sweeps clockwise forward from 12 o'clock
            double startDeg;
            double endDeg;
            if (_isStopwatch)
            {
                startDeg = -90.0;
                endDeg = -90.0 + ratio * 360.0;
            }
            else
            {
                double elapsedDeg = (1.0 - ratio) * 360.0;
                startDeg = -90.0 + elapsedDeg;
                endDeg = 270.0;
            }

            RingProgressArc.Data = BuildArcGeometry(24.0, 24.0, 19.75, startDeg, endDeg);
        }

        private static Geometry BuildArcGeometry(double cx, double cy, double radius, double startDeg, double endDeg)
        {
            double sweepDeg = endDeg - startDeg;
            if (sweepDeg <= 0.01) return Geometry.Empty;

            double startRad = startDeg * Math.PI / 180.0;
            double endRad = endDeg * Math.PI / 180.0;

            var startPt = new Point(cx + radius * Math.Cos(startRad), cy + radius * Math.Sin(startRad));
            var endPt = new Point(cx + radius * Math.Cos(endRad), cy + radius * Math.Sin(endRad));

            var geom = new StreamGeometry();
            using (var ctx = geom.Open())
            {
                ctx.BeginFigure(startPt, isFilled: false, isClosed: false);
                ctx.ArcTo(
                    endPt,
                    new Size(radius, radius),
                    rotationAngle: 0,
                    isLargeArc: sweepDeg > 180.0,
                    SweepDirection.Clockwise,
                    isStroked: true,
                    isSmoothJoin: true);
            }
            geom.Freeze();
            return geom;
        }

        private void ApplyModeVisuals()
        {
            if (QuickActionPanel == null) return;

            var timerOnlyVis = _isStopwatch ? Visibility.Collapsed : Visibility.Visible;
            QuickActionPanel.Visibility = timerOnlyVis;
            TimeStepperPanel.Visibility = timerOnlyVis;
            ModeHeaderText.Text = _isStopwatch ? "Stopwatch" : "Timer";

            TimeDisplayText.Cursor = _isStopwatch ? Cursors.Arrow : Cursors.Hand;
            TimeDisplayText.ToolTip = _isStopwatch
                ? null
                : "Klik untuk ketik durasi kustom (contoh: 10 atau 1:30) • Scroll +/- 1m";
        }

        private void UpdateQuickActionHighlights()
        {
            if (QuickFocusButton == null) return;

            int activeSeconds = !_isStopwatch && _configuredCountdown > TimeSpan.Zero
                ? (int)Math.Round(_configuredCountdown.TotalSeconds)
                : -1;

            SetQuickPillVisual(QuickFocusButton, activeSeconds == 1500);
            SetQuickPillVisual(QuickBreakButton, activeSeconds == 300);
            SetQuickPillVisual(QuickLongButton, activeSeconds == 900);
        }

        private static void SetQuickPillVisual(Button btn, bool active)
        {
            btn.Background = active ? QuickActiveBg : QuickDefaultBg;
            btn.BorderBrush = active ? QuickActiveBorder : QuickDefaultBorder;
            btn.Foreground = active ? QuickActiveText : QuickDefaultText;
            btn.FontWeight = active ? FontWeights.SemiBold : FontWeights.Medium;
        }

        private static string FormatTime(TimeSpan ts)
        {
            if (ts < TimeSpan.Zero) ts = TimeSpan.Zero;
            int totalMinutes = (int)ts.TotalMinutes;
            if (totalMinutes >= 60)
            {
                return $"{(int)ts.TotalHours:D2}:{ts.Minutes:D2}:{ts.Seconds:D2}";
            }
            return $"{totalMinutes:D2}:{ts.Seconds:D2}";
        }

        private void ModeRadio_Checked(object sender, RoutedEventArgs e)
        {
            if (!_initialized) return;
            if (sender is not RadioButton) return;

            CancelInlineDurationEdit();

            bool nextStopwatch = StopwatchModeRadio != null && StopwatchModeRadio.IsChecked == true;
            _isRunning = false;
            _isPaused = false;
            _timer.Stop();
            _isStopwatch = nextStopwatch;

            _remainingOrElapsed = _isStopwatch ? TimeSpan.Zero : _configuredCountdown;
            ApplyModeVisuals();
            UpdateQuickActionHighlights();
            UpdateDisplay(isFinished: false);
        }

        private void QuickActionButton_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string tagStr) return;
            if (!int.TryParse(tagStr, out int seconds) || seconds <= 0) return;

            CancelInlineDurationEdit();

            _isStopwatch = false;
            if (TimerModeRadio != null && TimerModeRadio.IsChecked != true)
            {
                TimerModeRadio.IsChecked = true;
            }

            _isRunning = false;
            _isPaused = false;
            _timer.Stop();
            _configuredCountdown = TimeSpan.FromSeconds(seconds);
            _remainingOrElapsed = _configuredCountdown;

            ApplyModeVisuals();
            UpdateQuickActionHighlights();
            UpdateDisplay(isFinished: false);
        }

        private void AdjustTimeButton_Click(object sender, RoutedEventArgs e)
        {
            if (_isStopwatch) return;
            if (sender is not Button btn || btn.Tag is not string deltaStr) return;
            if (!int.TryParse(deltaStr, out int deltaSeconds)) return;

            ApplyTimeDelta(TimeSpan.FromSeconds(deltaSeconds));
        }

        private void ClockRow_PreviewMouseWheel(object sender, MouseWheelEventArgs e)
        {
            if (_isStopwatch || _isEditingDuration) return;
            int stepSeconds = e.Delta > 0 ? 60 : -60;
            ApplyTimeDelta(TimeSpan.FromSeconds(stepSeconds));
            e.Handled = true;
        }

        private void ApplyTimeDelta(TimeSpan delta)
        {
            CancelInlineDurationEdit();

            if (_isRunning)
            {
                var updated = _remainingOrElapsed + delta;
                if (updated <= TimeSpan.Zero)
                {
                    _remainingOrElapsed = TimeSpan.Zero;
                    _isRunning = false;
                    _isPaused = false;
                    _timer.Stop();
                    UpdateQuickActionHighlights();
                    UpdateDisplay(isFinished: false);
                    return;
                }

                if (updated > MaxCountdown) updated = MaxCountdown;
                _remainingOrElapsed = updated;
                if (_remainingOrElapsed > _configuredCountdown)
                {
                    _configuredCountdown = _remainingOrElapsed;
                }
            }
            else if (_isPaused)
            {
                var next = _remainingOrElapsed + delta;
                if (next < MinCountdown) next = MinCountdown;
                if (next > MaxCountdown) next = MaxCountdown;

                _remainingOrElapsed = next;
                if (_remainingOrElapsed <= TimeSpan.Zero)
                {
                    _configuredCountdown = TimeSpan.Zero;
                    _isPaused = false;
                }
                else if (_remainingOrElapsed > _configuredCountdown)
                {
                    _configuredCountdown = _remainingOrElapsed;
                }
            }
            else
            {
                var next = _configuredCountdown + delta;
                if (next < MinCountdown) next = MinCountdown;
                if (next > MaxCountdown) next = MaxCountdown;

                _configuredCountdown = next;
                _remainingOrElapsed = next;
            }

            UpdateQuickActionHighlights();
            UpdateDisplay(isFinished: false);
        }

        private void TimeDisplayText_MouseLeftButtonUp(object sender, MouseButtonEventArgs e)
        {
            if (_isStopwatch || _isRunning) return;

            _isEditingDuration = true;
            TimeDisplayText.Visibility = Visibility.Collapsed;
            CustomTimeTextBox.Text = FormatTime(_isPaused ? _remainingOrElapsed : _configuredCountdown);
            CustomTimeInputBorder.Visibility = Visibility.Visible;
            CustomTimeTextBox.Focus();
            CustomTimeTextBox.SelectAll();
            Dispatcher.BeginInvoke(() =>
            {
                if (_isEditingDuration)
                {
                    CustomTimeTextBox.Focus();
                    CustomTimeTextBox.SelectAll();
                }
            }, DispatcherPriority.Input);
            e.Handled = true;
        }

        private void CustomTimeTextBox_KeyDown(object sender, KeyEventArgs e)
        {
            if (e.Key == Key.Enter)
            {
                CommitInlineDurationEdit();
                e.Handled = true;
            }
            else if (e.Key == Key.Escape)
            {
                CancelInlineDurationEdit();
                e.Handled = true;
            }
        }

        private void CustomTimeTextBox_LostKeyboardFocus(object sender, KeyboardFocusChangedEventArgs e)
        {
            if (_isEditingDuration)
            {
                CommitInlineDurationEdit();
            }
        }

        private void CommitInlineDurationEdit()
        {
            if (!_isEditingDuration) return;
            _isEditingDuration = false;

            string raw = CustomTimeTextBox.Text.Trim();
            CustomTimeInputBorder.Visibility = Visibility.Collapsed;
            TimeDisplayText.Visibility = Visibility.Visible;

            if (TryParseDurationInput(raw, out TimeSpan parsed))
            {
                if (parsed < MinCountdown) parsed = MinCountdown;
                if (parsed > MaxCountdown) parsed = MaxCountdown;

                _isRunning = false;
                _isPaused = false;
                _timer.Stop();
                _configuredCountdown = parsed;
                _remainingOrElapsed = parsed;
                UpdateQuickActionHighlights();
                UpdateDisplay(isFinished: false);
            }
        }

        private void CancelInlineDurationEdit()
        {
            if (!_isEditingDuration) return;
            _isEditingDuration = false;
            CustomTimeInputBorder.Visibility = Visibility.Collapsed;
            TimeDisplayText.Visibility = Visibility.Visible;
        }

        private static bool TryParseDurationInput(string raw, out TimeSpan duration)
        {
            duration = TimeSpan.Zero;
            if (string.IsNullOrWhiteSpace(raw)) return false;

            string text = raw.Trim().ToLowerInvariant();
            if (text is "0" or "0:0" or "0:00" or "00:00" or "0m" or "0s")
            {
                duration = TimeSpan.Zero;
                return true;
            }

            if (text.EndsWith("s", StringComparison.Ordinal)
                && int.TryParse(text[..^1].Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out int secs)
                && secs >= 0)
            {
                duration = TimeSpan.FromSeconds(secs);
                return true;
            }

            if (text.EndsWith("m", StringComparison.Ordinal))
            {
                text = text[..^1].Trim();
            }

            if (!text.Contains(':')
                && double.TryParse(text.Replace(',', '.'), NumberStyles.Float, CultureInfo.InvariantCulture, out double mins)
                && mins >= 0)
            {
                duration = TimeSpan.FromSeconds(Math.Round(mins * 60));
                return true;
            }

            var parts = text.Split(':', StringSplitOptions.TrimEntries);
            if (parts.Length == 2
                && int.TryParse(parts[0], out int mm)
                && int.TryParse(parts[1], out int ss)
                && mm >= 0 && ss >= 0)
            {
                duration = TimeSpan.FromSeconds(mm * 60L + ss);
                return true;
            }

            if (parts.Length == 3
                && int.TryParse(parts[0], out int hh)
                && int.TryParse(parts[1], out int mm3)
                && int.TryParse(parts[2], out int ss3)
                && hh >= 0 && mm3 >= 0 && ss3 >= 0)
            {
                duration = new TimeSpan(hh, mm3, ss3);
                return true;
            }

            return false;
        }

        private void StartPauseButton_Click(object sender, RoutedEventArgs e)
        {
            CancelInlineDurationEdit();

            if (_isRunning)
            {
                _isRunning = false;
                _isPaused = true;
                _timer.Stop();
                UpdateDisplay(isFinished: false);
                return;
            }

            if (!_isStopwatch)
            {
                if (_configuredCountdown <= TimeSpan.Zero && _remainingOrElapsed <= TimeSpan.Zero)
                {
                    return;
                }

                if (_remainingOrElapsed <= TimeSpan.Zero)
                {
                    _remainingOrElapsed = _configuredCountdown;
                }
            }

            _lastTickUtc = DateTime.UtcNow;
            _isRunning = true;
            _isPaused = false;
            _timer.Start();
            UpdateDisplay(isFinished: false);
        }

        private void ResetButton_Click(object sender, RoutedEventArgs e)
        {
            CancelInlineDurationEdit();

            if (_isStopwatch)
            {
                _isRunning = false;
                _isPaused = false;
                _timer.Stop();
                _remainingOrElapsed = TimeSpan.Zero;
                UpdateDisplay(isFinished: false);
                return;
            }

            bool isAlreadyFullIdle = !_isRunning
                && !_isPaused
                && !_isFinished
                && _remainingOrElapsed == _configuredCountdown;

            _isRunning = false;
            _isPaused = false;
            _timer.Stop();

            if (isAlreadyFullIdle && _configuredCountdown > TimeSpan.Zero)
            {
                _configuredCountdown = TimeSpan.Zero;
                _remainingOrElapsed = TimeSpan.Zero;
            }
            else
            {
                _remainingOrElapsed = _configuredCountdown;
            }

            UpdateQuickActionHighlights();
            UpdateDisplay(isFinished: false);
        }
    }
}
