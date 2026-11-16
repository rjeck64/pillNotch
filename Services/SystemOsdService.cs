using System;
using System.Diagnostics;
using System.Management;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Threading;
using Microsoft.Win32;
using PillNotch.Interop;

namespace PillNotch.Services
{
    public enum SystemOsdKind
    {
        Volume,
        Brightness,
        KeyLock,
        Power
    }

    public sealed class SystemOsdEvent
    {
        public SystemOsdKind Kind { get; init; }
        public string Label { get; init; } = string.Empty;
        public string ValueText { get; init; } = string.Empty;
        public int Percent { get; init; }
        public bool IsMuted { get; init; }
        public bool IsActive { get; init; }
        public bool IsInteractiveSlider { get; init; }
    }

    /// <summary>
    /// Integrates with Windows Core Audio, monitor brightness (WMI + DDC/CI),
    /// keyboard lock keys, power line status, and safely takes over the native Windows OSD.
    /// </summary>
    public sealed class SystemOsdService : IDisposable
    {
        private static readonly Guid PillNotchAudioContextGuid = new("D3E5E9F8-7D8B-45F6-87D5-0C3251F19A4B");

        private readonly Dispatcher _uiDispatcher;
        private readonly SynchronizationContext? _uiSyncContext;
        private readonly object _audioLock = new();
        private readonly object _brightnessLock = new();

        private IMMDeviceEnumerator? _deviceEnumerator;
        private IMMDevice? _activeDevice;
        private IAudioEndpointVolume? _endpointVolume;
        private AudioVolumeCallback? _volumeCallback;
        private AudioDeviceNotificationClient? _deviceNotificationClient;

        private ManagementEventWatcher? _brightnessWatcher;
        private IntPtr _keyboardHook = IntPtr.Zero;
        private IntPtr _winEventHook = IntPtr.Zero;
        private LowLevelKeyboardProc? _keyboardHookProc;
        private WinEventProc? _winEventProc;

        private DispatcherTimer? _osdRefreshDebounce;
        private int _lastBrightnessPercent = -1;
        private int _pendingBrightnessTarget = -1;
        private int _brightnessWriteRunning;
        private byte _lastAcLineStatus = 255;

        [StructLayout(LayoutKind.Sequential)]
        private struct SYSTEM_POWER_STATUS
        {
            public byte ACLineStatus;
            public byte BatteryFlag;
            public byte BatteryLifePercent;
            public byte SystemStatusFlag;
            public uint BatteryLifeTime;
            public uint BatteryFullLifeTime;
        }

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetSystemPowerStatus(out SYSTEM_POWER_STATUS lpSystemPowerStatus);

        private bool _enableSystemOsd = true;
        private bool _takeOverVolumeKeys = true;
        private bool _suppressWindowsNativeOsd = true;
        private bool _showKeyLockOsd = true;
        private bool _showPowerOsd = true;
        private bool _isDisposed;
        private long _lastSelfVolumeSetTicks;

        public event Action<SystemOsdEvent>? OsdTriggered;

        public bool IsVolumeAvailable { get; private set; }
        public bool IsWmiBrightnessAvailable { get; private set; }
        public bool IsDdcBrightnessAvailable { get; private set; }

        public SystemOsdService(Dispatcher uiDispatcher)
        {
            _uiDispatcher = uiDispatcher;
            _uiSyncContext = SynchronizationContext.Current;
        }

        public void Configure(
            bool enableSystemOsd,
            bool takeOverVolumeKeys,
            bool suppressWindowsNativeOsd,
            bool showKeyLockOsd,
            bool showPowerOsd)
        {
            _enableSystemOsd = enableSystemOsd;
            _takeOverVolumeKeys = takeOverVolumeKeys;
            _suppressWindowsNativeOsd = suppressWindowsNativeOsd;
            _showKeyLockOsd = showKeyLockOsd;
            _showPowerOsd = showPowerOsd;

            if (_isDisposed) return;

            if (enableSystemOsd)
            {
                EnsureHooksInstalled();
            }
            else
            {
                UninstallHooks();
            }
        }

        public void Initialize()
        {
            if (_isDisposed) return;

            InitializeCoreAudio();
            InitializeBrightness();
            InitializePowerTracking();

            if (_enableSystemOsd)
            {
                EnsureHooksInstalled();
            }
        }

        public string GetCapabilitiesSummary()
        {
            string audio = IsVolumeAvailable ? "Volume: Aktif (Core Audio)" : "Volume: Tidak tersedia";
            string bright = IsWmiBrightnessAvailable
                ? "Brightness: WMI Laptop"
                : (IsDdcBrightnessAvailable ? "Brightness: DDC/CI Monitor" : "Brightness: Tidak didukung layar ini");
            return $"{audio}  •  {bright}";
        }

        public void TriggerTestVolumeOsd()
        {
            var (percent, muted) = GetCurrentVolume();
            EmitOsd(new SystemOsdEvent
            {
                Kind = SystemOsdKind.Volume,
                Label = muted ? "Volume (Mute)" : "Volume",
                ValueText = muted ? "Muted" : $"{percent}%",
                Percent = percent,
                IsMuted = muted,
                IsActive = !muted && percent > 0,
                IsInteractiveSlider = true
            });
        }

