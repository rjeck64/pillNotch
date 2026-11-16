using System;
using System.Collections.Generic;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using Microsoft.Win32;
using PillNotch.Services;

namespace PillNotch.Views
{
    public partial class NotesView : UserControl
    {
        private const double DefaultFontSize = 10.5;
        private readonly NotesService _notesService;
        private readonly DispatcherTimer _saveDebounceTimer;
        private NotesData _notesData;
        private string? _activeFilePath;
        private bool _isLoading = true;
        private bool _isExternalDirty;

        public event Action<bool>? BrowseStateChanged;

        public string CurrentText => NoteTextBox.Text;
        public string? ActiveFilePath => _activeFilePath;
        public bool IsWordWrapEnabled => WordWrapToggle.IsChecked == true;
        public bool IsFindBarOpen => FindBarGrid.Visibility == Visibility.Visible;
        public bool IsPointerOverEditor =>
            NoteTextBox.IsMouseOver &&
            (NoteTextBox.ExtentHeight > NoteTextBox.ViewportHeight ||
             (NoteTextBox.TextWrapping == TextWrapping.NoWrap && NoteTextBox.ExtentWidth > NoteTextBox.ViewportWidth));

        public NotesView() : this(null)
        {
        }

        public NotesView(string? storageDirectory)
        {
            InitializeComponent();
            _notesService = new NotesService(storageDirectory);

            _saveDebounceTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromMilliseconds(500)
            };
            _saveDebounceTimer.Tick += (_, _) =>
            {
                _saveDebounceTimer.Stop();
                SaveNow();
            };

            _isLoading = true;
            _notesData = _notesService.Load();
            NoteTextBox.FontSize = Math.Clamp(_notesData.FontSize, 8.5, 16.0);
            WordWrapToggle.IsChecked = _notesData.WordWrap;
            ApplyWordWrapSetting(_notesData.WordWrap);

            if (!string.IsNullOrWhiteSpace(_notesData.ActiveFilePath) && File.Exists(_notesData.ActiveFilePath))
            {
                try
                {
                    _activeFilePath = _notesData.ActiveFilePath;
                    NoteTextBox.Text = File.ReadAllText(_activeFilePath);
                    _isExternalDirty = false;
                }
                catch
                {
                    _activeFilePath = null;
                    NoteTextBox.Text = _notesData.Content;
                }
            }
            else
            {
                _activeFilePath = null;
                NoteTextBox.Text = _notesData.Content;
            }

            _isLoading = false;
            UpdateNotePlaceholder();
            UpdateHeaderAndStatus(isSavingPending: false);
            UpdateCursorStatus();
            UpdateUndoRedoButtons();
        }

        private void UpdateNotePlaceholder()
        {
            NotePlaceholderText.Visibility = string.IsNullOrEmpty(NoteTextBox.Text)
                ? Visibility.Visible
                : Visibility.Collapsed;
        }

        private static readonly System.Windows.Media.Brush BoxedSurfaceBg = FreezeBrush(System.Windows.Media.Color.FromArgb(0x0A, 0xFF, 0xFF, 0xFF));
        private static readonly System.Windows.Media.Brush BoxedSurfaceBorder = FreezeBrush(System.Windows.Media.Color.FromArgb(0x1A, 0xFF, 0xFF, 0xFF));
        private string _viewStyle = "Minimal";

        private static System.Windows.Media.SolidColorBrush FreezeBrush(System.Windows.Media.Color c)
        {
            var b = new System.Windows.Media.SolidColorBrush(c);
            b.Freeze();
            return b;
        }

