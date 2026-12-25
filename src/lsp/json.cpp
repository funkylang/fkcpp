// Minimal JSON parser implementation.

#include <fkcpp/lsp/json.hpp>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace fkcpp::lsp {

JsonParser::JsonParser(const std::string& input) : input_(input), pos_(0) {}

JsonValue JsonParser::parse() {
  skip_whitespace();
  JsonValue value = parse_value();
  return value;
}

void JsonParser::skip_whitespace() {
  while (pos_ < input_.size() && std::isspace(input_[pos_])) {
    ++pos_;
  }
}

char JsonParser::peek() const {
  if (pos_ >= input_.size()) {
    throw std::runtime_error("JSON parse error: unexpected end of input");
  }
  return input_[pos_];
}

char JsonParser::consume() {
  if (pos_ >= input_.size()) {
    throw std::runtime_error("JSON parse error: unexpected end of input");
  }
  return input_[pos_++];
}

void JsonParser::expect(char c) {
  char actual = consume();
  if (actual != c) {
    std::ostringstream oss;
    oss << "JSON parse error: expected '" << c << "' but got '" << actual << "'";
    throw std::runtime_error(oss.str());
  }
}

JsonValue JsonParser::parse_value() {
  skip_whitespace();
  char c = peek();

  if (c == 'n') return parse_null();
  if (c == 't' || c == 'f') return parse_bool();
  if (c == '"') return JsonValue(parse_string());
  if (c == '[') return parse_array();
  if (c == '{') return parse_object();
  if (c == '-' || std::isdigit(c)) return parse_number();

  throw std::runtime_error(std::string("JSON parse error: unexpected character '") + c + "'");
}

JsonValue JsonParser::parse_null() {
  expect('n'); expect('u'); expect('l'); expect('l');
  return JsonValue();
}

JsonValue JsonParser::parse_bool() {
  if (peek() == 't') {
    expect('t'); expect('r'); expect('u'); expect('e');
    return JsonValue(true);
  } else {
    expect('f'); expect('a'); expect('l'); expect('s'); expect('e');
    return JsonValue(false);
  }
}

JsonValue JsonParser::parse_number() {
  size_t start = pos_;
  if (peek() == '-') consume();
  while (pos_ < input_.size() && std::isdigit(peek())) consume();
  if (pos_ < input_.size() && peek() == '.') {
    consume();
    while (pos_ < input_.size() && std::isdigit(peek())) consume();
  }
  if (pos_ < input_.size() && (peek() == 'e' || peek() == 'E')) {
    consume();
    if (pos_ < input_.size() && (peek() == '+' || peek() == '-')) consume();
    while (pos_ < input_.size() && std::isdigit(peek())) consume();
  }
  std::string num_str = input_.substr(start, pos_ - start);
  return JsonValue(std::stod(num_str));
}

std::string JsonParser::parse_string_raw() {
  expect('"');
  std::string result;
  while (true) {
    char c = consume();
    if (c == '"') break;
    if (c == '\\') {
      char escaped = consume();
      switch (escaped) {
        case '"': result += '"'; break;
        case '\\': result += '\\'; break;
        case '/': result += '/'; break;
        case 'b': result += '\b'; break;
        case 'f': result += '\f'; break;
        case 'n': result += '\n'; break;
        case 'r': result += '\r'; break;
        case 't': result += '\t'; break;
        case 'u': {
          // Unicode escape — simplified: just skip 4 hex digits.
          for (int i = 0; i < 4; ++i) consume();
          result += '?';  // placeholder
          break;
        }
        default:
          throw std::runtime_error("JSON parse error: invalid escape sequence");
      }
    } else {
      result += c;
    }
  }
  return result;
}

JsonValue JsonParser::parse_string() {
  return JsonValue(parse_string_raw());
}

JsonValue JsonParser::parse_array() {
  expect('[');
  JsonArray arr;
  skip_whitespace();
  if (peek() == ']') {
    consume();
    return JsonValue::array(arr);
  }
  while (true) {
    arr.push_back(parse_value());
    skip_whitespace();
    char c = consume();
    if (c == ']') break;
    if (c != ',') {
      throw std::runtime_error("JSON parse error: expected ',' or ']' in array");
    }
  }
  return JsonValue::array(arr);
}

JsonValue JsonParser::parse_object() {
  expect('{');
  JsonObject obj;
  skip_whitespace();
  if (peek() == '}') {
    consume();
    return JsonValue::object(obj);
  }
  while (true) {
    skip_whitespace();
    std::string key = parse_string_raw();
    skip_whitespace();
    expect(':');
    obj[key] = parse_value();
    skip_whitespace();
    char c = consume();
    if (c == '}') break;
    if (c != ',') {
      throw std::runtime_error("JSON parse error: expected ',' or '}' in object");
    }
  }
  return JsonValue::object(obj);
}

}  // namespace fkcpp::lsp