#include "services/NotificationListenerService.hpp"
#include "config/NotchSettings.hpp"
#include "core/JsonLite.hpp"
#include "core/StringUtil.hpp"

#include <shlobj.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <winrt/Windows.UI.Notifications.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <deque>
#include <thread>
#include <unordered_set>

extern "C" {
struct sqlite3;
struct sqlite3_stmt;
int sqlite3_open_v2(const char* filename, sqlite3** ppDb, int flags, const char* zVfs);
int sqlite3_close_v2(sqlite3* db);
int sqlite3_busy_timeout(sqlite3* db, int ms);
int sqlite3_prepare_v2(sqlite3* db, const char* zSql, int nByte, sqlite3_stmt** ppStmt, const char** pzTail);
int sqlite3_step(sqlite3_stmt* pStmt);
int sqlite3_finalize(sqlite3_stmt* pStmt);
const unsigned char* sqlite3_column_text(sqlite3_stmt* pStmt, int iCol);
int sqlite3_column_bytes(sqlite3_stmt* pStmt, int iCol);
long long sqlite3_column_int64(sqlite3_stmt* pStmt, int iCol);
}

namespace pn {

namespace {

constexpr int kSqliteOpenReadOnly = 0x00000001;
constexpr int kSqliteOk = 0;
constexpr int kSqliteRow = 100;
constexpr size_t kMaxDismissedHistory = 150;
constexpr size_t kMaxKnownIds = 256;

std::string DecodeXmlEntities(std::string s) {
    auto replaceAll = [&](const char* from, const char* to) {
        size_t pos = 0;
        size_t flen = std::strlen(from);
        size_t tlen = std::strlen(to);
        while ((pos = s.find(from, pos)) != std::string::npos) {
            s.replace(pos, flen, to);
            pos += tlen;
        }
    };
    replaceAll("&amp;", "&");
    replaceAll("&lt;", "<");
    replaceAll("&gt;", ">");
    replaceAll("&quot;", "\"");
    replaceAll("&apos;", "'");
    replaceAll("&#39;", "'");
    replaceAll("&#10;", " ");
    replaceAll("&#13;", "");
    return TrimAscii(s);
}

void ExtractToastTextsFromXml(const std::string& xml, std::string& outTitle, std::string& outBody) {
    std::vector<std::string> texts;
    size_t pos = 0;
    while (pos < xml.size()) {
        size_t openStart = xml.find("<text", pos);
        if (openStart == std::string::npos) break;
        size_t openEnd = xml.find('>', openStart);
        if (openEnd == std::string::npos) break;
        if (xml[openEnd - 1] == '/') {
            pos = openEnd + 1;
            continue;
        }
        size_t closeStart = xml.find("</text>", openEnd + 1);
        if (closeStart == std::string::npos) break;
        std::string inner = DecodeXmlEntities(xml.substr(openEnd + 1, closeStart - openEnd - 1));
        if (!inner.empty()) {
            texts.push_back(std::move(inner));
        }
        pos = closeStart + 7;
    }

    if (!texts.empty()) {
        outTitle = texts[0];
        std::string body;
        for (size_t i = 1; i < texts.size(); ++i) {
            if (!body.empty()) body += " \xE2\x80\xA2 ";
            body += texts[i];
        }
        outBody = body;
    }
}

std::string MapFriendlyAppName(const std::string& rawId) {
    std::string low = ToLowerAscii(rawId);
    if (low.find("whatsapp") != std::string::npos) return "WhatsApp";
    if (low.find("discord") != std::string::npos) return "Discord";
    if (low.find("spotify") != std::string::npos) return "Spotify";
    if (low.find("telegram") != std::string::npos) return "Telegram";
    if (low.find("msedge") != std::string::npos || low.find("microsoftedge") != std::string::npos) return "Microsoft Edge";
    if (low.find("chrome") != std::string::npos) return "Google Chrome";
    if (low.find("firefox") != std::string::npos) return "Firefox";
    if (low.find("brave") != std::string::npos) return "Brave";
    if (low.find("outlook") != std::string::npos || low.find("officehub") != std::string::npos) return "Outlook";
    if (low.find("teams") != std::string::npos) return "Microsoft Teams";
    if (low.find("slack") != std::string::npos) return "Slack";
    if (low.find("vscode") != std::string::npos || low.find("visualstudiocode") != std::string::npos) return "VS Code";
    if (low.find("windowsstore") != std::string::npos) return "Microsoft Store";
    if (low.find("sechealthui") != std::string::npos) return "Windows Security";

    std::string work = rawId;
    size_t bang = work.rfind('!');
    if (bang != std::string::npos && bang + 1 < work.size()) {
        std::string after = work.substr(bang + 1);
        if (!EqualsIgnoreCaseAscii(after, "app") && !EqualsIgnoreCaseAscii(after, "main")) {
            work = after;
        } else {
            work = work.substr(0, bang);
        }
    }
    size_t slash = work.find_last_of("\\/");
    if (slash != std::string::npos) work = work.substr(slash + 1);
    size_t underscore = work.find('_');
    if (underscore != std::string::npos) work = work.substr(0, underscore);
    size_t dot = work.rfind('.');
    if (dot != std::string::npos && work.size() - dot <= 5) {
        std::string ext = ToLowerAscii(work.substr(dot));
        if (ext == ".exe" || ext == ".app") work = work.substr(0, dot);
    }
    size_t lastDot = work.rfind('.');
    if (lastDot != std::string::npos && lastDot + 1 < work.size()) {
        work = work.substr(lastDot + 1);
    }
    work = TrimAscii(work);
    if (!work.empty() && work[0] >= 'a' && work[0] <= 'z') {
        work[0] = static_cast<char>(work[0] - 'a' + 'A');
    }
    return work.empty() ? "Windows" : work;
}

std::string FormatFileTimeClock(int64_t ftTicks) {
    if (ftTicks <= 0) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%02u:%02u", st.wHour, st.wMinute);
        return buf;
    }
    FILETIME ftUtc{};
    ftUtc.dwLowDateTime = static_cast<DWORD>(ftTicks & 0xFFFFFFFFULL);
    ftUtc.dwHighDateTime = static_cast<DWORD>((static_cast<uint64_t>(ftTicks) >> 32) & 0xFFFFFFFFULL);
    FILETIME ftLocal{};
    SYSTEMTIME st{};
    if (FileTimeToLocalFileTime(&ftUtc, &ftLocal) && FileTimeToSystemTime(&ftLocal, &st)) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%02u:%02u", st.wHour, st.wMinute);
        return buf;
    }
    return "";
}