        public void TriggerTestBrightnessOsd()
        {
            int percent = ReadCurrentBrightnessPercent();
            if (percent < 0) percent = 75;
            EmitOsd(new SystemOsdEvent
            {
                Kind = SystemOsdKind.Brightness,
                Label = "Brightness",
                ValueText = $"{percent}%",
                Percent = percent,
                IsActive = percent > 0,
                IsInteractiveSlider = true
            });
        }

        public (int percent, bool isMuted) GetCurrentVolume()
        {
            lock (_audioLock)
            {
                if (_endpointVolume == null)
                {
                    return (50, false);
                }

                try
                {
                    _endpointVolume.GetMasterVolumeLevelScalar(out float scalar);
                    _endpointVolume.GetMute(out bool muted);
                    return (Math.Clamp((int)Math.Round(scalar * 100f), 0, 100), muted);
                }
                catch
                {
                    return (50, false);
                }
            }
        }

        public void SetVolumePercent(int percent)
        {
            int clamped = Math.Clamp(percent, 0, 100);
            float scalar = clamped / 100f;
            bool muted = clamped == 0;

            lock (_audioLock)
            {
                if (_endpointVolume == null) return;
                try
                {
                    _lastSelfVolumeSetTicks = Environment.TickCount64;
                    var ctx = PillNotchAudioContextGuid;
                    if (!muted)
                    {
                        _endpointVolume.GetMute(out bool wasMuted);
                        if (wasMuted)
                        {
                            _endpointVolume.SetMute(false, ref ctx);
                        }
                    }
                    _endpointVolume.SetMasterVolumeLevelScalar(scalar, ref ctx);
                }
                catch { }
            }

            var (actualPct, actualMuted) = GetCurrentVolume();
            EmitOsd(new SystemOsdEvent
            {
                Kind = SystemOsdKind.Volume,
                Label = actualMuted ? "Volume (Mute)" : "Volume",
                ValueText = actualMuted ? "Muted" : $"{actualPct}%",
                Percent = actualPct,
                IsMuted = actualMuted,
                IsActive = !actualMuted && actualPct > 0,
                IsInteractiveSlider = true
            });
        }

        public void AdjustVolumeStep(int deltaPercent)
        {
            var (currentPct, currentMuted) = GetCurrentVolume();
            int basePct = currentMuted && deltaPercent > 0 ? 0 : currentPct;
            int snapped = (int)Math.Round(basePct / 2.0) * 2;
            int nextPct = Math.Clamp(snapped + deltaPercent, 0, 100);

            lock (_audioLock)
            {
                if (_endpointVolume == null) return;
                try
                {
                    _lastSelfVolumeSetTicks = Environment.TickCount64;
                    var ctx = PillNotchAudioContextGuid;
                    if (currentMuted && deltaPercent > 0)
                    {
                        _endpointVolume.SetMute(false, ref ctx);
                    }
                    _endpointVolume.SetMasterVolumeLevelScalar(nextPct / 100f, ref ctx);
                }
                catch { }
            }

            var (actualPct, actualMuted) = GetCurrentVolume();
            EmitOsd(new SystemOsdEvent
            {
                Kind = SystemOsdKind.Volume,
                Label = actualMuted ? "Volume (Mute)" : "Volume",
                ValueText = actualMuted ? "Muted" : $"{actualPct}%",
                Percent = actualPct,
                IsMuted = actualMuted,
                IsActive = !actualMuted && actualPct > 0,
                IsInteractiveSlider = true
            });
        }

        public void ToggleMute()
        {
            bool nextMute;
            int pct;
            lock (_audioLock)
            {
                if (_endpointVolume == null) return;
                try
                {
                    _lastSelfVolumeSetTicks = Environment.TickCount64;
                    var ctx = PillNotchAudioContextGuid;
                    _endpointVolume.GetMute(out bool muted);
                    nextMute = !muted;
                    _endpointVolume.SetMute(nextMute, ref ctx);
                    _endpointVolume.GetMasterVolumeLevelScalar(out float scalar);
                    pct = Math.Clamp((int)Math.Round(scalar * 100f), 0, 100);
                }
                catch
                {
                    return;
                }
            }

            EmitOsd(new SystemOsdEvent
            {
                Kind = SystemOsdKind.Volume,
                Label = nextMute ? "Volume (Mute)" : "Volume",
                ValueText = nextMute ? "Muted" : $"{pct}%",
                Percent = pct,
                IsMuted = nextMute,
                IsActive = !nextMute && pct > 0,
                IsInteractiveSlider = true
            });
        }

        public int ReadCurrentBrightnessPercent()
        {
            int wmi = TryReadWmiBrightness();
            if (wmi >= 0)
            {
                IsWmiBrightnessAvailable = true;
                _lastBrightnessPercent = wmi;
                return wmi;
            }

            int ddc = TryReadDdcBrightness();
            if (ddc >= 0)
            {
                IsDdcBrightnessAvailable = true;
                _lastBrightnessPercent = ddc;
                return ddc;
            }

            return _lastBrightnessPercent;
        }

