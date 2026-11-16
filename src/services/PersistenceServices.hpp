#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pn {

struct TodoItemRecord {
    std::string id;
    std::string title;
    bool isDone = false;
    std::string createdAt;
    std::string completedAt;
};

class TodoService {
public:
    static std::wstring FilePath();
    static std::vector<TodoItemRecord> Load();
    static void Save(const std::vector<TodoItemRecord>& items);
    static std::string NewGuidHex();
    static std::string NowIso8601();
};

struct NotesData {
    std::string content;
    std::string activeFilePath;
    bool wordWrap = true;
    double fontSize = 10.5;
    std::string updatedAt;
};

class NotesService {
public:
    static std::wstring FilePath();
    static NotesData Load();
    static void Save(const NotesData& data);
};

class ShortcutsService {
public:
    static std::wstring FilePath();
    static std::vector<std::string> Load();
    static void Save(const std::vector<std::string>& paths);
};

} // namespace pn
