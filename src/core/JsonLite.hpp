#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace pn {

std::wstring Utf8ToWide(const std::string& utf8);
std::string WideToUtf8(const std::wstring& wide);

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string strVal;
    std::vector<JsonValue> arrVal;
    std::map<std::string, JsonValue> objVal;

    static JsonValue MakeNull() { return {}; }
    static JsonValue MakeBool(bool b) { JsonValue v; v.type = Type::Bool; v.boolVal = b; return v; }
    static JsonValue MakeNumber(double n) { JsonValue v; v.type = Type::Number; v.numVal = n; return v; }
    static JsonValue MakeString(std::string s) { JsonValue v; v.type = Type::String; v.strVal = std::move(s); return v; }
    static JsonValue MakeArray() { JsonValue v; v.type = Type::Array; return v; }
    static JsonValue MakeObject() { JsonValue v; v.type = Type::Object; return v; }

    bool IsObject() const { return type == Type::Object; }
    bool IsArray() const { return type == Type::Array; }
    bool IsString() const { return type == Type::String; }
    bool IsBool() const { return type == Type::Bool; }
    bool IsNumber() const { return type == Type::Number; }

    const JsonValue* Find(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        auto it = objVal.find(key);
        return it == objVal.end() ? nullptr : &it->second;
    }

    std::string GetString(const std::string& key, const std::string& def = "") const {
        const auto* v = Find(key);
        return (v && v->type == Type::String) ? v->strVal : def;
    }

    bool GetBool(const std::string& key, bool def = false) const {
        const auto* v = Find(key);
        return (v && v->type == Type::Bool) ? v->boolVal : def;
    }

    double GetDouble(const std::string& key, double def = 0.0) const {
        const auto* v = Find(key);
        return (v && v->type == Type::Number) ? v->numVal : def;
    }

    int GetInt(const std::string& key, int def = 0) const {
        const auto* v = Find(key);
        return (v && v->type == Type::Number) ? static_cast<int>(v->numVal) : def;
    }
};

bool ParseJson(const std::string& text, JsonValue& out);
std::string DumpJson(const JsonValue& val, int indent = 0);

bool ReadFileUtf8(const std::wstring& path, std::string& out);
bool WriteFileUtf8(const std::wstring& path, const std::string& content);

} // namespace pn
