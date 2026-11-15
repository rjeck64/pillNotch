using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;
using WinForms = System.Windows.Forms;

namespace PillNotch.Services
{
    public sealed class TrayService : IDisposable
    {
        private readonly WinForms.NotifyIcon _notifyIcon;
        private readonly WinForms.ToolStripMenuItem _pinItem;
        private readonly WinForms.ToolStripMenuItem _modeItem;
        private readonly WinForms.ToolStripMenuItem _autoHideItem;
        private readonly Icon _trayIcon;
        private IntPtr _iconHandle;

        public event Action? ToggleExpandRequested;
        public event Action? TogglePinRequested;
        public event Action? ToggleModeRequested;
        public event Action? ToggleAutoHideRequested;
        public event Action? RecenterRequested;
        public event Action<string>? OpenSettingsRequested;
        public event Action? ExitRequested;

        public TrayService()
        {
            _trayIcon = CreatePillTrayIcon(out _iconHandle);

            var menu = new WinForms.ContextMenuStrip();

            var toggleExpandItem = new WinForms.ToolStripMenuItem("Buka / Tutup Notch");
            toggleExpandItem.Click += (_, _) => ToggleExpandRequested?.Invoke();

            _pinItem = new WinForms.ToolStripMenuItem("Pin (Tetap Terbuka)");
            _pinItem.Click += (_, _) => TogglePinRequested?.Invoke();

            _modeItem = new WinForms.ToolStripMenuItem("Mode: Floating Pill");
            _modeItem.Click += (_, _) => ToggleModeRequested?.Invoke();

            _autoHideItem = new WinForms.ToolStripMenuItem("Auto-Hide Cerdas");
            _autoHideItem.Click += (_, _) => ToggleAutoHideRequested?.Invoke();

            var recenterItem = new WinForms.ToolStripMenuItem("Posisikan Ulang (Tengah Atas)");
            recenterItem.Click += (_, _) => RecenterRequested?.Invoke();

            var settingsItem = new WinForms.ToolStripMenuItem("Settings...");
            settingsItem.Click += (_, _) => OpenSettingsRequested?.Invoke("General");

            var exitItem = new WinForms.ToolStripMenuItem("Keluar");
            exitItem.Click += (_, _) => ExitRequested?.Invoke();

            menu.Items.Add(toggleExpandItem);
            menu.Items.Add(_pinItem);
            menu.Items.Add(_modeItem);
            menu.Items.Add(_autoHideItem);
            menu.Items.Add(new WinForms.ToolStripSeparator());
            menu.Items.Add(settingsItem);
            menu.Items.Add(recenterItem);
            menu.Items.Add(new WinForms.ToolStripSeparator());
            menu.Items.Add(exitItem);

            _notifyIcon = new WinForms.NotifyIcon
            {
                Icon = _trayIcon,
                Text = "PillNotch — Dynamic Island for Windows",
                ContextMenuStrip = menu,
                Visible = true
            };

            _notifyIcon.DoubleClick += (_, _) => ToggleExpandRequested?.Invoke();
        }

        public void UpdateState(bool isPinned, bool isNotchMode, bool isAutoHideActive)
        {
            _pinItem.Checked = isPinned;
            _modeItem.Text = isNotchMode ? "Mode: Attached Notch (klik untuk Pill)" : "Mode: Floating Pill (klik untuk Notch)";
            _autoHideItem.Checked = isAutoHideActive;
        }

        private static Icon CreatePillTrayIcon(out IntPtr handle)
        {
            using var bmp = new Bitmap(32, 32);
            using var g = Graphics.FromImage(bmp);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.Clear(Color.Transparent);

            // Dark pill capsule background (like Nusa)
            using var bgBrush = new SolidBrush(Color.FromArgb(220, 14, 14, 18));
            using var path = CreateRoundedRect(new RectangleF(1f, 8.5f, 30f, 15f), 7.5f);
            g.FillPath(bgBrush, path);

            // White active pill on left (from user logo: [ — • • • • ])
            using var whiteBrush = new SolidBrush(Color.White);
            using var pillPath = CreateRoundedRect(new RectangleF(4f, 13f, 9f, 6f), 3f);
            g.FillPath(whiteBrush, pillPath);

            // 4 grey inactive dots
            using var dotBrush = new SolidBrush(Color.FromArgb(170, 170, 175));
            float dotSize = 3.2f;
            float startX = 15.5f;
            float gap = 3.6f;
            for (int i = 0; i < 4; i++)
            {
                g.FillEllipse(dotBrush, startX + (i * gap), 14.4f, dotSize, dotSize);
            }

            handle = bmp.GetHicon();
            return Icon.FromHandle(handle);
        }

        private static GraphicsPath CreateRoundedRect(RectangleF bounds, float radius)
        {
            var d = radius * 2f;
            var path = new GraphicsPath();
            path.AddArc(bounds.X, bounds.Y, d, d, 180, 90);
            path.AddArc(bounds.Right - d, bounds.Y, d, d, 270, 90);
            path.AddArc(bounds.Right - d, bounds.Bottom - d, d, d, 0, 90);
            path.AddArc(bounds.X, bounds.Bottom - d, d, d, 90, 90);
            path.CloseFigure();
            return path;
        }

        [DllImport("user32.dll", SetLastError = true)]
        private static extern bool DestroyIcon(IntPtr hIcon);

        public void Dispose()
        {
            _notifyIcon.Visible = false;
            _notifyIcon.Dispose();
            _trayIcon.Dispose();
            if (_iconHandle != IntPtr.Zero)
            {
                DestroyIcon(_iconHandle);
                _iconHandle = IntPtr.Zero;
            }
        }
    }
}

