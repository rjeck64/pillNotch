using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Shapes;
using PillNotch.Services;

namespace PillNotch.Views
{
    public partial class SystemStatsView : UserControl
    {
        private const int MaxSparkSamples = 20;

        private static readonly Color CpuNormalColor = Color.FromRgb(0x60, 0xA5, 0xFA);
        private static readonly Color RamNormalColor = Color.FromRgb(0x34, 0xD3, 0x99);
        private static readonly Color GpuNormalColor = Color.FromRgb(0xA7, 0x8B, 0xFA);
        private static readonly Color NetNormalColor = Color.FromRgb(0x34, 0xD3, 0x99);
        private static readonly Color WarnAmberColor = Color.FromRgb(0xFB, 0xBF, 0x24);
        private static readonly Color HighRedColor = Color.FromRgb(0xF8, 0x71, 0x71);

        private static readonly Brush CpuNormalBrush = FreezeBrush(CpuNormalColor);
        private static readonly Brush RamNormalBrush = FreezeBrush(RamNormalColor);
        private static readonly Brush GpuNormalBrush = FreezeBrush(GpuNormalColor);
        private static readonly Brush WarnAmberBrush = FreezeBrush(WarnAmberColor);
        private static readonly Brush HighRedBrush = FreezeBrush(HighRedColor);

        private static readonly Brush PrimaryTextBrush = Brushes.White;
        private static readonly Brush WarnTextBrush = FreezeBrush(Color.FromRgb(0xFD, 0xE6, 0x8A));
        private static readonly Brush HighTextBrush = FreezeBrush(Color.FromRgb(0xFC, 0xA5, 0xA5));
        private static readonly Brush OnlineDotBrush = FreezeBrush(NetNormalColor);
        private static readonly Brush OfflineDotBrush = FreezeBrush(Color.FromRgb(0x6B, 0x72, 0x80));

        private static SolidColorBrush FreezeBrush(Color color)
        {
            var b = new SolidColorBrush(color);
            b.Freeze();
            return b;
        }

        private readonly Queue<double> _cpuHistory = new();
        private readonly Queue<double> _ramHistory = new();
        private readonly Queue<double> _gpuHistory = new();
        private readonly Queue<double> _netHistory = new();
        private string _viewStyle = "FourCards";

        public SystemStatsView()
        {
            InitializeComponent();
        }

        public void SetViewStyle(string? style)
        {
            _viewStyle = style switch
            {
                "MinimalFlat" => "MinimalFlat",
                "CompactBars" => "CompactBars",
                _ => "FourCards"
            };

            bool isFlat = _viewStyle != "FourCards";
            bool hideSpark = _viewStyle == "CompactBars";
            var cardStyle = (Style)FindResource(isFlat ? "StatCardFlatStyle" : "StatCardStyle");
            CpuCard.Style = cardStyle;
            RamCard.Style = cardStyle;
            GpuCard.Style = cardStyle;
            NetCard.Style = cardStyle;

            var sepVis = isFlat ? Visibility.Visible : Visibility.Collapsed;
            ColSep1.Visibility = sepVis;
            ColSep2.Visibility = sepVis;
            ColSep3.Visibility = sepVis;

            var sparkVis = hideSpark ? Visibility.Collapsed : Visibility.Visible;
            CpuSparkCanvas.Visibility = sparkVis;
            RamSparkCanvas.Visibility = sparkVis;
            GpuSparkCanvas.Visibility = sparkVis;
            NetSparkCanvas.Visibility = sparkVis;

            double barH = hideSpark ? 4.5 : 2.5;
            CpuBar.Height = barH;
            RamBar.Height = barH;
            GpuBar.Height = barH;

            double numSize = hideSpark ? 17.5 : 15.5;
            CpuText.FontSize = numSize;
            RamPercentText.FontSize = numSize;
            GpuPercentText.FontSize = numSize;
        }

