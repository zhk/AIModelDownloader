// json.cpp - 递归下降 JSON 解析器
#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace js {
namespace {

struct Parser {
  const std::string& s;
  size_t i = 0;
  std::string err;

  explicit Parser(const std::string& t) : s(t) {}

  void skipWs() {
    while (i < s.size()) {
      char c = s[i];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++i;
      } else if (c == '/' && i + 1 < s.size() && (s[i + 1] == '/')) {
        while (i < s.size() && s[i] != '\n') ++i;
      } else {
        break;
      }
    }
  }

  bool fail(const std::string& m) {
    if (err.empty()) {
      char buf[64];
      snprintf(buf, sizeof(buf), "位置 %zu: %s", i, m.c_str());
      err = buf;
    }
    return false;
  }

  bool value(Value& out) {
    skipWs();
    if (i >= s.size()) return fail("意外结束");
    char c = s[i];
    if (c == '{') return object(out);
    if (c == '[') return array(out);
    if (c == '"') {
      std::string str;
      if (!string(str)) return false;
      out.kind = Value::Str;
      out.str = std::move(str);
      return true;
    }
    if (c == 't' || c == 'f' || c == 'n') return literal(out);
    if (c == '-' || (c >= '0' && c <= '9') || c == '+' || c == '.') return number(out);
    return fail(std::string("无法解析字符 '") + c + "'");
  }

  bool object(Value& out) {
    out.kind = Value::Obj;
    ++i;  // {
    skipWs();
    if (i < s.size() && s[i] == '}') {
      ++i;
      return true;
    }
    for (;;) {
      skipWs();
      if (i >= s.size() || s[i] != '"') return fail("对象键需要字符串");
      std::string key;
      if (!string(key)) return false;
      skipWs();
      if (i >= s.size() || s[i] != ':') return fail("缺少 ':'");
      ++i;
      Value v;
      if (!value(v)) return false;
      out.obj.emplace_back(std::move(key), std::move(v));
      skipWs();
      if (i >= s.size()) return fail("对象未结束");
      if (s[i] == ',') {
        ++i;
        continue;
      }
      if (s[i] == '}') {
        ++i;
        return true;
      }
      return fail("对象中缺少 ',' 或 '}'");
    }
  }

  bool array(Value& out) {
    out.kind = Value::Arr;
    ++i;  // [
    skipWs();
    if (i < s.size() && s[i] == ']') {
      ++i;
      return true;
    }
    for (;;) {
      Value v;
      if (!value(v)) return false;
      out.arr.push_back(std::move(v));
      skipWs();
      if (i >= s.size()) return fail("数组未结束");
      if (s[i] == ',') {
        ++i;
        continue;
      }
      if (s[i] == ']') {
        ++i;
        return true;
      }
      return fail("数组中缺少 ',' 或 ']'");
    }
  }

  static void appendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
      out.push_back((char)cp);
    } else if (cp < 0x800) {
      out.push_back((char)(0xC0 | (cp >> 6)));
      out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out.push_back((char)(0xE0 | (cp >> 12)));
      out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
      out.push_back((char)(0xF0 | (cp >> 18)));
      out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back((char)(0x80 | (cp & 0x3F)));
    }
  }

  bool hex4(unsigned& cp) {
    if (i + 4 > s.size()) return fail("\\u 不完整");
    cp = 0;
    for (int k = 0; k < 4; ++k) {
      char c = s[i + k];
      unsigned d;
      if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
      else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
      else return fail("\\u 十六进制非法");
      cp = cp * 16 + d;
    }
    i += 4;
    return true;
  }

  bool string(std::string& out) {
    ++i;  // "
    for (;;) {
      if (i >= s.size()) return fail("字符串未结束");
      char c = s[i++];
      if (c == '"') return true;
      if (c != '\\') {
        out.push_back(c);
        continue;
      }
      if (i >= s.size()) return fail("转义未结束");
      char e = s[i++];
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
          unsigned cp = 0;
          if (!hex4(cp)) return false;
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
              i += 2;
              unsigned lo = 0;
              if (!hex4(lo)) return false;
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
          }
          appendUtf8(out, cp);
          break;
        }
        default:
          out.push_back(e);
          break;
      }
    }
  }

  bool number(Value& out) {
    size_t start = i;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
    bool digits = false;
    while (i < s.size()) {
      char c = s[i];
      if (c >= '0' && c <= '9') {
        digits = true;
        ++i;
      } else if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') {
        ++i;
      } else {
        break;
      }
    }
    if (!digits) return fail("非法数字");
    out.kind = Value::Num;
    out.num = atof(s.substr(start, i - start).c_str());
    return true;
  }

  bool literal(Value& out) {
    if (s.compare(i, 4, "true") == 0) {
      out.kind = Value::Bool;
      out.b = true;
      i += 4;
      return true;
    }
    if (s.compare(i, 5, "false") == 0) {
      out.kind = Value::Bool;
      out.b = false;
      i += 5;
      return true;
    }
    if (s.compare(i, 4, "null") == 0) {
      out.kind = Value::Null;
      i += 4;
      return true;
    }
    return fail("非法字面量");
  }
};

}  // namespace

bool parse(const std::string& text, Value& out, std::string* err) {
  Parser p(text);
  if (!p.value(out)) {
    if (err) *err = p.err;
    return false;
  }
  return true;
}

}  // namespace js
