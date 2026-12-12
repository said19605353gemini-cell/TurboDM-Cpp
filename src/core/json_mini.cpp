#include "json_mini.hpp"
#include "str_utils.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace turbodm::json {

const Value* Value::FindIgnoreCase(const std::string& key) const {
    if (type_ != Type::Object) return nullptr;
    if (auto it = obj_.find(key); it != obj_.end())
        return &it->second;
    for (const auto& kv : obj_) {
        if (str::EqualsIgnoreCase(kv.first, key))
            return &kv.second;
    }
    return nullptr;
}

std::string Value::GetString(const std::string& key, const std::string& def) const {
    const auto* v = FindIgnoreCase(key);
    return (v && v->IsString()) ? v->AsString() : def;
}

int64_t Value::GetInt(const std::string& key, int64_t def) const {
    const auto* v = FindIgnoreCase(key);
    return (v && v->IsNumber()) ? v->AsInt(def) : def;
}

double Value::GetDouble(const std::string& key, double def) const {
    const auto* v = FindIgnoreCase(key);
    return (v && v->IsNumber()) ? v->AsDouble(def) : def;
}

bool Value::GetBool(const std::string& key, bool def) const {
    const auto* v = FindIgnoreCase(key);
    return (v && (v->IsBool() || v->IsNumber())) ? v->AsBool(def) : def;
}

namespace {

void EscapeString(const std::string& s, std::string& out) {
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
                char hex[8]{};
                std::snprintf(hex, sizeof(hex), "\\u%04x", c);
                out += hex;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

void DumpImpl(const Value& v, std::string& out, bool pretty, int indent) {
    auto addIndent = [&](int lvl) {
        if (pretty) out.append(static_cast<size_t>(lvl * 2), ' ');
    };
    switch (v.GetType()) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += (v.AsBool() ? "true" : "false"); break;
    case Type::Int: out += std::to_string(v.AsInt()); break;
    case Type::Double: {
        double d = v.AsDouble();
        if (!std::isfinite(d)) { out += "null"; break; }
        char buf[64]{};
        std::snprintf(buf, sizeof(buf), "%.15g", d);
        out += buf;
        break;
    }
    case Type::String: EscapeString(v.AsString(), out); break;
    case Type::Array: {
        const auto& arr = v.AsArray();
        if (arr.empty()) { out += "[]"; break; }
        out.push_back('[');
        if (pretty) out.push_back('\n');
        for (size_t i = 0; i < arr.size(); ++i) {
            addIndent(indent + 1);
            DumpImpl(arr[i], out, pretty, indent + 1);
            if (i + 1 < arr.size()) out.push_back(',');
            if (pretty) out.push_back('\n');
        }
        addIndent(indent);
        out.push_back(']');
        break;
    }
    case Type::Object: {
        const auto& obj = v.AsObject();
        if (obj.empty()) { out += "{}"; break; }
        out.push_back('{');
        if (pretty) out.push_back('\n');
        size_t i = 0;
        for (const auto& kv : obj) {
            addIndent(indent + 1);
            EscapeString(kv.first, out);
            out += pretty ? ": " : ":";
            DumpImpl(kv.second, out, pretty, indent + 1);
            if (i + 1 < obj.size()) out.push_back(',');
            if (pretty) out.push_back('\n');
            ++i;
        }
        addIndent(indent);
        out.push_back('}');
        break;
    }
    }
}

class Parser {
public:
    explicit Parser(const std::string& s) : s_(s) {}

