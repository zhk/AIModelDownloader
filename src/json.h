// json.h - 极简 JSON 解析（无第三方依赖）
#pragma once

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace js {

struct Value {
  enum Kind { Null, Bool, Num, Str, Arr, Obj } kind = Null;
  bool b = false;
  double num = 0;
  std::string str;
  std::vector<Value> arr;
  std::vector<std::pair<std::string, Value>> obj;

  const Value* at(const std::string& key) const {
    for (auto& kv : obj)
      if (kv.first == key) return &kv.second;
    return nullptr;
  }
  // 支持 "Data.Files" 这种点号路径
  const Value* path(const std::string& dotted) const {
    const Value* cur = this;
    size_t i = 0;
    while (cur) {
      size_t j = dotted.find('.', i);
      std::string key = dotted.substr(i, j == std::string::npos ? std::string::npos : j - i);
      cur = cur->at(key);
      if (j == std::string::npos) break;
      i = j + 1;
    }
    return cur;
  }
  const std::vector<Value>* asArr() const { return kind == Arr ? &arr : nullptr; }
  std::string asStr(const std::string& def = std::string()) const {
    return kind == Str ? str : (kind == Num ? std::to_string((long long)num) : def);
  }
  double asNum(double def = 0) const { return kind == Num ? num : (kind == Str ? atof(str.c_str()) : def); }
  bool asBool(bool def = false) const {
    if (kind == Bool) return b;
    if (kind == Num) return num != 0;
    return def;
  }
  bool isNull() const { return kind == Null; }
};

bool parse(const std::string& text, Value& out, std::string* err = nullptr);

}  // namespace js
