#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace pn {

struct NotificationItem {
    std::string id;
    uint32_t osId = 0;
    int64_t dbId = 0;
    std::string appName;
    std::string appId;
    std::string title;
    std::string body;
    std::string timeText;
    std::string imagePath;
    bool imageHintCropCircle = false;
    int64_t timestampFileTime = 0;
    bool isRead = false;
    bool fromDbFallback = false;
};

class NotificationListenerService {
public:
    NotificationListenerService() = default;
    ~NotificationListenerService();

    NotificationListenerService(const NotificationListenerService&) = delete;
    NotificationListenerService& operator=(const NotificationListenerService&) = delete;

    void Initialize(HWND notifyHwnd, UINT msgListChanged, UINT msgPopup, bool initialEnabled = true);
    void Shutdown();

    void SetEnabled(bool enabled);
    std::vector<NotificationItem> Notifications() const;
    int UnreadCount() const;
    bool IsSupported() const;

    void Dismiss(const std::string& id);
    void ClearAll();
    void MarkRead(const std::string& id);
    void MarkAllRead();

    void TriggerTestNotification();
    void PublishInternalNotification(const std::string& appName, const std::string& title, const std::string& body);

private:
    struct Impl;
    Impl* _impl = nullptr;
};

} // namespace pn
