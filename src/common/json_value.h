#pragma once

#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace project {

class JsonValue {
public:
    enum class Type {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object,
    };

    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;

    JsonValue() = default;
    JsonValue(std::nullptr_t) {}
    JsonValue(bool value) : type_(Type::Bool), bool_value_(value) {}
    JsonValue(int value) : type_(Type::Number), number_value_(static_cast<double>(value)) {}
    JsonValue(double value) : type_(Type::Number), number_value_(value) {}
    JsonValue(const char* value) : type_(Type::String), string_value_(value) {}
    JsonValue(std::string value) : type_(Type::String), string_value_(std::move(value)) {}
    JsonValue(Array value) : type_(Type::Array), array_value_(std::move(value)) {}
    JsonValue(Object value) : type_(Type::Object), object_value_(std::move(value)) {}

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    bool asBool() const {
        if (!isBool()) {
            throw std::runtime_error("JsonValue is not a bool");
        }
        return bool_value_;
    }

    double asNumber() const {
        if (!isNumber()) {
            throw std::runtime_error("JsonValue is not a number");
        }
        return number_value_;
    }

    const std::string& asString() const {
        if (!isString()) {
            throw std::runtime_error("JsonValue is not a string");
        }
        return string_value_;
    }

    const Array& asArray() const {
        if (!isArray()) {
            throw std::runtime_error("JsonValue is not an array");
        }
        return array_value_;
    }

    Array& asArray() {
        if (!isArray()) {
            throw std::runtime_error("JsonValue is not an array");
        }
        return array_value_;
    }

    const Object& asObject() const {
        if (!isObject()) {
            throw std::runtime_error("JsonValue is not an object");
        }
        return object_value_;
    }

    Object& asObject() {
        if (!isObject()) {
            throw std::runtime_error("JsonValue is not an object");
        }
        return object_value_;
    }

    bool contains(const std::string& key) const {
        return isObject() && object_value_.find(key) != object_value_.end();
    }

    const JsonValue& at(const std::string& key) const {
        if (!isObject()) {
            throw std::runtime_error("JsonValue is not an object");
        }
        auto it = object_value_.find(key);
        if (it == object_value_.end()) {
            throw std::runtime_error("Missing key: " + key);
        }
        return it->second;
    }

    JsonValue& operator[](const std::string& key) {
        if (!isObject()) {
            if (!isNull()) {
                throw std::runtime_error("JsonValue is not an object");
            }
            type_ = Type::Object;
        }
        return object_value_[key];
    }

    std::string getString(const std::string& fallback = "") const {
        return isString() ? string_value_ : fallback;
    }

    double getNumber(double fallback = 0.0) const {
        return isNumber() ? number_value_ : fallback;
    }

    bool getBool(bool fallback = false) const {
        return isBool() ? bool_value_ : fallback;
    }

private:
    Type type_ = Type::Null;
    bool bool_value_ = false;
    double number_value_ = 0.0;
    std::string string_value_;
    Array array_value_;
    Object object_value_;
};

}  // namespace project