        public void SetBrightnessPercent(int percent)
        {
            int clamped = Math.Clamp(percent, 0, 100);
            _lastBrightnessPercent = clamped;
            Interlocked.Exchange(ref _pendingBrightnessTarget, clamped);

            EmitOsd(new SystemOsdEvent
            {
                Kind = SystemOsdKind.Brightness,
                Label = "Brightness",
                ValueText = $"{clamped}%",
                Percent = clamped,
                IsActive = clamped > 0,
                IsInteractiveSlider = true
            });

            if (Interlocked.CompareExchange(ref _brightnessWriteRunning, 1, 0) == 0)
            {
                Task.Run(DrainBrightnessWritesAsync);
            }
        }

        public void AdjustBrightnessStep(int deltaPercent)
        {
            int basePct = _lastBrightnessPercent >= 0 ? _lastBrightnessPercent : ReadCurrentBrightnessPercent();
            if (basePct < 0) basePct = 50;
            SetBrightnessPercent(Math.Clamp(basePct + deltaPercent, 0, 100));
        }

        private void DrainBrightnessWritesAsync()
        {
            try
            {
                while (!_isDisposed)
                {
                    int target = Interlocked.Exchange(ref _pendingBrightnessTarget, -1);
                    if (target < 0) break;

                    if (!TryWriteWmiBrightness(target))
                    {
                        TryWriteDdcBrightness(target);
                    }
                }
            }
            catch { }
            finally
            {
                Interlocked.Exchange(ref _brightnessWriteRunning, 0);
                if (!_isDisposed && Volatile.Read(ref _pendingBrightnessTarget) >= 0 &&
                    Interlocked.CompareExchange(ref _brightnessWriteRunning, 1, 0) == 0)
                {
                    Task.Run(DrainBrightnessWritesAsync);
                }
            }
        }

        private void InitializeCoreAudio()
        {
            lock (_audioLock)
            {
                ReleaseAudioEndpoint();
                try
                {
                    _deviceEnumerator ??= (IMMDeviceEnumerator)new MMDeviceEnumeratorComObject();
                    if (_deviceNotificationClient == null)
                    {
                        _deviceNotificationClient = new AudioDeviceNotificationClient(this);
                        _deviceEnumerator.RegisterEndpointNotificationCallback(_deviceNotificationClient);
                    }

                    if (_deviceEnumerator.GetDefaultAudioEndpoint(EDataFlow.eRender, ERole.eMultimedia, out var dev) == 0 && dev != null)
                    {
                        _activeDevice = dev;
                        Guid iidEpv = new("5CDF2C82-841E-4546-9722-0CF74078229A");
                        if (_activeDevice.Activate(ref iidEpv, 23 /* CLSCTX_ALL */, IntPtr.Zero, out var obj) == 0 && obj is IAudioEndpointVolume epv)
                        {
                            _endpointVolume = epv;
                            _volumeCallback = new AudioVolumeCallback(this);
                            _endpointVolume.RegisterControlChangeNotify(_volumeCallback);
                            IsVolumeAvailable = true;
                        }
                    }
                }
                catch
                {
                    IsVolumeAvailable = false;
                }
            }
        }

        private void OnAudioDeviceChanged()
        {
            if (_isDisposed) return;
            _uiDispatcher.BeginInvoke(() =>
            {
                if (_isDisposed) return;
                InitializeCoreAudio();
            });
        }

        private void OnExternalVolumeNotification(Guid eventContext, float scalarLevel, bool muted)
        {
            if (_isDisposed || !_enableSystemOsd) return;
            if (eventContext == PillNotchAudioContextGuid && Environment.TickCount64 - Interlocked.Read(ref _lastSelfVolumeSetTicks) < 400)
            {
                return;
            }

            int pct = Math.Clamp((int)Math.Round(scalarLevel * 100f), 0, 100);
            EmitOsd(new SystemOsdEvent
            {
                Kind = SystemOsdKind.Volume,
                Label = muted ? "Volume (Mute)" : "Volume",
                ValueText = muted ? "Muted" : $"{pct}%",
                Percent = pct,
                IsMuted = muted,
                IsActive = !muted && pct > 0,
                IsInteractiveSlider = true
            });
        }

        private void InitializeBrightness()
        {
            Task.Run(() =>
            {
                if (_isDisposed) return;

                int initial = TryReadWmiBrightness();
                if (initial >= 0)
                {
                    IsWmiBrightnessAvailable = true;
                    _lastBrightnessPercent = initial;
                }
                else
                {
                    int ddc = TryReadDdcBrightness();
                    if (ddc >= 0)
                    {
                        IsDdcBrightnessAvailable = true;
                        _lastBrightnessPercent = ddc;
                    }
                }

                try
                {
                    var scope = new ManagementScope(@"\\.\root\WMI");
                    scope.Connect();
                    var query = new WqlEventQuery("SELECT * FROM WmiMonitorBrightnessEvent");
                    var watcher = new ManagementEventWatcher(scope, query);
                    watcher.EventArrived += (_, args) =>
                    {
                        if (_isDisposed || !_enableSystemOsd) return;
                        try
                        {
                            if (args.NewEvent?["Brightness"] is byte b)
                            {
                                int pct = Math.Clamp((int)b, 0, 100);
                                _lastBrightnessPercent = pct;
                                EmitOsd(new SystemOsdEvent
                                {
                                    Kind = SystemOsdKind.Brightness,
                                    Label = "Brightness",
                                    ValueText = $"{pct}%",
                                    Percent = pct,
                                    IsActive = pct > 0,
                                    IsInteractiveSlider = true
                                });
                            }
                        }
                        catch { }
                    };
                    watcher.Start();
                    _brightnessWatcher = watcher;
                }
                catch
                {
                    // WmiMonitorBrightnessEvent unavailable (e.g. desktop external monitor); fall back cleanly.
                }
            });
        }

