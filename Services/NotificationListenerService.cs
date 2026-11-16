using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Threading;
using Windows.UI.Notifications;
using Windows.UI.Notifications.Management;

namespace PillNotch.Services
{
    public sealed class NotchNotificationItem : INotifyPropertyChanged
    {
        private bool _isRead;

        public uint NotificationId { get; init; }
        public string AppName { get; init; } = "Windows";
        public string Title { get; init; } = string.Empty;
        public string Body { get; init; } = string.Empty;
        public DateTime ReceivedAt { get; init; } = DateTime.Now;
        public string SourceKind { get; init; } = "Windows";

        public string TimeDisplay => ReceivedAt.ToString("HH:mm");

        public string AppInitial
        {
            get
            {
                if (string.IsNullOrWhiteSpace(AppName)) return "N";
                char c = AppName.Trim()[0];
                return char.ToUpperInvariant(c).ToString();
            }
        }

        private static readonly Dictionary<string, (System.Windows.Media.Brush Fg, System.Windows.Media.Brush Bg)> BadgeBrushCache =
            new(StringComparer.OrdinalIgnoreCase);

        public string BadgeColorHex => ResolveAppBadgeColorHex(AppName, SourceKind);

        public System.Windows.Media.Brush BadgeBrush => GetCachedBadgeBrushes(BadgeColorHex).Fg;

        public System.Windows.Media.Brush BadgeBackgroundBrush => GetCachedBadgeBrushes(BadgeColorHex).Bg;

        private static (System.Windows.Media.Brush Fg, System.Windows.Media.Brush Bg) GetCachedBadgeBrushes(string hex)
        {
            lock (BadgeBrushCache)
            {
                if (BadgeBrushCache.TryGetValue(hex, out var pair))
                {
                    return pair;
                }

                var c = (System.Windows.Media.Color)System.Windows.Media.ColorConverter.ConvertFromString(hex);
                var fg = new System.Windows.Media.SolidColorBrush(c);
                fg.Freeze();
                var bg = new System.Windows.Media.SolidColorBrush(System.Windows.Media.Color.FromArgb(0x28, c.R, c.G, c.B));
                bg.Freeze();
                pair = (fg, bg);
                BadgeBrushCache[hex] = pair;
                return pair;
            }
        }

        public bool IsRead
        {
            get => _isRead;
            set
            {
                if (_isRead != value)
                {
                    _isRead = value;
                    OnPropertyChanged();
                    OnPropertyChanged(nameof(IsUnread));
                }
            }
        }

        public bool IsUnread => !_isRead;

        public event PropertyChangedEventHandler? PropertyChanged;