        public void SetViewStyle(string? style)
        {
            _viewStyle = style switch
            {
                "Boxed" => "Boxed",
                "FocusClean" => "FocusClean",
                _ => "Minimal"
            };

            if (_viewStyle == "Boxed")
            {
                HeaderDivider.Visibility = Visibility.Collapsed;
                NoteEditorSurface.Background = BoxedSurfaceBg;
                NoteEditorSurface.BorderBrush = BoxedSurfaceBorder;
                NoteEditorSurface.BorderThickness = new Thickness(1);
                NoteEditorSurface.Padding = new Thickness(5, 3, 5, 3);
                NoteEditorSurface.MinHeight = 52;
                StatusBarGrid.Visibility = Visibility.Visible;
            }
            else if (_viewStyle == "FocusClean")
            {
                HeaderDivider.Visibility = Visibility.Visible;
                NoteEditorSurface.Background = System.Windows.Media.Brushes.Transparent;
                NoteEditorSurface.BorderBrush = System.Windows.Media.Brushes.Transparent;
                NoteEditorSurface.BorderThickness = new Thickness(0);
                NoteEditorSurface.Padding = new Thickness(0);
                NoteEditorSurface.MinHeight = 68;
                StatusBarGrid.Visibility = Visibility.Collapsed;
            }
            else
            {
                HeaderDivider.Visibility = Visibility.Visible;
                NoteEditorSurface.Background = System.Windows.Media.Brushes.Transparent;
                NoteEditorSurface.BorderBrush = System.Windows.Media.Brushes.Transparent;
                NoteEditorSurface.BorderThickness = new Thickness(0);
                NoteEditorSurface.Padding = new Thickness(0);
                NoteEditorSurface.MinHeight = 57;
                StatusBarGrid.Visibility = Visibility.Visible;
            }
        }

        public void SaveNow()
        {
            _saveDebounceTimer.Stop();
            _notesData.Content = NoteTextBox.Text;
            _notesData.ActiveFilePath = _activeFilePath;
            _notesData.WordWrap = WordWrapToggle.IsChecked == true;
            _notesData.FontSize = NoteTextBox.FontSize;
            _notesService.Save(_notesData);
            UpdateHeaderAndStatus(isSavingPending: false);
        }

        public void NewDocument()
        {
            _saveDebounceTimer.Stop();
            _isLoading = true;
            _activeFilePath = null;
            _isExternalDirty = false;
            NoteTextBox.Clear();
            _isLoading = false;
            UpdateNotePlaceholder();
            SaveNow();
            UpdateCursorStatus();
            UpdateUndoRedoButtons();
            if (IsFindBarOpen) RefreshFindMatches(moveSelection: false);
            NoteTextBox.Focus();
        }

        public void OpenDocument() => RunWithBrowseGuard(() =>
        {
            var dlg = new OpenFileDialog
            {
                Title = "Buka file teks",
                Filter = "File Teks (*.txt;*.md;*.log;*.json;*.csv)|*.txt;*.md;*.log;*.json;*.csv|Semua File (*.*)|*.*",
                CheckFileExists = true
            };

            if (dlg.ShowDialog() == true)
            {
                LoadExternalFile(dlg.FileName);
            }
        });

        public void LoadExternalFile(string filePath)
        {
            if (string.IsNullOrWhiteSpace(filePath) || !File.Exists(filePath)) return;

            try
            {
                string content = File.ReadAllText(filePath);
                _isLoading = true;
                _activeFilePath = filePath;
                _isExternalDirty = false;
                NoteTextBox.Text = content;
                NoteTextBox.CaretIndex = 0;
                _isLoading = false;
                UpdateNotePlaceholder();
                SaveNow();
                UpdateCursorStatus();
                UpdateUndoRedoButtons();
                if (IsFindBarOpen) RefreshFindMatches(moveSelection: false);
                SaveStatusText.Text = "File dimuat";
                NoteTextBox.Focus();
            }
            catch
            {
                SaveStatusText.Text = "Gagal buka file";
            }
        }

        public bool SaveDocument(bool forceSaveAs = false)
        {
            if (!forceSaveAs && !string.IsNullOrWhiteSpace(_activeFilePath))
            {
                return WriteToExternalFile(_activeFilePath);
            }

            bool saved = false;
            RunWithBrowseGuard(() =>
            {
                var dlg = new SaveFileDialog
                {
                    Title = "Simpan file teks",
                    Filter = "Text Document (*.txt)|*.txt|Markdown (*.md)|*.md|Semua File (*.*)|*.*",
                    DefaultExt = ".txt",
                    AddExtension = true,
                    FileName = string.IsNullOrWhiteSpace(_activeFilePath)
                        ? "catatan.txt"
                        : Path.GetFileName(_activeFilePath)
                };

                if (dlg.ShowDialog() == true)
                {
                    saved = WriteToExternalFile(dlg.FileName);
                }
            });
            return saved;
        }

