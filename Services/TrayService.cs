using System;
using System.Runtime.InteropServices;
using System.Windows.Interop;

namespace PillNotch.Services
{
    /// <summary>
    /// Native Win32 system tray icon &amp; popup menu (zero WinForms/GDI+ runtime overhead).
    /// </summary>
    public sealed class TrayService : IDisposable
    {
        private const int WM_APP = 0x8000;
        private const int WM_TRAY_CALLBACK = WM_APP + 1;
        private const int WM_NULL = 0x0000;
        private const int WM_LBUTTONDBLCLK = 0x0203;
        private const int WM_RBUTTONUP = 0x0205;
        private const int WM_CONTEXTMENU = 0x007B;

        private const uint NIM_ADD = 0x00000000;
        private const uint NIM_DELETE = 0x00000002;
        private const uint NIF_MESSAGE = 0x00000001;
        private const uint NIF_ICON = 0x00000002;
        private const uint NIF_TIP = 0x00000004;

        private const uint MF_STRING = 0x00000000;
        private const uint MF_CHECKED = 0x00000008;
        private const uint MF_SEPARATOR = 0x00000800;
        private const uint TPM_RIGHTBUTTON = 0x0002;
        private const uint TPM_RETURNCMD = 0x0100;
        private const uint TPM_NONOTIFY = 0x0080;

        private const uint CmdToggleExpand = 1;
        private const uint CmdTogglePin = 2;
        private const uint CmdToggleMode = 3;
        private const uint CmdToggleAutoHide = 4;
        private const uint CmdSettings = 5;
        private const uint CmdRecenter = 6;
        private const uint CmdExit = 7;

        private readonly HwndSource _messageWindow;
        private readonly uint _taskbarCreatedMsg;
        private IntPtr _iconHandle;
        private bool _iconAdded;
        private bool _isPinned;
        private bool _isNotchMode;
        private bool _isAutoHideActive;
        private bool _disposed;

        public event Action? ToggleExpandRequested;
        public event Action? TogglePinRequested;
        public event Action? ToggleModeRequested;
        public event Action? ToggleAutoHideRequested;
        public event Action? RecenterRequested;
        public event Action<string>? OpenSettingsRequested;
        public event Action? ExitRequested;

        public TrayService()
        {
            _iconHandle = CreatePillTrayIconHandle();
            _taskbarCreatedMsg = RegisterWindowMessage("TaskbarCreated");

            var parameters = new HwndSourceParameters("PillNotchTraySink")
            {
                WindowStyle = 0,
                ExtendedWindowStyle = 0,
                ParentWindow = new IntPtr(-3), // HWND_MESSAGE (no visual surface)
                Width = 0,
                Height = 0
            };

            _messageWindow = new HwndSource(parameters);
            _messageWindow.AddHook(WndProc);
            AddOrRefreshNotifyIcon();
        }

        public void UpdateState(bool isPinned, bool isNotchMode, bool isAutoHideActive)
        {
            _isPinned = isPinned;
            _isNotchMode = isNotchMode;
            _isAutoHideActive = isAutoHideActive;
        }

        private void AddOrRefreshNotifyIcon()
        {
            if (_disposed || _messageWindow.Handle == IntPtr.Zero) return;

            var nid = new NOTIFYICONDATAW
            {
                cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATAW>(),
                hWnd = _messageWindow.Handle,
                uID = 1,
                uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP,
                uCallbackMessage = WM_TRAY_CALLBACK,
                hIcon = _iconHandle,
                szTip = "PillNotch — Dynamic Island for Windows"
            };

            _iconAdded = Shell_NotifyIconW(NIM_ADD, ref nid);
        }