std::wstring GetWpnFolderPath() {
    wchar_t* localApp = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
        std::wstring dir = std::wstring(localApp) + L"\\Microsoft\\Windows\\Notifications";
        CoTaskMemFree(localApp);
        return dir;
    }
    return {};
}

bool ShouldIgnoreItem(const NotificationItem& item) {
    std::string app = ToLowerAscii(item.appName + " " + item.appId);
    if (app.find("pillnotch") != std::string::npos) return true;
    return TrimAscii(item.title).empty() && TrimAscii(item.body).empty();
}

} // namespace

struct NotificationListenerService::Impl {
    HWND notifyHwnd = nullptr;
    UINT msgListChanged = 0;
    UINT msgPopup = 0;

    mutable std::mutex mutex;
    std::vector<NotificationItem> items;
    std::unordered_set<std::string> knownIds;
    std::unordered_set<std::string> dismissedIds;
    std::deque<std::string> dismissedOrder;
    bool initialSeedDone = false;

    std::atomic<bool> enabled{true};
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> winrtAllowed{false};

    winrt::Windows::UI::Notifications::Management::UserNotificationListener listener{nullptr};
    winrt::event_token changedToken{};
    bool hasListener = false;

    std::wstring wpnDir;
    std::wstring wpnDbPath;
    int64_t lastDbWriteTicks = 0;

