#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace json {

enum class Type { Null, Bool, Number, String, Array, Object };

class Value {
 public:
  Type type = Type::Null;
  bool boolean = false;
  double number = 0.0;
  std::string string;
  std::vector<Value> array;
  std::vector<std::pair<std::string, Value>> object;

  bool isNull() const { return type == Type::Null; }
  bool isObject() const { return type == Type::Object; }
  bool isArray() const { return type == Type::Array; }
  bool isString() const { return type == Type::String; }
  bool isNumber() const { return type == Type::Number; }

  const Value *find(std::string_view key) const;
  const Value *at(size_t i) const;
  std::string str(const std::string &fallback = {}) const;
  int64_t integer(int64_t fallback = 0) const;

  static std::optional<Value> parse(std::string_view text, std::string *error = nullptr);
};

// Convenience helpers for the handful of fixed API paths we read.
const Value *path(const Value *root, std::initializer_list<std::string_view> keys);

}  // namespace json
