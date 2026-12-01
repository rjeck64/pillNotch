#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace pn {

std::wstring Utf8ToWide(std::string_view utf8);
std::string WideToUtf8(std::wstring_view wide);

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;

    Type type = Type::Null;
    std::variant<
        std::monostate,
        bool,
        double,
        std::string,
        std::unique_ptr<Array>,
        std::unique_ptr<Object>> data;

    JsonValue() = default;
    ~JsonValue() = default;
    JsonValue(const JsonValue& other);
    JsonValue& operator=(const JsonValue& other);
    JsonValue(JsonValue&&) noexcept = default;
    JsonValue& operator=(JsonValue&&) noexcept = default;

    static JsonValue MakeNull() { return {}; }
    static JsonValue MakeBool(bool b) {
        JsonValue v;
        v.type = Type::Bool;
        v.data = b;
        return v;
    }
    static JsonValue MakeNumber(double n) {
        JsonValue v;
        v.type = Type::Number;
        v.data = n;
        return v;
    }
    static JsonValue MakeString(std::string s) {
        JsonValue v;
        v.type = Type::String;
        v.data = std::move(s);
        return v;
    }
    static JsonValue MakeArray() {
        JsonValue v;
        v.type = Type::Array;
        v.data = std::make_unique<Array>();
        return v;
    }
    static JsonValue MakeObject() {
        JsonValue v;
        v.type = Type::Object;
        v.data = std::make_unique<Object>();
        return v;
    }

    bool IsObject() const { return type == Type::Object; }
    bool IsArray() const { return type == Type::Array; }
    bool IsString() const { return type == Type::String; }
    bool IsNumber() const { return type == Type::Number; }

    bool AsBool(bool def = false) const {
        if (type != Type::Bool) return def;
        if (const auto* p = std::get_if<bool>(&data)) return *p;
        return def;
    }

    double AsNumber(double def = 0.0) const {
        if (type != Type::Number) return def;
        if (const auto* p = std::get_if<double>(&data)) return *p;
        return def;
    }

    const std::string& AsString() const {
        static const std::string kEmpty;
        if (type != Type::String) return kEmpty;
        if (const auto* p = std::get_if<std::string>(&data)) return *p;
        return kEmpty;
    }

    const Array& AsArray() const {
        static const Array kEmpty;
        if (type != Type::Array) return kEmpty;
        if (const auto* p = std::get_if<std::unique_ptr<Array>>(&data); p && *p) return **p;
        return kEmpty;
    }

    Array& AsArray() {
        if (type != Type::Array) {
            type = Type::Array;
            data = std::make_unique<Array>();
        }
        auto& up = std::get<std::unique_ptr<Array>>(data);
        if (!up) up = std::make_unique<Array>();
        return *up;
    }

    const Object& AsObject() const {
        static const Object kEmpty;
        if (type != Type::Object) return kEmpty;
        if (const auto* p = std::get_if<std::unique_ptr<Object>>(&data); p && *p) return **p;
        return kEmpty;
    }

    Object& AsObject() {
        if (type != Type::Object) {
            type = Type::Object;
            data = std::make_unique<Object>();
        }
        auto& up = std::get<std::unique_ptr<Object>>(data);
        if (!up) up = std::make_unique<Object>();
        return *up;
    }

    void Set(std::string key, JsonValue val) {
        AsObject().insert_or_assign(std::move(key), std::move(val));
    }

    void Push(JsonValue val) {
        AsArray().push_back(std::move(val));
    }

    const JsonValue* Find(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        const auto& obj = AsObject();
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }

    std::string GetString(const std::string& key, const std::string& def = "") const {
        const auto* v = Find(key);
        return (v && v->type == Type::String) ? v->AsString() : def;
    }

    bool GetBool(const std::string& key, bool def = false) const {
        const auto* v = Find(key);
        return (v && v->type == Type::Bool) ? v->AsBool(def) : def;
    }

    double GetDouble(const std::string& key, double def = 0.0) const {
        const auto* v = Find(key);
        return (v && v->type == Type::Number) ? v->AsNumber(def) : def;
    }

    int GetInt(const std::string& key, int def = 0) const {
        const auto* v = Find(key);
        return (v && v->type == Type::Number) ? static_cast<int>(v->AsNumber(def)) : def;
    }
};

bool ParseJson(const std::string& text, JsonValue& out);
std::string DumpJson(const JsonValue& val, int indent = 0);

bool ReadFileUtf8(const std::wstring& path, std::string& out);
bool WriteFileUtf8(const std::wstring& path, const std::string& content);

} // namespace pn