    HANDLE stopEvent = nullptr;
    HANDLE wakeEvent = nullptr;
    std::thread watcherThread;

    static std::wstring DismissedFilePath() {
        return NotchSettings::SettingsDirectory() + L"\\dismissed_notifications.json";
    }

    void RecordDismissedIdLocked(const std::string& id) {
        if (id.empty()) return;
        if (dismissedIds.insert(id).second) {
            dismissedOrder.push_back(id);
            while (dismissedOrder.size() > kMaxDismissedHistory) {
                dismissedIds.erase(dismissedOrder.front());
                dismissedOrder.pop_front();
            }
        }
    }

    void LoadDismissedIdsLocked() {
        std::string raw;
        if (!ReadFileUtf8(DismissedFilePath(), raw)) return;
        JsonValue arr;
        if (ParseJson(raw, arr) && arr.IsArray()) {
            for (const auto& v : arr.AsArray()) {
                if (v.IsString() && !v.AsString().empty()) {
                    RecordDismissedIdLocked(v.AsString());
                }
            }
        }
    }

    void SaveDismissedIdsLocked() {
        NotchSettings::EnsureSettingsDirectory();
        JsonValue arr = JsonValue::MakeArray();
        arr.AsArray().reserve(dismissedOrder.size());
        for (const auto& id : dismissedOrder) {
            arr.Push(JsonValue::MakeString(id));
        }
        WriteFileUtf8(DismissedFilePath(), DumpJson(arr, 0));
    }

    void InitializeAsync(bool initialEnabled) {
        enabled.store(initialEnabled);
        {
            std::lock_guard lk(mutex);
            LoadDismissedIdsLocked();
        }
        wpnDir = GetWpnFolderPath();
        if (!wpnDir.empty()) {
            wpnDbPath = wpnDir + L"\\wpndatabase.db";
        }
        stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        watcherThread = std::thread([this]() { WorkerProc(); });
    }

    void Shutdown() {
        stopRequested.store(true);
        if (stopEvent) SetEvent(stopEvent);
        if (wakeEvent) SetEvent(wakeEvent);

        if (watcherThread.joinable()) {
            watcherThread.join();
        }

        winrt::Windows::UI::Notifications::Management::UserNotificationListener localListener{nullptr};
        winrt::event_token tok{};
        bool hadListener = false;
        {
            std::lock_guard lk(mutex);
            localListener = std::move(listener);
            listener = nullptr;
            tok = changedToken;
            hadListener = hasListener;
            hasListener = false;
        }
        if (hadListener && localListener) {
            try { localListener.NotificationChanged(tok); } catch (...) {}
        }

        if (stopEvent) {
            CloseHandle(stopEvent);
            stopEvent = nullptr;
        }
        if (wakeEvent) {
            CloseHandle(wakeEvent);
            wakeEvent = nullptr;
        }
    }

    void EnsureBackendInitialized() {
        bool alreadyTried = false;
        {
            std::lock_guard lk(mutex);
            alreadyTried = hasListener || winrtAllowed.load();
        }
        if (alreadyTried) return;

        try {
            auto l = winrt::Windows::UI::Notifications::Management::UserNotificationListener::Current();
            if (l) {
                auto status = l.RequestAccessAsync().get();
                if (status == winrt::Windows::UI::Notifications::Management::UserNotificationListenerAccessStatus::Allowed) {
                    auto tok = l.NotificationChanged([this](auto&&, auto&&) {
                        if (enabled.load() && !stopRequested.load()) {
                            RefreshFromWinRt(true);
                        }
                    });
                    {
                        std::lock_guard lk(mutex);
                        listener = l;
                        changedToken = tok;
                        hasListener = true;
                        winrtAllowed.store(true);
                    }
                    RefreshFromWinRt(false);
                    return;
                }
            }
        } catch (...) {
            winrtAllowed.store(false);
        }

        RefreshFromDatabase(false);
    }

