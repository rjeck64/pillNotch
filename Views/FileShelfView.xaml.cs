using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Microsoft.Win32;
using PillNotch.Services;

namespace PillNotch.Views
{
    public sealed class ShelfFileItem
    {
        public string FullPath { get; init; } = string.Empty;
        public string FileName { get; init; } = string.Empty;
        public bool IsDirectory { get; init; }
        public ImageSource? Icon { get; init; }
        public string ToolTipText { get; init; } = string.Empty;
    }

    public partial class FileShelfView : UserControl
    {
        private const uint SHGFI_ICON = 0x000000100;
        private const uint SHGFI_LARGEICON = 0x000000000;
        private const uint SHGFI_USEFILEATTRIBUTES = 0x000000010;
        private const uint FILE_ATTRIBUTE_DIRECTORY = 0x00000010;
        private const uint FILE_ATTRIBUTE_NORMAL = 0x00000080;

        private static readonly Brush DefaultDropBorderBrush = FreezeBrush(Color.FromArgb(0x22, 0xFF, 0xFF, 0xFF));
        private static readonly Brush DefaultDropBackground = FreezeBrush(Color.FromArgb(0x0C, 0xFF, 0xFF, 0xFF));
        private static readonly Brush ActiveDropBorderBrush = FreezeBrush(Color.FromRgb(0x60, 0xA5, 0xFA));
        private static readonly Brush ActiveDropBackground = FreezeBrush(Color.FromArgb(0x22, 0x60, 0xA5, 0xFA));

        public static readonly DependencyProperty ViewStyleProperty = DependencyProperty.Register(
            nameof(ViewStyle),
            typeof(string),
            typeof(FileShelfView),
            new PropertyMetadata("Tiles"));

        public string ViewStyle
        {
            get => (string)GetValue(ViewStyleProperty);
            set => SetValue(ViewStyleProperty, value);
        }

        private readonly ObservableCollection<ShelfFileItem> _items = new();
        private readonly ShortcutsService _shortcutsService;
        private ShelfFileItem? _pendingClickItem;
        private string _lastLaunchedPath = string.Empty;
        private DateTime _lastLaunchedAtUtc = DateTime.MinValue;

        public event Action<int>? ShelfCountChanged;
        public event Action<bool>? BrowseStateChanged;

        public int ItemCount => _items.Count;
        public bool IsPointerOverScrollableStrip =>
            FilesScrollViewer.Visibility == Visibility.Visible &&
            FilesScrollViewer.ScrollableWidth > 0 &&
            FilesScrollViewer.IsMouseOver;

        public FileShelfView() : this(null)
        {
        }

        public FileShelfView(string? storageDirectory)
        {
            InitializeComponent();
            _shortcutsService = new ShortcutsService(storageDirectory);
            FilesItemsControl.ItemsSource = _items;

            if (IsProcessElevated())
            {
                EmptySubText.Text = "Mode Admin: gunakan + File / + Folder / Ctrl+V (drag Explorer diblokir Windows)";
            }

            var saved = _shortcutsService.Load();
            if (saved.Paths.Count > 0)
            {
                AddPathsInternal(saved.Paths, persist: false);
            }

            RefreshViewState();
        }

        private static bool IsProcessElevated()
        {
            try
            {
                using var identity = WindowsIdentity.GetCurrent();
                return new WindowsPrincipal(identity).IsInRole(WindowsBuiltInRole.Administrator);
            }
            catch
            {
                return false;
            }
        }

