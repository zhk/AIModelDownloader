// log.cpp
#include "log.h"

#include "util.h"

#include <windows.h>

#include <cstdio>
#include <deque>
#include <mutex>

namespace lg {
namespace {

std::mutex g_mu;
std::deque<std::string> g_tail;
unsigned long long g_seqBase = 0;  // g_tail[0] 的绝对序号
std::string g_logFile;
size_t g_errors = 0;

void push(const std::string& lineUtf8, bool isError) {
  std::lock_guard<std::mutex> lk(g_mu);
  g_tail.push_back(lineUtf8);
  if (isError) ++g_errors;
  while (g_tail.size() > 400) {
    g_tail.pop_front();
    ++g_seqBase;
  }
  if (g_logFile.empty()) return;
  HANDLE h = CreateFileW(u::utf8ToWide(g_logFile).c_str(), FILE_APPEND_DATA,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                         nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  LARGE_INTEGER sz{};
  DWORD written = 0;
  if (GetFileSizeEx(h, &sz) && sz.QuadPart == 0) {
    static const char kBom[3] = {'\xEF', '\xBB', '\xBF'};
    WriteFile(h, kBom, 3, &written, nullptr);
  }
  std::string s = lineUtf8 + "\r\n";
  WriteFile(h, s.data(), (DWORD)s.size(), &written, nullptr);
  CloseHandle(h);
}

}  // namespace

void setLogFile(const std::string& pathUtf8) {
  std::lock_guard<std::mutex> lk(g_mu);
  g_logFile = pathUtf8;
}

void line(const std::string& level, const std::string& msg) {
  SYSTEMTIME st{};
  GetLocalTime(&st);
  char ts[24];
  snprintf(ts, sizeof(ts), "%02d:%02d:%02d", st.wHour, st.wMinute, st.wSecond);
  std::string out = std::string("[") + ts + "] " + level + " " + msg;
  push(out, level == "错误");
}

void info(const std::string& m) { line("信息", m); }
void warn(const std::string& m) { line("警告", m); }
void error(const std::string& m) { line("错误", m); }

std::vector<std::string> recent(size_t count) {
  std::lock_guard<std::mutex> lk(g_mu);
  std::vector<std::string> out;
  size_t start = g_tail.size() > count ? g_tail.size() - count : 0;
  for (size_t i = start; i < g_tail.size(); ++i) out.push_back(g_tail[i]);
  return out;
}

std::vector<std::string> since(unsigned long long& seq) {
  std::vector<std::string> out;
  std::lock_guard<std::mutex> lk(g_mu);
  if (seq < g_seqBase) seq = g_seqBase;
  if (seq > g_seqBase + g_tail.size()) seq = g_seqBase + g_tail.size();
  for (unsigned long long i = seq; i < g_seqBase + g_tail.size(); ++i) out.push_back(g_tail[(size_t)(i - g_seqBase)]);
  seq = g_seqBase + g_tail.size();
  return out;
}

unsigned long long seqNow() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_seqBase + g_tail.size();
}

size_t errorCount() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_errors;
}

}  // namespace lg