    void WorkerProc() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);

        bool initialized = false;
        HANDLE dirChange = INVALID_HANDLE_VALUE;

        while (!stopRequested.load()) {
            if (!enabled.load()) {
                if (dirChange != INVALID_HANDLE_VALUE) {
                    FindCloseChangeNotification(dirChange);
                    dirChange = INVALID_HANDLE_VALUE;
                }
                HANDLE waitHandles[2] = { stopEvent, wakeEvent };
                DWORD res = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
                if (res == WAIT_OBJECT_0 || stopRequested.load()) break;
                continue;
            }

            if (!initialized) {
                EnsureBackendInitialized();
                initialized = true;
            }

            if (!winrtAllowed.load() && dirChange == INVALID_HANDLE_VALUE && !wpnDir.empty()) {
                dirChange = FindFirstChangeNotificationW(
                    wpnDir.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
            }

            DWORD waitRes = WAIT_TIMEOUT;
            if (!winrtAllowed.load() && dirChange != INVALID_HANDLE_VALUE) {
                HANDLE handles[3] = { stopEvent, wakeEvent, dirChange };
                waitRes = WaitForMultipleObjects(3, handles, FALSE, 5000);
                if (waitRes == WAIT_OBJECT_0) break;
                if (waitRes == WAIT_OBJECT_0 + 2) {
                    FindNextChangeNotification(dirChange);
                    Sleep(180);
                }
            } else {
                // WinRT push events notify on arrival; 15s lightweight sync handles external dismissals
                HANDLE handles[2] = { stopEvent, wakeEvent };
                waitRes = WaitForMultipleObjects(2, handles, FALSE, 15000);
                if (waitRes == WAIT_OBJECT_0) break;
            }

            if (stopRequested.load() || !enabled.load()) continue;

            if (winrtAllowed.load()) {
                RefreshFromWinRt(false);
            } else {
                WIN32_FILE_ATTRIBUTE_DATA fad{};
                if (!wpnDbPath.empty() && GetFileAttributesExW(wpnDbPath.c_str(), GetFileExInfoStandard, &fad)) {
                    int64_t ticks = (static_cast<int64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
                                    fad.ftLastWriteTime.dwLowDateTime;
                    if (ticks != lastDbWriteTicks) {
                        lastDbWriteTicks = ticks;
                        RefreshFromDatabase(initialSeedDone && waitRes != (WAIT_OBJECT_0 + 1));
                    }
                }
            }
        }

        if (dirChange != INVALID_HANDLE_VALUE) {
            FindCloseChangeNotification(dirChange);
        }
        winrt::uninit_apartment();
    }

    void ApplyScannedList(std::vector<NotificationItem> scanned, bool allowPopup) {
        NotificationItem firstNew{};
        bool hasNewPopup = false;
        bool listChanged = false;

        {
            std::lock_guard lk(mutex);

            std::unordered_set<std::string> prevReadIds;
            for (const auto& existing : items) {
                if (existing.isRead) prevReadIds.insert(existing.id);
            }

            std::vector<NotificationItem> next;
            next.reserve(scanned.size());

            for (auto& s : scanned) {
                if (dismissedIds.contains(s.id) || ShouldIgnoreItem(s)) continue;
                if (prevReadIds.contains(s.id)) s.isRead = true;
                bool inserted = knownIds.insert(s.id).second;
                if (initialSeedDone && allowPopup && inserted && !hasNewPopup) {
                    firstNew = s;
                    hasNewPopup = true;
                }
                next.push_back(std::move(s));
            }

            if (knownIds.size() > kMaxKnownIds) {
                knownIds.clear();
                for (const auto& n : next) knownIds.insert(n.id);
            }

            if (next.size() != items.size()) {
                listChanged = true;
            } else {
                for (size_t i = 0; i < next.size(); ++i) {
                    if (next[i].id != items[i].id || next[i].title != items[i].title ||
                        next[i].body != items[i].body || next[i].isRead != items[i].isRead) {
                        listChanged = true;
                        break;
                    }
                }
            }

            if (listChanged) {
                items = std::move(next);
            }
            initialSeedDone = true;
        }

        if (listChanged && notifyHwnd && msgListChanged && !stopRequested.load()) {
            PostMessageW(notifyHwnd, msgListChanged, 0, 0);
        }
        if (hasNewPopup && notifyHwnd && msgPopup && !stopRequested.load() && enabled.load()) {
            auto* heapCopy = new NotificationItem(std::move(firstNew));
            if (!PostMessageW(notifyHwnd, msgPopup, 0, reinterpret_cast<LPARAM>(heapCopy))) {
                delete heapCopy;
            }
        }
    }

    void RefreshFromWinRt(bool allowPopup) {
        winrt::Windows::UI::Notifications::Management::UserNotificationListener l{nullptr};
        {
            std::lock_guard lk(mutex);
            l = listener;
        }
        if (!l) return;

        std::vector<NotificationItem> scanned;
        try {
            auto list = l.GetNotificationsAsync(
                winrt::Windows::UI::Notifications::NotificationKinds::Toast).get();
            for (const auto& un : list) {
                NotificationItem item;
                item.osId = un.Id();
                item.id = "winrt_" + std::to_string(item.osId);
                try {
                    auto appInfo = un.AppInfo();
                    if (appInfo) {
                        item.appId = winrt::to_string(appInfo.AppUserModelId());
                        item.appName = winrt::to_string(appInfo.DisplayInfo().DisplayName());
                    }
                } catch (...) {}
                if (item.appName.empty()) item.appName = MapFriendlyAppName(item.appId);

                auto ctime = un.CreationTime();
                item.timestampFileTime = ctime.time_since_epoch().count();
                item.timeText = FormatFileTimeClock(item.timestampFileTime);

                try {
                    auto binding = un.Notification().Visual().GetBinding(
                        winrt::Windows::UI::Notifications::KnownNotificationBindings::ToastGeneric());
                    if (binding) {
                        auto textEls = binding.GetTextElements();
                        int idx = 0;
                        for (const auto& el : textEls) {
                            std::string t = TrimAscii(winrt::to_string(el.Text()));
                            if (t.empty()) continue;
                            if (idx == 0) item.title = t;
                            else {
                                if (!item.body.empty()) item.body += " \xE2\x80\xA2 ";
                                item.body += t;
                            }
                            ++idx;
                        }
                    }
                } catch (...) {}

                scanned.push_back(std::move(item));
            }
        } catch (...) {
            RefreshFromDatabase(allowPopup);
            return;
        }

        std::sort(scanned.begin(), scanned.end(), [](const NotificationItem& a, const NotificationItem& b) {
            return a.timestampFileTime > b.timestampFileTime;
        });
        if (scanned.size() > 40) scanned.resize(40);
        ApplyScannedList(std::move(scanned), allowPopup);
    }

    void RefreshFromDatabase(bool allowPopup) {
        if (wpnDbPath.empty()) return;
        std::string utf8Path = WideToUtf8(wpnDbPath);
        if (utf8Path.empty()) return;

        sqlite3* db = nullptr;
        if (sqlite3_open_v2(utf8Path.c_str(), &db, kSqliteOpenReadOnly, nullptr) != kSqliteOk || !db) {
            if (db) sqlite3_close_v2(db);
            return;
        }
        sqlite3_busy_timeout(db, 350);

        FILETIME nowFt{};
        GetSystemTimeAsFileTime(&nowFt);
        int64_t nowTicks = (static_cast<int64_t>(nowFt.dwHighDateTime) << 32) | nowFt.dwLowDateTime;

        std::string query =
            "SELECT n.[Id], n.[ArrivalTime], COALESCE(h.[PrimaryId], ''), COALESCE(CAST(n.[Payload] AS TEXT), '') "
            "FROM Notification n "
            "LEFT JOIN NotificationHandler h ON n.[HandlerId] = h.[RecordId] "
            "WHERE n.[Type] = 'toast' AND (n.[ExpiryTime] = 0 OR n.[ExpiryTime] > " +
            std::to_string(nowTicks) +
            ") ORDER BY n.[ArrivalTime] DESC LIMIT 40";

        sqlite3_stmt* stmt = nullptr;
        std::vector<NotificationItem> scanned;
        if (sqlite3_prepare_v2(db, query.c_str(), -1, &stmt, nullptr) == kSqliteOk && stmt) {
            while (sqlite3_step(stmt) == kSqliteRow) {
                NotificationItem item;
                item.dbId = sqlite3_column_int64(stmt, 0);
                item.id = "db_" + std::to_string(item.dbId);
                item.timestampFileTime = sqlite3_column_int64(stmt, 1);
                item.timeText = FormatFileTimeClock(item.timestampFileTime);
                item.fromDbFallback = true;

                const unsigned char* appRaw = sqlite3_column_text(stmt, 2);
                int appLen = sqlite3_column_bytes(stmt, 2);
                if (appRaw && appLen > 0) {
                    item.appId.assign(reinterpret_cast<const char*>(appRaw), static_cast<size_t>(appLen));
                }
                item.appName = MapFriendlyAppName(item.appId);

                const unsigned char* xmlRaw = sqlite3_column_text(stmt, 3);
                int xmlLen = sqlite3_column_bytes(stmt, 3);
                if (xmlRaw && xmlLen > 0) {
                    std::string xml(reinterpret_cast<const char*>(xmlRaw), static_cast<size_t>(xmlLen));
                    ExtractToastTextsFromXml(xml, item.title, item.body);
                }

                scanned.push_back(std::move(item));
            }
            sqlite3_finalize(stmt);
        }

        sqlite3_close_v2(db);
        ApplyScannedList(std::move(scanned), allowPopup);
    }
};