        private IntPtr WndProc(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
        {
            if (_taskbarCreatedMsg != 0 && msg == (int)_taskbarCreatedMsg)
            {
                AddOrRefreshNotifyIcon();
                handled = true;
                return IntPtr.Zero;
            }

            if (msg == WM_TRAY_CALLBACK)
            {
                int mouseMsg = lParam.ToInt32() & 0xFFFF;
                if (mouseMsg == WM_LBUTTONDBLCLK)
                {
                    ToggleExpandRequested?.Invoke();
                    handled = true;
                }
                else if (mouseMsg == WM_RBUTTONUP || mouseMsg == WM_CONTEXTMENU)
                {
                    ShowContextMenu();
                    handled = true;
                }
            }

            return IntPtr.Zero;
        }

        private void ShowContextMenu()
        {
            if (_disposed || _messageWindow.Handle == IntPtr.Zero) return;

            IntPtr menu = CreatePopupMenu();
            if (menu == IntPtr.Zero) return;

            try
            {
                AppendMenuW(menu, MF_STRING, new UIntPtr(CmdToggleExpand), "Buka / Tutup Notch");
                AppendMenuW(menu, MF_STRING | (_isPinned ? MF_CHECKED : 0), new UIntPtr(CmdTogglePin), "Pin (Tetap Terbuka)");
                AppendMenuW(menu, MF_STRING, new UIntPtr(CmdToggleMode),
                    _isNotchMode ? "Mode: Attached Notch (klik untuk Pill)" : "Mode: Floating Pill (klik untuk Notch)");
                AppendMenuW(menu, MF_STRING | (_isAutoHideActive ? MF_CHECKED : 0), new UIntPtr(CmdToggleAutoHide), "Auto-Hide Cerdas");
                AppendMenuW(menu, MF_SEPARATOR, UIntPtr.Zero, null);
                AppendMenuW(menu, MF_STRING, new UIntPtr(CmdSettings), "Settings...");
                AppendMenuW(menu, MF_STRING, new UIntPtr(CmdRecenter), "Posisikan Ulang (Tengah Atas)");
                AppendMenuW(menu, MF_SEPARATOR, UIntPtr.Zero, null);
                AppendMenuW(menu, MF_STRING, new UIntPtr(CmdExit), "Keluar");

                GetCursorPos(out var pt);
                SetForegroundWindow(_messageWindow.Handle);
                uint cmd = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.X, pt.Y, _messageWindow.Handle, IntPtr.Zero);
                PostMessage(_messageWindow.Handle, WM_NULL, IntPtr.Zero, IntPtr.Zero);

                switch (cmd)
                {
                    case CmdToggleExpand:
                        ToggleExpandRequested?.Invoke();
                        break;
                    case CmdTogglePin:
                        TogglePinRequested?.Invoke();
                        break;
                    case CmdToggleMode:
                        ToggleModeRequested?.Invoke();
                        break;
                    case CmdToggleAutoHide:
                        ToggleAutoHideRequested?.Invoke();
                        break;
                    case CmdSettings:
                        OpenSettingsRequested?.Invoke("General");
                        break;
                    case CmdRecenter:
                        RecenterRequested?.Invoke();
                        break;
                    case CmdExit:
                        ExitRequested?.Invoke();
                        break;
                }
            }
            finally
            {
                DestroyMenu(menu);
            }
        }

        private static IntPtr CreatePillTrayIconHandle()
        {
            const int size = 32;
            var pixels = new int[size * size];

            static double SdfRoundedBox(double px, double py, double cx, double cy, double halfW, double halfH, double r)
            {
                double qx = Math.Abs(px - cx) - (halfW - r);
                double qy = Math.Abs(py - cy) - (halfH - r);
                double outDist = Math.Sqrt(Math.Max(qx, 0) * Math.Max(qx, 0) + Math.Max(qy, 0) * Math.Max(qy, 0));
                return outDist + Math.Min(Math.Max(qx, qy), 0) - r;
            }

            static void BlendPixel(int[] buf, int idx, double cov, byte r, byte g, byte b, byte a)
            {
                if (cov <= 0) return;
                cov = Math.Clamp(cov, 0, 1);
                double sa = (a / 255.0) * cov;
                uint dst = (uint)buf[idx];
                double da = ((dst >> 24) & 0xFF) / 255.0;
                double dr = ((dst >> 16) & 0xFF) / 255.0;
                double dg = ((dst >> 8) & 0xFF) / 255.0;
                double db = (dst & 0xFF) / 255.0;

                double outA = sa + (da * (1.0 - sa));
                double outR = ((r / 255.0) * sa) + (dr * (1.0 - sa));
                double outG = ((g / 255.0) * sa) + (dg * (1.0 - sa));
                double outB = ((b / 255.0) * sa) + (db * (1.0 - sa));

                byte fb = (byte)Math.Clamp(Math.Round(outB * 255.0), 0, 255);
                byte fg = (byte)Math.Clamp(Math.Round(outG * 255.0), 0, 255);
                byte fr = (byte)Math.Clamp(Math.Round(outR * 255.0), 0, 255);
                byte fa = (byte)Math.Clamp(Math.Round(outA * 255.0), 0, 255);
                buf[idx] = (fa << 24) | (fr << 16) | (fg << 8) | fb;
            }

            for (int y = 0; y < size; y++)
            {
                for (int x = 0; x < size; x++)
                {
                    int idx = (y * size) + x;
                    double px = x + 0.5;
                    double py = y + 0.5;

                    // Dark capsule background (matching [ — • • • • ] tray emblem)
                    double bgDist = SdfRoundedBox(px, py, 16.0, 16.0, 15.0, 7.5, 7.5);
                    if (bgDist < 0.8)
                    {
                        BlendPixel(pixels, idx, 0.8 - bgDist, 14, 14, 18, 225);
                    }

                    // Active white pill on the left
                    double pillDist = SdfRoundedBox(px, py, 8.5, 16.0, 4.5, 3.0, 3.0);
                    if (pillDist < 0.7)
                    {
                        BlendPixel(pixels, idx, 0.7 - pillDist, 255, 255, 255, 255);
                    }

                    // 4 subtle dot indicators
                    for (int i = 0; i < 4; i++)
                    {
                        double dx = px - (17.1 + (i * 3.6));
                        double dy = py - 16.0;
                        double dist = Math.Sqrt((dx * dx) + (dy * dy)) - 1.6;
                        if (dist < 0.7)
                        {
                            BlendPixel(pixels, idx, 0.7 - dist, 175, 175, 180, 220);
                        }
                    }
                }
            }

            var bmi = new BITMAPINFOHEADER
            {
                biSize = (uint)Marshal.SizeOf<BITMAPINFOHEADER>(),
                biWidth = size,
                biHeight = -size,
                biPlanes = 1,
                biBitCount = 32,
                biCompression = 0
            };

            IntPtr hbmColor = CreateDIBSection(IntPtr.Zero, ref bmi, 0, out IntPtr bitsPtr, IntPtr.Zero, 0);
            if (hbmColor == IntPtr.Zero || bitsPtr == IntPtr.Zero)
            {
                return IntPtr.Zero;
            }

            Marshal.Copy(pixels, 0, bitsPtr, pixels.Length);
            IntPtr hbmMask = CreateBitmap(size, size, 1, 1, IntPtr.Zero);
            try
            {
                var iconInfo = new ICONINFO
                {
                    fIcon = true,
                    hbmMask = hbmMask,
                    hbmColor = hbmColor
                };
                return CreateIconIndirect(ref iconInfo);
            }
            finally
            {
                if (hbmColor != IntPtr.Zero) DeleteObject(hbmColor);
                if (hbmMask != IntPtr.Zero) DeleteObject(hbmMask);
            }
        }

