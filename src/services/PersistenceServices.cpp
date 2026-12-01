#include "services/PersistenceServices.hpp"
#include "config/NotchSettings.hpp"
#include "core/JsonLite.hpp"
#include "core/StringUtil.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cstdio>
#include <unordered_set>

namespace pn {

std::string TodoService::NewGuidHex() {
    GUID g{};
    if (SUCCEEDED(CoCreateGuid(&g))) {
        char buf[33]{};
        std::snprintf(buf, sizeof(buf), "%08lx%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x",
            g.Data1, g.Data2, g.Data3,
            g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
            g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
        return std::string(buf);
    }
    return std::to_string(GetTickCount64());
}

std::string TodoService::NowIso8601() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    TIME_ZONE_INFORMATION tz{};
    DWORD tzRes = GetTimeZoneInformation(&tz);
    LONG bias = tz.Bias;
    if (tzRes == TIME_ZONE_ID_DAYLIGHT) bias += tz.DaylightBias;
    else if (tzRes == TIME_ZONE_ID_STANDARD) bias += tz.StandardBias;
    int offsetMin = -static_cast<int>(bias);
    char sign = offsetMin >= 0 ? '+' : '-';
    int absMin = std::abs(offsetMin);
    char buf[40]{};
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02u%c%02d:%02d",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        sign, absMin / 60, absMin % 60);
    return std::string(buf);
}

std::wstring TodoService::FilePath() {
    return NotchSettings::SettingsDirectory() + L"\\todos.json";
}

std::vector<TodoItemRecord> TodoService::Load() {
    std::vector<TodoItemRecord> items;
    std::string raw;
    if (!ReadFileUtf8(FilePath(), raw)) return items;

    JsonValue root;
    if (!ParseJson(raw, root) || !root.IsObject()) return items;
    const auto* arr = root.Find("Items");
    if (!arr || !arr->IsArray()) return items;

    const auto& elems = arr->AsArray();
    items.reserve(elems.size());
    for (const auto& elem : elems) {
        if (!elem.IsObject()) continue;
        TodoItemRecord r;
        r.title = elem.GetString("Title", "");
        if (r.title.empty()) continue;
        r.id = elem.GetString("Id", "");
        if (r.id.empty()) r.id = NewGuidHex();
        r.isDone = elem.GetBool("IsDone", false);
        r.createdAt = elem.GetString("CreatedAt", "");
        if (r.createdAt.empty()) r.createdAt = NowIso8601();
        r.completedAt = elem.GetString("CompletedAt", "");
        items.push_back(std::move(r));
    }
    return items;
}

void TodoService::Save(const std::vector<TodoItemRecord>& items) {
    NotchSettings::EnsureSettingsDirectory();
    JsonValue root = JsonValue::MakeObject();
    JsonValue arr = JsonValue::MakeArray();
    arr.AsArray().reserve(items.size());
    for (const auto& item : items) {
        if (item.title.empty()) continue;
        JsonValue o = JsonValue::MakeObject();
        o.Set("Id", JsonValue::MakeString(item.id.empty() ? NewGuidHex() : item.id));
        o.Set("Title", JsonValue::MakeString(item.title));
        o.Set("IsDone", JsonValue::MakeBool(item.isDone));
        o.Set("CreatedAt", JsonValue::MakeString(item.createdAt.empty() ? NowIso8601() : item.createdAt));
        o.Set("CompletedAt", item.completedAt.empty() ? JsonValue::MakeNull() : JsonValue::MakeString(item.completedAt));
        arr.Push(std::move(o));
    }
    root.Set("Items", std::move(arr));
    root.Set("UpdatedAt", JsonValue::MakeString(NowIso8601()));
    WriteFileUtf8(FilePath(), DumpJson(root, 2));
}

std::wstring NotesService::FilePath() {
    return NotchSettings::SettingsDirectory() + L"\\notes.json";
}

NotesData NotesService::Load() {
    NotesData data;
    std::string raw;
    if (!ReadFileUtf8(FilePath(), raw)) return data;
    JsonValue root;
    if (!ParseJson(raw, root) || !root.IsObject()) return data;
    data.content = root.GetString("Content", "");
    data.activeFilePath = root.GetString("ActiveFilePath", "");
    data.wordWrap = root.GetBool("WordWrap", true);
    data.fontSize = std::clamp(root.GetDouble("FontSize", 10.5), 8.5, 16.0);
    return data;
}

void NotesService::Save(const NotesData& data) {
    NotchSettings::EnsureSettingsDirectory();
    JsonValue root = JsonValue::MakeObject();
    root.Set("Content", JsonValue::MakeString(data.content));
    root.Set("ActiveFilePath", data.activeFilePath.empty() ? JsonValue::MakeNull() : JsonValue::MakeString(data.activeFilePath));
    root.Set("WordWrap", JsonValue::MakeBool(data.wordWrap));
    root.Set("FontSize", JsonValue::MakeNumber(std::clamp(data.fontSize, 8.5, 16.0)));
    root.Set("UpdatedAt", JsonValue::MakeString(TodoService::NowIso8601()));
    WriteFileUtf8(FilePath(), DumpJson(root, 2));
}

std::wstring ShortcutsService::FilePath() {
    return NotchSettings::SettingsDirectory() + L"\\shortcuts.json";
}

std::vector<std::string> ShortcutsService::Load() {
    std::vector<std::string> paths;
    std::string raw;
    if (!ReadFileUtf8(FilePath(), raw)) return paths;
    JsonValue root;
    if (!ParseJson(raw, root) || !root.IsObject()) return paths;
    const auto* arr = root.Find("Paths");
    if (!arr || !arr->IsArray()) return paths;
    const auto& elems = arr->AsArray();
    paths.reserve(elems.size());
    for (const auto& elem : elems) {
        if (elem.IsString() && !elem.AsString().empty()) {
            paths.push_back(elem.AsString());
        }
    }
    return paths;
}

void ShortcutsService::Save(const std::vector<std::string>& paths) {
    NotchSettings::EnsureSettingsDirectory();
    JsonValue root = JsonValue::MakeObject();
    JsonValue arr = JsonValue::MakeArray();
    arr.AsArray().reserve(paths.size());
    std::unordered_set<std::string> seen;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        if (seen.insert(ToLowerAscii(p)).second) {
            arr.Push(JsonValue::MakeString(p));
        }
    }
    root.Set("Paths", std::move(arr));
    root.Set("UpdatedAt", JsonValue::MakeString(TodoService::NowIso8601()));
    WriteFileUtf8(FilePath(), DumpJson(root, 2));
}

} // namespace pn
