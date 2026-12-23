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
#include <unordered_map>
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

void AppendUtf8Codepoint(std::string& out, uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFF) return;
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string DecodeXmlEntities(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            size_t semi = s.find(';', i + 1);
            if (semi != std::string_view::npos && (semi - i) <= 12) {
                std::string_view ent = s.substr(i + 1, semi - i - 1);
                if (ent == "amp") { out.push_back('&'); i = semi; continue; }
                if (ent == "lt") { out.push_back('<'); i = semi; continue; }
                if (ent == "gt") { out.push_back('>'); i = semi; continue; }
                if (ent == "quot") { out.push_back('"'); i = semi; continue; }
                if (ent == "apos") { out.push_back('\''); i = semi; continue; }
                if (ent == "nbsp") { out.push_back(' '); i = semi; continue; }
                if (!ent.empty() && ent[0] == '#') {
                    try {
                        uint32_t cp = 0;
                        if (ent.size() > 2 && (ent[1] == 'x' || ent[1] == 'X')) {
                            cp = static_cast<uint32_t>(std::stoul(std::string(ent.substr(2)), nullptr, 16));
                        } else if (ent.size() > 1) {
                            cp = static_cast<uint32_t>(std::stoul(std::string(ent.substr(1)), nullptr, 10));
                        }
                        if (cp == 10) { out.push_back(' '); i = semi; continue; }
                        if (cp == 13) { i = semi; continue; }
                        if (cp > 0) {
                            AppendUtf8Codepoint(out, cp);
                            i = semi;
                            continue;
                        }
                    } catch (...) {}
                }
            }
        }
        out.push_back(s[i]);
    }
    return TrimAscii(out);
}

