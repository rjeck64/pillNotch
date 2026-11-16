using System;
using System.Diagnostics;
using System.Threading;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using PillNotch.Config;
using PillNotch.Services;

namespace PillNotch
{
    public partial class App : Application
    {
        private Mutex? _singleInstanceMutex;
        private bool _ownsMutex;
        private TrayService? _trayService;
        private MainWindow? _mainWindow;
        private NotchSettings _settings;

        public App()
        {
            _settings = NotchSettings.Load();
            RenderOptions.ProcessRenderMode = _settings.LowRamSoftwareRender
                ? RenderMode.SoftwareOnly
                : RenderMode.Default;
        }

        protected override void OnStartup(StartupEventArgs e)
        {
            base.OnStartup(e);

            DispatcherUnhandledException += (_, args) =>
            {
                Debug.WriteLine($"[PillNotch ERROR] {args.Exception}");
                args.Handled = true;
            };

            bool isElevatedRestart = Array.Exists(e.Args, a => a == "--elevated");
#if DEBUG
            bool isWatchMode = string.Equals(Environment.GetEnvironmentVariable("DOTNET_WATCH"), "1", StringComparison.Ordinal);
#else
            const bool isWatchMode = false;
#endif
            _singleInstanceMutex = new Mutex(false, "PillNotch_SingleInstance_Mutex");

            try
            {
                _ownsMutex = _singleInstanceMutex.WaitOne(isElevatedRestart || isWatchMode ? 2500 : 0, false);
            }
            catch (AbandonedMutexException)
            {
                _ownsMutex = true;
            }

#if DEBUG
            if (!_ownsMutex && isWatchMode)
            {
                TerminateStaleSamePathInstances();
                try
                {
                    _ownsMutex = _singleInstanceMutex.WaitOne(1500, false);
                }
                catch (AbandonedMutexException)
                {
                    _ownsMutex = true;
                }
            }
#endif

            if (!_ownsMutex)
            {
                Shutdown();
                return;
            }

            _settings.Save();

            _mainWindow = new MainWindow(_settings);
            MainWindow = _mainWindow;

            _trayService = new TrayService();
            _trayService.ToggleExpandRequested += () => _mainWindow.Dispatcher.Invoke(_mainWindow.ToggleExpandFromTray);
            _trayService.TogglePinRequested += () => _mainWindow.Dispatcher.Invoke(_mainWindow.TogglePin);
            _trayService.ToggleModeRequested += () => _mainWindow.Dispatcher.Invoke(_mainWindow.ToggleDisplayMode);
            _trayService.ToggleAutoHideRequested += () => _mainWindow.Dispatcher.Invoke(_mainWindow.ToggleAutoHideMode);
            _trayService.RecenterRequested += () => _mainWindow.Dispatcher.Invoke(_mainWindow.RecenterWindow);
            _trayService.OpenSettingsRequested += subTab => _mainWindow.Dispatcher.Invoke(() => _mainWindow.OpenSettings(subTab));
            _trayService.ExitRequested += () => Dispatcher.Invoke(Shutdown);

            _mainWindow.StateChangedCustom += (isPinned, isNotchMode, isAutoHide) =>
                _trayService.UpdateState(isPinned, isNotchMode, isAutoHide);

            _mainWindow.Show();
            _trayService.UpdateState(
                _mainWindow.IsPinned,
                _settings.DisplayMode == NotchDisplayMode.AttachedNotch,
                _settings.VisibilityMode != NotchVisibilityMode.AlwaysVisible);
        }

        protected override void OnExit(ExitEventArgs e)
        {
            _settings.Save();
            _trayService?.Dispose();
            if (_ownsMutex)
            {
                _singleInstanceMutex?.ReleaseMutex();
            }
            _singleInstanceMutex?.Dispose();
            base.OnExit(e);
        }

#if DEBUG
        private static void TerminateStaleSamePathInstances()
        {
            string? currentPath = Environment.ProcessPath;
            int currentPid = Environment.ProcessId;
            if (string.IsNullOrWhiteSpace(currentPath)) return;

            foreach (var proc in Process.GetProcessesByName("PillNotch"))
            {
                try
                {
                    if (proc.Id == currentPid) continue;
                    string? procPath = null;
                    try { procPath = proc.MainModule?.FileName; } catch { }
                    if (!string.Equals(procPath, currentPath, StringComparison.OrdinalIgnoreCase)) continue;

                    proc.Kill(entireProcessTree: true);
                    proc.WaitForExit(1500);
                }
                catch
                {
                    // Ignore elevated or already-exited instances.
                }
                finally
                {
                    proc.Dispose();
                }
            }
        }
#endif
    }
}