        public void ApplyHardwareSnapshot(HardwareSnapshot snap)
        {
            // 1. CPU Card
            CpuText.Text = $"{snap.CpuPercent:0}%";
            CpuBar.Value = snap.CpuPercent;
            var cpuAccent = ResolveSeverityBrush(snap.CpuPercent, CpuNormalBrush);
            ApplyMetricStyling(CpuText, CpuBar, CpuSparkLine, CpuSparkFill, CpuStatusDot, snap.CpuPercent, cpuAccent);

            bool showAdminChip = !snap.CpuTempCelsius.HasValue && !snap.IsAdmin;
            RunAdminButton.Visibility = showAdminChip ? Visibility.Visible : Visibility.Collapsed;
            CpuStatusDot.Visibility = showAdminChip ? Visibility.Collapsed : Visibility.Visible;

            if (snap.CpuTempCelsius.HasValue)
            {
                CpuSubText.Text = snap.CpuClockGhz.HasValue
                    ? $"{snap.CpuTempCelsius.Value:0}°C · {snap.CpuClockGhz.Value:0.0}G"
                    : $"{snap.CpuTempCelsius.Value:0}°C";
            }
            else if (snap.CpuClockGhz.HasValue)
            {
                CpuSubText.Text = $"{snap.CpuClockGhz.Value:0.0} GHz";
            }
            else if (snap.ProcessCount > 0)
            {
                CpuSubText.Text = $"{snap.ProcessCount} proses";
            }
            else
            {
                CpuSubText.Text = "Normal";
            }

            CpuCard.ToolTip = BuildCpuTooltip(snap);

            // 2. RAM Card
            RamPercentText.Text = $"{snap.RamPercent:0}%";
            RamBar.Value = snap.RamPercent;
            var ramAccent = ResolveSeverityBrush(snap.RamPercent, RamNormalBrush);
            ApplyMetricStyling(RamPercentText, RamBar, RamSparkLine, RamSparkFill, RamStatusDot, snap.RamPercent, ramAccent);
            RamDetailText.Text = $"{snap.RamUsedGb:0.0}/{snap.RamTotalGb:0.0}G";
            RamCard.ToolTip = BuildRamTooltip(snap);

            // 3. GPU Card
            double gpuLoad = snap.GpuPercent ?? 0;
            GpuPercentText.Text = snap.GpuPercent.HasValue ? $"{gpuLoad:0}%" : "--";
            GpuBar.Value = gpuLoad;
            var gpuAccent = ResolveSeverityBrush(gpuLoad, GpuNormalBrush);
            ApplyMetricStyling(GpuPercentText, GpuBar, GpuSparkLine, GpuSparkFill, GpuStatusDot, gpuLoad, gpuAccent);

            if (snap.GpuTempCelsius.HasValue)
            {
                GpuSubText.Text = snap.GpuClockMhz.HasValue
                    ? $"{snap.GpuTempCelsius.Value:0}°C · {snap.GpuClockMhz.Value:0}M"
                    : $"{snap.GpuTempCelsius.Value:0}°C";
            }
            else if (snap.GpuClockMhz.HasValue)
            {
                GpuSubText.Text = $"{snap.GpuClockMhz.Value:0} MHz";
            }
            else
            {
                GpuSubText.Text = ExtractShortGpuVendor(snap.GpuName);
            }
            GpuCard.ToolTip = BuildGpuTooltip(snap);

            // 4. Network Card
            NetAdapterText.Text = string.IsNullOrWhiteSpace(snap.NetworkAdapterLabel) ? "Offline" : snap.NetworkAdapterLabel;
            NetStatusDot.Fill = string.Equals(snap.NetworkAdapterLabel, "Offline", StringComparison.OrdinalIgnoreCase)
                ? OfflineDotBrush
                : OnlineDotBrush;
            NetDownText.Text = $"↓ {FormatSpeed(snap.DownloadBytesPerSec)}";
            NetUpText.Text = $"↑ {FormatSpeed(snap.UploadBytesPerSec)}";
            NetSubText.Text = $"Max {FormatCompactSpeed(snap.PeakDownloadBytesPerSec)}";
            NetCard.ToolTip = BuildNetworkTooltip(snap);

            // 5. Update Rolling Sparklines
            PushSample(_cpuHistory, snap.CpuPercent);
            PushSample(_ramHistory, snap.RamPercent);
            PushSample(_gpuHistory, gpuLoad);
            PushSample(_netHistory, snap.DownloadBytesPerSec + snap.UploadBytesPerSec);
            RedrawAllSparklines();
        }

        private static Brush ResolveSeverityBrush(double percent, Brush normalBrush)
        {
            if (percent >= 90) return HighRedBrush;
            if (percent >= 75) return WarnAmberBrush;
            return normalBrush;
        }

        private static void ApplyMetricStyling(
            TextBlock valueText,
            ProgressBar bar,
            Polyline sparkLine,
            Polygon sparkFill,
            Ellipse statusDot,
            double percent,
            Brush accent)
        {
            bar.Foreground = accent;
            sparkLine.Stroke = accent;
            sparkFill.Fill = accent;
            statusDot.Fill = accent;
            valueText.Foreground = percent >= 90
                ? HighTextBrush
                : (percent >= 75 ? WarnTextBrush : PrimaryTextBrush);
        }

