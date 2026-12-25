// Minimal JSON parser for LSP communication.
// Parses JSON-RPC messages (objects, arrays, strings, numbers).

#pragma once

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <stdexcept>

namespace fkcpp::lsp {

class JsonValue;
using JsonObject = std::map<std::string, JsonValue>;
using JsonArray = std::vector<JsonValue>;

class JsonValue {
public:
  enum class Type { Null, Bool, Number, String, Array, Object };

  JsonValue() : type_(Type::Null) {}
  JsonValue(bool b) : type_(Type::Bool), bool_val_(b) {}
  JsonValue(double n) : type_(Type::Number), number_val_(n) {}
  JsonValue(const std::string& s) : type_(Type::String), string_val_(s) {}
  JsonValue(const char* s) : type_(Type::String), string_val_(s) {}

  static JsonValue array(const JsonArray& arr) {
    JsonValue val;
    val.type_ = Type::Array;
    val.array_val_ = arr;
    return val;
  }

  static JsonValue object(const JsonObject& obj) {
    JsonValue val;
    val.type_ = Type::Object;
    val.object_val_ = obj;
    return val;
  }

  Type type() const { return type_; }
  bool is_null() const { return type_ == Type::Null; }
  bool is_bool() const { return type_ == Type::Bool; }
  bool is_number() const { return type_ == Type::Number; }
  bool is_string() const { return type_ == Type::String; }
  bool is_array() const { return type_ == Type::Array; }
  bool is_object() const { return type_ == Type::Object; }

  bool as_bool() const { return bool_val_; }
  double as_number() const { return number_val_; }
  int as_int() const { return static_cast<int>(number_val_); }
  const std::string& as_string() const { return string_val_; }
  const JsonArray& as_array() const { return array_val_; }
  const JsonObject& as_object() const { return object_val_; }

  // Convenience accessors for objects.
  const JsonValue& operator[](const std::string& key) const {
    auto it = object_val_.find(key);
    if (it == object_val_.end()) {
      static JsonValue null_value;
      return null_value;
    }
    return it->second;
  }

  // Convenience accessors for arrays.
  const JsonValue& operator[](size_t index) const {
    if (index >= array_val_.size()) {
      static JsonValue null_value;
      return null_value;
    }
    return array_val_[index];
  }

  size_t size() const {
    if (type_ == Type::Array) return array_val_.size();
    if (type_ == Type::Object) return object_val_.size();
    return 0;
  }

private:
  Type type_;
  bool bool_val_ = false;
  double number_val_ = 0.0;
  std::string string_val_;
  JsonArray array_val_;
  JsonObject object_val_;
};

class JsonParser {
public:
  explicit JsonParser(const std::string& input);
  JsonValue parse();

private:
  const std::string& input_;
  size_t pos_;

  void skip_whitespace();
  char peek() const;
  char consume();
  void expect(char c);
  JsonValue parse_value();
  JsonValue parse_null();
  JsonValue parse_bool();
  JsonValue parse_number();
  JsonValue parse_string();
  JsonValue parse_array();
  JsonValue parse_object();
  std::string parse_string_raw();
};

}  // namespace fkcpp::lsp