NotificationListenerService::~NotificationListenerService() {
    Shutdown();
}

void NotificationListenerService::Initialize(HWND notifyHwnd, UINT msgListChanged, UINT msgPopup, bool initialEnabled) {
    if (_impl) return;
    _impl = new Impl();
    _impl->notifyHwnd = notifyHwnd;
    _impl->msgListChanged = msgListChanged;
    _impl->msgPopup = msgPopup;
    _impl->InitializeAsync(initialEnabled);
}

void NotificationListenerService::Shutdown() {
    if (!_impl) return;
    _impl->Shutdown();
    delete _impl;
    _impl = nullptr;
}

void NotificationListenerService::SetEnabled(bool enabled) {
    if (!_impl) return;
    bool prev = _impl->enabled.exchange(enabled);
    if (!enabled && prev) {
        {
            std::lock_guard lk(_impl->mutex);
            _impl->items.clear();
            _impl->items.shrink_to_fit();
            _impl->lastDbWriteTicks = 0;
        }
        if (_impl->notifyHwnd && _impl->msgListChanged) {
            PostMessageW(_impl->notifyHwnd, _impl->msgListChanged, 0, 0);
        }
    } else if (enabled && !prev && _impl->wakeEvent) {
        SetEvent(_impl->wakeEvent);
    }
}