        private static SolidColorBrush FreezeBrush(Color color)
        {
            var brush = new SolidColorBrush(color);
            brush.Freeze();
            return brush;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct SHFILEINFO
        {
            public IntPtr hIcon;
            public int iIcon;
            public uint dwAttributes;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)]
            public string szDisplayName;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 80)]
            public string szTypeName;
        }

        [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr SHGetFileInfo(
            string pszPath,
            uint dwFileAttributes,
            ref SHFILEINFO psfi,
            uint cbFileInfo,
            uint uFlags);

        [DllImport("user32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool DestroyIcon(IntPtr hIcon);

        private static ImageSource? ExtractShellIcon(string fullPath, bool isDir)
        {
            var shfi = new SHFILEINFO();
            uint attrs = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;

            try
            {
                // Query the actual path first so folders, .exe, .lnk, and archives keep native Windows icons
                SHGetFileInfo(
                    fullPath,
                    attrs,
                    ref shfi,
                    (uint)Marshal.SizeOf<SHFILEINFO>(),
                    SHGFI_ICON | SHGFI_LARGEICON);

                if (shfi.hIcon == IntPtr.Zero)
                {
                    SHGetFileInfo(
                        fullPath,
                        attrs,
                        ref shfi,
                        (uint)Marshal.SizeOf<SHFILEINFO>(),
                        SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES);
                }

                if (shfi.hIcon != IntPtr.Zero)
                {
                    var bmp = Imaging.CreateBitmapSourceFromHIcon(
                        shfi.hIcon,
                        Int32Rect.Empty,
                        BitmapSizeOptions.FromWidthAndHeight(32, 32));
                    bmp.Freeze();
                    return bmp;
                }
            }
            catch
            {
                // Ignore shell icon extraction failures cleanly and let XAML vector fallback show
            }
            finally
            {
                if (shfi.hIcon != IntPtr.Zero)
                {
                    DestroyIcon(shfi.hIcon);
                }
            }

            return null;
        }

        private static string NormalizeCandidatePath(string rawPath)
        {
            string normalized = rawPath.Trim().Trim('"');
            if (normalized.StartsWith("file://", StringComparison.OrdinalIgnoreCase) &&
                Uri.TryCreate(normalized, UriKind.Absolute, out var uri) &&
                uri.IsFile)
            {
                normalized = uri.LocalPath;
            }

            string root = Path.GetPathRoot(normalized) ?? string.Empty;
            if (normalized.Length > root.Length)
            {
                normalized = normalized.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
            }
            return normalized;
        }

        private static string[] ExtractValidPathsFromLines(string rawText)
        {
            return rawText
                .Split(new[] { "\r\n", "\n" }, StringSplitOptions.RemoveEmptyEntries)
                .Select(NormalizeCandidatePath)
                .Where(p => !string.IsNullOrWhiteSpace(p) && (File.Exists(p) || Directory.Exists(p)))
                .Distinct(StringComparer.OrdinalIgnoreCase)
                .ToArray();
        }

        public static bool HasSupportedDropData(IDataObject? data)
        {
            if (data == null) return false;
            if (data.GetDataPresent(DataFormats.FileDrop)) return true;
            return TryExtractDropPaths(data, out _);
        }

        public static bool TryExtractDropPaths(IDataObject? data, out string[] paths)
        {
            paths = Array.Empty<string>();
            if (data == null) return false;

            if (data.GetDataPresent(DataFormats.FileDrop) &&
                data.GetData(DataFormats.FileDrop) is string[] dropFiles &&
                dropFiles.Length > 0)
            {
                paths = dropFiles;
                return true;
            }

            if (data.GetDataPresent(DataFormats.UnicodeText) &&
                data.GetData(DataFormats.UnicodeText) is string rawText &&
                !string.IsNullOrWhiteSpace(rawText) &&
                (rawText.Contains('\\') || rawText.Contains('/')))
            {
                var parsed = ExtractValidPathsFromLines(rawText);
                if (parsed.Length > 0)
                {
                    paths = parsed;
                    return true;
                }
            }

            return false;
        }

        private static string ResolveDisplayName(string normalized, bool isDir)
        {
            string trimmed = normalized.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
            if (!isDir)
            {
                string ext = Path.GetExtension(trimmed);
                if (string.Equals(ext, ".lnk", StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(ext, ".url", StringComparison.OrdinalIgnoreCase))
                {
                    string withoutExt = Path.GetFileNameWithoutExtension(trimmed);
                    if (!string.IsNullOrWhiteSpace(withoutExt)) return withoutExt;
                }
            }

            string name = Path.GetFileName(trimmed);
            return string.IsNullOrEmpty(name) ? normalized : name;
        }

        private static string BuildItemToolTip(string name, string normalized, bool isDir)
        {
            string typeLabel;
            if (isDir)
            {
                typeLabel = "Folder";
            }
            else
            {
                string ext = Path.GetExtension(normalized).ToLowerInvariant();
                typeLabel = ext switch
                {
                    ".exe" => "Aplikasi (.exe)",
                    ".lnk" or ".url" => "Shortcut",
                    ".zip" or ".rar" or ".7z" or ".tar" or ".gz" => $"Arsip ({FormatSize(new FileInfo(normalized).Length)})",
                    _ => FormatSize(new FileInfo(normalized).Length)
                };
            }

            return $"{name} ({typeLabel})\n{normalized}\nKlik kiri untuk buka • Klik kanan untuk opsi";
        }

        public void AddPaths(IEnumerable<string> paths) => AddPathsInternal(paths, persist: true);

        private void AddPathsInternal(IEnumerable<string> paths, bool persist)
        {
            bool changed = false;
            foreach (var rawPath in paths)
            {
                if (string.IsNullOrWhiteSpace(rawPath)) continue;
                string normalized = NormalizeCandidatePath(rawPath);
                if (string.IsNullOrWhiteSpace(normalized)) continue;
                if (_items.Any(i => string.Equals(i.FullPath, normalized, StringComparison.OrdinalIgnoreCase)))
                {
                    continue;
                }

                bool isDir = Directory.Exists(normalized);
                bool isFile = !isDir && File.Exists(normalized);
                if (!isDir && !isFile) continue;

                string name = ResolveDisplayName(normalized, isDir);
                _items.Add(new ShelfFileItem
                {
                    FullPath = normalized,
                    FileName = name,
                    IsDirectory = isDir,
                    Icon = ExtractShellIcon(normalized, isDir),
                    ToolTipText = BuildItemToolTip(name, normalized, isDir)
                });
                changed = true;
            }

            if (changed)
            {
                if (persist)
                {
                    PersistShortcuts();
                }
                RefreshViewState();
            }
        }

        private void PersistShortcuts()
        {
            _shortcutsService.Save(_items.Select(i => i.FullPath));
        }

        private void RefreshViewState()
        {
            bool hasItems = _items.Count > 0;
            EmptyStatePanel.Visibility = hasItems ? Visibility.Collapsed : Visibility.Visible;
            FilesScrollViewer.Visibility = hasItems ? Visibility.Visible : Visibility.Collapsed;
            ClearAllButton.IsEnabled = hasItems;
            ClearAllButton.Opacity = hasItems ? 1.0 : 0.45;
            ShelfCountText.Text = $"{_items.Count} shortcut";
            ShelfCountChanged?.Invoke(_items.Count);
        }

        private static string FormatSize(long bytes)
        {
            string[] units = { "B", "KB", "MB", "GB" };
            double size = bytes;
            int idx = 0;
            while (size >= 1024 && idx < units.Length - 1)
            {
                size /= 1024;
                idx++;
            }
            return idx == 0 ? $"{size:0} {units[idx]}" : $"{size:0.#} {units[idx]}";
        }

        public void SetViewStyle(string? style)
        {
            ViewStyle = string.Equals(style, "CompactList", StringComparison.OrdinalIgnoreCase)
                ? "CompactList"
                : "Tiles";
            SetDropHighlightState(false);
        }

        public void SetDropHighlightState(bool active)
        {
            if (active)
            {
                DropBorder.BorderBrush = ActiveDropBorderBrush;
                DropBorder.Background = ActiveDropBackground;
                return;
            }

            if (ViewStyle == "CompactList")
            {
                DropBorder.BorderBrush = Brushes.Transparent;
                DropBorder.Background = Brushes.Transparent;
            }
            else
            {
                DropBorder.BorderBrush = DefaultDropBorderBrush;
                DropBorder.Background = DefaultDropBackground;
            }
        }

        private void DropZone_DragEnter(object sender, DragEventArgs e)
        {
            if (HasSupportedDropData(e.Data))
            {
                e.Effects = DragDropEffects.Copy;
                SetDropHighlightState(true);
            }
            else
            {
                e.Effects = DragDropEffects.None;
            }
            e.Handled = true;
        }

        private void DropZone_DragOver(object sender, DragEventArgs e)
        {
            if (HasSupportedDropData(e.Data))
            {
                e.Effects = DragDropEffects.Copy;
                SetDropHighlightState(true);
            }
            else
            {
                e.Effects = DragDropEffects.None;
            }
            e.Handled = true;
        }

        private void DropZone_DragLeave(object sender, DragEventArgs e)
        {
            SetDropHighlightState(false);
        }

        private void DropZone_Drop(object sender, DragEventArgs e)
        {
            SetDropHighlightState(false);
            if (TryExtractDropPaths(e.Data, out var files))
            {
                AddPaths(files);
                e.Handled = true;
            }
        }

        private void EmptyZone_MouseLeftButtonUp(object sender, MouseButtonEventArgs e)
        {
            e.Handled = true;
            BrowseAndAddFiles();
        }

        private void AddFilesButton_Click(object sender, RoutedEventArgs e) => BrowseAndAddFiles();

        private void AddFoldersButton_Click(object sender, RoutedEventArgs e) => BrowseAndAddFolders();

        private void RunWithBrowseGuard(Action browseAction)
        {
            try
            {
                BrowseStateChanged?.Invoke(true);
                browseAction();
            }
            catch
            {
                // Ignore OS dialog cancellation/COM errors gracefully
            }
            finally
            {
                BrowseStateChanged?.Invoke(false);
            }
        }

        private void BrowseAndAddFiles() => RunWithBrowseGuard(() =>
        {
            var dlg = new OpenFileDialog
            {
                Title = "Pilih file / aplikasi (.exe, .zip, .lnk, dll)",
                Multiselect = true,
                CheckFileExists = true,
                DereferenceLinks = false
            };

            if (dlg.ShowDialog() == true && dlg.FileNames.Length > 0)
            {
                AddPaths(dlg.FileNames);
            }
        });

        private void BrowseAndAddFolders() => RunWithBrowseGuard(() =>
        {
            var dlg = new OpenFolderDialog
            {
                Title = "Pilih folder untuk dijadikan shortcut",
                Multiselect = true
            };

            if (dlg.ShowDialog() == true && dlg.FolderNames.Length > 0)
            {
                AddPaths(dlg.FolderNames);
            }
        });

        private void UserControl_PreviewKeyDown(object sender, KeyEventArgs e)
        {
            if (e.Key == Key.V && (Keyboard.Modifiers & ModifierKeys.Control) == ModifierKeys.Control)
            {
                if (PasteFromClipboard())
                {
                    e.Handled = true;
                }
            }
        }

        public bool PasteFromClipboard()
        {
            try
            {
                if (Clipboard.ContainsFileDropList())
                {
                    var list = Clipboard.GetFileDropList();
                    if (list != null && list.Count > 0)
                    {
                        AddPaths(list.Cast<string>());
                        return true;
                    }
                }
                else if (Clipboard.ContainsText())
                {
                    var parsed = ExtractValidPathsFromLines(Clipboard.GetText());
                    if (parsed.Length > 0)
                    {
                        AddPaths(parsed);
                        return true;
                    }
                }
            }
            catch
            {
                // Clipboard locked by another process
            }

            return false;
        }

        private void FilesScrollViewer_PreviewMouseWheel(object sender, MouseWheelEventArgs e)
        {
            if (FilesScrollViewer.ScrollableWidth <= 0) return;
            double nextOffset = FilesScrollViewer.HorizontalOffset - (e.Delta * 0.45);
            FilesScrollViewer.ScrollToHorizontalOffset(Math.Clamp(nextOffset, 0, FilesScrollViewer.ScrollableWidth));
            e.Handled = true;
        }

        private void Tile_MouseLeftButtonDown(object sender, MouseButtonEventArgs e)
        {
            if (IsInsideButton(e.OriginalSource as DependencyObject))
            {
                _pendingClickItem = null;
                return;
            }

            if (sender is FrameworkElement fe && fe.DataContext is ShelfFileItem item)
            {
                _pendingClickItem = item;
                e.Handled = true;
            }
        }

        private void Tile_MouseLeftButtonUp(object sender, MouseButtonEventArgs e)
        {
            if (IsInsideButton(e.OriginalSource as DependencyObject))
            {
                _pendingClickItem = null;
                return;
            }

            if (sender is FrameworkElement fe &&
                fe.DataContext is ShelfFileItem item &&
                ReferenceEquals(item, _pendingClickItem))
            {
                _pendingClickItem = null;
                e.Handled = true;
                LaunchShortcutItem(item);
            }
            else
            {
                _pendingClickItem = null;
            }
        }

        public void LaunchShortcutItem(ShelfFileItem item)
        {
            // Prevent accidental double-click from spawning duplicate Explorer/app instances
            var now = DateTime.UtcNow;
            if (string.Equals(_lastLaunchedPath, item.FullPath, StringComparison.OrdinalIgnoreCase) &&
                (now - _lastLaunchedAtUtc).TotalMilliseconds < 600)
            {
                return;
            }

            bool isDir = Directory.Exists(item.FullPath);
            bool isFile = !isDir && File.Exists(item.FullPath);
            if (!isDir && !isFile)
            {
                return;
            }

            try
            {
                string workingDir = isDir
                    ? item.FullPath
                    : (Path.GetDirectoryName(item.FullPath) ?? string.Empty);

                Process.Start(new ProcessStartInfo(item.FullPath)
                {
                    UseShellExecute = true,
                    WorkingDirectory = workingDir
                });

                _lastLaunchedPath = item.FullPath;
                _lastLaunchedAtUtc = now;
            }
            catch
            {
                // Ignore shell launch cancellation (e.g., UAC canceled or invalid association)
            }
        }

        private void TileContextMenu_Opened(object sender, RoutedEventArgs e) => BrowseStateChanged?.Invoke(true);
        private void TileContextMenu_Closed(object sender, RoutedEventArgs e) => BrowseStateChanged?.Invoke(false);

        private static bool TryGetMenuTargetItem(object sender, out ShelfFileItem? item)
        {
            if (sender is MenuItem mi &&
                mi.Parent is ContextMenu cm &&
                cm.PlacementTarget is FrameworkElement fe &&
                fe.DataContext is ShelfFileItem boundItem)
            {
                item = boundItem;
                return true;
            }

            item = null;
            return false;
        }

        private void ContextOpenItem_Click(object sender, RoutedEventArgs e)
        {
            if (TryGetMenuTargetItem(sender, out var item) && item != null)
            {
                LaunchShortcutItem(item);
            }
        }

        private void ContextRevealItem_Click(object sender, RoutedEventArgs e)
        {
            if (!TryGetMenuTargetItem(sender, out var item) || item == null) return;

            try
            {
                if (File.Exists(item.FullPath) || Directory.Exists(item.FullPath))
                {
                    Process.Start(new ProcessStartInfo("explorer.exe", $"/select,\"{item.FullPath}\"")
                    {
                        UseShellExecute = true
                    });
                }
            }
            catch
            {
                // Ignore Explorer launch errors
            }
        }

        private void ContextCopyPath_Click(object sender, RoutedEventArgs e)
        {
            if (!TryGetMenuTargetItem(sender, out var item) || item == null) return;
            try
            {
                Clipboard.SetText(item.FullPath);
            }
            catch
            {
                // Ignore locked clipboard
            }
        }

        private void ContextRemoveItem_Click(object sender, RoutedEventArgs e)
        {
            if (TryGetMenuTargetItem(sender, out var item) && item != null)
            {
                RemoveShortcutItem(item);
            }
        }

        private static bool IsInsideButton(DependencyObject? source)
        {
            while (source != null)
            {
                if (source is Button) return true;
                source = VisualTreeHelper.GetParent(source);
            }
            return false;
        }

        private void RemoveShortcutItem(ShelfFileItem item)
        {
            if (_items.Remove(item))
            {
                PersistShortcuts();
                RefreshViewState();
            }
        }

        private void RemoveItem_Click(object sender, RoutedEventArgs e)
        {
            e.Handled = true;
            if (sender is Button btn && btn.Tag is ShelfFileItem item)
            {
                RemoveShortcutItem(item);
            }
        }

        private void ClearAll_Click(object sender, RoutedEventArgs e)
        {
            if (_items.Count == 0) return;
            _items.Clear();
            PersistShortcuts();
            RefreshViewState();
        }
    }
}
