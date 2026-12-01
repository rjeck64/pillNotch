#include "core/JsonLite.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>

namespace pn {

std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring wide(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), needed);
    return wide;
}

std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string utf8(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), needed, nullptr, nullptr);
    return utf8;
}

JsonValue::JsonValue(const JsonValue& other) {
    *this = other;
}

JsonValue& JsonValue::operator=(const JsonValue& other) {
    if (this == &other) return *this;
    type = other.type;
    switch (other.type) {
        case Type::Null:
            data = std::monostate{};
            break;
        case Type::Bool:
            data = other.AsBool();
            break;
        case Type::Number:
            data = other.AsNumber();
            break;
        case Type::String:
            data = other.AsString();
            break;
        case Type::Array:
            data = std::make_unique<Array>(other.AsArray());
            break;
        case Type::Object:
            data = std::make_unique<Object>(other.AsObject());
            break;
    }
    return *this;
}

namespace {

constexpr int kMaxJsonDepth = 64;

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : _s(s) {}

    bool Parse(JsonValue& out) {
        SkipWs();
        if (!ParseValue(out, 0)) return false;
        SkipWs();
        return _pos == _s.size();
    }

private:
    const std::string& _s;
    size_t _pos = 0;

    void SkipWs() {
        while (_pos < _s.size()) {
            unsigned char c = static_cast<unsigned char>(_s[_pos]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++_pos;
            } else if (_pos == 0 &&
                       _pos + 2 < _s.size() &&
                       static_cast<unsigned char>(_s[_pos]) == 0xEF &&
                       static_cast<unsigned char>(_s[_pos + 1]) == 0xBB &&
                       static_cast<unsigned char>(_s[_pos + 2]) == 0xBF) {
                _pos += 3;
            } else {
                break;
            }
        }
    }

    bool ParseValue(JsonValue& out, int depth) {
        if (depth > kMaxJsonDepth) return false;
        SkipWs();
        if (_pos >= _s.size()) return false;
        char c = _s[_pos];
        if (c == '{') return ParseObject(out, depth);
        if (c == '[') return ParseArray(out, depth);
        if (c == '"') {
            std::string str;
            if (!ParseString(str)) return false;
            out = JsonValue::MakeString(std::move(str));
            return true;
        }
        if (c == 't' && _s.compare(_pos, 4, "true") == 0) {
            _pos += 4;
            out = JsonValue::MakeBool(true);
            return true;
        }
        if (c == 'f' && _s.compare(_pos, 5, "false") == 0) {
            _pos += 5;
            out = JsonValue::MakeBool(false);
            return true;
        }
        if (c == 'n' && _s.compare(_pos, 4, "null") == 0) {
            _pos += 4;
            out = JsonValue::MakeNull();
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return ParseNumber(out);
        }
        return false;
    }

    bool ParseObject(JsonValue& out, int depth) {
        out = JsonValue::MakeObject();
        ++_pos; // '{'
        SkipWs();
        if (_pos < _s.size() && _s[_pos] == '}') {
            ++_pos;
            return true;
        }
        auto& obj = out.AsObject();
        while (_pos < _s.size()) {
            SkipWs();
            if (_pos >= _s.size() || _s[_pos] != '"') return false;
            std::string key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (_pos >= _s.size() || _s[_pos] != ':') return false;
            ++_pos;
            JsonValue val;
            if (!ParseValue(val, depth + 1)) return false;
            obj.insert_or_assign(std::move(key), std::move(val));
            SkipWs();
            if (_pos >= _s.size()) return false;
            if (_s[_pos] == '}') {
                ++_pos;
                return true;
            }
            if (_s[_pos] != ',') return false;
            ++_pos;
        }
        return false;
    }

    bool ParseArray(JsonValue& out, int depth) {
        out = JsonValue::MakeArray();
        ++_pos; // '['
        SkipWs();
        if (_pos < _s.size() && _s[_pos] == ']') {
            ++_pos;
            return true;
        }
        auto& arr = out.AsArray();
        while (_pos < _s.size()) {
            JsonValue elem;
            if (!ParseValue(elem, depth + 1)) return false;
            arr.push_back(std::move(elem));
            SkipWs();
            if (_pos >= _s.size()) return false;
            if (_s[_pos] == ']') {
                ++_pos;
                return true;
            }
            if (_s[_pos] != ',') return false;
            ++_pos;
        }
        return false;
    }

