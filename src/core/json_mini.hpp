#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace turbodm::json {

enum class Type { Null, Bool, Int, Double, String, Array, Object };

class Value {
public:
    using Array = std::vector<Value>;
    using Object = std::map<std::string, Value, std::less<>>;

    Value() = default;
    Value(std::nullptr_t) : type_(Type::Null) {}
    Value(bool b) : type_(Type::Bool), bVal_(b) {}
    Value(int i) : type_(Type::Int), iVal_(i) {}
    Value(int64_t i) : type_(Type::Int), iVal_(i) {}
    Value(double d) : type_(Type::Double), dVal_(d) {}
    Value(const char* s) : type_(Type::String), sVal_(s ? s : "") {}
    Value(std::string s) : type_(Type::String), sVal_(std::move(s)) {}
    Value(Array arr) : type_(Type::Array), arr_(std::move(arr)) {}
    Value(Object obj) : type_(Type::Object), obj_(std::move(obj)) {}

    static Value MakeArray() { return Value(Array{}); }
    static Value MakeObject() { return Value(Object{}); }

    Type GetType() const { return type_; }
    bool IsNull() const { return type_ == Type::Null; }
    bool IsBool() const { return type_ == Type::Bool; }
    bool IsNumber() const { return type_ == Type::Int || type_ == Type::Double; }
    bool IsString() const { return type_ == Type::String; }
    bool IsArray() const { return type_ == Type::Array; }
    bool IsObject() const { return type_ == Type::Object; }

    bool AsBool(bool def = false) const {
        if (type_ == Type::Bool) return bVal_;
        if (type_ == Type::Int) return iVal_ != 0;
        return def;
    }

    int64_t AsInt(int64_t def = 0) const {
        if (type_ == Type::Int) return iVal_;
        if (type_ == Type::Double) return static_cast<int64_t>(dVal_);
        return def;
    }

    double AsDouble(double def = 0.0) const {
        if (type_ == Type::Double) return dVal_;
        if (type_ == Type::Int) return static_cast<double>(iVal_);
        return def;
    }

    const std::string& AsString() const {
        static const std::string empty;
        return type_ == Type::String ? sVal_ : empty;
    }

    std::string AsStringOr(const std::string& def) const {
        return type_ == Type::String ? sVal_ : def;
    }

    const Array& AsArray() const {
        static const Array empty;
        return type_ == Type::Array ? arr_ : empty;
    }

    Array& MutableArray() {
        if (type_ != Type::Array) { type_ = Type::Array; arr_.clear(); }
        return arr_;
    }

    const Object& AsObject() const {
        static const Object empty;
        return type_ == Type::Object ? obj_ : empty;
    }

    Object& MutableObject() {
        if (type_ != Type::Object) { type_ = Type::Object; obj_.clear(); }
        return obj_;
    }

    Value& operator[](const std::string& key) {
        if (type_ != Type::Object) { type_ = Type::Object; obj_.clear(); }
        return obj_[key];
    }

    const Value* Find(const std::string& key) const {
        if (type_ != Type::Object) return nullptr;
        auto it = obj_.find(key);
        return it == obj_.end() ? nullptr : &it->second;
    }

    const Value* FindIgnoreCase(const std::string& key) const;
    std::string GetString(const std::string& key, const std::string& def = "") const;
    int64_t GetInt(const std::string& key, int64_t def = 0) const;
    double GetDouble(const std::string& key, double def = 0.0) const;
    bool GetBool(const std::string& key, bool def = false) const;

    void PushBack(Value v) {
        MutableArray().push_back(std::move(v));
    }

    std::string Dump(bool pretty = true, int indent = 0) const;

private:
    Type type_ = Type::Null;
    bool bVal_ = false;
    int64_t iVal_ = 0;
    double dVal_ = 0.0;
    std::string sVal_;
    Array arr_;
    Object obj_;
};

bool Parse(const std::string& text, Value& out, std::string* errOut = nullptr);

} // namespace turbodm::json
