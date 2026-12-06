// util.cpp
#include "util.h"

#include <bcrypt.h>

#pragma comment(lib, "bcrypt.lib")

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace u {

// ---------------- 编码 ----------------

std::string wideToUtf8(const std::wstring& w) {
  if (w.empty()) return std::string();
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  if (n <= 0) return std::string();
  std::string out((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), n, nullptr, nullptr);
  return out;
}

std::wstring utf8ToWide(const std::string& s) {
  if (s.empty()) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  if (n <= 0) return std::wstring();
  std::wstring out((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
  return out;
}

void enableUtf8Console() {
  SetConsoleOutputCP(CP_UTF8);
  SetConsoleCP(CP_UTF8);
}

bool consoleTryEnableAnsi() {
  HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
  if (h == nullptr || h == INVALID_HANDLE_VALUE) return false;
  DWORD mode = 0;
  if (!GetConsoleMode(h, &mode)) return false;  // 重定向到文件
  mode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN;
  if (!SetConsoleMode(h, mode)) {
    mode &= ~(ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN);
    SetConsoleMode(h, mode);
    return false;
  }
  return true;
}

// ---------------- 字符串 ----------------

static const char* kSpace = " \t\r\n";

std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(kSpace);
  if (a == std::string::npos) return std::string();
  size_t b = s.find_last_not_of(kSpace);
  return s.substr(a, b - a + 1);
}

std::string lower(const std::string& s) {
  std::string r = s;
  for (char& c : r)
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
  return r;
}

bool iequals(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    char x = a[i], y = b[i];
    if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
    if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
    if (x != y) return false;
  }
  return true;
}

bool startsWith(const std::string& s, const std::string& p) {
  return s.size() >= p.size() && memcmp(s.data(), p.data(), p.size()) == 0;
}

bool endsWith(const std::string& s, const std::string& p) {
  return s.size() >= p.size() && memcmp(s.data() + (s.size() - p.size()), p.data(), p.size()) == 0;
}

std::vector<std::string> split(const std::string& s, char delim, bool keepEmpty) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i <= s.size()) {
    size_t j = s.find(delim, i);
    if (j == std::string::npos) {
      std::string t = s.substr(i);
      if (keepEmpty || !t.empty()) out.push_back(t);
      break;
    }
    std::string t = s.substr(i, j - i);
    if (keepEmpty || !t.empty()) out.push_back(t);
    i = j + 1;
  }
  return out;
}

std::vector<std::string> splitComma(const std::string& s) {
  std::vector<std::string> out;
  for (auto& p : split(s, ',', true)) {
    std::string t = trim(p);
    if (!t.empty()) out.push_back(t);
  }
  return out;
}

std::string join(const std::vector<std::string>& v, const std::string& sep) {
  std::string r;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) r += sep;
    r += v[i];
  }
  return r;
}

std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
  if (from.empty()) return s;
  size_t pos = 0;
  while ((pos = s.find(from, pos)) != std::string::npos) {
    s.replace(pos, from.size(), to);
    pos += to.size();
  }
  return s;
}

bool wildcardMatch(const std::string& patIn, const std::string& txtIn) {
  std::string pat = lower(patIn), txt = lower(txtIn);
  size_t p = 0, t = 0;
  size_t star = std::string::npos, mark = 0;
  while (t < txt.size()) {
    if (p < pat.size() && (pat[p] == '?' || pat[p] == txt[t])) {
      ++p;
      ++t;
    } else if (p < pat.size() && pat[p] == '*') {
      star = p++;
      mark = t;
    } else if (star != std::string::npos) {
      p = star + 1;
      t = ++mark;
    } else {
      return false;
    }
  }
  while (p < pat.size() && pat[p] == '*') ++p;
  return p == pat.size();
}

std::string urlEncode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : s) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
        c == '_' || c == '.' || c == '~' || c == '/' || c == ':') {
      out.push_back((char)c);
    } else {
      out.push_back('%');
      out.push_back(hex[c >> 4]);
      out.push_back(hex[c & 15]);
    }
  }
  return out;
}