    static void AppendCodepointUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool ParseHex4(uint32_t& val) {
        if (_pos + 4 > _s.size()) return false;
        val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = _s[_pos++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') val |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') val |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool ParseString(std::string& out) {
        if (_pos >= _s.size() || _s[_pos] != '"') return false;
        ++_pos;
        out.clear();
        while (_pos < _s.size()) {
            char c = _s[_pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (_pos >= _s.size()) return false;
                char esc = _s[_pos++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!ParseHex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF && _pos + 2 <= _s.size() && _s[_pos] == '\\' && _s[_pos + 1] == 'u') {
                            _pos += 2;
                            uint32_t low = 0;
                            if (!ParseHex4(low)) return false;
                            if (low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            }
                        }
                        AppendCodepointUtf8(out, cp);
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseNumber(JsonValue& out) {
        size_t start = _pos;
        if (_s[_pos] == '-') ++_pos;
        if (_pos >= _s.size() || !std::isdigit(static_cast<unsigned char>(_s[_pos]))) return false;
        while (_pos < _s.size() && std::isdigit(static_cast<unsigned char>(_s[_pos]))) ++_pos;
        if (_pos < _s.size() && _s[_pos] == '.') {
            ++_pos;
            if (_pos >= _s.size() || !std::isdigit(static_cast<unsigned char>(_s[_pos]))) return false;
            while (_pos < _s.size() && std::isdigit(static_cast<unsigned char>(_s[_pos]))) ++_pos;
        }
        if (_pos < _s.size() && (_s[_pos] == 'e' || _s[_pos] == 'E')) {
            ++_pos;
            if (_pos < _s.size() && (_s[_pos] == '+' || _s[_pos] == '-')) ++_pos;
            if (_pos >= _s.size() || !std::isdigit(static_cast<unsigned char>(_s[_pos]))) return false;
            while (_pos < _s.size() && std::isdigit(static_cast<unsigned char>(_s[_pos]))) ++_pos;
        }
        double v = 0.0;
        auto [ptr, ec] = std::from_chars(_s.data() + start, _s.data() + _pos, v);
        if (ec != std::errc{}) return false;
        out = JsonValue::MakeNumber(v);
        return true;
    }
};

void EscapeJsonString(std::string& out, const std::string& s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void DumpImpl(std::string& out, const JsonValue& v, int indentStep, int depth) {
    auto newlineIndent = [&](int d) {
        if (indentStep > 0) {
            out.push_back('\n');
            out.append(static_cast<size_t>(d * indentStep), ' ');
        }
    };

    switch (v.type) {
        case JsonValue::Type::Null: out += "null"; break;
        case JsonValue::Type::Bool: out += (v.AsBool() ? "true" : "false"); break;
        case JsonValue::Type::Number: {
            double numVal = v.AsNumber();
            if (!std::isfinite(numVal)) {
                out += "0";
            } else if (std::floor(numVal) == numVal && std::abs(numVal) < 9e15) {
                char buf[48];
                std::snprintf(buf, sizeof(buf), "%.0f", numVal);
                out += buf;
            } else {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.15g", numVal);
                out += buf;
            }
            break;
        }
        case JsonValue::Type::String:
            EscapeJsonString(out, v.AsString());
            break;
        case JsonValue::Type::Array: {
            const auto& arr = v.AsArray();
            if (arr.empty()) {
                out += "[]";
                break;
            }
            out.push_back('[');
            for (size_t i = 0; i < arr.size(); ++i) {
                if (i > 0) out.push_back(',');
                newlineIndent(depth + 1);
                DumpImpl(out, arr[i], indentStep, depth + 1);
            }
            newlineIndent(depth);
            out.push_back(']');
            break;
        }
        case JsonValue::Type::Object: {
            const auto& obj = v.AsObject();
            if (obj.empty()) {
                out += "{}";
                break;
            }
            out.push_back('{');
            bool first = true;
            for (const auto& [k, val] : obj) {
                if (!first) out.push_back(',');
                first = false;
                newlineIndent(depth + 1);
                EscapeJsonString(out, k);
                out += (indentStep > 0 ? ": " : ":");
                DumpImpl(out, val, indentStep, depth + 1);
            }
            newlineIndent(depth);
            out.push_back('}');
            break;
        }
    }
}

bool WriteRawFileUtf8(const std::wstring& path, const std::string& content) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = content.empty() || (WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &written, nullptr) != FALSE && written == content.size());
    CloseHandle(h);
    return ok;
}

} // namespace

bool ParseJson(const std::string& text, JsonValue& out) {
    JsonParser parser(text);
    return parser.Parse(out);
}

std::string DumpJson(const JsonValue& val, int indent) {
    std::string out;
    out.reserve(512);
    DumpImpl(out, val, indent, 0);
    return out;
}

bool ReadFileUtf8(const std::wstring& path, std::string& out) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || sz.QuadPart > 16 * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    DWORD readBytes = 0;
    bool ok = (sz.QuadPart == 0) || (ReadFile(h, out.data(), static_cast<DWORD>(sz.QuadPart), &readBytes, nullptr) != FALSE);
    CloseHandle(h);
    if (!ok) {
        out.clear();
        return false;
    }
    out.resize(readBytes);
    return true;
}

bool WriteFileUtf8(const std::wstring& path, const std::string& content) {
    std::wstring tmpPath = path + L".tmp";
    if (WriteRawFileUtf8(tmpPath, content)) {
        if (MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE) {
            return true;
        }
        DeleteFileW(tmpPath.c_str());
    }
    return WriteRawFileUtf8(path, content);
}

} // namespace pn