        private bool WriteToExternalFile(string path)
        {
            try
            {
                File.WriteAllText(path, NoteTextBox.Text);
                _activeFilePath = path;
                _isExternalDirty = false;
                SaveNow();
                SaveStatusText.Text = "Tersimpan ke file";
                return true;
            }
            catch
            {
                SaveStatusText.Text = "Gagal simpan file";
                return false;
            }
        }

        public void OpenFindBar()
        {
            EditorToolbarGrid.Visibility = Visibility.Collapsed;
            FindBarGrid.Visibility = Visibility.Visible;

            if (!string.IsNullOrEmpty(NoteTextBox.SelectedText) &&
                !NoteTextBox.SelectedText.Contains('\n') &&
                !NoteTextBox.SelectedText.Contains('\r'))
            {
                FindTextBox.Text = NoteTextBox.SelectedText;
            }

            FindPlaceholderText.Visibility = string.IsNullOrEmpty(FindTextBox.Text) ? Visibility.Visible : Visibility.Collapsed;
            RefreshFindMatches(moveSelection: false);
            FindTextBox.Focus();
            FindTextBox.SelectAll();
        }

        public void CloseFindBar()
        {
            FindBarGrid.Visibility = Visibility.Collapsed;
            EditorToolbarGrid.Visibility = Visibility.Visible;
            NoteTextBox.Focus();
        }

        public void FindNext(bool backward = false)
        {
            var matches = FindAllMatches(FindTextBox.Text);
            if (matches.Count == 0)
            {
                FindMatchText.Text = string.IsNullOrEmpty(FindTextBox.Text) ? string.Empty : "0/0";
                return;
            }

            int len = FindTextBox.Text.Length;
            int chosenIdx;
            if (!backward)
            {
                int searchFrom = NoteTextBox.SelectionStart + NoteTextBox.SelectionLength;
                chosenIdx = matches.FindIndex(pos => pos >= searchFrom);
                if (chosenIdx < 0) chosenIdx = 0;
            }
            else
            {
                int searchBefore = NoteTextBox.SelectionStart;
                chosenIdx = matches.FindLastIndex(pos => pos < searchBefore);
                if (chosenIdx < 0) chosenIdx = matches.Count - 1;
            }

            int matchPos = matches[chosenIdx];
            NoteTextBox.Select(matchPos, len);
            int line = NoteTextBox.GetLineIndexFromCharacterIndex(matchPos);
            if (line >= 0) NoteTextBox.ScrollToLine(line);
            FindMatchText.Text = $"{chosenIdx + 1}/{matches.Count}";
        }

        private List<int> FindAllMatches(string query)
        {
            var result = new List<int>();
            if (string.IsNullOrEmpty(query) || string.IsNullOrEmpty(NoteTextBox.Text))
            {
                return result;
            }

            int idx = 0;
            while ((idx = NoteTextBox.Text.IndexOf(query, idx, StringComparison.OrdinalIgnoreCase)) >= 0)
            {
                result.Add(idx);
                idx += query.Length;
            }
            return result;
        }

        private void RefreshFindMatches(bool moveSelection)
        {
            string query = FindTextBox.Text;
            FindPlaceholderText.Visibility = string.IsNullOrEmpty(query) ? Visibility.Visible : Visibility.Collapsed;

            if (string.IsNullOrEmpty(query))
            {
                FindMatchText.Text = string.Empty;
                return;
            }

            var matches = FindAllMatches(query);
            if (matches.Count == 0)
            {
                FindMatchText.Text = "0/0";
                return;
            }

            if (moveSelection)
            {
                int caret = NoteTextBox.SelectionStart;
                int chosenIdx = matches.FindIndex(pos => pos >= caret);
                if (chosenIdx < 0) chosenIdx = 0;
                NoteTextBox.Select(matches[chosenIdx], query.Length);
                int line = NoteTextBox.GetLineIndexFromCharacterIndex(matches[chosenIdx]);
                if (line >= 0) NoteTextBox.ScrollToLine(line);
                FindMatchText.Text = $"{chosenIdx + 1}/{matches.Count}";
            }
            else
            {
                int activeIdx = matches.IndexOf(NoteTextBox.SelectionStart);
                FindMatchText.Text = activeIdx >= 0 ? $"{activeIdx + 1}/{matches.Count}" : $"0/{matches.Count}";
            }
        }