std::vector<NotificationItem> NotificationListenerService::Notifications() const {
    if (!_impl) return {};
    std::lock_guard lk(_impl->mutex);
    return _impl->items;
}

int NotificationListenerService::UnreadCount() const {
    if (!_impl) return 0;
    std::lock_guard lk(_impl->mutex);
    int c = 0;
    for (const auto& item : _impl->items) {
        if (!item.isRead) ++c;
    }
    return c;
}

bool NotificationListenerService::IsSupported() const {
    return _impl && (_impl->winrtAllowed.load() || !_impl->wpnDbPath.empty());
}

void NotificationListenerService::Dismiss(const std::string& id) {
    if (!_impl) return;
    uint32_t osId = 0;
    winrt::Windows::UI::Notifications::Management::UserNotificationListener l{nullptr};
    {
        std::lock_guard lk(_impl->mutex);
        _impl->RecordDismissedIdLocked(id);
        _impl->SaveDismissedIdsLocked();
        auto it = std::find_if(_impl->items.begin(), _impl->items.end(), [&](const NotificationItem& n) {
            return n.id == id;
        });
        if (it != _impl->items.end()) {
            osId = it->osId;
            _impl->items.erase(it);
        }
        if (_impl->winrtAllowed.load()) l = _impl->listener;
    }
    if (osId > 0 && l) {
        try { l.RemoveNotification(osId); } catch (...) {}
    }
    if (_impl->notifyHwnd && _impl->msgListChanged) {
        PostMessageW(_impl->notifyHwnd, _impl->msgListChanged, 0, 0);
    }
}