    bool ParseRoot(Value& out, std::string* err) {
        SkipWs();
        if (!ParseValue(out, 0)) {
            if (err) *err = err_.empty() ? "Invalid JSON" : err_;
            return false;
        }
        SkipWs();
        if (pos_ != s_.size()) {
            if (err) *err = "Trailing characters after JSON";
            return false;
        }
        return true;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;
    std::string err_;

    void SkipWs() {
        while (pos_ < s_.size()) {
            char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    static void AppendUtf8(std::string& dst, uint32_t cp) {
        if (cp <= 0x7F) {
            dst.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            dst.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            dst.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            dst.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool ParseHex4(uint32_t& code) {
        if (pos_ + 4 > s_.size()) return false;
        code = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            code <<= 4;
            if (c >= '0' && c <= '9') code |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') code |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') code |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        return true;
    }

    bool ParseString(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) { err_ = "Unterminated escape"; return false; }
                char esc = s_[pos_++];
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
                    if (!ParseHex4(cp)) { err_ = "Invalid \\u escape"; return false; }
                    if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 6 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                        size_t save = pos_;
                        pos_ += 2;
                        uint32_t low = 0;
                        if (ParseHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        } else {
                            pos_ = save;
                        }
                    }
                    AppendUtf8(out, cp);
                    break;
                }
                default: err_ = "Invalid escape sequence"; return false;
                }
            } else {
                out.push_back(c);
            }
        }
        err_ = "Unterminated string";
        return false;
    }

    bool ParseNumber(Value& out) {
        size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) return false;
        while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        bool isFloat = false;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            isFloat = true;
            ++pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            isFloat = true;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        std::string token = s_.substr(start, pos_ - start);
        if (token.empty() || token == "-") return false;
        if (isFloat) {
            out = Value(std::strtod(token.c_str(), nullptr));
        } else {
            out = Value(static_cast<int64_t>(std::strtoll(token.c_str(), nullptr, 10)));
        }
        return true;
    }

    bool ParseValue(Value& out, int depth) {
        if (depth > 128) { err_ = "JSON depth limit"; return false; }
        SkipWs();
        if (pos_ >= s_.size()) { err_ = "Unexpected EOF"; return false; }
        char c = s_[pos_];
        if (c == 'n' && s_.compare(pos_, 4, "null") == 0) { pos_ += 4; out = Value(nullptr); return true; }
        if (c == 't' && s_.compare(pos_, 4, "true") == 0) { pos_ += 4; out = Value(true); return true; }
        if (c == 'f' && s_.compare(pos_, 5, "false") == 0) { pos_ += 5; out = Value(false); return true; }
        if (c == '"') {
            std::string strVal;
            if (!ParseString(strVal)) return false;
            out = Value(std::move(strVal));
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(out);
        if (c == '[') {
            ++pos_;
            Value::Array arr;
            SkipWs();
            if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; out = Value(std::move(arr)); return true; }
            while (pos_ < s_.size()) {
                Value item;
                if (!ParseValue(item, depth + 1)) return false;
                arr.push_back(std::move(item));
                SkipWs();
                if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < s_.size() && s_[pos_] == ']') { ++pos_; out = Value(std::move(arr)); return true; }
                err_ = "Expected ',' or ']'";
                return false;
            }
            return false;
        }
        if (c == '{') {
            ++pos_;
            Value::Object obj;
            SkipWs();
            if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; out = Value(std::move(obj)); return true; }
            while (pos_ < s_.size()) {
                SkipWs();
                std::string key;
                if (!ParseString(key)) { if (err_.empty()) err_ = "Expected string key"; return false; }
                SkipWs();
                if (pos_ >= s_.size() || s_[pos_] != ':') { err_ = "Expected ':'"; return false; }
                ++pos_;
                Value val;
                if (!ParseValue(val, depth + 1)) return false;
                obj[std::move(key)] = std::move(val);
                SkipWs();
                if (pos_ < s_.size() && s_[pos_] == ',') { ++pos_; continue; }
                if (pos_ < s_.size() && s_[pos_] == '}') { ++pos_; out = Value(std::move(obj)); return true; }
                err_ = "Expected ',' or '}'";
                return false;
            }
            return false;
        }
        err_ = "Unexpected character in JSON";
        return false;
    }
};

} // namespace

std::string Value::Dump(bool pretty, int indent) const {
    std::string out;
    DumpImpl(*this, out, pretty, indent);
    return out;
}

bool Parse(const std::string& text, Value& out, std::string* errOut) {
    // Strip optional UTF-8 BOM
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        Parser p(text.substr(3));
        return p.ParseRoot(out, errOut);
    }
    Parser p(text);
    return p.ParseRoot(out, errOut);
}

} // namespace turbodm::json
