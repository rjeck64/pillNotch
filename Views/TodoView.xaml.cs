using System;
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using PillNotch.Services;

namespace PillNotch.Views
{
    public sealed class TodoDisplayItem : INotifyPropertyChanged
    {
        private string _title = string.Empty;
        private bool _isDone;
        private bool _isEditing;
        private string _editText = string.Empty;

        public string Id { get; init; } = Guid.NewGuid().ToString("N");
        public DateTimeOffset CreatedAt { get; init; } = DateTimeOffset.Now;
        public DateTimeOffset? CompletedAt { get; set; }

        public string Title
        {
            get => _title;
            set { if (_title != value) { _title = value; OnPropertyChanged(); } }
        }

        public bool IsDone
        {
            get => _isDone;
            set { if (_isDone != value) { _isDone = value; OnPropertyChanged(); } }
        }

        public bool IsEditing
        {
            get => _isEditing;
            set { if (_isEditing != value) { _isEditing = value; OnPropertyChanged(); } }
        }

        public string EditText
        {
            get => _editText;
            set { if (_editText != value) { _editText = value; OnPropertyChanged(); } }
        }

        public TodoItemRecord ToRecord() => new()
        {
            Id = Id,
            Title = Title,
            IsDone = IsDone,
            CreatedAt = CreatedAt,
            CompletedAt = CompletedAt
        };

        public event PropertyChangedEventHandler? PropertyChanged;