void NotificationListenerService::ClearAll() {
    if (!_impl) return;
    std::vector<uint32_t> osIds;
    winrt::Windows::UI::Notifications::Management::UserNotificationListener l{nullptr};
    {
        std::lock_guard lk(_impl->mutex);
        for (const auto& it : _impl->items) {
            _impl->RecordDismissedIdLocked(it.id);
            if (it.osId > 0) osIds.push_back(it.osId);
        }
        _impl->SaveDismissedIdsLocked();
        _impl->items.clear();
        if (_impl->winrtAllowed.load()) l = _impl->listener;
    }
    if (l) {
        try { l.ClearNotifications(); } catch (...) {}
        for (uint32_t id : osIds) {
            try { l.RemoveNotification(id); } catch (...) {}
        }
    }
    if (_impl->notifyHwnd && _impl->msgListChanged) {
        PostMessageW(_impl->notifyHwnd, _impl->msgListChanged, 0, 0);
    }
}

void NotificationListenerService::MarkAllRead() {
    if (!_impl) return;
    bool changed = false;
    {
        std::lock_guard lk(_impl->mutex);
        for (auto& it : _impl->items) {
            if (!it.isRead) {
                it.isRead = true;
                changed = true;
            }
        }
    }
    if (changed && _impl->notifyHwnd && _impl->msgListChanged) {
        PostMessageW(_impl->notifyHwnd, _impl->msgListChanged, 0, 0);
    }
}

void NotificationListenerService::TriggerTestNotification() {
    PublishInternalNotification(
        "PillNotch",
        "Pratinjau Notifikasi",
        "Notifikasi real-time aktif di PillNotch Native C++");
}

void NotificationListenerService::PublishInternalNotification(const std::string& appName, const std::string& title, const std::string& body) {
    if (!_impl) return;
    NotificationItem item;
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    int64_t ticks = (static_cast<int64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    item.id = "internal_" + std::to_string(ticks) + "_" + std::to_string(GetTickCount64() & 0xFFFFu);
    item.appName = appName.empty() ? "PillNotch" : appName;
    item.title = title;
    item.body = body;
    item.timestampFileTime = ticks;
    item.timeText = FormatFileTimeClock(ticks);

    {
        std::lock_guard lk(_impl->mutex);
        _impl->items.insert(_impl->items.begin(), item);
        if (_impl->items.size() > 40) _impl->items.resize(40);
    }
    if (_impl->notifyHwnd && _impl->msgListChanged) {
        PostMessageW(_impl->notifyHwnd, _impl->msgListChanged, 0, 0);
    }
    if (_impl->notifyHwnd && _impl->msgPopup) {
        auto* heapCopy = new NotificationItem(item);
        if (!PostMessageW(_impl->notifyHwnd, _impl->msgPopup, 0, reinterpret_cast<LPARAM>(heapCopy))) {
            delete heapCopy;
        }
    }
}

} // namespace pn
