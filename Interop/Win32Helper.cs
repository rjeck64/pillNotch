using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Interop;

namespace PillNotch.Interop
{
    public readonly struct ScreenBounds
    {
        public int Left { get; init; }
        public int Top { get; init; }
        public int Width { get; init; }
        public int Height { get; init; }
        public int Right => Left + Width;
        public int Bottom => Top + Height;
    }

    public readonly struct WindowObstructionState
    {
        public bool IsFullscreen { get; init; }
        public bool IsExclusiveFullscreen { get; init; }
        public bool IsMaximizedOrCoveringTopCenter { get; init; }
        public bool IsCursorInTopHeaderBand { get; init; }
        public string ActiveProcessName { get; init; }
        public string ActiveWindowTitle { get; init; }
    }

    public static class Win32Helper
    {
        private const int GWL_STYLE = -16;
        private const int GWL_EXSTYLE = -20;
        private const int WS_EX_TRANSPARENT = 0x00000020;
        private const int WS_EX_TOOLWINDOW = 0x00000080;
        private const int WS_EX_LAYERED = 0x00080000;
        private const int WS_EX_APPWINDOW = 0x00040000;
        private const long WS_CAPTION = 0x00C00000;

        private const int DWMWA_EXTENDED_FRAME_BOUNDS = 9;
        private const int DWMWA_CLOAKED = 14;
        private const int DWMWA_USE_IMMUTABLE_DARK_MODE = 20;

        private const uint MONITOR_DEFAULTTOPRIMARY = 1;
        private const uint MONITOR_DEFAULTTONEAREST = 2;
        private const int SM_CXSCREEN = 0;
        private const int SM_CYSCREEN = 1;
        private const uint SWP_NOSIZE = 0x0001;
        private const uint SWP_NOMOVE = 0x0002;
        private const uint SWP_NOZORDER = 0x0004;
        private const uint SWP_NOACTIVATE = 0x0010;
        private const uint SWP_FRAMECHANGED = 0x0020;

        public const int WM_HOTKEY = 0x0312;
        public const uint MOD_ALT = 0x0001;
        public const uint MOD_CONTROL = 0x0002;
        public const uint MOD_SHIFT = 0x0004;
        public const uint MOD_NOREPEAT = 0x4000;

        private enum QUERY_USER_NOTIFICATION_STATE
        {
            QUNS_NOT_PRESENT = 1,
            QUNS_BUSY = 2,
            QUNS_RUNNING_D3D_FULL_SCREEN = 3,
            QUNS_PRESENTATION_MODE = 4,
            QUNS_ACCEPTS_NOTIFICATIONS = 5,
            QUNS_QUIET_TIME = 6,
            QUNS_APP = 7
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct RECT
        {
            public int Left;
            public int Top;
            public int Right;
            public int Bottom;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Auto)]
        private struct MONITORINFO
        {
            public int cbSize;
            public RECT rcMonitor;
            public RECT rcWork;
            public uint dwFlags;
        }

        [DllImport("dwmapi.dll", PreserveSig = true)]
        private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);

        [DllImport("dwmapi.dll", PreserveSig = true)]
        private static extern int DwmGetWindowAttribute(IntPtr hwnd, int dwAttribute, out int pvAttribute, int cbAttribute);

        [DllImport("dwmapi.dll", PreserveSig = true)]
        private static extern int DwmGetWindowAttribute(IntPtr hwnd, int dwAttribute, out RECT pvAttribute, int cbAttribute);