        private void InitializePowerTracking()
        {
            try
            {
                if (GetSystemPowerStatus(out var status))
                {
                    _lastAcLineStatus = status.ACLineStatus;
                }
                SystemEvents.PowerModeChanged += SystemEvents_PowerModeChanged;
            }
            catch { }
        }

        private void SystemEvents_PowerModeChanged(object? sender, PowerModeChangedEventArgs e)
        {
            if (_isDisposed || !_enableSystemOsd || !_showPowerOsd || e.Mode != PowerModes.StatusChange)
            {
                return;
            }

            try
            {
                if (!GetSystemPowerStatus(out var status) ||
                    (status.ACLineStatus != 0 && status.ACLineStatus != 1) ||
                    status.ACLineStatus == _lastAcLineStatus)
                {
                    return;
                }

                _lastAcLineStatus = status.ACLineStatus;
                bool online = status.ACLineStatus == 1;
                bool hasBattery = (status.BatteryFlag & 128) == 0 && status.BatteryLifePercent <= 100;
                int pct = hasBattery ? Math.Clamp((int)status.BatteryLifePercent, 0, 100) : (online ? 100 : 0);

                EmitOsd(new SystemOsdEvent
                {
                    Kind = SystemOsdKind.Power,
                    Label = online ? "Charger Terhubung" : "Mode Baterai",
                    ValueText = hasBattery ? $"{pct}%" : (online ? "AC Power" : "Baterai"),
                    Percent = hasBattery ? pct : (online ? 100 : 0),
                    IsActive = online,
                    IsInteractiveSlider = false
                });
            }
            catch { }
        }

        private void EnsureHooksInstalled()
        {
            if (_keyboardHook == IntPtr.Zero)
            {
                _keyboardHookProc = KeyboardHookCallback;
                IntPtr mod = GetModuleHandle(null);
                _keyboardHook = SetWindowsHookEx(WH_KEYBOARD_LL, _keyboardHookProc, mod, 0);
            }

            if (_winEventHook == IntPtr.Zero)
            {
                _winEventProc = WinEventCallback;
                _winEventHook = SetWinEventHook(
                    EVENT_OBJECT_SHOW,
                    EVENT_OBJECT_SHOW,
                    IntPtr.Zero,
                    _winEventProc,
                    0,
                    0,
                    WINEVENT_OUTOFCONTEXT);
            }
        }

        private void UninstallHooks()
        {
            if (_keyboardHook != IntPtr.Zero)
            {
                UnhookWindowsHookEx(_keyboardHook);
                _keyboardHook = IntPtr.Zero;
            }
            if (_winEventHook != IntPtr.Zero)
            {
                UnhookWinEvent(_winEventHook);
                _winEventHook = IntPtr.Zero;
            }
        }

        private IntPtr KeyboardHookCallback(int nCode, IntPtr wParam, IntPtr lParam)
        {
            if (nCode >= 0 && _enableSystemOsd && !_isDisposed)
            {
                int msg = wParam.ToInt32();
                bool isKeyDown = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
                bool isKeyUp = msg == WM_KEYUP || msg == WM_SYSKEYUP;

                if (isKeyDown || isKeyUp)
                {
                    var hookInfo = Marshal.PtrToStructure<KBDLLHOOKSTRUCT>(lParam);
                    uint vk = hookInfo.vkCode;

                    if (_takeOverVolumeKeys && IsVolumeAvailable &&
                        (vk == VK_VOLUME_MUTE || vk == VK_VOLUME_DOWN || vk == VK_VOLUME_UP))
                    {
                        if (isKeyDown)
                        {
                            _uiDispatcher.BeginInvoke(() =>
                            {
                                if (_isDisposed) return;
                                if (vk == VK_VOLUME_UP) AdjustVolumeStep(+2);
                                else if (vk == VK_VOLUME_DOWN) AdjustVolumeStep(-2);
                                else if (vk == VK_VOLUME_MUTE) ToggleMute();
                            });
                        }
                        return (IntPtr)1;
                    }

                    if (_showKeyLockOsd && isKeyDown &&
                        (vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL))
                    {
                        ScheduleLockKeyRead(vk);
                    }
                }
            }

            return CallNextHookEx(_keyboardHook, nCode, wParam, lParam);
        }

        private void ScheduleLockKeyRead(uint vk)
        {
            _uiDispatcher.BeginInvoke(async () =>
            {
                await Task.Delay(25);
                if (_isDisposed || !_enableSystemOsd || !_showKeyLockOsd) return;

                string label = vk switch
                {
                    VK_CAPITAL => "Caps Lock",
                    VK_NUMLOCK => "Num Lock",
                    _ => "Scroll Lock"
                };

                bool isOn = vk switch
                {
                    VK_CAPITAL => (GetKeyState((int)VK_CAPITAL) & 0x0001) != 0,
                    VK_NUMLOCK => (GetKeyState((int)VK_NUMLOCK) & 0x0001) != 0,
                    _ => (GetKeyState((int)VK_SCROLL) & 0x0001) != 0
                };

                EmitOsd(new SystemOsdEvent
                {
                    Kind = SystemOsdKind.KeyLock,
                    Label = label,
                    ValueText = isOn ? "AKTIF" : "NONAKTIF",
                    Percent = isOn ? 100 : 0,
                    IsActive = isOn,
                    IsInteractiveSlider = false
                });
            });
        }

