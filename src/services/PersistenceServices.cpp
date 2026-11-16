#include "services/PersistenceServices.hpp"
#include "config/NotchSettings.hpp"
#include "core/JsonLite.hpp"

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
    GetTimeZoneInformation(&tz);
    int offsetMin = -tz.Bias;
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

    for (const auto& elem : arr->arrVal) {
        if (!elem.IsObject()) continue;
        TodoItemRecord r;
        r.id = elem.GetString("Id", NewGuidHex());
        r.title = elem.GetString("Title", "");
        r.isDone = elem.GetBool("IsDone", false);
        r.createdAt = elem.GetString("CreatedAt", NowIso8601());
        r.completedAt = elem.GetString("CompletedAt", "");
        if (!r.title.empty()) items.push_back(std::move(r));
    }
    return items;
}

void TodoService::Save(const std::vector<TodoItemRecord>& items) {
    CreateDirectoryW(NotchSettings::SettingsDirectory().c_str(), nullptr);
    JsonValue root = JsonValue::MakeObject();
    JsonValue arr = JsonValue::MakeArray();
    for (const auto& item : items) {
        if (item.title.empty()) continue;
        JsonValue o = JsonValue::MakeObject();
        o.objVal["Id"] = JsonValue::MakeString(item.id.empty() ? NewGuidHex() : item.id);
        o.objVal["Title"] = JsonValue::MakeString(item.title);
        o.objVal["IsDone"] = JsonValue::MakeBool(item.isDone);
        o.objVal["CreatedAt"] = JsonValue::MakeString(item.createdAt.empty() ? NowIso8601() : item.createdAt);
        o.objVal["CompletedAt"] = item.completedAt.empty() ? JsonValue::MakeNull() : JsonValue::MakeString(item.completedAt);
        arr.arrVal.push_back(std::move(o));
    }
    root.objVal["Items"] = std::move(arr);
    root.objVal["UpdatedAt"] = JsonValue::MakeString(NowIso8601());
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
    data.updatedAt = root.GetString("UpdatedAt", "");
    return data;
}

void NotesService::Save(const NotesData& data) {
    CreateDirectoryW(NotchSettings::SettingsDirectory().c_str(), nullptr);
    JsonValue root = JsonValue::MakeObject();
    root.objVal["Content"] = JsonValue::MakeString(data.content);
    root.objVal["ActiveFilePath"] = data.activeFilePath.empty() ? JsonValue::MakeNull() : JsonValue::MakeString(data.activeFilePath);
    root.objVal["WordWrap"] = JsonValue::MakeBool(data.wordWrap);
    root.objVal["FontSize"] = JsonValue::MakeNumber(std::clamp(data.fontSize, 8.5, 16.0));
    root.objVal["UpdatedAt"] = JsonValue::MakeString(TodoService::NowIso8601());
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
    for (const auto& elem : arr->arrVal) {
        if (elem.IsString() && !elem.strVal.empty()) {
            paths.push_back(elem.strVal);
        }
    }
    return paths;
}

void ShortcutsService::Save(const std::vector<std::string>& paths) {
    CreateDirectoryW(NotchSettings::SettingsDirectory().c_str(), nullptr);
    JsonValue root = JsonValue::MakeObject();
    JsonValue arr = JsonValue::MakeArray();
    std::unordered_set<std::string> seen;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        std::string lower = p;
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (seen.insert(lower).second) {
            arr.arrVal.push_back(JsonValue::MakeString(p));
        }
    }
    root.objVal["Paths"] = std::move(arr);
    root.objVal["UpdatedAt"] = JsonValue::MakeString(TodoService::NowIso8601());
    WriteFileUtf8(FilePath(), DumpJson(root, 2));
}

} // namespace pn