void ExtractToastTextsFromXml(const std::string& xml, std::string& outTitle, std::string& outBody) {
    std::vector<std::string> texts;
    size_t pos = 0;
    while (pos < xml.size()) {
        size_t openStart = xml.find("<text", pos);
        if (openStart == std::string::npos) break;
        if (openStart + 5 >= xml.size()) break;
        char afterTag = xml[openStart + 5];
        if (afterTag != ' ' && afterTag != '\t' && afterTag != '\r' && afterTag != '\n' && afterTag != '>' && afterTag != '/') {
            pos = openStart + 5;
            continue;
        }
        size_t openEnd = xml.find('>', openStart + 5);
        if (openEnd == std::string::npos) break;
        if (xml[openEnd - 1] == '/') {
            pos = openEnd + 1;
            continue;
        }
        size_t closeStart = xml.find("</text>", openEnd + 1);
        if (closeStart == std::string::npos) break;

        std::string openTagLow = ToLowerAscii(std::string_view(xml.data() + openStart, openEnd - openStart));
        bool isAttribution = openTagLow.find("placement=\"attribution\"") != std::string::npos ||
                             openTagLow.find("placement='attribution'") != std::string::npos;
        if (!isAttribution) {
            std::string inner = DecodeXmlEntities(std::string_view(xml.data() + openEnd + 1, closeStart - openEnd - 1));
            if (!inner.empty()) {
                texts.push_back(std::move(inner));
            }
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

std::string UrlDecodeBasic(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hexVal(s[i + 1]);
            int lo = hexVal(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string ExtractXmlAttrSimple(std::string_view tag, std::string_view attrName) {
    std::string lowTag = ToLowerAscii(tag);
    std::string lowAttr = ToLowerAscii(attrName);
    size_t pos = 0;
    while (pos < lowTag.size()) {
        size_t hit = lowTag.find(lowAttr, pos);
        if (hit == std::string::npos) return "";
        pos = hit + lowAttr.size();
        if (hit > 0) {
            unsigned char prev = static_cast<unsigned char>(lowTag[hit - 1]);
            if (std::isalnum(prev) || prev == '_' || prev == '-' || prev == ':') continue;
        }
        size_t eq = pos;
        while (eq < tag.size() && (tag[eq] == ' ' || tag[eq] == '\t')) ++eq;
        if (eq >= tag.size() || tag[eq] != '=') continue;
        size_t q = eq + 1;
        while (q < tag.size() && (tag[q] == ' ' || tag[q] == '\t')) ++q;
        if (q >= tag.size() || (tag[q] != '"' && tag[q] != '\'')) continue;
        char quote = tag[q];
        size_t end = tag.find(quote, q + 1);
        if (end == std::string_view::npos) return "";
        return DecodeXmlEntities(tag.substr(q + 1, end - q - 1));
    }
    return "";
}

std::string GetLocalAppDataUtf8() {
    static std::string cached = []() {
        std::string res;
        wchar_t* localApp = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
            res = WideToUtf8(localApp);
            CoTaskMemFree(localApp);
        }
        return res;
    }();
    return cached;
}

std::string ExtractPackageFamilyName(const std::string& appId) {
    if (appId.empty()) return "";
    size_t bang = appId.find('!');
    std::string pfn = (bang != std::string::npos) ? appId.substr(0, bang) : appId;
    pfn = TrimAscii(pfn);
    // MSIX PackageFamilyName contains an underscore followed by 13-char publisher id and no path separators
    if (pfn.find('_') == std::string::npos || pfn.find('\\') != std::string::npos || pfn.find('/') != std::string::npos) {
        return "";
    }
    return pfn;
}

bool IsExistingRegularFile(const std::string& pathUtf8) {
    if (pathUtf8.size() < 4 || pathUtf8[1] != ':') return false;
    std::wstring wp = Utf8ToWide(pathUtf8);
    DWORD attr = GetFileAttributesW(wp.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::string NormalizeToastImagePath(const std::string& rawSrc, const std::string& appId, const std::string& baseUri) {
    std::string s = TrimAscii(rawSrc);
    if (s.empty()) return "";

    std::string low = ToLowerAscii(s);
    if (!baseUri.empty() && low.find("://") == std::string::npos && !(s.size() >= 2 && s[1] == ':')) {
        std::string b = TrimAscii(baseUri);
        if (!b.empty() && b.back() != '/' && b.back() != '\\' && s.front() != '/' && s.front() != '\\') {
            b.push_back('/');
        }
        s = b + s;
        low = ToLowerAscii(s);
    }

    // Strip query/fragment if any
    size_t qPos = s.find_first_of("?#");
    if (qPos != std::string::npos) {
        s.resize(qPos);
        low = ToLowerAscii(s);
    }

    if (low.rfind("http://", 0) == 0 || low.rfind("https://", 0) == 0 ||
        low.rfind("ms-appx:", 0) == 0 || low.rfind("ms-resource:", 0) == 0) {
        return "";
    }

    // Resolve ms-appdata:///local|temp|roaming|localcache/... for Store/MSIX apps (WhatsApp, Instagram, etc.)
    if (low.rfind("ms-appdata:", 0) == 0) {
        std::string pfn = ExtractPackageFamilyName(appId);
        std::string localApp = GetLocalAppDataUtf8();
        if (pfn.empty() || localApp.empty()) return "";

        size_t restPos = 11; // after "ms-appdata:"
        while (restPos < s.size() && (s[restPos] == '/' || s[restPos] == '\\')) ++restPos;
        std::string rest = s.substr(restPos);
        std::string restLow = ToLowerAscii(rest);

        std::string subDir;
        std::string relPath;
        auto matchBucket = [&](const char* bucket, const char* folder) -> bool {
            size_t blen = std::strlen(bucket);
            if (restLow.rfind(bucket, 0) == 0 && (rest.size() == blen || rest[blen] == '/' || rest[blen] == '\\')) {
                subDir = folder;
                relPath = (rest.size() > blen) ? rest.substr(blen + 1) : "";
                return true;
            }
            return false;
        };
        if (!matchBucket("local", "LocalState") &&
            !matchBucket("temp", "TempState") &&
            !matchBucket("roaming", "RoamingState") &&
            !matchBucket("localcache", "LocalCache")) {
            return "";
        }

        relPath = UrlDecodeBasic(relPath);
        for (char& c : relPath) {
            if (c == '/') c = '\\';
        }
        while (!relPath.empty() && relPath.front() == '\\') relPath.erase(relPath.begin());
        if (relPath.empty()) return "";

        std::string candidate = localApp + "\\Packages\\" + pfn + "\\" + subDir + "\\" + relPath;
        return IsExistingRegularFile(candidate) ? candidate : "";
    }

    if (low.rfind("file:///", 0) == 0) {
        s = UrlDecodeBasic(std::string_view(s).substr(8));
    } else if (low.rfind("file://", 0) == 0) {
        s = UrlDecodeBasic(std::string_view(s).substr(7));
    } else if (s.size() >= 2 && s[1] != ':') {
        // Relative path fallback inside MSIX LocalState
        std::string pfn = ExtractPackageFamilyName(appId);
        std::string localApp = GetLocalAppDataUtf8();
        if (!pfn.empty() && !localApp.empty()) {
            std::string rel = UrlDecodeBasic(s);
            for (char& c : rel) {
                if (c == '/') c = '\\';
            }
            while (!rel.empty() && rel.front() == '\\') rel.erase(rel.begin());
            std::string cand = localApp + "\\Packages\\" + pfn + "\\LocalState\\" + rel;
            if (IsExistingRegularFile(cand)) return cand;
            std::string candTemp = localApp + "\\Packages\\" + pfn + "\\TempState\\" + rel;
            if (IsExistingRegularFile(candTemp)) return candTemp;
        }
        return "";
    }

    while (!s.empty() && (s.front() == '/' || s.front() == '\\') && s.size() >= 3 && s[2] == ':') {
        s.erase(s.begin());
    }
    for (char& c : s) {
        if (c == '/') c = '\\';
    }
    return IsExistingRegularFile(s) ? s : "";
}

void ExtractToastImageFromXml(const std::string& xml, const std::string& appId, std::string& outImagePath, bool& outCircle) {
    outImagePath.clear();
    outCircle = false;

    std::string baseUri;
    auto findBaseUri = [&](const char* tagName) {
        size_t p = xml.find(tagName);
        if (p != std::string::npos) {
            size_t e = xml.find('>', p);
            if (e != std::string::npos) {
                std::string bu = ExtractXmlAttrSimple(std::string_view(xml.data() + p, e - p), "baseUri");
                if (!bu.empty()) baseUri = bu;
            }
        }
    };
    findBaseUri("<visual");
    findBaseUri("<binding");

    std::string fallbackPath;
    bool fallbackCircle = false;

    size_t pos = 0;
    while (pos < xml.size()) {
        size_t openStart = xml.find("<image", pos);
        if (openStart == std::string::npos) break;
        if (openStart + 6 >= xml.size()) break;
        char afterTag = xml[openStart + 6];
        if (afterTag != ' ' && afterTag != '\t' && afterTag != '\r' && afterTag != '\n' && afterTag != '>' && afterTag != '/') {
            pos = openStart + 6;
            continue;
        }
        size_t openEnd = xml.find('>', openStart + 6);
        if (openEnd == std::string::npos) break;

        std::string_view tag(xml.data() + openStart, openEnd - openStart);
        std::string src = ExtractXmlAttrSimple(tag, "src");
        std::string localPath = NormalizeToastImagePath(src, appId, baseUri);
        if (!localPath.empty()) {
            std::string placement = ToLowerAscii(ExtractXmlAttrSimple(tag, "placement"));
            std::string crop = ToLowerAscii(ExtractXmlAttrSimple(tag, "hint-crop"));
            bool isCircle = (crop == "circle");
            if (placement == "applogooverride") {
                outImagePath = std::move(localPath);
                outCircle = isCircle;
                return;
            }
            if (fallbackPath.empty()) {
                fallbackPath = std::move(localPath);
                fallbackCircle = isCircle;
            }
        }
        pos = openEnd + 1;
    }

    if (!fallbackPath.empty()) {
        outImagePath = std::move(fallbackPath);
        outCircle = fallbackCircle;
    }
}

void ConfigureSqliteLowMemory(sqlite3* db) {
    if (!db) return;
    sqlite3_stmt* pragmaStmt = nullptr;
    if (sqlite3_prepare_v2(db, "PRAGMA cache_size = -64;", -1, &pragmaStmt, nullptr) == kSqliteOk && pragmaStmt) {
        sqlite3_step(pragmaStmt);
        sqlite3_finalize(pragmaStmt);
    }
}

std::string BuildNotifContentSignature(const NotificationItem& item) {
    return std::to_string(item.timestampFileTime) + "|" + item.title + "|" + item.body;
}

std::string MapFriendlyAppName(const std::string& rawId) {
    std::string low = ToLowerAscii(rawId);
    if (low.find("whatsapp") != std::string::npos) return "WhatsApp";
    if (low.find("discord") != std::string::npos) return "Discord";
    if (low.find("spotify") != std::string::npos) return "Spotify";
    if (low.find("telegram") != std::string::npos) return "Telegram";
    if (low.find("instagram") != std::string::npos) return "Instagram";
    if (low.find("messenger") != std::string::npos) return "Messenger";
    if (low.find("steam") != std::string::npos) return "Steam";
    if (low.find("youtube") != std::string::npos) return "YouTube";
    if (low.find("snippingtool") != std::string::npos || low.find("screensketch") != std::string::npos) return "Snipping Tool";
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
    std::unordered_map<std::string, std::string> knownSignatures;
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
    int64_t lastDbMaxId = -1;
    int64_t lastDbMaxArrival = -1;
    int64_t lastDbCount = -1;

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

        int64_t maxId = 0, maxArrival = 0, count = 0;
        bool probed = ProbeDatabaseWatermark(maxId, maxArrival, count);
        if (RefreshFromDatabase(false) && probed) {
            lastDbMaxId = maxId;
            lastDbMaxArrival = maxArrival;
            lastDbCount = count;
        }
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
                waitRes = WaitForMultipleObjects(3, handles, FALSE, 1200);
                if (waitRes == WAIT_OBJECT_0) break;
                if (waitRes == WAIT_OBJECT_0 + 2) {
                    FindNextChangeNotification(dirChange);
                    Sleep(140);
                }
            } else if (!winrtAllowed.load()) {
                HANDLE handles[2] = { stopEvent, wakeEvent };
                waitRes = WaitForMultipleObjects(2, handles, FALSE, 1200);
                if (waitRes == WAIT_OBJECT_0) break;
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
                int64_t maxId = 0, maxArrival = 0, count = 0;
                if (ProbeDatabaseWatermark(maxId, maxArrival, count)) {
                    bool changed = !initialSeedDone ||
                                   maxId != lastDbMaxId ||
                                   maxArrival != lastDbMaxArrival ||
                                   count != lastDbCount;
                    if (changed) {
                        bool allowPopup = initialSeedDone && waitRes != (WAIT_OBJECT_0 + 1);
                        if (RefreshFromDatabase(allowPopup)) {
                            lastDbMaxId = maxId;
                            lastDbMaxArrival = maxArrival;
                            lastDbCount = count;
                        }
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
                std::string sig = BuildNotifContentSignature(s);
                auto itKnown = knownSignatures.find(s.id);
                bool isNewOrUpdated = (itKnown == knownSignatures.end()) || (itKnown->second != sig);
                if (isNewOrUpdated) {
                    knownSignatures[s.id] = sig;
                    s.isRead = false;
                } else if (prevReadIds.contains(s.id)) {
                    s.isRead = true;
                }
                if (initialSeedDone && allowPopup && isNewOrUpdated && !hasNewPopup) {
                    firstNew = s;
                    hasNewPopup = true;
                }
                next.push_back(std::move(s));
            }

            if (knownSignatures.size() > kMaxKnownIds) {
                knownSignatures.clear();
                for (const auto& n : next) {
                    knownSignatures[n.id] = BuildNotifContentSignature(n);
                }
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

    bool ProbeDatabaseWatermark(int64_t& outMaxId, int64_t& outMaxArrival, int64_t& outCount) {
        outMaxId = 0;
        outMaxArrival = 0;
        outCount = 0;
        if (wpnDbPath.empty()) return false;
        std::string utf8Path = WideToUtf8(wpnDbPath);
        if (utf8Path.empty()) return false;

        sqlite3* db = nullptr;
        if (sqlite3_open_v2(utf8Path.c_str(), &db, kSqliteOpenReadOnly, nullptr) != kSqliteOk || !db) {
            if (db) sqlite3_close_v2(db);
            return false;
        }
        sqlite3_busy_timeout(db, 200);
        ConfigureSqliteLowMemory(db);

        FILETIME nowFt{};
        GetSystemTimeAsFileTime(&nowFt);
        int64_t nowTicks = (static_cast<int64_t>(nowFt.dwHighDateTime) << 32) | nowFt.dwLowDateTime;

        std::string query =
            "SELECT COALESCE(MAX([Id]), 0), COALESCE(MAX([ArrivalTime]), 0), COUNT(*) "
            "FROM Notification "
            "WHERE LOWER([Type]) = 'toast' AND (COALESCE([ExpiryTime], 0) = 0 OR [ExpiryTime] > " +
            std::to_string(nowTicks) + ")";

        bool ok = false;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, query.c_str(), -1, &stmt, nullptr) == kSqliteOk && stmt) {
            if (sqlite3_step(stmt) == kSqliteRow) {
                outMaxId = sqlite3_column_int64(stmt, 0);
                outMaxArrival = sqlite3_column_int64(stmt, 1);
                outCount = sqlite3_column_int64(stmt, 2);
                ok = true;
            }
            sqlite3_finalize(stmt);
        }

        sqlite3_close_v2(db);
        return ok;
    }

    bool RefreshFromDatabase(bool allowPopup) {
        if (wpnDbPath.empty()) return false;
        std::string utf8Path = WideToUtf8(wpnDbPath);
        if (utf8Path.empty()) return false;

        sqlite3* db = nullptr;
        if (sqlite3_open_v2(utf8Path.c_str(), &db, kSqliteOpenReadOnly, nullptr) != kSqliteOk || !db) {
            if (db) sqlite3_close_v2(db);
            return false;
        }
        sqlite3_busy_timeout(db, 350);
        ConfigureSqliteLowMemory(db);

        FILETIME nowFt{};
        GetSystemTimeAsFileTime(&nowFt);
        int64_t nowTicks = (static_cast<int64_t>(nowFt.dwHighDateTime) << 32) | nowFt.dwLowDateTime;

        std::string query =
            "SELECT n.[Id], n.[ArrivalTime], COALESCE(h.[PrimaryId], ''), COALESCE(CAST(n.[Payload] AS TEXT), '') "
            "FROM Notification n "
            "LEFT JOIN NotificationHandler h ON n.[HandlerId] = h.[RecordId] "
            "WHERE LOWER(n.[Type]) = 'toast' AND (COALESCE(n.[ExpiryTime], 0) = 0 OR n.[ExpiryTime] > " +
            std::to_string(nowTicks) +
            ") ORDER BY n.[ArrivalTime] DESC LIMIT 40";

        sqlite3_stmt* stmt = nullptr;
        std::vector<NotificationItem> scanned;
        bool queryOk = false;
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
                    ExtractToastImageFromXml(xml, item.appId, item.imagePath, item.imageHintCropCircle);
                }

                scanned.push_back(std::move(item));
            }
            sqlite3_finalize(stmt);
            queryOk = true;
        }

        sqlite3_close_v2(db);
        if (queryOk) {
            ApplyScannedList(std::move(scanned), allowPopup);
        }
        return queryOk;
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
            _impl->lastDbMaxId = -1;
            _impl->lastDbMaxArrival = -1;
            _impl->lastDbCount = -1;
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

void NotificationListenerService::MarkRead(const std::string& id) {
    if (!_impl || id.empty()) return;
    bool changed = false;
    {
        std::lock_guard lk(_impl->mutex);
        for (auto& it : _impl->items) {
            if (it.id == id && !it.isRead) {
                it.isRead = true;
                changed = true;
                break;
            }
        }
    }
    if (changed && _impl->notifyHwnd && _impl->msgListChanged) {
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