        private static void PushSample(Queue<double> queue, double value)
        {
            if (queue.Count >= MaxSparkSamples)
            {
                queue.Dequeue();
            }
            queue.Enqueue(value);
        }

        private void SparkCanvas_SizeChanged(object sender, SizeChangedEventArgs e)
        {
            RedrawAllSparklines();
        }

        private void RedrawAllSparklines()
        {
            if (CpuSparkCanvas.Visibility != Visibility.Visible) return;

            DrawSparkline(CpuSparkCanvas, CpuSparkLine, CpuSparkFill, _cpuHistory, 100.0);
            DrawSparkline(RamSparkCanvas, RamSparkLine, RamSparkFill, _ramHistory, 100.0);
            DrawSparkline(GpuSparkCanvas, GpuSparkLine, GpuSparkFill, _gpuHistory, 100.0);

            double netMax = _netHistory.Count > 0 ? Math.Max(64 * 1024.0, _netHistory.Max()) : 64 * 1024.0;
            DrawSparkline(NetSparkCanvas, NetSparkLine, NetSparkFill, _netHistory, netMax);
        }

        private static void DrawSparkline(
            Canvas canvas,
            Polyline line,
            Polygon fill,
            Queue<double> samples,
            double maxScale)
        {
            double width = canvas.ActualWidth > 1 ? canvas.ActualWidth : 56.0;
            double height = canvas.ActualHeight > 1 ? canvas.ActualHeight : 16.0;

            if (samples.Count == 0 || maxScale <= 0)
            {
                line.Points = new PointCollection();
                fill.Points = new PointCollection();
                return;
            }

            double[] values = samples.ToArray();
            var linePoints = new PointCollection(values.Length + 1);
            var fillPoints = new PointCollection(values.Length + 3);

            double padTop = 1.5;
            double padBottom = 1.5;
            double usableH = Math.Max(2.0, height - padTop - padBottom);

            if (values.Length == 1)
            {
                double y = padTop + usableH * (1.0 - Math.Clamp(values[0] / maxScale, 0, 1));
                linePoints.Add(new Point(0, y));
                linePoints.Add(new Point(width, y));
                fillPoints.Add(new Point(0, height));
                fillPoints.Add(new Point(0, y));
                fillPoints.Add(new Point(width, y));
                fillPoints.Add(new Point(width, height));
            }
            else
            {
                fillPoints.Add(new Point(0, height));
                for (int i = 0; i < values.Length; i++)
                {
                    double x = (i / (double)(values.Length - 1)) * width;
                    double norm = Math.Clamp(values[i] / maxScale, 0, 1);
                    double y = padTop + usableH * (1.0 - norm);
                    var pt = new Point(x, y);
                    linePoints.Add(pt);
                    fillPoints.Add(pt);
                }
                fillPoints.Add(new Point(width, height));
            }

            line.Points = linePoints;
            fill.Points = fillPoints;
        }

        private static string BuildCpuTooltip(HardwareSnapshot snap)
        {
            var sb = new StringBuilder();
            sb.Append(string.IsNullOrWhiteSpace(snap.CpuName) ? "Prosesor" : snap.CpuName);
            sb.Append($" · {snap.CpuPercent:0}%");
            if (snap.CpuClockGhz.HasValue) sb.Append($" · {snap.CpuClockGhz.Value:0.00} GHz");
            if (snap.CpuTempCelsius.HasValue) sb.Append($" · {snap.CpuTempCelsius.Value:0}°C");
            else if (!snap.IsAdmin) sb.Append("\nSuhu CPU butuh mode Admin (klik chip 'Admin')");

            if (snap.TopCpuProcesses.Count > 0)
            {
                sb.Append("\nTop CPU:");
                foreach (var p in snap.TopCpuProcesses)
                {
                    sb.Append($"\n  • {p.Name}: {p.CpuPercent:0.0}% ({FormatMemoryMb(p.MemoryMb)})");
                }
            }

            sb.Append("\nKlik untuk buka Task Manager");
            return sb.ToString();
        }

        private static string BuildRamTooltip(HardwareSnapshot snap)
        {
            var sb = new StringBuilder();
            sb.Append($"Memori: {snap.RamUsedGb:0.00} / {snap.RamTotalGb:0.00} GB ({snap.RamPercent:0}%)");

            if (snap.TopRamProcesses.Count > 0)
            {
                sb.Append("\nTop Memori:");
                foreach (var p in snap.TopRamProcesses)
                {
                    sb.Append($"\n  • {p.Name}: {FormatMemoryMb(p.MemoryMb)}");
                }
            }

            sb.Append("\nKlik untuk buka Task Manager");
            return sb.ToString();
        }