int visibleWidth(const std::string& s) {
  int w = 0;
  size_t i = 0;
  while (i < s.size()) {
    unsigned char c = (unsigned char)s[i];
    int len = 1;
    unsigned cp = c;
    if (c >= 0xF0) {
      len = 4;
      cp = c & 0x7;
    } else if (c >= 0xE0) {
      len = 3;
      cp = c & 0xF;
    } else if (c >= 0xC0) {
      len = 2;
      cp = c & 0x1F;
    } else if (c < 0x80) {
      cp = c;
    }
    for (int k = 1; k < len && i + k < s.size(); ++k) cp = (cp << 6) | ((unsigned)s[i + k] & 0x3F);
    i += (size_t)len;
    if (cp >= 0x1100 &&
        (cp <= 0x115F || (cp >= 0x2E80 && cp <= 0xA4CF) || (cp >= 0xAC00 && cp <= 0xD7A3) ||
         (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE6F) ||
         (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6)))
      w += 2;
    else
      w += 1;
  }
  return w;
}

std::string padOrTruncate(const std::string& s, int width) {
  if (width <= 0) return std::string();
  if (s.empty()) return std::string((size_t)width, ' ');
  if (startsWith(s, "\x1b[")) {
    // 含 ANSI 颜色序列：按可见宽度处理
    if (visibleWidth(s) <= width) return s;
  }
  if (visibleWidth(s) <= width) return s + std::string((size_t)(width - visibleWidth(s)), ' ');
  // 截断：保留尾部省略号
  std::string out;
  int w = 0;
  size_t i = 0;
  while (i < s.size() && w < width - 1) {
    unsigned char c = (unsigned char)s[i];
    int len = 1;
    unsigned cp = c;
    if (c >= 0xF0) {
      len = 4;
      cp = c & 0x7;
    } else if (c >= 0xE0) {
      len = 3;
      cp = c & 0xF;
    } else if (c >= 0xC0) {
      len = 2;
      cp = c & 0x1F;
    }
    int cw = (cp >= 0x1100) ? 2 : 1;
    if (w + cw > width - 1) break;
    out.append(s, i, (size_t)len);
    w += cw;
    i += (size_t)len;
  }
  return out + "..";
}

// ---------------- 路径 ----------------

std::string baseName(const std::string& path) {
  std::string p = path;
  while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
  size_t i = p.find_last_of("/\\");
  return i == std::string::npos ? p : p.substr(i + 1);
}

std::string dirName(const std::string& path) {
  std::string p = path;
  while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
  size_t i = p.find_last_of("/\\");
  if (i == std::string::npos) return std::string();
  return p.substr(0, i);
}

std::string pathJoin(const std::string& a, const std::string& b) {
  if (a.empty()) return b;
  if (b.empty()) return a;
  char sep = a.find('\\') != std::string::npos ? '\\' : '/';
  std::string r = a;
  if (r.back() != '/' && r.back() != '\\') r.push_back(sep);
  size_t i = 0;
  while (i < b.size() && (b[i] == '/' || b[i] == '\\')) ++i;
  r += b.substr(i);
  return r;
}

bool pathIsAbsolute(const std::string& p) {
  if (p.size() >= 2 && p[1] == ':') return true;  // C:
  if (!p.empty() && (p[0] == '\\' || p[0] == '/')) return true;
  return false;
}

std::string makeAbsolute(const std::string& p) {
  std::wstring w = utf8ToWide(p);
  wchar_t buf[4096];
  DWORD n = GetFullPathNameW(w.c_str(), (DWORD)(sizeof(buf) / sizeof(wchar_t)), buf, nullptr);
  if (n == 0 || n >= (DWORD)(sizeof(buf) / sizeof(wchar_t))) return p;
  std::string out = wideToUtf8(std::wstring(buf, n));
  while (out.size() > 3 && (out.back() == '\\' || out.back() == '/')) out.pop_back();
  return out;
}

