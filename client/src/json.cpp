#include "json.h"

#include <cmath>
#include <cstdlib>
#include <limits>

namespace json {
namespace {

void appendUtf8(std::string &out, uint32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(char(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(char(0xC0 | (cp >> 6)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(char(0xE0 | (cp >> 12)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(char(0xF0 | (cp >> 18)));
    out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  }
}

class Parser {
 public:
  Parser(std::string_view text, std::string &error) : text_(text), error_(error) {}

  std::optional<Value> run() {
    skipWs();
    auto v = value(0);
    if (!v) return std::nullopt;
    skipWs();
    if (pos_ != text_.size()) return fail("trailing data");
    return v;
  }

 private:
  std::string_view text_;
  size_t pos_ = 0;
  std::string &error_;

  std::nullopt_t fail(const char *what) {
    error_ = std::string(what) + " at byte " + std::to_string(pos_);
    return std::nullopt;
  }

  void skipWs() {
    while (pos_ < text_.size()) {
      char c = text_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') pos_++;
      else break;
    }
  }

  bool consume(std::string_view s) {
    if (text_.substr(pos_, s.size()) != s) return false;
    pos_ += s.size();
    return true;
  }

  std::optional<Value> value(int depth) {
    if (depth > 64) return fail("nesting too deep");
    skipWs();
    if (pos_ >= text_.size()) return fail("unexpected end");
    char c = text_[pos_];
    if (c == '{') return objectValue(depth + 1);
    if (c == '[') return arrayValue(depth + 1);
    if (c == '"') {
      Value v;
      v.type = Type::String;
      auto s = parseString();
      if (!s) return std::nullopt;
      v.string = std::move(*s);
      return v;
    }
    if (consume("true")) {
      Value v;
      v.type = Type::Bool;
      v.boolean = true;
      return v;
    }
    if (consume("false")) {
      Value v;
      v.type = Type::Bool;
      return v;
    }
    if (consume("null")) return Value{};
    if (c == '-' || (c >= '0' && c <= '9')) return numberValue();
    return fail("unexpected character");
  }

  std::optional<Value> objectValue(int depth) {
    Value v;
    v.type = Type::Object;
    pos_++;  // {
    skipWs();
    if (pos_ < text_.size() && text_[pos_] == '}') {
      pos_++;
      return v;
    }
    for (;;) {
      skipWs();
      if (pos_ >= text_.size() || text_[pos_] != '"') return fail("expected object key");
      auto key = parseString();
      if (!key) return std::nullopt;
      skipWs();
      if (pos_ >= text_.size() || text_[pos_] != ':') return fail("expected ':'");
      pos_++;
      auto val = value(depth);
      if (!val) return std::nullopt;
      v.object.emplace_back(std::move(*key), std::move(*val));
      skipWs();
      if (pos_ >= text_.size()) return fail("unterminated object");
      if (text_[pos_] == ',') { pos_++; continue; }
      if (text_[pos_] == '}') { pos_++; return v; }
      return fail("expected ',' or '}'");
    }
  }

  std::optional<Value> arrayValue(int depth) {
    Value v;
    v.type = Type::Array;
    pos_++;  // [
    skipWs();
    if (pos_ < text_.size() && text_[pos_] == ']') {
      pos_++;
      return v;
    }
    for (;;) {
      auto val = value(depth);
      if (!val) return std::nullopt;
      v.array.push_back(std::move(*val));
      skipWs();
      if (pos_ >= text_.size()) return fail("unterminated array");
      if (text_[pos_] == ',') { pos_++; continue; }
      if (text_[pos_] == ']') { pos_++; return v; }
      return fail("expected ',' or ']'");
    }
  }

  std::optional<uint32_t> hex4() {
    if (pos_ + 4 > text_.size()) return std::nullopt;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
      char c = text_[pos_++];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
      else if (c >= 'a' && c <= 'f') v |= uint32_t(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') v |= uint32_t(c - 'A' + 10);
      else return std::nullopt;
    }
    return v;
  }

  std::optional<std::string> parseString() {
    if (pos_ >= text_.size() || text_[pos_] != '"') return std::nullopt;
    pos_++;
    std::string out;
    while (pos_ < text_.size()) {
      unsigned char c = static_cast<unsigned char>(text_[pos_++]);
      if (c == '"') return out;
      if (c < 0x20) {
        error_ = "control character in string";
        return std::nullopt;
      }
      if (c != '\\') {
        out.push_back(char(c));
        continue;
      }
      if (pos_ >= text_.size()) {
        error_ = "unterminated escape";
        return std::nullopt;
      }
      char e = text_[pos_++];
      switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          auto cp = hex4();
          if (!cp) {
            error_ = "bad unicode escape";
            return std::nullopt;
          }
          uint32_t code = *cp;
          if (code >= 0xD800 && code <= 0xDBFF && pos_ + 6 <= text_.size() &&
              text_[pos_] == '\\' && text_[pos_ + 1] == 'u') {
            size_t save = pos_;
            pos_ += 2;
            auto low = hex4();
            if (low && *low >= 0xDC00 && *low <= 0xDFFF) {
              code = 0x10000 + ((code - 0xD800) << 10) + (*low - 0xDC00);
            } else {
              pos_ = save;
            }
          }
          appendUtf8(out, code);
          break;
        }
        default:
          error_ = "unknown escape";
          return std::nullopt;
      }
    }
    error_ = "unterminated string";
    return std::nullopt;
  }

  std::optional<Value> numberValue() {
    size_t start = pos_;
    if (pos_ < text_.size() && text_[pos_] == '-') pos_++;
    while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') pos_++;
    if (pos_ < text_.size() && text_[pos_] == '.') {
      pos_++;
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') pos_++;
    }
    if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
      pos_++;
      if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) pos_++;
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') pos_++;
    }
    std::string tmp(text_.substr(start, pos_ - start));
    char *end = nullptr;
    double d = std::strtod(tmp.c_str(), &end);
    if (end == tmp.c_str() || *end != '\0') {
      pos_ = start;
      return fail("bad number");
    }
    Value v;
    v.type = Type::Number;
    v.number = d;
    return v;
  }
};

}  // namespace

const Value *Value::find(std::string_view key) const {
  if (type != Type::Object) return nullptr;
  for (const auto &kv : object) {
    if (kv.first == key) return &kv.second;
  }
  return nullptr;
}

const Value *Value::at(size_t i) const {
  return (type == Type::Array && i < array.size()) ? &array[i] : nullptr;
}

std::string Value::str(const std::string &fallback) const {
  return type == Type::String ? string : fallback;
}

int64_t Value::integer(int64_t fallback) const {
  if (type != Type::Number) return fallback;
  if (number < double(std::numeric_limits<int64_t>::min()) ||
      number > double(std::numeric_limits<int64_t>::max())) return fallback;
  return static_cast<int64_t>(number);
}

std::optional<Value> Value::parse(std::string_view text, std::string *error) {
  std::string local;
  Parser p(text, local);
  auto v = p.run();
  if (!v && error) *error = local;
  return v;
}

const Value *path(const Value *root, std::initializer_list<std::string_view> keys) {
  const Value *v = root;
  for (auto k : keys) {
    if (!v) return nullptr;
    v = v->find(k);
  }
  return v;
}

}  // namespace json