        private void OnPropertyChanged([CallerMemberName] string? propName = null) =>
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propName));
    }

    public partial class TodoView : UserControl
    {
        private const double FallbackProgressTrackWidth = 338.0;
        private static readonly Brush ActiveProgressBrush = FreezeBrush(Color.FromRgb(0x60, 0xA5, 0xFA));
        private static readonly Brush CompleteProgressBrush = FreezeBrush(Color.FromRgb(0x34, 0xD3, 0x99));
        private static readonly Brush MutedStatsBrush = FreezeBrush(Color.FromArgb(0x7A, 0xFF, 0xFF, 0xFF));
        private static readonly Brush CompleteStatsBrush = FreezeBrush(Color.FromRgb(0xA7, 0xF3, 0xD0));

        public static readonly DependencyProperty ViewStyleProperty = DependencyProperty.Register(
            nameof(ViewStyle),
            typeof(string),
            typeof(TodoView),
            new PropertyMetadata("Frameless"));

        public string ViewStyle
        {
            get => (string)GetValue(ViewStyleProperty);
            set => SetValue(ViewStyleProperty, value);
        }

        private readonly ObservableCollection<TodoDisplayItem> _items = new();
        private readonly TodoService _todoService;

        public event Action<int>? ActiveCountChanged;

        public int ActiveCount => _items.Count(i => !i.IsDone);
        public int CompletedCount => _items.Count(i => i.IsDone);
        public int TotalCount => _items.Count;
        public bool IsPointerOverList =>
            TodoScrollViewer.Visibility == Visibility.Visible &&
            TodoScrollViewer.ScrollableHeight > 0 &&
            TodoScrollViewer.IsMouseOver;

        public TodoView() : this(null)
        {
        }

        public TodoView(string? storageDirectory)
        {
            InitializeComponent();
            _todoService = new TodoService(storageDirectory);
            TodoItemsControl.ItemsSource = _items;

            var loaded = _todoService.Load();
            foreach (var rec in loaded.Items.OrderBy(r => r.IsDone))
            {
                if (string.IsNullOrWhiteSpace(rec.Title)) continue;
                _items.Add(new TodoDisplayItem
                {
                    Id = string.IsNullOrWhiteSpace(rec.Id) ? Guid.NewGuid().ToString("N") : rec.Id,
                    Title = rec.Title.Trim(),
                    IsDone = rec.IsDone,
                    CreatedAt = rec.CreatedAt,
                    CompletedAt = rec.CompletedAt
                });
            }

            UpdateSummaryAndNotify();
        }

        public void SetViewStyle(string? style)
        {
            string normalized = style switch
            {
                "ProgressFooter" => "ProgressFooter",
                "CompactFocus" => "CompactFocus",
                _ => "Frameless"
            };
            ViewStyle = normalized;

            bool isFooter = normalized == "ProgressFooter";
            if (isFooter)
            {
                Grid.SetRow(TodoFooterGrid, 3);
                Grid.SetColumn(TodoFooterGrid, 0);
                Grid.SetColumnSpan(TodoFooterGrid, 2);
                TodoFooterGrid.HorizontalAlignment = HorizontalAlignment.Stretch;
                TodoFooterGrid.Margin = new Thickness(3, 3, 3, 0);
                Grid.SetColumnSpan(TodoInputBorder, 2);
                FooterMiniBarTrack.Visibility = Visibility.Visible;
                TodoProgressTrack.Height = 1;
                TodoProgressFill.Visibility = Visibility.Collapsed;
                TodoListContainer.MinHeight = 46;
                TodoListContainer.MaxHeight = 52;
            }
            else
            {
                Grid.SetRow(TodoFooterGrid, 0);
                Grid.SetColumn(TodoFooterGrid, 1);
                Grid.SetColumnSpan(TodoFooterGrid, 1);
                TodoFooterGrid.HorizontalAlignment = HorizontalAlignment.Right;
                TodoFooterGrid.Margin = new Thickness(5, 0, 2, 3);
                Grid.SetColumnSpan(TodoInputBorder, 1);
                FooterMiniBarTrack.Visibility = Visibility.Collapsed;
                TodoProgressTrack.Height = 1.5;
                TodoProgressFill.Visibility = Visibility.Visible;
                TodoListContainer.MinHeight = 62;
                TodoListContainer.MaxHeight = 66;
            }

            int total = _items.Count;
            int done = _items.Count(i => i.IsDone);
            UpdateProgressBarVisual(total == 0 ? 0.0 : (double)done / total, total > 0 && done == total);
        }

        private static SolidColorBrush FreezeBrush(Color color)
        {
            var brush = new SolidColorBrush(color);
            brush.Freeze();
            return brush;
        }

        public void SaveNow()
        {
            foreach (var editing in _items.Where(i => i.IsEditing).ToList())
            {
                CommitEditItem(editing, persist: false);
            }
            _todoService.Save(_items.Select(i => i.ToRecord()));
        }

        public TodoDisplayItem? AddTask(string rawTitle)
        {
            string trimmed = rawTitle.Trim();
            if (string.IsNullOrWhiteSpace(trimmed)) return null;

            CommitAnyActiveEdit(persist: false);

            var item = new TodoDisplayItem
            {
                Title = trimmed,
                IsDone = false,
                CreatedAt = DateTimeOffset.Now
            };

            // Insert just above completed items so active tasks stay grouped at top
            int firstDoneIdx = FindFirstCompletedIndex();
            if (firstDoneIdx >= 0)
            {
                _items.Insert(firstDoneIdx, item);
            }
            else
            {
                _items.Add(item);
            }

            PersistAndRefresh();
            return item;
        }

        public void SetTaskDone(TodoDisplayItem item, bool isDone)
        {
            if (item.IsEditing)
            {
                CommitEditItem(item, persist: false);
            }

            item.IsDone = isDone;
            item.CompletedAt = isDone ? DateTimeOffset.Now : null;
            ReorderByCompletion();
            PersistAndRefresh();
        }

        public void EditTaskTitle(TodoDisplayItem item, string newTitle)
        {
            string trimmed = newTitle.Trim();
            if (!string.IsNullOrWhiteSpace(trimmed))
            {
                item.Title = trimmed;
            }
            item.IsEditing = false;
            PersistAndRefresh();
        }

        public void DeleteTask(TodoDisplayItem item)
        {
            if (_items.Remove(item))
            {
                PersistAndRefresh();
            }
        }

        public void ClearCompletedTasks()
        {
            bool removed = false;
            for (int i = _items.Count - 1; i >= 0; i--)
            {
                if (_items[i].IsDone)
                {
                    _items.RemoveAt(i);
                    removed = true;
                }
            }

            if (removed)
            {
                PersistAndRefresh();
            }
        }

        private int FindFirstCompletedIndex()
        {
            for (int i = 0; i < _items.Count; i++)
            {
                if (_items[i].IsDone) return i;
            }
            return -1;
        }

        private void ReorderByCompletion()
        {
            var ordered = _items.Where(i => !i.IsDone).Concat(_items.Where(i => i.IsDone)).ToList();
            for (int targetIdx = 0; targetIdx < ordered.Count; targetIdx++)
            {
                int currentIdx = _items.IndexOf(ordered[targetIdx]);
                if (currentIdx != targetIdx)
                {
                    _items.Move(currentIdx, targetIdx);
                }
            }
        }

        private void PersistAndRefresh()
        {
            _todoService.Save(_items.Select(i => i.ToRecord()));
            UpdateSummaryAndNotify();
        }

        private void UpdateSummaryAndNotify()
        {
            int total = _items.Count;
            int done = _items.Count(i => i.IsDone);
            int active = total - done;

            EmptyStatePanel.Visibility = total == 0 ? Visibility.Visible : Visibility.Collapsed;
            TodoScrollViewer.Visibility = total > 0 ? Visibility.Visible : Visibility.Collapsed;
            TodoFooterGrid.Visibility = total > 0 ? Visibility.Visible : Visibility.Collapsed;

            bool allDone = total > 0 && done == total;
            TodoStatsText.Text = total == 0
                ? "0 tugas"
                : $"{done}/{total} selesai";
            TodoStatsText.Foreground = allDone ? CompleteStatsBrush : MutedStatsBrush;

            double ratio = total == 0 ? 0.0 : (double)done / total;
            UpdateProgressBarVisual(ratio, allDone);

            ClearCompletedButton.IsEnabled = done > 0;
            ClearCompletedButton.Visibility = done > 0 ? Visibility.Visible : Visibility.Collapsed;
            ClearCompletedButton.Content = done > 0 ? $"Bersihkan ({done})" : "Bersihkan";

            ActiveCountChanged?.Invoke(active);
        }

        private void UpdateProgressBarVisual(double ratio, bool allDone)
        {
            double trackW = TodoProgressTrack.ActualWidth > 0 ? TodoProgressTrack.ActualWidth : FallbackProgressTrackWidth;
            TodoProgressFill.Width = Math.Round(trackW * ratio, 1);
            TodoProgressFill.Background = allDone
                ? CompleteProgressBrush
                : ActiveProgressBrush;

            FooterMiniBarFill.Width = Math.Round(56.0 * ratio, 1);
            FooterMiniBarFill.Background = TodoProgressFill.Background;
        }

        private void TodoProgressTrack_SizeChanged(object sender, SizeChangedEventArgs e)
        {
            int total = _items.Count;
            int done = _items.Count(i => i.IsDone);
            double ratio = total == 0 ? 0.0 : (double)done / total;
            UpdateProgressBarVisual(ratio, total > 0 && done == total);
        }

        private void BeginEditItem(TodoDisplayItem item)
        {
            CommitAnyActiveEdit(persist: true);
            item.EditText = item.Title;
            item.IsEditing = true;
        }

        private void CommitAnyActiveEdit(bool persist)
        {
            foreach (var editing in _items.Where(i => i.IsEditing).ToList())
            {
                CommitEditItem(editing, persist);
            }
        }

        private void CommitEditItem(TodoDisplayItem item, bool persist)
        {
            if (!item.IsEditing) return;
            string trimmed = item.EditText.Trim();
            if (!string.IsNullOrWhiteSpace(trimmed))
            {
                item.Title = trimmed;
            }
            item.IsEditing = false;
            if (persist)
            {
                PersistAndRefresh();
            }
        }

        private static void CancelEditItem(TodoDisplayItem item)
        {
            item.IsEditing = false;
            item.EditText = item.Title;
        }

        private void NewTodoTextBox_TextChanged(object sender, TextChangedEventArgs e)
        {
            bool isEmpty = string.IsNullOrEmpty(NewTodoTextBox.Text);
            AddPlaceholderText.Visibility = isEmpty
                ? Visibility.Visible
                : Visibility.Collapsed;
            AddTodoButton.Tag = !isEmpty && !string.IsNullOrWhiteSpace(NewTodoTextBox.Text)
                ? "HasText"
                : null;
        }

        private void NewTodoTextBox_PreviewKeyDown(object sender, KeyEventArgs e)
        {
            if (e.Key == Key.Enter)
            {
                SubmitNewTodoFromInput();
                e.Handled = true;
            }
        }

        private void AddTodoButton_Click(object sender, RoutedEventArgs e) => SubmitNewTodoFromInput();

        private void SubmitNewTodoFromInput()
        {
            if (AddTask(NewTodoTextBox.Text) != null)
            {
                NewTodoTextBox.Clear();
            }
            NewTodoTextBox.Focus();
        }

        private void TodoCheckBox_Click(object sender, RoutedEventArgs e)
        {
            if (sender is CheckBox cb && cb.DataContext is TodoDisplayItem item)
            {
                SetTaskDone(item, cb.IsChecked == true);
            }
        }

        private void TodoTitle_MouseLeftButtonDown(object sender, MouseButtonEventArgs e)
        {
            if (e.ClickCount == 2 && sender is FrameworkElement fe && fe.DataContext is TodoDisplayItem item)
            {
                BeginEditItem(item);
                e.Handled = true;
            }
        }

        private void EditTodoButton_Click(object sender, RoutedEventArgs e)
        {
            if (sender is Button btn && btn.DataContext is TodoDisplayItem item)
            {
                BeginEditItem(item);
            }
        }

        private void DeleteTodoButton_Click(object sender, RoutedEventArgs e)
        {
            if (sender is Button btn && btn.DataContext is TodoDisplayItem item)
            {
                DeleteTask(item);
            }
        }

        private void InlineEditTextBox_IsVisibleChanged(object sender, DependencyPropertyChangedEventArgs e)
        {
            if (sender is TextBox tb && e.NewValue is true)
            {
                Dispatcher.BeginInvoke(DispatcherPriority.Input, new Action(() =>
                {
                    tb.Focus();
                    tb.SelectAll();
                }));
            }
        }

        private void InlineEditTextBox_PreviewKeyDown(object sender, KeyEventArgs e)
        {
            if (sender is TextBox tb && tb.DataContext is TodoDisplayItem item)
            {
                if (e.Key == Key.Enter)
                {
                    CommitEditItem(item, persist: true);
                    e.Handled = true;
                }
                else if (e.Key == Key.Escape)
                {
                    CancelEditItem(item);
                    e.Handled = true;
                }
            }
        }

        private void InlineEditTextBox_LostFocus(object sender, RoutedEventArgs e)
        {
            if (sender is TextBox tb && tb.DataContext is TodoDisplayItem item && item.IsEditing)
            {
                CommitEditItem(item, persist: true);
            }
        }

        private void ClearCompletedButton_Click(object sender, RoutedEventArgs e) => ClearCompletedTasks();
    }
}