        public void InsertTimestamp()
        {
            string stamp = DateTime.Now.ToString("HH:mm dd/MM/yyyy");
            int caret = NoteTextBox.SelectionStart;
            NoteTextBox.SelectedText = stamp;
            NoteTextBox.SelectionStart = caret + stamp.Length;
            NoteTextBox.SelectionLength = 0;
            NoteTextBox.Focus();
        }

        private void RunWithBrowseGuard(Action action)
        {
            try
            {
                BrowseStateChanged?.Invoke(true);
                action();
            }
            catch
            {
                // Ignore dialog cancellation errors cleanly
            }
            finally
            {
                BrowseStateChanged?.Invoke(false);
            }
        }

        private void ApplyWordWrapSetting(bool wrap)
        {
            if (NoteTextBox == null) return;
            NoteTextBox.TextWrapping = wrap ? TextWrapping.Wrap : TextWrapping.NoWrap;
            NoteTextBox.HorizontalScrollBarVisibility = wrap ? ScrollBarVisibility.Disabled : ScrollBarVisibility.Auto;
        }

        private void UpdateHeaderAndStatus(bool isSavingPending)
        {
            if (string.IsNullOrWhiteSpace(_activeFilePath))
            {
                FileTitleText.Text = "Catatan";
                FileTitleText.ToolTip = "Catatan tersimpan otomatis ke notes.json";
                SaveStatusText.Text = isSavingPending ? "Menyimpan..." : "Tersimpan otomatis";
            }
            else
            {
                string fileName = Path.GetFileName(_activeFilePath);
                FileTitleText.Text = _isExternalDirty ? $"*{fileName}" : fileName;
                FileTitleText.ToolTip = _activeFilePath;
                SaveStatusText.Text = _isExternalDirty ? "Belum disimpan (Ctrl+S)" : "Tersimpan ke file";
            }
        }

        private void UpdateCursorStatus()
        {
            string text = NoteTextBox.Text;
            int length = text.Length;
            int caret = Math.Clamp(NoteTextBox.CaretIndex, 0, length);
            int lineIdx = length == 0 ? 0 : Math.Max(0, NoteTextBox.GetLineIndexFromCharacterIndex(caret));
            int lineStart = length == 0 ? 0 : NoteTextBox.GetCharacterIndexFromLineIndex(lineIdx);
            int col = Math.Max(0, caret - lineStart) + 1;
            int totalLines = Math.Max(1, NoteTextBox.LineCount);
            CursorStatusText.Text = $"Ln {lineIdx + 1}, Kol {col} • {totalLines} brs • {length} kar";
        }

        private void UpdateUndoRedoButtons()
        {
            UndoButton.IsEnabled = NoteTextBox.CanUndo;
            RedoButton.IsEnabled = NoteTextBox.CanRedo;
        }

        private void AdjustZoom(double delta, bool reset = false)
        {
            double next = reset ? DefaultFontSize : Math.Clamp(NoteTextBox.FontSize + delta, 8.5, 16.0);
            NoteTextBox.FontSize = next;
            _notesData.FontSize = next;
            int pct = (int)Math.Round(next / DefaultFontSize * 100.0);
            SaveStatusText.Text = $"Zoom {pct}%";
            _saveDebounceTimer.Stop();
            _saveDebounceTimer.Start();
        }

        private void NoteTextBox_TextChanged(object sender, TextChangedEventArgs e)
        {
            UpdateNotePlaceholder();
            if (_isLoading) return;
            if (!string.IsNullOrWhiteSpace(_activeFilePath))
            {
                _isExternalDirty = true;
            }
            UpdateHeaderAndStatus(isSavingPending: true);
            UpdateCursorStatus();
            UpdateUndoRedoButtons();
            if (IsFindBarOpen) RefreshFindMatches(moveSelection: false);
            _saveDebounceTimer.Stop();
            _saveDebounceTimer.Start();
        }

        private void NoteTextBox_SelectionChanged(object sender, RoutedEventArgs e)
        {
            if (_isLoading) return;
            UpdateCursorStatus();
        }