        /// <summary>
        /// Enables native Windows 11 dark titlebar on standard windows such as SettingsWindow.
        /// </summary>
        public static void EnableDarkTitleBar(Window window)
        {
            var hwnd = new WindowInteropHelper(window).Handle;
            if (hwnd == IntPtr.Zero) return;

            int useImmersiveDarkMode = 1;
            _ = DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMUTABLE_DARK_MODE, ref useImmersiveDarkMode, sizeof(int));
        }

        [DllImport("user32.dll", EntryPoint = "GetWindowLong")]
        private static extern IntPtr GetWindowLong32(IntPtr hWnd, int nIndex);

        [DllImport("user32.dll", EntryPoint = "GetWindowLongPtr")]
        private static extern IntPtr GetWindowLongPtr64(IntPtr hWnd, int nIndex);

        [DllImport("user32.dll", EntryPoint = "SetWindowLong")]
        private static extern IntPtr SetWindowLong32(IntPtr hWnd, int nIndex, IntPtr dwNewLong);

        [DllImport("user32.dll", EntryPoint = "SetWindowLongPtr")]
        private static extern IntPtr SetWindowLongPtr64(IntPtr hWnd, int nIndex, IntPtr dwNewLong);

        private static IntPtr GetWindowLongPtr(IntPtr hWnd, int nIndex) =>
            IntPtr.Size == 8 ? GetWindowLongPtr64(hWnd, nIndex) : GetWindowLong32(hWnd, nIndex);

        private static IntPtr SetWindowLongPtr(IntPtr hWnd, int nIndex, IntPtr dwNewLong) =>
            IntPtr.Size == 8 ? SetWindowLongPtr64(hWnd, nIndex, dwNewLong) : SetWindowLong32(hWnd, nIndex, dwNewLong);

        /// <summary>
        /// Marks the WPF window as a tool window so it does not appear in Alt+Tab or Task View.
        /// Call inside Window.SourceInitialized.
        /// </summary>
        public static void HideFromAltTab(Window window)
        {
            var hwnd = new WindowInteropHelper(window).Handle;
            if (hwnd == IntPtr.Zero) return;

            long exStyle = GetWindowLongPtr(hwnd, GWL_EXSTYLE).ToInt64();
            exStyle |= WS_EX_TOOLWINDOW;
            exStyle &= ~WS_EX_APPWINDOW;
            SetWindowLongPtr(hwnd, GWL_EXSTYLE, new IntPtr(exStyle));
        }

        /// <summary>
        /// Positions the window horizontally centered at the top of the primary monitor,
        /// accounting for Windows DPI scaling.
        /// </summary>
        public static void PositionTopCenterOnPrimaryScreen(Window window, double topOffsetDip = 0)
        {
            double screenLeftDip = 0;
            double screenTopDip = 0;
            double screenWidthDip = SystemParameters.PrimaryScreenWidth;

            var source = PresentationSource.FromVisual(window);
            if (TryGetPrimaryMonitorBounds(out var primary) && source?.CompositionTarget != null)
            {
                var transformFromDevice = source.CompositionTarget.TransformFromDevice;
                var topLeftDip = transformFromDevice.Transform(new Point(primary.Left, primary.Top));
                var sizeDip = transformFromDevice.Transform(new Vector(primary.Width, primary.Height));

                screenLeftDip = topLeftDip.X;
                screenTopDip = topLeftDip.Y;
                screenWidthDip = sizeDip.X;
            }

            window.Left = screenLeftDip + (screenWidthDip - window.Width) / 2.0;
            window.Top = screenTopDip + topOffsetDip;
        }

        [DllImport("user32.dll")]
        private static extern IntPtr MonitorFromPoint(POINT pt, uint dwFlags);

        [DllImport("user32.dll")]
        private static extern int GetSystemMetrics(int nIndex);

        [DllImport("kernel32.dll")]
        private static extern IntPtr GetCurrentProcess();

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetProcessWorkingSetSizeEx(IntPtr hProcess, IntPtr dwMinimumWorkingSetSize, IntPtr dwMaximumWorkingSetSize, uint flags);

        public static bool TryGetPrimaryMonitorBounds(out ScreenBounds bounds)
        {
            IntPtr hMon = MonitorFromPoint(new POINT { X = 0, Y = 0 }, MONITOR_DEFAULTTOPRIMARY);
            var mi = new MONITORINFO { cbSize = Marshal.SizeOf<MONITORINFO>() };
            if (hMon != IntPtr.Zero && GetMonitorInfo(hMon, ref mi))
            {
                int w = mi.rcMonitor.Right - mi.rcMonitor.Left;
                int h = mi.rcMonitor.Bottom - mi.rcMonitor.Top;
                if (w > 0 && h > 0)
                {
                    bounds = new ScreenBounds
                    {
                        Left = mi.rcMonitor.Left,
                        Top = mi.rcMonitor.Top,
                        Width = w,
                        Height = h
                    };
                    return true;
                }
            }

            int cx = GetSystemMetrics(SM_CXSCREEN);
            int cy = GetSystemMetrics(SM_CYSCREEN);
            if (cx > 0 && cy > 0)
            {
                bounds = new ScreenBounds { Left = 0, Top = 0, Width = cx, Height = cy };
                return true;
            }

            bounds = default;
            return false;
        }

        public static IntPtr GetForegroundWindowHandle() => GetForegroundWindow();

        public static bool TryGetWindowBounds(IntPtr hwnd, out ScreenBounds bounds)
        {
            if (hwnd != IntPtr.Zero && GetWindowRect(hwnd, out var r))
            {
                bounds = new ScreenBounds
                {
                    Left = r.Left,
                    Top = r.Top,
                    Width = r.Right - r.Left,
                    Height = r.Bottom - r.Top
                };
                return true;
            }
            bounds = default;
            return false;
        }

        public static bool TryGetCursorPosition(out int x, out int y)
        {
            if (GetCursorPos(out var pt))
            {
                x = pt.X;
                y = pt.Y;
                return true;
            }
            x = 0;
            y = 0;
            return false;
        }

        /// <summary>
        /// Softly hints Windows to trim unused cold pages from active working set when idle/hidden.
        /// </summary>
        public static void TrimProcessWorkingSet()
        {
            try
            {
                SetProcessWorkingSetSizeEx(GetCurrentProcess(), new IntPtr(-1), new IntPtr(-1), 0);
            }
            catch { }
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct POINT
        {
            public int X;
            public int Y;
        }

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetCursorPos(out POINT lpPoint);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);

        [DllImport("user32.dll")]
        private static extern IntPtr GetForegroundWindow();

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool IsWindowVisible(IntPtr hWnd);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool IsIconic(IntPtr hWnd);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool IsZoomed(IntPtr hWnd);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetClassName(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetClientRect(IntPtr hWnd, out RECT lpRect);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool ClientToScreen(IntPtr hWnd, ref POINT lpPoint);

        [DllImport("user32.dll")]
        private static extern IntPtr MonitorFromWindow(IntPtr hwnd, uint dwFlags);

        [DllImport("user32.dll", CharSet = CharSet.Auto)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetMonitorInfo(IntPtr hMonitor, ref MONITORINFO lpmi);

        [DllImport("shell32.dll")]
        private static extern int SHQueryUserNotificationState(out QUERY_USER_NOTIFICATION_STATE pquns);

        private delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool EnumWindows(EnumWindowsProc lpEnumFunc, IntPtr lParam);

        [DllImport("user32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        public static extern bool RegisterHotKey(IntPtr hWnd, int id, uint fsModifiers, uint vk);

        [DllImport("user32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        public static extern bool UnregisterHotKey(IntPtr hWnd, int id);

        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetWindowText(IntPtr hWnd, StringBuilder lpString, int nMaxCount);

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern IntPtr OpenProcess(uint dwDesiredAccess, [MarshalAs(UnmanagedType.Bool)] bool bInheritHandle, uint dwProcessId);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool QueryFullProcessImageName(IntPtr hProcess, uint dwFlags, StringBuilder lpExeName, ref uint lpdwSize);

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool CloseHandle(IntPtr hObject);

        private const uint PROCESS_QUERY_LIMITED_INFORMATION = 0x1000;

        public static string GetProcessNameForWindow(IntPtr hWnd)
        {
            if (hWnd == IntPtr.Zero) return string.Empty;
            try
            {
                _ = GetWindowThreadProcessId(hWnd, out uint pid);
                if (pid == 0) return string.Empty;

                IntPtr hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid);
                if (hProc == IntPtr.Zero) return string.Empty;

                try
                {
                    var sb = new StringBuilder(512);
                    uint size = (uint)sb.Capacity;
                    if (QueryFullProcessImageName(hProc, 0, sb, ref size))
                    {
                        return Path.GetFileNameWithoutExtension(sb.ToString()).ToLowerInvariant();
                    }
                }
                finally
                {
                    CloseHandle(hProc);
                }
            }
            catch { }
            return string.Empty;
        }

        public static string GetWindowTitleText(IntPtr hWnd)
        {
            if (hWnd == IntPtr.Zero) return string.Empty;
            try
            {
                var sb = new StringBuilder(256);
                int len = GetWindowText(hWnd, sb, sb.Capacity);
                return len > 0 ? sb.ToString().Trim() : string.Empty;
            }
            catch
            {
                return string.Empty;
            }
        }

        public static string GetForegroundUserAppProcessName(Window? referenceWindow)
        {
            IntPtr selfHwnd = referenceWindow != null ? new WindowInteropHelper(referenceWindow).Handle : IntPtr.Zero;
            IntPtr fg = GetForegroundWindow();
            if (fg == IntPtr.Zero || fg == selfHwnd || !IsWindowVisible(fg) || IsCloakedWindow(fg) || IsIgnoredShellClass(fg))
            {
                return string.Empty;
            }

            string proc = GetProcessNameForWindow(fg);
            return string.Equals(proc, "pillnotch", StringComparison.OrdinalIgnoreCase) ? string.Empty : proc;
        }

        public static List<(string ProcessName, string SampleTitle)> GetRunningTopLevelWindowApps(Window? referenceWindow = null)
        {
            IntPtr selfHwnd = referenceWindow != null ? new WindowInteropHelper(referenceWindow).Handle : IntPtr.Zero;
            var results = new List<(string ProcessName, string SampleTitle)>();
            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

            EnumWindows((hWnd, _) =>
            {
                if (hWnd == IntPtr.Zero || hWnd == selfHwnd || !IsWindowVisible(hWnd)) return true;
                long exStyle = GetWindowLongPtr(hWnd, GWL_EXSTYLE).ToInt64();
                if ((exStyle & WS_EX_TOOLWINDOW) != 0) return true;
                if (IsCloakedWindow(hWnd) || IsIgnoredShellClass(hWnd)) return true;

                string title = GetWindowTitleText(hWnd);
                if (string.IsNullOrWhiteSpace(title)) return true;

                string proc = GetProcessNameForWindow(hWnd);
                if (string.IsNullOrEmpty(proc) ||
                    string.Equals(proc, "pillnotch", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(proc, "applicationframehost", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(proc, "textinputhost", StringComparison.OrdinalIgnoreCase))
                {
                    return true;
                }

                if (seen.Add(proc))
                {
                    results.Add((proc, title));
                }
                return true;
            }, IntPtr.Zero);

            results.Sort((a, b) => string.Compare(a.ProcessName, b.ProcessName, StringComparison.OrdinalIgnoreCase));
            return results;
        }

        /// <summary>
        /// Enables or disables Win32 WS_EX_TRANSPARENT so a hidden notch does not intercept
        /// clicks over underlying window titlebars or browser tabs.
        /// </summary>
        public static void SetWindowClickThrough(Window window, bool clickThrough)
        {
            var hwnd = new WindowInteropHelper(window).Handle;
            if (hwnd == IntPtr.Zero) return;

            long exStyle = GetWindowLongPtr(hwnd, GWL_EXSTYLE).ToInt64();
            bool currentlyTransparent = (exStyle & WS_EX_TRANSPARENT) != 0;
            if (currentlyTransparent == clickThrough) return;

            if (clickThrough)
            {
                exStyle |= WS_EX_TRANSPARENT;
            }
            else
            {
                exStyle &= ~WS_EX_TRANSPARENT;
            }

            SetWindowLongPtr(hwnd, GWL_EXSTYLE, new IntPtr(exStyle));
            SetWindowPos(hwnd, IntPtr.Zero, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }

        /// <summary>
        /// Checks whether the physical mouse cursor lies inside the top-center trigger strip
        /// of the primary monitor so an auto-hidden notch can wake smoothly on edge hover.
        /// </summary>
        public static bool IsCursorInTopCenterTriggerZone(Window referenceWindow, double halfWidthDip = 95, double triggerHeightDip = 5)
        {
            if (!TryGetPrimaryMonitorBounds(out var primary) || !GetCursorPos(out var pt)) return false;

            double scaleX = 1.0;
            double scaleY = 1.0;
            var source = PresentationSource.FromVisual(referenceWindow);
            if (source?.CompositionTarget != null)
            {
                scaleX = Math.Max(1.0, source.CompositionTarget.TransformToDevice.M11);
                scaleY = Math.Max(1.0, source.CompositionTarget.TransformToDevice.M22);
            }

            double halfW = Math.Max(48.0, halfWidthDip * scaleX);
            double triggerH = Math.Max(4.0, triggerHeightDip * scaleY);
            double centerX = primary.Left + (primary.Width / 2.0);
            double topY = primary.Top;

            return pt.Y >= topY - 1 &&
                   pt.Y <= topY + triggerH &&
                   Math.Abs(pt.X - centerX) <= halfW;
        }

        /// <summary>
        /// Detects whether a fullscreen app or a maximized/top-overlapping window on the primary
        /// monitor occupies the screen area beneath PillNotch.
        /// </summary>
        public static WindowObstructionState GetPrimaryWindowObstructionState(
            Window referenceWindow,
            double notchBandHalfWidthDip = 90,
            double topHeaderBandDip = 44)
        {
            var selfHwnd = new WindowInteropHelper(referenceWindow).Handle;

            bool shExclusiveFullscreen = false;
            bool shBusy = false;
            try
            {
                if (SHQueryUserNotificationState(out var quns) == 0)
                {
                    shExclusiveFullscreen = quns == QUERY_USER_NOTIFICATION_STATE.QUNS_RUNNING_D3D_FULL_SCREEN ||
                                            quns == QUERY_USER_NOTIFICATION_STATE.QUNS_PRESENTATION_MODE;
                    shBusy = quns == QUERY_USER_NOTIFICATION_STATE.QUNS_BUSY;
                }
            }
            catch { }

            IntPtr fg = GetForegroundWindow();
            if (shExclusiveFullscreen)
            {
                return new WindowObstructionState
                {
                    IsFullscreen = true,
                    IsExclusiveFullscreen = true,
                    IsMaximizedOrCoveringTopCenter = true,
                    ActiveProcessName = fg != selfHwnd ? GetProcessNameForWindow(fg) : string.Empty,
                    ActiveWindowTitle = fg != selfHwnd ? GetWindowTitleText(fg) : string.Empty
                };
            }

            if (!TryGetPrimaryMonitorBounds(out var primary)) return default;

            double scaleX = 1.0;
            double scaleY = 1.0;
            var source = PresentationSource.FromVisual(referenceWindow);
            if (source?.CompositionTarget != null)
            {
                scaleX = Math.Max(1.0, source.CompositionTarget.TransformToDevice.M11);
                scaleY = Math.Max(1.0, source.CompositionTarget.TransformToDevice.M22);
            }

            bool cursorInTopHeaderBand = false;
            if (GetCursorPos(out var cursorPt))
            {
                double headerBottomPx = primary.Top + Math.Max(20.0, topHeaderBandDip * scaleY);
                cursorInTopHeaderBand =
                    cursorPt.X >= primary.Left &&
                    cursorPt.X <= primary.Right &&
                    cursorPt.Y >= primary.Top - 2 &&
                    cursorPt.Y <= headerBottomPx;
            }

            double centerX = primary.Left + (primary.Width / 2.0);
            double bandHalfPx = notchBandHalfWidthDip * scaleX;

            if (IsPrimaryMonitorFullscreenCandidate(fg, selfHwnd, primary, shBusy, out bool fgFullscreen) && fgFullscreen)
            {
                return new WindowObstructionState
                {
                    IsFullscreen = true,
                    IsExclusiveFullscreen = shBusy,
                    IsMaximizedOrCoveringTopCenter = true,
                    IsCursorInTopHeaderBand = cursorInTopHeaderBand,
                    ActiveProcessName = GetProcessNameForWindow(fg),
                    ActiveWindowTitle = GetWindowTitleText(fg)
                };
            }

            bool overlapsTopCenter = false;
            IntPtr coveringHwnd = IntPtr.Zero;
            EnumWindows((hWnd, _) =>
            {
                if (IsVisibleAppCoveringTopCenter(hWnd, selfHwnd, primary, centerX, bandHalfPx, scaleY))
                {
                    overlapsTopCenter = true;
                    coveringHwnd = hWnd;
                    return false; // Stop enumerating once an overlapping app is found
                }
                return true;
            }, IntPtr.Zero);

            return new WindowObstructionState
            {
                IsFullscreen = false,
                IsExclusiveFullscreen = false,
                IsMaximizedOrCoveringTopCenter = overlapsTopCenter,
                IsCursorInTopHeaderBand = cursorInTopHeaderBand,
                ActiveProcessName = coveringHwnd != IntPtr.Zero ? GetProcessNameForWindow(coveringHwnd) : string.Empty,
                ActiveWindowTitle = coveringHwnd != IntPtr.Zero ? GetWindowTitleText(coveringHwnd) : string.Empty
            };
        }

        private static bool IsIgnoredShellClass(IntPtr hWnd)
        {
            var classBuilder = new StringBuilder(128);
            GetClassName(hWnd, classBuilder, classBuilder.Capacity);
            string cls = classBuilder.ToString();
            return string.Equals(cls, "Progman", StringComparison.OrdinalIgnoreCase) ||
                   string.Equals(cls, "WorkerW", StringComparison.OrdinalIgnoreCase) ||
                   string.Equals(cls, "Shell_TrayWnd", StringComparison.OrdinalIgnoreCase) ||
                   string.Equals(cls, "Shell_SecondaryTrayWnd", StringComparison.OrdinalIgnoreCase) ||
                   string.Equals(cls, "NotifyIconOverflowWindow", StringComparison.OrdinalIgnoreCase) ||
                   string.Equals(cls, "XamlExplorerHostIslandWindow", StringComparison.OrdinalIgnoreCase) ||
                   string.Equals(cls, "Windows.UI.Core.CoreWindow", StringComparison.OrdinalIgnoreCase) ||
                   string.Equals(cls, "tooltips_class32", StringComparison.OrdinalIgnoreCase);
        }

        private static bool IsCloakedWindow(IntPtr hWnd)
        {
            try
            {
                return DwmGetWindowAttribute(hWnd, DWMWA_CLOAKED, out int cloaked, sizeof(int)) == 0 && cloaked != 0;
            }
            catch
            {
                return false;
            }
        }

        private static bool IsPrimaryMonitorFullscreenCandidate(
            IntPtr hWnd,
            IntPtr selfHwnd,
            ScreenBounds primary,
            bool shBusy,
            out bool isFullscreen)
        {
            isFullscreen = false;
            if (hWnd == IntPtr.Zero || hWnd == selfHwnd || !IsWindowVisible(hWnd) || IsIconic(hWnd))
            {
                return false;
            }

            if (IsCloakedWindow(hWnd) || IsIgnoredShellClass(hWnd))
            {
                return false;
            }

            IntPtr hMon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
            var mi = new MONITORINFO { cbSize = Marshal.SizeOf<MONITORINFO>() };
            if (!GetMonitorInfo(hMon, ref mi))
            {
                return false;
            }

            if (Math.Abs(mi.rcMonitor.Left - primary.Left) > 4 ||
                Math.Abs(mi.rcMonitor.Top - primary.Top) > 4)
            {
                return false;
            }

            if (DwmGetWindowAttribute(hWnd, DWMWA_EXTENDED_FRAME_BOUNDS, out RECT frame, Marshal.SizeOf<RECT>()) != 0)
            {
                if (!GetWindowRect(hWnd, out frame)) return false;
            }

            bool coversFullMonitor =
                frame.Left <= mi.rcMonitor.Left + 2 &&
                frame.Top <= mi.rcMonitor.Top + 2 &&
                frame.Right >= mi.rcMonitor.Right - 2 &&
                frame.Bottom >= mi.rcMonitor.Bottom - 2;

            if (!coversFullMonitor)
            {
                return true;
            }

            bool clientCoversFullMonitor = false;
            if (GetClientRect(hWnd, out var clientRect))
            {
                var ptZero = new POINT { X = 0, Y = 0 };
                if (ClientToScreen(hWnd, ref ptZero))
                {
                    int clientRight = ptZero.X + (clientRect.Right - clientRect.Left);
                    int clientBottom = ptZero.Y + (clientRect.Bottom - clientRect.Top);
                    clientCoversFullMonitor =
                        ptZero.X <= mi.rcMonitor.Left + 2 &&
                        ptZero.Y <= mi.rcMonitor.Top + 2 &&
                        clientRight >= mi.rcMonitor.Right - 2 &&
                        clientBottom >= mi.rcMonitor.Bottom - 2;
                }
            }

            long style = GetWindowLongPtr(hWnd, GWL_STYLE).ToInt64();
            bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
            bool hasTaskbarSpace = mi.rcWork.Bottom < mi.rcMonitor.Bottom - 2 ||
                                   mi.rcWork.Top > mi.rcMonitor.Top + 2 ||
                                   mi.rcWork.Left > mi.rcMonitor.Left + 2 ||
                                   mi.rcWork.Right < mi.rcMonitor.Right - 2;
            bool coversTaskbar = hasTaskbarSpace && coversFullMonitor;

            bool isZoomed = IsZoomed(hWnd);
            isFullscreen = shBusy || coversTaskbar || (!isZoomed && (!hasCaption || clientCoversFullMonitor));
            return true;
        }

        private static bool IsVisibleAppCoveringTopCenter(
            IntPtr hWnd,
            IntPtr selfHwnd,
            ScreenBounds primary,
            double centerX,
            double bandHalfPx,
            double scaleY)
        {
            if (hWnd == IntPtr.Zero || hWnd == selfHwnd || !IsWindowVisible(hWnd) || IsIconic(hWnd))
            {
                return false;
            }

            long exStyle = GetWindowLongPtr(hWnd, GWL_EXSTYLE).ToInt64();
            if ((exStyle & WS_EX_TOOLWINDOW) != 0 || (exStyle & WS_EX_TRANSPARENT) != 0)
            {
                return false;
            }

            if (IsCloakedWindow(hWnd) || IsIgnoredShellClass(hWnd))
            {
                return false;
            }

            IntPtr hMon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
            var mi = new MONITORINFO { cbSize = Marshal.SizeOf<MONITORINFO>() };
            if (!GetMonitorInfo(hMon, ref mi))
            {
                return false;
            }

            if (Math.Abs(mi.rcMonitor.Left - primary.Left) > 4 ||
                Math.Abs(mi.rcMonitor.Top - primary.Top) > 4)
            {
                return false;
            }

            if (DwmGetWindowAttribute(hWnd, DWMWA_EXTENDED_FRAME_BOUNDS, out RECT frame, Marshal.SizeOf<RECT>()) != 0)
            {
                if (!GetWindowRect(hWnd, out frame)) return false;
            }

            if (frame.Right - frame.Left < 40 || frame.Bottom - frame.Top < 30)
            {
                return false;
            }

            if (IsZoomed(hWnd))
            {
                return true;
            }

            double topStripPx = mi.rcMonitor.Top + (38.0 * scaleY);
            return frame.Top <= topStripPx &&
                   frame.Bottom > mi.rcMonitor.Top + 4 &&
                   frame.Left < centerX + bandHalfPx &&
                   frame.Right > centerX - bandHalfPx;
        }

        /// <summary>
        /// Checks whether the physical mouse cursor lies inside a visual element's screen bounds,
        /// remaining reliable even during external OLE drag-and-drop operations.
        /// </summary>
        public static bool IsCursorOverElement(FrameworkElement? element)
        {
            if (element == null || !element.IsVisible || element.ActualWidth <= 0 || element.ActualHeight <= 0)
            {
                return false;
            }

            if (PresentationSource.FromVisual(element) == null || !GetCursorPos(out var pt))
            {
                return false;
            }

            try
            {
                var topLeft = element.PointToScreen(new Point(0, 0));
                var bottomRight = element.PointToScreen(new Point(element.ActualWidth, element.ActualHeight));
                double minX = Math.Min(topLeft.X, bottomRight.X);
                double maxX = Math.Max(topLeft.X, bottomRight.X);
                double minY = Math.Min(topLeft.Y, bottomRight.Y);
                double maxY = Math.Max(topLeft.Y, bottomRight.Y);
                return pt.X >= minX && pt.X <= maxX && pt.Y >= minY && pt.Y <= maxY;
            }
            catch
            {
                return false;
            }
        }
    }
}