        private void WinEventCallback(
            IntPtr hWinEventHook,
            uint eventType,
            IntPtr hwnd,
            int idObject,
            int idChild,
            uint dwEventThread,
            uint dwmsEventTime)
        {
            if (_isDisposed || !_enableSystemOsd || hwnd == IntPtr.Zero || idObject != 0)
            {
                return;
            }

            try
            {
                if (!IsNativeHardwareOsdWindow(hwnd)) return;

                if (_suppressWindowsNativeOsd)
                {
                    ShowWindow(hwnd, SW_HIDE);
                }

                // Trigger fallback poll for hardware brightness/volume changes (e.g. ACPI Fn keys)
                ScheduleFallbackHardwarePoll();
            }
            catch { }
        }

        private static bool IsNativeHardwareOsdWindow(IntPtr hwnd)
        {
            var cls = new StringBuilder(128);
            GetClassName(hwnd, cls, cls.Capacity);
            string className = cls.ToString();

            bool isWin11 = Environment.OSVersion.Version.Build >= 22000;
            bool classMatch = isWin11
                ? string.Equals(className, "XamlExplorerHostIslandWindow", StringComparison.Ordinal)
                : string.Equals(className, "NativeHWNDHost", StringComparison.Ordinal);

            if (!classMatch) return false;

            // Alt+Tab ("Task Switching") & titled windows are never native Volume/Brightness OSDs.
            if (GetWindowTextLength(hwnd) > 0) return false;

            if (!GetWindowRect(hwnd, out var rect)) return false;
            if (!Win32Helper.TryGetPrimaryMonitorBounds(out var primary)) return false;

            int width = rect.Right - rect.Left;
            int height = rect.Bottom - rect.Top;
            if (width <= 0 || height <= 0) return false;

            double dpiScale = GetWindowDpiScale(hwnd, primary);
            if (isWin11)
            {
                // Hardware Confirm OSD sits bottom-center in a compact rectangle (~200x56 DIP)
                if (width < 70 * dpiScale || width > 310 * dpiScale ||
                    height < 24 * dpiScale || height > 125 * dpiScale)
                {
                    return false;
                }

                double winCenterX = (rect.Left + rect.Right) / 2.0;
                double screenCenterX = primary.Left + primary.Width / 2.0;
                if (Math.Abs(winCenterX - screenCenterX) > 100 * dpiScale)
                {
                    return false;
                }

                if (rect.Bottom < primary.Bottom - 200 * dpiScale)
                {
                    return false;
                }
            }
            else
            {
                if (FindWindowEx(hwnd, IntPtr.Zero, "DirectUIHWND", null) == IntPtr.Zero) return false;
                if (width > 280 * dpiScale || height > 220 * dpiScale) return false;
                if (rect.Left > primary.Left + 200 * dpiScale || rect.Top > primary.Top + 200 * dpiScale)
                {
                    return false;
                }
            }

            string procName = Win32Helper.GetProcessNameForWindow(hwnd);
            return string.Equals(procName, "explorer", StringComparison.OrdinalIgnoreCase) ||
                   string.Equals(procName, "ShellExperienceHost", StringComparison.OrdinalIgnoreCase);
        }

        private static double GetWindowDpiScale(IntPtr hwnd, ScreenBounds screen)
        {
            try
            {
                uint dpi = GetDpiForWindow(hwnd);
                if (dpi >= 96) return dpi / 96.0;
            }
            catch { }

            return Math.Max(1.0, screen.Width >= 2560 ? 1.5 : 1.0);
        }

        private void ScheduleFallbackHardwarePoll()
        {
            _uiDispatcher.BeginInvoke(() =>
            {
                if (_isDisposed || !_enableSystemOsd) return;
                if (_osdRefreshDebounce == null)
                {
                    _osdRefreshDebounce = new DispatcherTimer
                    {
                        Interval = TimeSpan.FromMilliseconds(55)
                    };
                    _osdRefreshDebounce.Tick += (_, _) =>
                    {
                        _osdRefreshDebounce.Stop();
                        PollBrightnessChangeOnce();
                    };
                }
                _osdRefreshDebounce.Stop();
                _osdRefreshDebounce.Start();
            });
        }

        private void PollBrightnessChangeOnce()
        {
            Task.Run(() =>
            {
                if (_isDisposed || !_enableSystemOsd) return;
                int prev = _lastBrightnessPercent;
                int curr = ReadCurrentBrightnessPercent();
                if (curr >= 0 && curr != prev)
                {
                    EmitOsd(new SystemOsdEvent
                    {
                        Kind = SystemOsdKind.Brightness,
                        Label = "Brightness",
                        ValueText = $"{curr}%",
                        Percent = curr,
                        IsActive = curr > 0,
                        IsInteractiveSlider = true
                    });
                }
            });
        }

