// util.h - 通用工具（编码、路径、格式化、限速统计、sha256）
#pragma once

#include <windows.h>

#include <bcrypt.h>

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace u {

// ---------- 编码 ----------
std::string wideToUtf8(const std::wstring& w);
std::wstring utf8ToWide(const std::string& s);
void enableUtf8Console();
bool consoleTryEnableAnsi();

// ---------- 字符串 ----------
std::string trim(const std::string& s);
std::string lower(const std::string& s);
bool iequals(const std::string& a, const std::string& b);
bool startsWith(const std::string& s, const std::string& p);
bool endsWith(const std::string& s, const std::string& p);
std::vector<std::string> split(const std::string& s, char delim, bool keepEmpty = false);
std::vector<std::string> splitComma(const std::string& s);
std::string join(const std::vector<std::string>& v, const std::string& sep);
std::string replaceAll(std::string s, const std::string& from, const std::string& to);
// 通配符匹配（大小写不敏感，支持 * 与 ?）
bool wildcardMatch(const std::string& pattern, const std::string& text);
std::string urlEncode(const std::string& s);
// 去掉 ANSI 控制字符后的可见宽度
int visibleWidth(const std::string& s);
std::string padOrTruncate(const std::string& s, int width);

// ---------- 路径 ----------
std::string baseName(const std::string& path);
std::string dirName(const std::string& path);
std::string pathJoin(const std::string& a, const std::string& b);
bool pathIsAbsolute(const std::string& p);
std::string makeAbsolute(const std::string& p);
bool makeDirs(const std::string& pathUtf8);
bool fileExists(const std::string& pathUtf8);
long long fileSize(const std::string& pathUtf8);
bool readFileAll(const std::string& pathUtf8, std::string& out);
bool writeFileAtomic(const std::string& pathUtf8, const std::string& content);

// ---------- 数字/时间 ----------
std::string fmtBytes(double bytes);
std::string fmtSpeed(double bytesPerSec);
std::string fmtDuration(double seconds);
double nowSec();
int64_t nowMs();
std::string fmtInt(int64_t v);

// ---------- 速率统计（滑动窗口）----------
class SpeedMeter {
 public:
  void add(int64_t bytes);
  double rate() const;  // 字节/秒
  void reset();

 private:
  static const int64_t kWindowMs = 5000;
  mutable std::mutex m_;
  std::deque<std::pair<int64_t, int64_t>> ev_;  // {时间ms, 字节}
};

// ---------- sha256 ----------
class Sha256 {
 public:
  Sha256() = default;
  ~Sha256();
  Sha256(const Sha256&) = delete;
  Sha256& operator=(const Sha256&) = delete;

  bool begin();
  bool update(const void* data, size_t len);
  bool finish(std::string& hexOut);

 private:
  BCRYPT_ALG_HANDLE alg_ = nullptr;
  BCRYPT_HASH_HANDLE hash_ = nullptr;
  std::vector<BYTE> buf_;
};

std::string toHexLower(const uint8_t* data, size_t n);

}  // namespace u
