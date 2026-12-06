// log.h - 线程安全日志（同时写入 download.log 与界面）
#pragma once

#include <string>
#include <vector>

namespace lg {

void setLogFile(const std::string& pathUtf8);
void info(const std::string& msg);
void warn(const std::string& msg);
void error(const std::string& msg);
void line(const std::string& level, const std::string& msg);

std::vector<std::string> recent(size_t count);  // 尾部若干行
// 返回 seq 之后的新日志行，并把 seq 更新为最新序号（供界面增量刷新）
std::vector<std::string> since(unsigned long long& seq);
unsigned long long seqNow();
size_t errorCount();

}  // namespace lg