        private void EmitOsd(SystemOsdEvent evt)
        {
            if (_isDisposed) return;
            if (_uiDispatcher.CheckAccess())
            {
                OsdTriggered?.Invoke(evt);
            }
            else
            {
                _uiDispatcher.BeginInvoke(() =>
                {
                    if (!_isDisposed)
                    {
                        OsdTriggered?.Invoke(evt);
                    }
                });
            }
        }

        private static int TryReadWmiBrightness()
        {
            try
            {
                using var searcher = new ManagementObjectSearcher(@"root\WMI", "SELECT CurrentBrightness FROM WmiMonitorBrightness");
                foreach (ManagementObject obj in searcher.Get())
                {
                    using (obj)
                    {
                        if (obj["CurrentBrightness"] != null)
                        {
                            return Math.Clamp(Convert.ToInt32(obj["CurrentBrightness"]), 0, 100);
                        }
                    }
                }
            }
            catch { }
            return -1;
        }

        private static bool TryWriteWmiBrightness(int percent)
        {
            try
            {
                using var searcher = new ManagementObjectSearcher(@"root\WMI", "SELECT * FROM WmiMonitorBrightnessMethods");
                bool updated = false;
                foreach (ManagementObject obj in searcher.Get())
                {
                    using (obj)
                    {
                        obj.InvokeMethod("WmiSetBrightness", new object[] { (uint)1, (byte)Math.Clamp(percent, 0, 100) });
                        updated = true;
                    }
                }
                return updated;
            }
            catch
            {
                return false;
            }
        }

        private int TryReadDdcBrightness()
        {
            lock (_brightnessLock)
            {
                IntPtr hMon = GetPrimaryMonitorHandle();
                if (hMon == IntPtr.Zero || !GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, out uint count) || count == 0)
                {
                    return -1;
                }

                var monitors = new PHYSICAL_MONITOR[count];
                if (!GetPhysicalMonitorsFromHMONITOR(hMon, count, monitors))
                {
                    return -1;
                }

                try
                {
                    foreach (var m in monitors)
                    {
                        if (GetMonitorBrightness(m.hPhysicalMonitor, out uint min, out uint cur, out uint max) && max > min)
                        {
                            double pct = (cur - min) * 100.0 / (max - min);
                            return Math.Clamp((int)Math.Round(pct), 0, 100);
                        }
                    }
                }
                catch { }
                finally
                {
                    DestroyPhysicalMonitors(count, monitors);
                }

                return -1;
            }
        }

