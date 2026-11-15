using System;
using Microsoft.Win32;

namespace PillNotch.Services
{
    public static class AutoStartService
    {
        private const string RunKeyPath = @"SOFTWARE\Microsoft\Windows\CurrentVersion\Run";
        private const string AppValueName = "PillNotch";

        public static bool IsEnabled()
        {
            try
            {
                using var key = Registry.CurrentUser.OpenSubKey(RunKeyPath, writable: false);
                var value = key?.GetValue(AppValueName) as string;
                return !string.IsNullOrWhiteSpace(value);
            }
            catch
            {
                return false;
            }
        }

        public static bool SetEnabled(bool enable)
        {
            try
            {
                using var key = Registry.CurrentUser.OpenSubKey(RunKeyPath, writable: true)
                    ?? Registry.CurrentUser.CreateSubKey(RunKeyPath);

                if (key == null) return false;

                if (enable)
                {
                    var exePath = Environment.ProcessPath;
                    if (string.IsNullOrWhiteSpace(exePath)) return false;
                    key.SetValue(AppValueName, $"\"{exePath}\"");
                }
                else
                {
                    if (key.GetValue(AppValueName) != null)
                    {
                        key.DeleteValue(AppValueName, throwOnMissingValue: false);
                    }
                }

                return true;
            }
            catch
            {
                return false;
            }
        }
    }
}