bool makeDirs(const std::string& pathUtf8) {
  std::wstring w = utf8ToWide(pathUtf8);
  if (w.empty()) return false;
  DWORD attr = GetFileAttributesW(w.c_str());
  if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) return true;
  std::wstring cur;
  for (size_t i = 0; i < w.size(); ++i) {
    cur.push_back(w[i]);
    if (w[i] == L'\\' || w[i] == L'/') {
      if (cur.size() <= 3 && cur.find(L':') == std::wstring::npos) continue;  // 盘符/根
      CreateDirectoryW(cur.c_str(), nullptr);
    }
  }
  if (!cur.empty() && cur.back() != L'\\' && cur.back() != L'/') CreateDirectoryW(cur.c_str(), nullptr);
  attr = GetFileAttributesW(w.c_str());
  return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool fileExists(const std::string& pathUtf8) {
  DWORD a = GetFileAttributesW(utf8ToWide(pathUtf8).c_str());
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

long long fileSize(const std::string& pathUtf8) {
  WIN32_FILE_ATTRIBUTE_DATA d{};
  if (!GetFileAttributesExW(utf8ToWide(pathUtf8).c_str(), GetFileExInfoStandard, &d)) return -1;
  LARGE_INTEGER li;
  li.HighPart = d.nFileSizeHigh;
  li.LowPart = d.nFileSizeLow;
  return (long long)li.QuadPart;
}

bool readFileAll(const std::string& pathUtf8, std::string& out) {
  HANDLE h = CreateFileW(utf8ToWide(pathUtf8).c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  out.clear();
  char buf[65536];
  for (;;) {
    DWORD got = 0;
    if (!ReadFile(h, buf, sizeof(buf), &got, nullptr)) {
      CloseHandle(h);
      return !out.empty();
    }
    if (got == 0) break;
    out.append(buf, got);
    if (out.size() > 64u * 1024u * 1024u) break;
  }
  CloseHandle(h);
  return true;
}

bool writeFileAtomic(const std::string& pathUtf8, const std::string& content) {
  std::string tmp = pathUtf8 + ".tmp";
  HANDLE h = CreateFileW(utf8ToWide(tmp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  bool ok = true;
  size_t off = 0;
  while (off < content.size()) {
    DWORD n = (DWORD)std::min<size_t>(content.size() - off, 1u << 20);
    DWORD written = 0;
    if (!WriteFile(h, content.data() + off, n, &written, nullptr) || written != n) {
      ok = false;
      break;
    }
    off += written;
  }
  CloseHandle(h);
  if (!ok) {
    DeleteFileW(utf8ToWide(tmp).c_str());
    return false;
  }
  if (!MoveFileExW(utf8ToWide(tmp).c_str(), utf8ToWide(pathUtf8).c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(utf8ToWide(tmp).c_str());
    return false;
  }
  return true;
}

// ---------------- 数字/时间 ----------------

std::string fmtBytes(double bytes) {
  if (bytes < 0) return std::string("-");
  static const char* unit[] = {"B", "KB", "MB", "GB", "TB", "PB"};
  int i = 0;
  while (bytes >= 1024.0 && i < 5) {
    bytes /= 1024.0;
    ++i;
  }
  char buf[48];
  if (i == 0) snprintf(buf, sizeof(buf), "%.0f %s", bytes, unit[i]);
  else if (bytes >= 100) snprintf(buf, sizeof(buf), "%.0f %s", bytes, unit[i]);
  else snprintf(buf, sizeof(buf), "%.2f %s", bytes, unit[i]);
  return buf;
}

std::string fmtSpeed(double bps) {
  if (bps <= 0) return "-- B/s";
  return fmtBytes(bps) + "/s";
}

std::string fmtDuration(double sec) {
  if (!(sec >= 0) || sec > 999 * 3600 * 24) return "--:--";
  int s = (int)(sec + 0.5);
  int h = s / 3600, m = (s % 3600) / 60, ss = s % 60;
  char buf[48];
  if (h > 0) snprintf(buf, sizeof(buf), "%dh%02dm", h, m);
  else snprintf(buf, sizeof(buf), "%02d:%02d", m, ss);
  return buf;
}

double nowSec() {
  LARGE_INTEGER f, c;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&c);
  return (double)c.QuadPart / (double)f.QuadPart;
}

int64_t nowMs() { return (int64_t)(GetTickCount64()); }

std::string fmtInt(int64_t v) {
  char buf[32];
  snprintf(buf, sizeof(buf), "%lld", (long long)v);
  std::string s = buf;
  bool neg = !s.empty() && s[0] == '-';
  if (neg) s.erase(s.begin());
  std::string out;
  int cnt = 0;
  for (auto it = s.rbegin(); it != s.rend(); ++it) {
    out.push_back(*it);
    if (++cnt % 3 == 0 && it + 1 != s.rend()) out.push_back(',');
  }
  std::reverse(out.begin(), out.end());
  return (neg ? "-" : "") + out;
}

// ---------------- SpeedMeter ----------------

void SpeedMeter::add(int64_t bytes) {
  if (bytes <= 0) return;
  std::lock_guard<std::mutex> lk(m_);
  int64_t t = nowMs();
  ev_.push_back({t, bytes});
  while (!ev_.empty() && t - ev_.front().first > kWindowMs) ev_.pop_front();
}

double SpeedMeter::rate() const {
  std::lock_guard<std::mutex> lk(m_);
  if (ev_.empty()) return 0.0;
  int64_t t = nowMs();
  int64_t bytes = 0;
  int64_t first = t;
  for (auto& e : ev_) {
    if (t - e.first > kWindowMs) continue;
    bytes += e.second;
    if (e.first < first) first = e.first;
  }
  double span = (double)(t - first) / 1000.0;
  if (span < 0.5) span = 0.5;
  return (double)bytes / span;
}

void SpeedMeter::reset() {
  std::lock_guard<std::mutex> lk(m_);
  ev_.clear();
}

// ---------------- Sha256 ----------------

Sha256::~Sha256() {
  if (hash_) BCryptDestroyHash(hash_);
  if (alg_) BCryptCloseAlgorithmProvider(alg_, 0);
}

bool Sha256::begin() {
  if (BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
  DWORD objLen = 0, got = 0;
  if (BCryptGetProperty(alg_, BCRYPT_OBJECT_LENGTH, (PUCHAR)&objLen, sizeof(objLen), &got, 0) != 0)
    return false;
  buf_.resize(objLen);
  if (BCryptCreateHash(alg_, &hash_, buf_.data(), objLen, nullptr, 0, 0) != 0) return false;
  return true;
}

bool Sha256::update(const void* data, size_t len) {
  if (!hash_) return false;
  return BCryptHashData(hash_, (PUCHAR)data, (ULONG)len, 0) == 0;
}

bool Sha256::finish(std::string& hexOut) {
  if (!hash_) return false;
  DWORD hashLen = 0, got = 0;
  if (BCryptGetProperty(alg_, BCRYPT_HASH_LENGTH, (PUCHAR)&hashLen, sizeof(hashLen), &got, 0) != 0)
    return false;
  std::vector<BYTE> out(hashLen);
  if (BCryptFinishHash(hash_, out.data(), hashLen, 0) != 0) return false;
  hexOut = toHexLower(out.data(), out.size());
  return true;
}

std::string toHexLower(const uint8_t* data, size_t n) {
  static const char* hex = "0123456789abcdef";
  std::string s;
  s.resize(n * 2);
  for (size_t i = 0; i < n; ++i) {
    s[i * 2] = hex[data[i] >> 4];
    s[i * 2 + 1] = hex[data[i] & 15];
  }
  return s;
}

}  // namespace u