        private void TryWriteDdcBrightness(int percent)
        {
            lock (_brightnessLock)
            {
                IntPtr hMon = GetPrimaryMonitorHandle();
                if (hMon == IntPtr.Zero || !GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, out uint count) || count == 0)
                {
                    return;
                }

                var monitors = new PHYSICAL_MONITOR[count];
                if (!GetPhysicalMonitorsFromHMONITOR(hMon, count, monitors))
                {
                    return;
                }

                try
                {
                    foreach (var m in monitors)
                    {
                        if (GetMonitorBrightness(m.hPhysicalMonitor, out uint min, out _, out uint max) && max > min)
                        {
                            uint raw = min + (uint)Math.Round((Math.Clamp(percent, 0, 100) / 100.0) * (max - min));
                            SetMonitorBrightness(m.hPhysicalMonitor, raw);
                        }
                    }
                }
                catch { }
                finally
                {
                    DestroyPhysicalMonitors(count, monitors);
                }
            }
        }

        private static IntPtr GetPrimaryMonitorHandle()
        {
            var pt = new POINT { X = 1, Y = 1 };
            return MonitorFromPoint(pt, 1 /* MONITOR_DEFAULTTOPRIMARY */);
        }

        private void ReleaseAudioEndpoint()
        {
            try
            {
                if (_endpointVolume != null && _volumeCallback != null)
                {
                    _endpointVolume.UnregisterControlChangeNotify(_volumeCallback);
                }
            }
            catch { }
            _volumeCallback = null;

            if (_endpointVolume != null && Marshal.IsComObject(_endpointVolume))
            {
                Marshal.ReleaseComObject(_endpointVolume);
            }
            _endpointVolume = null;

            if (_activeDevice != null && Marshal.IsComObject(_activeDevice))
            {
                Marshal.ReleaseComObject(_activeDevice);
            }
            _activeDevice = null;
        }

        public void Dispose()
        {
            if (_isDisposed) return;
            _isDisposed = true;

            SystemEvents.PowerModeChanged -= SystemEvents_PowerModeChanged;
            _osdRefreshDebounce?.Stop();
            UninstallHooks();

            try
            {
                _brightnessWatcher?.Stop();
                _brightnessWatcher?.Dispose();
            }
            catch { }
            _brightnessWatcher = null;

            lock (_audioLock)
            {
                ReleaseAudioEndpoint();
                try
                {
                    if (_deviceEnumerator != null && _deviceNotificationClient != null)
                    {
                        _deviceEnumerator.UnregisterEndpointNotificationCallback(_deviceNotificationClient);
                    }
                }
                catch { }
                _deviceNotificationClient = null;

                if (_deviceEnumerator != null && Marshal.IsComObject(_deviceEnumerator))
                {
                    Marshal.ReleaseComObject(_deviceEnumerator);
                }
                _deviceEnumerator = null;
            }
        }

        #region Core Audio COM & Win32 Interop
        private enum EDataFlow { eRender = 0, eCapture = 1, eAll = 2 }
        private enum ERole { eConsole = 0, eMultimedia = 1, eCommunications = 2 }

        [StructLayout(LayoutKind.Sequential)]
        private struct PropertyKey
        {
            public Guid fmtid;
            public uint pid;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct AUDIO_VOLUME_NOTIFICATION_DATA
        {
            public Guid guidEventContext;
            [MarshalAs(UnmanagedType.Bool)]
            public bool bMuted;
            public float fMasterVolume;
            public uint nChannels;
        }

        [ComImport]
        [Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
        private class MMDeviceEnumeratorComObject { }

        [ComImport]
        [Guid("A95664D2-9614-4F35-A746-DE8DB63617E6")]
        [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IMMDeviceEnumerator
        {
            [PreserveSig] int EnumAudioEndpoints(EDataFlow dataFlow, uint dwStateMask, out IntPtr ppDevices);
            [PreserveSig] int GetDefaultAudioEndpoint(EDataFlow dataFlow, ERole role, out IMMDevice ppEndpoint);
            [PreserveSig] int GetDevice([MarshalAs(UnmanagedType.LPWStr)] string pwstrId, out IMMDevice ppDevice);
            [PreserveSig] int RegisterEndpointNotificationCallback(IMMNotificationClient pClient);
            [PreserveSig] int UnregisterEndpointNotificationCallback(IMMNotificationClient pClient);
        }

        [ComImport]
        [Guid("D666063F-1587-4E43-81F1-B948E807363F")]
        [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IMMDevice
        {
            [PreserveSig] int Activate(ref Guid iid, uint dwClsCtx, IntPtr pActivationParams, [MarshalAs(UnmanagedType.Interface)] out object ppInterface);
        }

        [ComImport]
        [Guid("7991EEC9-7E89-4D85-8390-6C703CEC60C0")]
        [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IMMNotificationClient
        {
            [PreserveSig] int OnDeviceStateChanged([MarshalAs(UnmanagedType.LPWStr)] string pwstrDeviceId, uint dwNewState);
            [PreserveSig] int OnDeviceAdded([MarshalAs(UnmanagedType.LPWStr)] string pwstrDeviceId);
            [PreserveSig] int OnDeviceRemoved([MarshalAs(UnmanagedType.LPWStr)] string pwstrDeviceId);
            [PreserveSig] int OnDefaultDeviceChanged(EDataFlow flow, ERole role, [MarshalAs(UnmanagedType.LPWStr)] string pwstrDefaultDeviceId);
            [PreserveSig] int OnPropertyValueChanged([MarshalAs(UnmanagedType.LPWStr)] string pwstrDeviceId, PropertyKey key);
        }

        [ComImport]
        [Guid("657804FA-D6AD-4496-8A60-352752AF4F89")]
        [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IAudioEndpointVolumeCallback
        {
            [PreserveSig] int OnNotify(IntPtr pNotify);
        }

        [ComImport]
        [Guid("5CDF2C82-841E-4546-9722-0CF74078229A")]
        [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IAudioEndpointVolume
        {
            [PreserveSig] int RegisterControlChangeNotify(IAudioEndpointVolumeCallback pNotify);
            [PreserveSig] int UnregisterControlChangeNotify(IAudioEndpointVolumeCallback pNotify);
            [PreserveSig] int GetChannelCount(out uint pnChannelCount);
            [PreserveSig] int SetMasterVolumeLevel(float fLevelDB, ref Guid pguidEventContext);
            [PreserveSig] int SetMasterVolumeLevelScalar(float fLevel, ref Guid pguidEventContext);
            [PreserveSig] int GetMasterVolumeLevel(out float pfLevelDB);
            [PreserveSig] int GetMasterVolumeLevelScalar(out float pfLevel);
            [PreserveSig] int SetChannelVolumeLevel(uint nChannel, float fLevelDB, ref Guid pguidEventContext);
            [PreserveSig] int SetChannelVolumeLevelScalar(uint nChannel, float fLevel, ref Guid pguidEventContext);
            [PreserveSig] int GetChannelVolumeLevel(uint nChannel, out float pfLevelDB);
            [PreserveSig] int GetChannelVolumeLevelScalar(uint nChannel, out float pfLevel);
            [PreserveSig] int SetMute([MarshalAs(UnmanagedType.Bool)] bool bMute, ref Guid pguidEventContext);
            [PreserveSig] int GetMute([MarshalAs(UnmanagedType.Bool)] out bool pbMute);
            [PreserveSig] int GetVolumeStepInfo(out uint pnStep, out uint pnStepCount);
            [PreserveSig] int VolumeStepUp(ref Guid pguidEventContext);
            [PreserveSig] int VolumeStepDown(ref Guid pguidEventContext);
            [PreserveSig] int QueryHardwareSupport(out uint pdwHardwareSupportMask);
            [PreserveSig] int GetVolumeRange(out float pflVolumeMindB, out float pflVolumeMaxdB, out float pflVolumeIncrementdB);
        }

        [ClassInterface(ClassInterfaceType.None)]
        private sealed class AudioVolumeCallback : IAudioEndpointVolumeCallback
        {
            private readonly SystemOsdService _owner;
            public AudioVolumeCallback(SystemOsdService owner) => _owner = owner;

            public int OnNotify(IntPtr pNotify)
            {
                if (pNotify != IntPtr.Zero)
                {
                    var data = Marshal.PtrToStructure<AUDIO_VOLUME_NOTIFICATION_DATA>(pNotify);
                    _owner.OnExternalVolumeNotification(data.guidEventContext, data.fMasterVolume, data.bMuted);
                }
                return 0;
            }
        }

        [ClassInterface(ClassInterfaceType.None)]
        private sealed class AudioDeviceNotificationClient : IMMNotificationClient
        {
            private readonly SystemOsdService _owner;
            public AudioDeviceNotificationClient(SystemOsdService owner) => _owner = owner;

            public int OnDeviceStateChanged(string pwstrDeviceId, uint dwNewState) => 0;
            public int OnDeviceAdded(string pwstrDeviceId) => 0;
            public int OnDeviceRemoved(string pwstrDeviceId) => 0;
            public int OnPropertyValueChanged(string pwstrDeviceId, PropertyKey key) => 0;

            public int OnDefaultDeviceChanged(EDataFlow flow, ERole role, string pwstrDefaultDeviceId)
            {
                if (flow == EDataFlow.eRender && role == ERole.eMultimedia)
                {
                    _owner.OnAudioDeviceChanged();
                }
                return 0;
            }
        }

        private const int WH_KEYBOARD_LL = 13;
        private const int WM_KEYDOWN = 0x0100;
        private const int WM_KEYUP = 0x0101;
        private const int WM_SYSKEYDOWN = 0x0104;
        private const int WM_SYSKEYUP = 0x0105;

        private const uint VK_CAPITAL = 0x14;
        private const uint VK_NUMLOCK = 0x90;
        private const uint VK_SCROLL = 0x91;
        private const uint VK_VOLUME_MUTE = 0xAD;
        private const uint VK_VOLUME_DOWN = 0xAE;
        private const uint VK_VOLUME_UP = 0xAF;

        private const uint EVENT_OBJECT_SHOW = 0x8002;
        private const uint WINEVENT_OUTOFCONTEXT = 0x0000;
        private const int SW_HIDE = 0;

        private delegate IntPtr LowLevelKeyboardProc(int nCode, IntPtr wParam, IntPtr lParam);
        private delegate void WinEventProc(IntPtr hWinEventHook, uint eventType, IntPtr hwnd, int idObject, int idChild, uint dwEventThread, uint dwmsEventTime);

        [StructLayout(LayoutKind.Sequential)]
        private struct KBDLLHOOKSTRUCT
        {
            public uint vkCode;
            public uint scanCode;
            public uint flags;
            public uint time;
            public IntPtr dwExtraInfo;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct POINT
        {
            public int X;
            public int Y;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct RECT
        {
            public int Left;
            public int Top;
            public int Right;
            public int Bottom;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct PHYSICAL_MONITOR
        {
            public IntPtr hPhysicalMonitor;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
            public string szPhysicalMonitorDescription;
        }

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr GetModuleHandle(string? lpModuleName);

        [DllImport("user32.dll", SetLastError = true)]
        private static extern IntPtr SetWindowsHookEx(int idHook, LowLevelKeyboardProc lpfn, IntPtr hMod, uint dwThreadId);

        [DllImport("user32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool UnhookWindowsHookEx(IntPtr hhk);

        [DllImport("user32.dll")]
        private static extern IntPtr CallNextHookEx(IntPtr hhk, int nCode, IntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll")]
        private static extern short GetKeyState(int nVirtKey);

        [DllImport("user32.dll")]
        private static extern IntPtr SetWinEventHook(uint eventMin, uint eventMax, IntPtr hmodWinEventProc, WinEventProc lpfnWinEventProc, uint idProcess, uint idThread, uint dwFlags);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool UnhookWinEvent(IntPtr hWinEventHook);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetClassName(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetWindowTextLength(IntPtr hWnd);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr FindWindowEx(IntPtr hwndParent, IntPtr hwndChildAfter, string lpszClass, string? lpszWindow);

        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);

        [DllImport("user32.dll")]
        private static extern IntPtr MonitorFromPoint(POINT pt, uint dwFlags);

        [DllImport("user32.dll")]
        private static extern uint GetDpiForWindow(IntPtr hwnd);

        [DllImport("dxva2.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetNumberOfPhysicalMonitorsFromHMONITOR(IntPtr hMonitor, out uint pdwNumberOfPhysicalMonitors);

        [DllImport("dxva2.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetPhysicalMonitorsFromHMONITOR(IntPtr hMonitor, uint dwPhysicalMonitorArraySize, [Out] PHYSICAL_MONITOR[] pPhysicalMonitorArray);

        [DllImport("dxva2.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool DestroyPhysicalMonitors(uint dwPhysicalMonitorArraySize, [In] PHYSICAL_MONITOR[] pPhysicalMonitorArray);

        [DllImport("dxva2.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetMonitorBrightness(IntPtr hMonitor, out uint pdwMinimumBrightness, out uint pdwCurrentBrightness, out uint pdwMaximumBrightness);

        [DllImport("dxva2.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetMonitorBrightness(IntPtr hMonitor, uint dwNewBrightness);
        #endregion
    }
}