        private static string BuildGpuTooltip(HardwareSnapshot snap)
        {
            var sb = new StringBuilder();
            sb.Append(string.IsNullOrWhiteSpace(snap.GpuName) ? "GPU" : snap.GpuName);
            if (snap.GpuPercent.HasValue) sb.Append($"\nBeban: {snap.GpuPercent.Value:0}%");
            if (snap.GpuClockMhz.HasValue) sb.Append($" · Clock: {snap.GpuClockMhz.Value:0} MHz");
            if (snap.GpuTempCelsius.HasValue) sb.Append($" · Suhu: {snap.GpuTempCelsius.Value:0}°C");
            sb.Append("\nKlik untuk buka Task Manager");
            return sb.ToString();
        }

        private static string BuildNetworkTooltip(HardwareSnapshot snap)
        {
            var sb = new StringBuilder();
            sb.Append(string.IsNullOrWhiteSpace(snap.NetworkAdapterDetail) ? snap.NetworkAdapterLabel : snap.NetworkAdapterDetail);
            sb.Append($"\nSaat ini: ↓ {FormatSpeed(snap.DownloadBytesPerSec)} · ↑ {FormatSpeed(snap.UploadBytesPerSec)}");
            sb.Append($"\nPuncak: ↓ {FormatSpeed(snap.PeakDownloadBytesPerSec)} · ↑ {FormatSpeed(snap.PeakUploadBytesPerSec)}");
            sb.Append($"\nTotal sesi: ↓ {FormatBytes(snap.SessionDownloadBytes)} · ↑ {FormatBytes(snap.SessionUploadBytes)}");
            sb.Append("\nKlik untuk buka Resource Monitor");
            return sb.ToString();
        }

        private static string ExtractShortGpuVendor(string gpuName)
        {
            if (string.IsNullOrWhiteSpace(gpuName)) return "GPU";
            if (gpuName.Contains("NVIDIA", StringComparison.OrdinalIgnoreCase)) return "NVIDIA";
            if (gpuName.Contains("AMD", StringComparison.OrdinalIgnoreCase) || gpuName.Contains("Radeon", StringComparison.OrdinalIgnoreCase)) return "AMD";
            if (gpuName.Contains("Intel", StringComparison.OrdinalIgnoreCase)) return "Intel";
            return "Aktif";
        }

        private static string FormatMemoryMb(double mb)
            => mb >= 1024 ? $"{mb / 1024.0:0.00} GB" : $"{mb:0} MB";

        private static string FormatBytes(long bytes)
        {
            if (bytes >= 1024L * 1024 * 1024) return $"{bytes / (1024.0 * 1024 * 1024):0.00} GB";
            if (bytes >= 1024L * 1024) return $"{bytes / (1024.0 * 1024):0.0} MB";
            if (bytes >= 1024L) return $"{bytes / 1024.0:0} KB";
            return $"{bytes} B";
        }

        private static string FormatSpeed(double bytesPerSec)
        {
            if (bytesPerSec >= 1024 * 1024) return $"{bytesPerSec / (1024 * 1024):0.0} MB/s";
            if (bytesPerSec >= 1024) return $"{bytesPerSec / 1024:0} KB/s";
            return $"{bytesPerSec:0} B/s";
        }

        private static string FormatCompactSpeed(double bytesPerSec)
        {
            if (bytesPerSec >= 1024 * 1024) return $"{bytesPerSec / (1024 * 1024):0.0}M";
            if (bytesPerSec >= 1024) return $"{bytesPerSec / 1024:0}K";
            return $"{bytesPerSec:0}B";
        }

        private void RunAdmin_Click(object sender, RoutedEventArgs e)
        {
            e.Handled = true;
            if (HardwareMonitorService.RestartAsAdministrator())
            {
                Application.Current.Shutdown();
            }
        }

        private void OpenTaskManager_Click(object sender, MouseButtonEventArgs e)
        {
            if (e.Handled) return;
            e.Handled = true;
            try
            {
                Process.Start(new ProcessStartInfo("taskmgr.exe") { UseShellExecute = true });
            }
            catch { }
        }

        private void OpenResourceMonitor_Click(object sender, MouseButtonEventArgs e)
        {
            if (e.Handled) return;
            e.Handled = true;
            try
            {
                Process.Start(new ProcessStartInfo("perfmon.exe", "/res") { UseShellExecute = true });
            }
            catch { }
        }
    }
}
