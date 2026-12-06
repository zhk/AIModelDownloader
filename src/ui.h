// ui.h - 控制台界面（总进度 / 每个文件 / 每个分块）
#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "config.h"
#include "download.h"

namespace ui {

// 持续刷新界面，直到 cancelFlag 置位
void progressLoop(Engine& eng, const Settings& st, const std::atomic<bool>& cancelFlag, bool ansi);

// 打印最终汇总
void printSummary(Engine& eng, const Settings& st);

// 交互模式：读取模型名/目录/设置；返回 false 表示用户取消
bool interactive(std::vector<std::string>& specs, Settings& st, const std::string& iniPath);

std::string askLine(const std::string& prompt, const std::string& def);
bool askYesNo(const std::string& prompt, bool def);

}  // namespace ui