        public void Dispose()
        {
            if (_disposed) return;
            _disposed = true;

            if (_iconAdded && _messageWindow.Handle != IntPtr.Zero)
            {
                var nid = new NOTIFYICONDATAW
                {
                    cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATAW>(),
                    hWnd = _messageWindow.Handle,
                    uID = 1
                };
                Shell_NotifyIconW(NIM_DELETE, ref nid);
                _iconAdded = false;
            }

            _messageWindow.RemoveHook(WndProc);
            _messageWindow.Dispose();

            if (_iconHandle != IntPtr.Zero)
            {
                DestroyIcon(_iconHandle);
                _iconHandle = IntPtr.Zero;
            }
        }

        #region Win32 Interop
        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct NOTIFYICONDATAW
        {
            public uint cbSize;
            public IntPtr hWnd;
            public uint uID;
            public uint uFlags;
            public uint uCallbackMessage;
            public IntPtr hIcon;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
            public string szTip;
            public uint dwState;
            public uint dwStateMask;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)]
            public string szInfo;
            public uint uTimeoutOrVersion;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)]
            public string szInfoTitle;
            public uint dwInfoFlags;
            public Guid guidItem;
            public IntPtr hBalloonIcon;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct POINT
        {
            public int X;
            public int Y;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct BITMAPINFOHEADER
        {
            public uint biSize;
            public int biWidth;
            public int biHeight;
            public ushort biPlanes;
            public ushort biBitCount;
            public uint biCompression;
            public uint biSizeImage;
            public int biXPelsPerMeter;
            public int biYPelsPerMeter;
            public uint biClrUsed;
            public uint biClrImportant;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct ICONINFO
        {
            [MarshalAs(UnmanagedType.Bool)]
            public bool fIcon;
            public int xHotspot;
            public int yHotspot;
            public IntPtr hbmMask;
            public IntPtr hbmColor;
        }

        [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool Shell_NotifyIconW(uint dwMessage, ref NOTIFYICONDATAW lpData);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern uint RegisterWindowMessage(string lpString);

        [DllImport("user32.dll")]
        private static extern IntPtr CreatePopupMenu();

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool AppendMenuW(IntPtr hMenu, uint uFlags, UIntPtr uIDNewItem, string? lpNewItem);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool DestroyMenu(IntPtr hMenu);

        [DllImport("user32.dll")]
        private static extern uint TrackPopupMenuEx(IntPtr hmenu, uint fuFlags, int x, int y, IntPtr hwnd, IntPtr lptpm);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetCursorPos(out POINT lpPoint);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetForegroundWindow(IntPtr hWnd);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool PostMessage(IntPtr hWnd, int Msg, IntPtr wParam, IntPtr lParam);

        [DllImport("gdi32.dll")]
        private static extern IntPtr CreateDIBSection(IntPtr hdc, ref BITMAPINFOHEADER pbmi, uint usage, out IntPtr ppvBits, IntPtr hSection, uint offset);

        [DllImport("gdi32.dll")]
        private static extern IntPtr CreateBitmap(int nWidth, int nHeight, uint nPlanes, uint nBitCount, IntPtr lpBits);

        [DllImport("gdi32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool DeleteObject(IntPtr hObject);

        [DllImport("user32.dll", SetLastError = true)]
        private static extern IntPtr CreateIconIndirect(ref ICONINFO piconinfo);

        [DllImport("user32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool DestroyIcon(IntPtr hIcon);
        #endregion
    }
}