        private void UserControl_PreviewKeyDown(object sender, KeyEventArgs e)
        {
            bool ctrl = (Keyboard.Modifiers & ModifierKeys.Control) == ModifierKeys.Control;
            bool shift = (Keyboard.Modifiers & ModifierKeys.Shift) == ModifierKeys.Shift;

            if (ctrl)
            {
                switch (e.Key)
                {
                    case Key.N:
                        NewDocument();
                        e.Handled = true;
                        return;
                    case Key.O:
                        OpenDocument();
                        e.Handled = true;
                        return;
                    case Key.S:
                        SaveDocument(forceSaveAs: shift);
                        e.Handled = true;
                        return;
                    case Key.F:
                        OpenFindBar();
                        e.Handled = true;
                        return;
                    case Key.OemPlus:
                    case Key.Add:
                        AdjustZoom(+1.0);
                        e.Handled = true;
                        return;
                    case Key.OemMinus:
                    case Key.Subtract:
                        AdjustZoom(-1.0);
                        e.Handled = true;
                        return;
                    case Key.D0:
                    case Key.NumPad0:
                        AdjustZoom(0, reset: true);
                        e.Handled = true;
                        return;
                }
            }
            else if (e.Key == Key.F3 && !string.IsNullOrEmpty(FindTextBox.Text))
            {
                FindNext(backward: shift);
                e.Handled = true;
            }
            else if (e.Key == Key.F5)
            {
                InsertTimestamp();
                e.Handled = true;
            }
            else if (e.Key == Key.Escape && IsFindBarOpen)
            {
                CloseFindBar();
                e.Handled = true;
            }
        }

        private void FindTextBox_TextChanged(object sender, TextChangedEventArgs e) => RefreshFindMatches(moveSelection: true);

        private void FindTextBox_PreviewKeyDown(object sender, KeyEventArgs e)
        {
            bool shift = (Keyboard.Modifiers & ModifierKeys.Shift) == ModifierKeys.Shift;
            if (e.Key == Key.Enter)
            {
                FindNext(backward: shift);
                e.Handled = true;
            }
            else if (e.Key == Key.Escape)
            {
                CloseFindBar();
                e.Handled = true;
            }
        }

        private void NewButton_Click(object sender, RoutedEventArgs e) => NewDocument();
        private void OpenButton_Click(object sender, RoutedEventArgs e) => OpenDocument();
        private void SaveButton_Click(object sender, RoutedEventArgs e) =>
            SaveDocument(forceSaveAs: (Keyboard.Modifiers & ModifierKeys.Shift) == ModifierKeys.Shift);
        private void UndoButton_Click(object sender, RoutedEventArgs e)
        {
            if (NoteTextBox.CanUndo)
            {
                NoteTextBox.Undo();
                UpdateUndoRedoButtons();
            }
        }
        private void RedoButton_Click(object sender, RoutedEventArgs e)
        {
            if (NoteTextBox.CanRedo)
            {
                NoteTextBox.Redo();
                UpdateUndoRedoButtons();
            }
        }
        private void FindToggleButton_Click(object sender, RoutedEventArgs e)
        {
            if (IsFindBarOpen) CloseFindBar();
            else OpenFindBar();
        }
        private void FindPrevButton_Click(object sender, RoutedEventArgs e) => FindNext(backward: true);
        private void FindNextButton_Click(object sender, RoutedEventArgs e) => FindNext(backward: false);
        private void CloseFindButton_Click(object sender, RoutedEventArgs e) => CloseFindBar();

        private void WordWrapToggle_Changed(object sender, RoutedEventArgs e)
        {
            if (_isLoading || NoteTextBox == null) return;
            bool wrap = WordWrapToggle.IsChecked == true;
            ApplyWordWrapSetting(wrap);
            _notesData.WordWrap = wrap;
            _saveDebounceTimer.Stop();
            _saveDebounceTimer.Start();
            UpdateCursorStatus();
        }

        private void CopyButton_Click(object sender, RoutedEventArgs e)
        {
            if (!string.IsNullOrEmpty(NoteTextBox.Text))
            {
                Clipboard.SetText(NoteTextBox.Text);
                SaveStatusText.Text = "Semua teks disalin";
            }
        }

        private void InsertTimestampMenu_Click(object sender, RoutedEventArgs e) => InsertTimestamp();
        private void EditorContextMenu_Opened(object sender, RoutedEventArgs e) => BrowseStateChanged?.Invoke(true);
        private void EditorContextMenu_Closed(object sender, RoutedEventArgs e) => BrowseStateChanged?.Invoke(false);
    }
}
