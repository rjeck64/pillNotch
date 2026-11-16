using System;
using System.Collections.Specialized;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using PillNotch.Services;

namespace PillNotch.Views
{
    public partial class NotificationsView : UserControl
    {
        private static readonly Brush ActiveDotBrush = FreezeBrush(Color.FromRgb(0x34, 0xD3, 0x99));
        private static readonly Brush WarningDotBrush = FreezeBrush(Color.FromRgb(0xF5, 0x9E, 0x0B));
        private static readonly Brush UnreadBadgeBgBrush = FreezeBrush(Color.FromArgb(0x20, 0x60, 0xA5, 0xFA));
        private static readonly Brush UnreadBadgeFgBrush = FreezeBrush(Color.FromRgb(0x93, 0xC5, 0xFD));
        private static readonly Brush ReadBadgeBgBrush = FreezeBrush(Color.FromArgb(0x14, 0xFF, 0xFF, 0xFF));
        private static readonly Brush ReadBadgeFgBrush = FreezeBrush(Color.FromRgb(0x94, 0xA3, 0xB8));

        public static readonly DependencyProperty ViewStyleProperty = DependencyProperty.Register(
            nameof(ViewStyle),
            typeof(string),
            typeof(NotificationsView),
            new PropertyMetadata("Frameless"));

        public string ViewStyle
        {
            get => (string)GetValue(ViewStyleProperty);
            set => SetValue(ViewStyleProperty, value);
        }

        private readonly NotificationListenerService _notificationService;

        public bool IsPointerOverList =>
            NotifScrollViewer.Visibility == Visibility.Visible &&
            NotifScrollViewer.ScrollableHeight > 0 &&
            NotifScrollViewer.IsMouseOver;

        public NotificationsView() : this(new NotificationListenerService())
        {
        }

        public NotificationsView(NotificationListenerService notificationService)
        {
            InitializeComponent();
            _notificationService = notificationService;
            NotifItemsControl.ItemsSource = _notificationService.RecentNotifications;

            _notificationService.RecentNotifications.CollectionChanged += RecentNotifications_CollectionChanged;
            _notificationService.StatusChanged += (_, _) => Dispatcher.BeginInvoke(RefreshViewState);
            _notificationService.UnreadCountChanged += _ => Dispatcher.BeginInvoke(RefreshViewState);

            RefreshViewState();
        }

        public void SetViewStyle(string? style)
        {
            string normalized = style switch
            {
                "Compact" => "Compact",
                "Cards" => "Cards",
                _ => "Frameless"
            };
            ViewStyle = normalized;
        }

        private static SolidColorBrush FreezeBrush(Color color)
        {
            var b = new SolidColorBrush(color);
            b.Freeze();
            return b;
        }

        private void RecentNotifications_CollectionChanged(object? sender, NotifyCollectionChangedEventArgs e)
        {
            RefreshViewState();
        }

        public void RefreshViewState()
        {
            int total = _notificationService.RecentNotifications.Count;
            int unread = _notificationService.UnreadCount;
            bool hasItems = total > 0;

            EmptyStatePanel.Visibility = hasItems ? Visibility.Collapsed : Visibility.Visible;
            NotifScrollViewer.Visibility = hasItems ? Visibility.Visible : Visibility.Collapsed;

            ClearNotifsButton.Visibility = hasItems ? Visibility.Visible : Visibility.Collapsed;
            MarkReadButton.Visibility = unread > 0 ? Visibility.Visible : Visibility.Collapsed;

            if (unread > 0)
            {
                HeaderCountBadge.Visibility = Visibility.Visible;
                HeaderCountBadge.Background = UnreadBadgeBgBrush;
                HeaderCountText.Foreground = UnreadBadgeFgBrush;
                HeaderCountText.Text = $"{unread} baru";
            }
            else if (total > 0)
            {
                HeaderCountBadge.Visibility = Visibility.Visible;
                HeaderCountBadge.Background = ReadBadgeBgBrush;
                HeaderCountText.Foreground = ReadBadgeFgBrush;
                HeaderCountText.Text = total.ToString();
            }
            else
            {
                HeaderCountBadge.Visibility = Visibility.Collapsed;
            }

            ListenerStatusDot.Fill = _notificationService.IsListening ? ActiveDotBrush : WarningDotBrush;
            ListenerStatusDot.ToolTip = _notificationService.StatusMessage;

            if (!_notificationService.IsListening && !string.IsNullOrWhiteSpace(_notificationService.StatusMessage))
            {
                EmptyStatusText.Text = _notificationService.StatusMessage;
                OpenPermSettingsButton.Visibility = Visibility.Visible;
            }
            else
            {
                EmptyStatusText.Text = "WhatsApp, Discord, sistem & Timer muncul di sini";
                OpenPermSettingsButton.Visibility = Visibility.Collapsed;
            }
        }

        private void NotificationRow_MouseLeftButtonDown(object sender, MouseButtonEventArgs e)
        {
            if (sender is FrameworkElement fe && fe.DataContext is NotchNotificationItem item)
            {
                _notificationService.MarkAsRead(item);
            }
        }

        private void DismissRowButton_Click(object sender, RoutedEventArgs e)
        {
            e.Handled = true;
            if (sender is FrameworkElement fe && fe.DataContext is NotchNotificationItem item)
            {
                _notificationService.RemoveNotification(item);
            }
        }

        private void MarkReadButton_Click(object sender, RoutedEventArgs e)
        {
            _notificationService.MarkAllAsRead();
        }

        private void ClearNotifsButton_Click(object sender, RoutedEventArgs e)
        {
            _notificationService.ClearHistory();
        }

        private void OpenPermSettingsButton_Click(object sender, RoutedEventArgs e)
        {
            NotificationListenerService.OpenWindowsNotificationSettings();
        }
    }
}