        private void OnPropertyChanged([CallerMemberName] string? propertyName = null) =>
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));

        private static string ResolveAppBadgeColorHex(string appName, string sourceKind)
        {
            if (string.Equals(sourceKind, "PillNotch", StringComparison.OrdinalIgnoreCase))
            {
                return "#60A5FA";
            }

            if (string.IsNullOrWhiteSpace(appName)) return "#60A5FA";

            string lower = appName.ToLowerInvariant();
            if (lower.Contains("whatsapp")) return "#34D399";
            if (lower.Contains("discord")) return "#818CF8";
            if (lower.Contains("steam")) return "#38BDF8";
            if (lower.Contains("snip") || lower.Contains("screen")) return "#FBBF24";
            if (lower.Contains("security") || lower.Contains("defender")) return "#F87171";
            if (lower.Contains("code") || lower.Contains("antigravity") || lower.Contains("cursor") || lower.Contains("windsurf")) return "#38BDF8";
            if (lower.Contains("claude")) return "#F59E0B";
            if (lower.Contains("chatgpt") || lower.Contains("openai")) return "#10B981";
            if (lower.Contains("terminal") || lower.Contains("powershell")) return "#A78BFA";
            if (lower.Contains("telegram")) return "#38BDF8";
            if (lower.Contains("mail") || lower.Contains("outlook")) return "#60A5FA";
            return "#A78BFA";
        }
    }

    public sealed class NotificationListenerService : IDisposable
    {
        private const int MaxHistoryCount = 50;
        private const int SqliteOpenReadOnly = 1;
        private const int SqliteOk = 0;
        private const int SqliteRow = 100;

        private readonly HashSet<uint> _seenIds = new();
        private readonly HashSet<uint> _dismissedIds = new();
        private readonly SemaphoreSlim _pollLock = new(1, 1);

        private Dispatcher? _uiDispatcher;
        private DispatcherTimer? _pollTimer;
        private DispatcherTimer? _debounceTimer;
        private FileSystemWatcher? _wpnWatcher;
        private UserNotificationListener? _listener;

        private DateTime _startupUtc = DateTime.UtcNow;
        private uint _maxSeededId;
        private uint _nextSyntheticId = 900_000_000;
        private bool _useWinRtListener;
        private bool _canReadWpnDb;
        private bool _hasInitialWpnStamp;
        private (long DbTicks, long DbSize, long WalTicks, long WalSize) _lastWpnDbStamp;
        private bool _disposed;

        public ObservableCollection<NotchNotificationItem> RecentNotifications { get; } = new();

        public string StatusMessage { get; private set; } = "Belum diinisialisasi";
        public bool IsListening { get; private set; }
        public int UnreadCount => RecentNotifications.Count(n => !n.IsRead);

        public event Action<NotchNotificationItem>? NotificationReceived;
        public event Action<string, bool>? StatusChanged;
        public event Action<int>? UnreadCountChanged;

        /// <summary>
        /// Initializes WinRT UserNotificationListener plus FileSystemWatcher + SQLite fallback.
        /// Must be called from the WPF UI thread.
        /// </summary>
        public async Task InitializeOnUiThreadAsync()
        {
            if (_disposed) return;

            _uiDispatcher = Dispatcher.CurrentDispatcher;
            _startupUtc = DateTime.UtcNow;

            EnsureTimersOnUiThread();

            try
            {
                _listener = UserNotificationListener.Current;
                var status = await _listener.RequestAccessAsync();

                switch (status)
                {
                    case UserNotificationListenerAccessStatus.Allowed:
                        _useWinRtListener = true;
                        _canReadWpnDb = CanOpenWpnDatabase();
                        IsListening = true;
                        StatusMessage = "Aktif memantau notifikasi Windows (Real-Time)";
                        _listener.NotificationChanged -= Listener_NotificationChanged;
                        _listener.NotificationChanged += Listener_NotificationChanged;
                        break;

                    case UserNotificationListenerAccessStatus.Denied:
                        _useWinRtListener = false;
                        _canReadWpnDb = CanOpenWpnDatabase();
                        IsListening = _canReadWpnDb;
                        StatusMessage = _canReadWpnDb
                            ? "Aktif via pemantau database Windows (mode kompatibilitas)"
                            : "Akses notifikasi ditolak (aktifkan di Settings Windows)";
                        break;

                    default:
                        _useWinRtListener = false;
                        _canReadWpnDb = CanOpenWpnDatabase();
                        IsListening = _canReadWpnDb;
                        StatusMessage = _canReadWpnDb
                            ? "Aktif via pemantau database Windows (non-MSIX)"
                            : "Izin notifikasi Windows belum diberikan";
                        break;
                }
            }
            catch (Exception ex)
            {
                _useWinRtListener = false;
                _canReadWpnDb = CanOpenWpnDatabase();
                IsListening = _canReadWpnDb;
                StatusMessage = _canReadWpnDb
                    ? "Aktif via pemantau database Windows (fallback)"
                    : $"Listener tidak tersedia ({ex.GetType().Name})";
            }

            StartWpnDirectoryWatcher();
            await SeedAndLoadInitialHistoryAsync();

            if (IsListening)
            {
                _pollTimer?.Start();
            }
            else
            {
                _pollTimer?.Stop();
            }

            StatusChanged?.Invoke(StatusMessage, IsListening);
            NotifyUnreadCountChanged();
        }

        private void EnsureTimersOnUiThread()
        {
            if (_uiDispatcher == null) return;

            if (_debounceTimer == null)
            {
                _debounceTimer = new DispatcherTimer(DispatcherPriority.Background, _uiDispatcher)
                {
                    Interval = TimeSpan.FromMilliseconds(140)
                };
                _debounceTimer.Tick += async (_, _) =>
                {
                    _debounceTimer.Stop();
                    await PollNotificationsAsync();
                };
            }

            if (_pollTimer == null)
            {
                // Unpackaged desktop apps frequently miss NotificationChanged events from WinRT;
                // a gentle fallback poll plus FileSystemWatcher ensures instant reliable capture.
                _pollTimer = new DispatcherTimer(DispatcherPriority.Background, _uiDispatcher)
                {
                    Interval = TimeSpan.FromMilliseconds(1800)
                };
                _pollTimer.Tick += async (_, _) => await PollNotificationsAsync();
            }
        }

        private void StartWpnDirectoryWatcher()
        {
            if (_wpnWatcher != null) return;

            try
            {
                string dir = GetWpnDirectoryPath();
                if (!Directory.Exists(dir)) return;

                _wpnWatcher = new FileSystemWatcher(dir)
                {
                    Filter = "wpndatabase.db*",
                    NotifyFilter = NotifyFilters.LastWrite | NotifyFilters.Size | NotifyFilters.FileName,
                    IncludeSubdirectories = false,
                    EnableRaisingEvents = true
                };

                FileSystemEventHandler onChanged = (_, _) => TriggerDebouncedPoll();
                _wpnWatcher.Changed += onChanged;
                _wpnWatcher.Created += onChanged;
            }
            catch
            {
                // Directory watcher is optional; safety poll handles fallback cleanly.
            }
        }

        private void TriggerDebouncedPoll()
        {
            if (_disposed || _uiDispatcher == null) return;
            _uiDispatcher.BeginInvoke(() =>
            {
                if (_disposed || _debounceTimer == null) return;
                _debounceTimer.Stop();
                _debounceTimer.Start();
            });
        }

        private async Task SeedAndLoadInitialHistoryAsync()
        {
            if (!await _pollLock.WaitAsync(1500)) return;
            try
            {
                var initial = await FetchCurrentWindowsToastsAsync();
                foreach (var n in initial)
                {
                    _seenIds.Add(n.NotificationId);
                    if (n.NotificationId > _maxSeededId)
                    {
                        _maxSeededId = n.NotificationId;
                    }
                }

                // Populate up to 25 most recent existing notifications silently as read history
                // so the Notification Tab immediately shows context without popup flooding.
                var ordered = initial
                    .Where(n => !_dismissedIds.Contains(n.NotificationId))
                    .OrderByDescending(n => n.ReceivedAt)
                    .ThenByDescending(n => n.NotificationId)
                    .Take(25)
                    .ToList();

                foreach (var item in ordered)
                {
                    item.IsRead = true;
                    if (!RecentNotifications.Any(existing => existing.NotificationId == item.NotificationId))
                    {
                        RecentNotifications.Add(item);
                    }
                }
            }
            finally
            {
                _pollLock.Release();
            }
        }

        private async Task PollNotificationsAsync()
        {
            if (_disposed || !IsListening) return;
            if (!await _pollLock.WaitAsync(0)) return;

            try
            {
                var current = await FetchCurrentWindowsToastsAsync();
                if (current.Count == 0) return;

                var newlyArrived = new List<NotchNotificationItem>();
                foreach (var item in current.OrderBy(x => x.NotificationId))
                {
                    if (_dismissedIds.Contains(item.NotificationId))
                    {
                        _seenIds.Add(item.NotificationId);
                        continue;
                    }

                    if (_seenIds.Add(item.NotificationId))
                    {
                        bool isFresh = item.NotificationId > _maxSeededId ||
                                       item.ReceivedAt.ToUniversalTime() >= _startupUtc.AddSeconds(-3);
                        if (isFresh)
                        {
                            newlyArrived.Add(item);
                        }
                    }
                }

                foreach (var item in newlyArrived)
                {
                    if (item.NotificationId > _maxSeededId)
                    {
                        _maxSeededId = item.NotificationId;
                    }
                    PublishNotification(item);
                }
            }
            catch
            {
                // Keep listener resilient against transient OS notification store locks.
            }
            finally
            {
                _pollLock.Release();
            }
        }

        private void Listener_NotificationChanged(UserNotificationListener sender, UserNotificationChangedEventArgs args)
        {
            if (_disposed || args.ChangeKind != UserNotificationChangedKind.Added) return;
            _uiDispatcher?.BeginInvoke(async () => await PollNotificationsAsync());
        }

        private async Task<List<NotchNotificationItem>> FetchCurrentWindowsToastsAsync()
        {
            var merged = new List<NotchNotificationItem>();
            var seenIds = new HashSet<uint>();
            var seenSignatures = new HashSet<string>(StringComparer.Ordinal);

            if (_useWinRtListener && _listener != null)
            {
                try
                {
                    var list = await _listener.GetNotificationsAsync(NotificationKinds.Toast);
                    foreach (var n in list)
                    {
                        var parsed = ParseWinRtNotification(n);
                        if (parsed != null && seenIds.Add(parsed.NotificationId))
                        {
                            merged.Add(parsed);
                            seenSignatures.Add($"{parsed.AppName}|{parsed.Title}|{parsed.Body}");
                        }
                    }
                }
                catch
                {
                    // Continue to SQLite fallback if WinRT retrieval fails transiently.
                }
            }

            if (_canReadWpnDb || !_useWinRtListener || merged.Count == 0)
            {
                var stamp = ReadWpnFileStamp();
                if (!_hasInitialWpnStamp || stamp != _lastWpnDbStamp)
                {
                    _lastWpnDbStamp = stamp;
                    _hasInitialWpnStamp = true;

                    foreach (var dbItem in ReadToastsFromWpnDatabase())
                    {
                        string sig = $"{dbItem.AppName}|{dbItem.Title}|{dbItem.Body}";
                        if (seenIds.Add(dbItem.NotificationId) && !seenSignatures.Contains(sig))
                        {
                            merged.Add(dbItem);
                            seenSignatures.Add(sig);
                        }
                    }
                }
            }

            return merged;
        }

        private static (long DbTicks, long DbSize, long WalTicks, long WalSize) ReadWpnFileStamp()
        {
            try
            {
                string dbPath = GetWpnDatabasePath();
                string walPath = dbPath + "-wal";
                var dbInfo = new FileInfo(dbPath);
                long dbTicks = dbInfo.Exists ? dbInfo.LastWriteTimeUtc.Ticks : 0;
                long dbSize = dbInfo.Exists ? dbInfo.Length : 0;
                var walInfo = new FileInfo(walPath);
                long walTicks = walInfo.Exists ? walInfo.LastWriteTimeUtc.Ticks : 0;
                long walSize = walInfo.Exists ? walInfo.Length : 0;
                return (dbTicks, dbSize, walTicks, walSize);
            }
            catch
            {
                return default;
            }
        }

        private static NotchNotificationItem? ParseWinRtNotification(UserNotification userNotification)
        {
            var visual = userNotification.Notification?.Visual;
            var binding = visual?.GetBinding(KnownNotificationBindings.ToastGeneric)
                          ?? visual?.Bindings?.FirstOrDefault();
            if (binding == null) return null;

            var texts = binding.GetTextElements()
                .Select(t => t.Text?.Trim())
                .Where(t => !string.IsNullOrEmpty(t))
                .ToList();

            string appName = "Windows";
            try
            {
                var displayName = userNotification.AppInfo?.DisplayInfo?.DisplayName;
                if (!string.IsNullOrWhiteSpace(displayName))
                {
                    appName = displayName;
                }
                else if (!string.IsNullOrWhiteSpace(userNotification.AppInfo?.AppUserModelId))
                {
                    appName = FormatPrimaryIdToAppName(userNotification.AppInfo.AppUserModelId);
                }
            }
            catch { }

            string title = texts.FirstOrDefault() ?? appName;
            string body = texts.Count > 1 ? string.Join(" — ", texts.Skip(1)) : string.Empty;
            DateTime receivedAt = userNotification.CreationTime.LocalDateTime;
            if (receivedAt.Year < 2000) receivedAt = DateTime.Now;

            return new NotchNotificationItem
            {
                NotificationId = userNotification.Id,
                AppName = appName,
                Title = title,
                Body = body,
                ReceivedAt = receivedAt,
                SourceKind = "Windows"
            };
        }

        public void PublishInternalNotification(string appName, string title, string body)
        {
            if (_disposed) return;

            var item = new NotchNotificationItem
            {
                NotificationId = ++_nextSyntheticId,
                AppName = string.IsNullOrWhiteSpace(appName) ? "PillNotch" : appName.Trim(),
                Title = title?.Trim() ?? string.Empty,
                Body = body?.Trim() ?? string.Empty,
                ReceivedAt = DateTime.Now,
                SourceKind = "PillNotch",
                IsRead = false
            };
            PublishNotification(item);
        }

        private void PublishNotification(NotchNotificationItem item)
        {
            AddToHistoryOnUiThread(item);
            NotificationReceived?.Invoke(item);
        }

        public void AddToHistoryOnUiThread(NotchNotificationItem item)
        {
            if (RecentNotifications.Any(existing => existing.NotificationId == item.NotificationId))
            {
                return;
            }

            RecentNotifications.Insert(0, item);
            while (RecentNotifications.Count > MaxHistoryCount)
            {
                RecentNotifications.RemoveAt(RecentNotifications.Count - 1);
            }

            NotifyUnreadCountChanged();
        }

        public void MarkAsRead(NotchNotificationItem item)
        {
            if (!item.IsRead)
            {
                item.IsRead = true;
                NotifyUnreadCountChanged();
            }
        }

        public void MarkAllAsRead()
        {
            bool changed = false;
            foreach (var item in RecentNotifications)
            {
                if (!item.IsRead)
                {
                    item.IsRead = true;
                    changed = true;
                }
            }

            if (changed)
            {
                NotifyUnreadCountChanged();
            }
        }

        public void RemoveNotification(NotchNotificationItem item)
        {
            _dismissedIds.Add(item.NotificationId);
            if (RecentNotifications.Remove(item))
            {
                NotifyUnreadCountChanged();
            }
        }

        public void ClearHistory()
        {
            foreach (var item in RecentNotifications)
            {
                _dismissedIds.Add(item.NotificationId);
            }

            if (RecentNotifications.Count > 0)
            {
                RecentNotifications.Clear();
                NotifyUnreadCountChanged();
            }
        }

        private void NotifyUnreadCountChanged()
        {
            UnreadCountChanged?.Invoke(UnreadCount);
        }

        public static void OpenWindowsNotificationSettings()
        {
            try
            {
                Process.Start(new ProcessStartInfo("ms-settings:privacy-notifications")
                {
                    UseShellExecute = true
                });
            }
            catch { }
        }

        #region WPN SQLite Direct Fallback (winsqlite3.dll built into Windows)
        private static string GetWpnDirectoryPath() =>
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Microsoft", "Windows", "Notifications");

        private static string GetWpnDatabasePath() =>
            Path.Combine(GetWpnDirectoryPath(), "wpndatabase.db");

        private static bool CanOpenWpnDatabase()
        {
            try
            {
                string path = GetWpnDatabasePath();
                if (!File.Exists(path)) return false;
                if (sqlite3_open_v2(path, out IntPtr db, SqliteOpenReadOnly, IntPtr.Zero) == SqliteOk && db != IntPtr.Zero)
                {
                    sqlite3_close_v2(db);
                    return true;
                }
            }
            catch { }
            return false;
        }

        private static List<NotchNotificationItem> ReadToastsFromWpnDatabase()
        {
            var items = new List<NotchNotificationItem>();
            string path = GetWpnDatabasePath();
            if (!File.Exists(path)) return items;

            IntPtr db = IntPtr.Zero;
            IntPtr stmt = IntPtr.Zero;
            try
            {
                if (sqlite3_open_v2(path, out db, SqliteOpenReadOnly, IntPtr.Zero) != SqliteOk || db == IntPtr.Zero)
                {
                    return items;
                }

                sqlite3_busy_timeout(db, 150);

                const string sql =
                    "SELECT n.Id, nh.PrimaryId, n.Payload " +
                    "FROM Notification n " +
                    "LEFT JOIN NotificationHandler nh ON n.HandlerId = nh.RecordId " +
                    "WHERE lower(n.Type) = 'toast' " +
                    "ORDER BY n.Id DESC LIMIT 35";

                if (sqlite3_prepare_v2(db, sql, -1, out stmt, out _) != SqliteOk || stmt == IntPtr.Zero)
                {
                    return items;
                }

                while (sqlite3_step(stmt) == SqliteRow)
                {
                    long rawId = sqlite3_column_int64(stmt, 0);
                    if (rawId <= 0) continue;

                    string primaryId = PtrToUtf8(sqlite3_column_text(stmt, 1));
                    string payloadXml = PtrToUtf8(sqlite3_column_text(stmt, 2));
                    if (string.IsNullOrWhiteSpace(payloadXml)) continue;

                    if (TryExtractXmlTexts(payloadXml, out var texts) && texts.Count > 0)
                    {
                        string appName = FormatPrimaryIdToAppName(primaryId);
                        string title = texts[0];
                        string body = texts.Count > 1 ? string.Join(" — ", texts.Skip(1)) : string.Empty;

                        items.Add(new NotchNotificationItem
                        {
                            NotificationId = (uint)rawId,
                            AppName = appName,
                            Title = title,
                            Body = body,
                            ReceivedAt = DateTime.Now,
                            SourceKind = "Windows"
                        });
                    }
                }
            }
            catch
            {
                // Ignore transient WPN DB lock contention.
            }
            finally
            {
                if (stmt != IntPtr.Zero) sqlite3_finalize(stmt);
                if (db != IntPtr.Zero) sqlite3_close_v2(db);
            }

            return items;
        }

        private static readonly Regex ToastTextTagRegex = new(
            @"<text(?:\s[^>]*)?>([\s\S]*?)</text>",
            RegexOptions.IgnoreCase | RegexOptions.Compiled);

        private static bool TryExtractXmlTexts(string xml, out List<string> texts)
        {
            texts = new List<string>();
            try
            {
                foreach (Match match in ToastTextTagRegex.Matches(xml))
                {
                    string raw = match.Groups[1].Value;
                    if (string.IsNullOrWhiteSpace(raw)) continue;
                    string decoded = WebUtility.HtmlDecode(raw).Trim();
                    if (!string.IsNullOrEmpty(decoded))
                    {
                        texts.Add(decoded);
                    }
                }
                return texts.Count > 0;
            }
            catch
            {
                return false;
            }
        }

        private static string FormatPrimaryIdToAppName(string primaryId)
        {
            if (string.IsNullOrWhiteSpace(primaryId)) return "Windows";

            string lower = primaryId.ToLowerInvariant();
            if (lower.Contains("whatsapp")) return "WhatsApp";
            if (lower.Contains("discord")) return "Discord";
            if (lower.Contains("screensketch")) return "Snipping Tool";
            if (lower.Contains("steam")) return "Steam";
            if (lower.Contains("telegram")) return "Telegram";
            if (lower.Contains("antigravity")) return "Antigravity";
            if (lower.Contains("cursor")) return "Cursor";
            if (lower.Contains("windsurf")) return "Windsurf";
            if (lower.Contains("claude")) return "Claude";
            if (lower.Contains("chatgpt") || lower.Contains("openai")) return "ChatGPT";
            if (lower.Contains("visualstudiocode") || lower.Contains("vscode")) return "VS Code";
            if (lower.Contains("windowsterminal")) return "Terminal";
            if (lower.Contains("sechealthui") || lower.Contains("defender")) return "Windows Security";
            if (lower.Contains("powertoys")) return "PowerToys";

            string trimmed = primaryId.Split('!')[0];
            int underscore = trimmed.IndexOf('_');
            if (underscore > 0) trimmed = trimmed[..underscore];
            int lastDot = trimmed.LastIndexOf('.');
            if (lastDot >= 0 && lastDot + 1 < trimmed.Length)
            {
                trimmed = trimmed[(lastDot + 1)..];
            }

            return string.IsNullOrWhiteSpace(trimmed) ? "Windows" : trimmed;
        }

        private static string PtrToUtf8(IntPtr ptr) =>
            ptr == IntPtr.Zero ? string.Empty : (Marshal.PtrToStringUTF8(ptr) ?? string.Empty);

        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        private static extern int sqlite3_open_v2(
            [MarshalAs(UnmanagedType.LPUTF8Str)] string filename,
            out IntPtr ppDb,
            int flags,
            IntPtr zVfs);

        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        private static extern int sqlite3_close_v2(IntPtr db);

        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        private static extern int sqlite3_busy_timeout(IntPtr db, int ms);

        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        private static extern int sqlite3_prepare_v2(
            IntPtr db,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string zSql,
            int nByte,
            out IntPtr ppStmt,
            out IntPtr pzTail);

        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        private static extern int sqlite3_step(IntPtr stmt);

        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        private static extern int sqlite3_finalize(IntPtr stmt);

        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        private static extern IntPtr sqlite3_column_text(IntPtr stmt, int iCol);

        [DllImport("winsqlite3.dll", CallingConvention = CallingConvention.Cdecl)]
        private static extern long sqlite3_column_int64(IntPtr stmt, int iCol);
        #endregion

        public void Dispose()
        {
            _disposed = true;
            _pollTimer?.Stop();
            _debounceTimer?.Stop();

            if (_wpnWatcher != null)
            {
                try
                {
                    _wpnWatcher.EnableRaisingEvents = false;
                    _wpnWatcher.Dispose();
                }
                catch { }
                _wpnWatcher = null;
            }

            if (_listener != null)
            {
                try
                {
                    _listener.NotificationChanged -= Listener_NotificationChanged;
                }
                catch { }
            }
        }
    }
}
