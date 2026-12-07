// ui.cpp - 控制台进度界面
#include "ui.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <thread>

#include "log.h"
#include "util.h"

namespace {

const char* kReset = "\x1b[0m";
const char* kGreen = "\x1b[32m";
const char* kRed = "\x1b[31m";
const char* kYellow = "\x1b[33m";
const char* kCyan = "\x1b[36m";
const char* kDim = "\x1b[2m";
const char* kBold = "\x1b[1m";

std::string col(const Settings& st, const char* c) { return st.uiColor ? c : ""; }

std::string bar(double frac, int width, bool ascii) {
  if (width < 4) width = 4;
  if (!(frac >= 0.0)) frac = 0.0;
  if (frac > 1.0) frac = 1.0;
  int filled = (int)(frac * width + 0.49);
  std::string s = "[";
  for (int i = 0; i < width; ++i) {
    if (ascii)
      s += (i < filled ? '#' : '.');
    else
      s += (i < filled ? "\xE2\x96\x88" : "\xE2\x96\x91");  // █ ░
  }
  s += "]";
  return s;
}

std::string pctStr(double f) {
  char b[24];
  snprintf(b, sizeof(b), "%5.1f%%", f * 100.0);
  return b;
}

void consoleSize(int& rows, int& cols) {
  rows = 32;
  cols = 110;
  HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
  CONSOLE_SCREEN_BUFFER_INFO i{};
  if (h && h != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(h, &i)) {
    rows = i.dwSize.Y;
    cols = i.dwSize.X;
  }
}

const char* stateName(int s) {
  switch (s) {
    case 0: return "等待";
    case 1: return "下载中";
    case 2: return "完成";
    case 3: return "失败";
    default: return "?";
  }
}

}  // namespace

namespace ui {

void progressLoop(Engine& eng, const Settings& st, const std::atomic<bool>& cancelFlag, bool ansi) {
  if (ansi) fputs("\x1b[?25l", stdout);
  std::string prev;
  int64_t plainNext = 0;
  while (!cancelFlag.load()) {
    int rows = 32, cols = 100;
    consoleSize(rows, cols);
    if (cols < 60) cols = 60;

    long long tSize = eng.totalSize();
    long long tDone = eng.totalDone();
    double speed = eng.totalSpeed();
    double frac = tSize > 0 ? (double)tDone / (double)tSize : 0.0;
    double eta = speed > 1.0 ? (double)(tSize - tDone) / speed : -1.0;

    std::vector<std::string> L;
    {
      int barW = std::max(10, cols - 88);
      std::string line = col(st, kBold);
      line += "AI 模型下载器  ";
      line += col(st, "");
      line += "总进度 ";
      line += col(st, frac >= 1.0 ? kGreen : kCyan);
      line += bar(frac, barW, st.asciiUi);
      line += col(st, kReset);
      line += " " + pctStr(frac);
      line += "  " + u::fmtBytes((double)tDone) + "/" + u::fmtBytes((double)tSize);
      line += "  " + u::fmtSpeed(speed);
      line += "  连接 " + std::to_string(eng.activeConnections());
      line += "  分块 " + std::to_string(eng.totalChunksDone()) + "/" + std::to_string(eng.totalChunks());
      line += "  剩余 " + u::fmtDuration(eta);
      line += col(st, kReset);
      L.push_back(line);
    }

    size_t files = eng.fileCount();
    int budget = rows - 4;  // 预留：总进度 + 空行 + 2 行日志
    if (budget < 4) budget = 4;
    int used = 0;
    size_t shown = 0;
    for (size_t i = 0; i < files; ++i) {
      SnapFile sf = eng.snapshot(i, (size_t)std::max(0, st.maxChunkLines));
      int chunkLines = std::min<int>((int)sf.chunks.size(), std::max(0, st.maxChunkLines));
      int need = 1 + (st.maxChunkLines > 0 ? chunkLines : 0);
      if (used + need > budget && shown > 0) break;
      ++shown;
      used += need;

      double ff = sf.size > 0 ? (double)sf.done / (double)sf.size : 0.0;
      std::string tag = sf.skipped ? "跳过" : (sf.complete ? "完成" : (sf.failed ? "失败" : "下载"));
      const char* tc = sf.complete ? kGreen : (sf.failed ? kRed : (sf.skipped ? kDim : kYellow));
      int nameW = std::max(12, cols - 76);
      std::string line = col(st, tc);
      line += std::string(" ") + tag + " ";
      line += col(st, kReset);
      line += u::padOrTruncate(sf.name, nameW);
      line += " " + col(st, sf.complete ? kGreen : kCyan) + bar(ff, 18, st.asciiUi) + col(st, kReset);
      line += " " + pctStr(ff);
      line += " " + u::fmtBytes((double)sf.done) + "/" + u::fmtBytes((double)sf.size);
      line += " " + u::fmtSpeed(sf.speed);
      line += " 分块 " + std::to_string(sf.completed) + "/" + std::to_string(sf.total);
      if (sf.failedCount > 0) line += std::string(col(st, kRed)) + " 失败 " + std::to_string(sf.failedCount) + col(st, kReset);
      if (sf.hashing) line += " 校验中";
      line += " [" + sf.sites + "]";
      L.push_back(line);

      if (sf.skipped && !sf.error.empty()) {
        L.push_back(std::string(col(st, kDim)) + "   " + sf.skipReason + col(st, kReset));
        continue;
      }
      int shownChunks = 0, hidden = 0;
      for (auto& c : sf.chunks) {
        if (st.maxChunkLines <= 0) break;
        if (shownChunks >= st.maxChunkLines) {
          ++hidden;
          continue;
        }
        ++shownChunks;
        double cf = c.size > 0 ? (double)c.done / (double)c.size : 0.0;
        const char* cc = c.state == 2 ? kGreen : (c.state == 3 ? kRed : (c.state == 1 ? kYellow : kDim));
        char idx[16];
        snprintf(idx, sizeof(idx), "#%02d", c.index + 1);
        std::string cl = "   ";
        cl += col(st, cc);
        cl += idx + std::string(" ");
        cl += bar(cf, 16, st.asciiUi);
        cl += " " + pctStr(cf);
        cl += " " + u::fmtBytes((double)c.done) + "/" + u::fmtBytes((double)c.size);
        cl += " ";
        cl += stateName(c.state);
        if (!c.site.empty()) cl += " @" + c.site;
        if (c.state == 3 && !c.err.empty()) cl += " " + u::padOrTruncate(c.err, 40);
        cl += col(st, kReset);
        L.push_back(cl);
      }
      if (hidden > 0)
        L.push_back(std::string(col(st, kDim)) + "   … 还有 " + std::to_string(hidden) + " 个分块未显示" +
                    col(st, kReset));
    }
    if (shown < files)
      L.push_back(std::string(col(st, kDim)) + "   … 还有 " + std::to_string(files - shown) +
                  " 个文件未显示" + col(st, kReset));

    if (cancelFlag.load()) L.push_back("正在停止…");
    else if (eng.cancelled()) L.push_back("正在停止…");
    else
      L.push_back(std::string(col(st, kDim)) + "   Ctrl+C 停止（已完成的分块会保存，可再次运行续传）" + col(st, kReset));

    auto logs = lg::recent(2);
    for (auto& s : logs) L.push_back(std::string(col(st, kDim)) + "   " + s + col(st, kReset));

    if (ansi) {
      std::string out = "\x1b[H";
      for (auto& l : L) {
        out += "\x1b[2K";
        out += l;
        out += "\r\n";
      }
      out += "\x1b[J";
      if (out != prev) {
        fputs(out.c_str(), stdout);
        fflush(stdout);
        prev = out;
      }
    } else {
      int64_t now = u::nowMs();
      if (now >= plainNext) {
        plainNext = now + 5000;
        printf("[%s] %s/%s %s 分块 %lld/%lld 文件 %zu\n", pctStr(frac).c_str(),
               u::fmtBytes((double)tDone).c_str(), u::fmtBytes((double)tSize).c_str(),
               u::fmtSpeed(speed).c_str(), (long long)eng.totalChunksDone(), (long long)eng.totalChunks(),
               files);
        fflush(stdout);
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
  }
  if (ansi) fputs("\x1b[?25h\x1b[J", stdout);
  fflush(stdout);
}

void printSummary(Engine& eng, const Settings& st) {
  (void)st;
  size_t files = eng.fileCount();
  long long ok = 0, fail = 0, skip = 0;
  printf("\n---- 结果 ----\n");
  for (size_t i = 0; i < files; ++i) {
    SnapFile sf = eng.snapshot(i, 0);
    if (sf.skipped) {
      ++skip;
      printf("  跳过  %s  (%s)\n", sf.name.c_str(), u::fmtBytes((double)sf.size).c_str());
      continue;
    }
    if (sf.complete) {
      ++ok;
      printf("  完成  %s  %s%s -> %s\n", sf.name.c_str(), u::fmtBytes((double)sf.size).c_str(),
             sf.shaOk ? "  [sha256 已校验]" : "", sf.outPath.c_str());
    } else {
      ++fail;
      printf("  未完成 %s  %s/%s  分块 %d/%d  %s\n", sf.name.c_str(), u::fmtBytes((double)sf.done).c_str(),
             u::fmtBytes((double)sf.size).c_str(), sf.completed, sf.total,
             sf.error.empty() ? "已中断，可续传" : sf.error.c_str());
    }
  }
  printf("  合计: 完成 %lld  未完成 %lld  跳过 %lld   总计 %s\n", ok, fail, skip,
         u::fmtBytes((double)eng.totalSize()).c_str());
  fflush(stdout);
}

std::string askLine(const std::string& prompt, const std::string& def) {
  if (def.empty())
    printf("%s", prompt.c_str());
  else
    printf("%s [%s]: ", prompt.c_str(), def.c_str());
  fflush(stdout);
  std::string line;
  if (!std::getline(std::cin, line)) return def;
  line = u::trim(line);
  if (line.empty()) return def;
  return line;
}

bool askYesNo(const std::string& prompt, bool def) {
  printf("%s [%s]: ", prompt.c_str(), def ? "Y/n" : "y/N");
  fflush(stdout);
  std::string line;
  if (!std::getline(std::cin, line)) return def;
  line = u::lower(u::trim(line));
  if (line.empty()) return def;
  return line == "y" || line == "yes" || line == "1";
}

bool interactive(std::vector<std::string>& specs, Settings& st, const std::string& iniPath) {
  printf("=== AI 模型多站点分块下载器 ===\n");
  printf("模型文件（一行一个，空行结束）。支持写法:\n");
  printf("  org/仓库/路径/文件名            例: Qwen/Qwen2.5-0.5B-Instruct/model.safetensors\n");
  printf("  org/仓库                        下载整个仓库的模型文件\n");
  printf("  org/仓库/*.safetensors          通配符\n");
  printf("  https://...                     直接 URL\n");
  printf("  文件名.ext                      按文件名搜索仓库\n");
  printf("输入> \n");
  for (;;) {
    std::string line;
    if (!std::getline(std::cin, line)) break;
    line = u::trim(line);
    if (line.empty()) break;
    if (line == "q" || line == "quit" || line == "exit") return false;
    specs.push_back(line);
  }
  if (specs.empty()) return false;

  st.outDir = askLine("下载目录", st.outDir);
  std::string th = askLine("并发线程数", std::to_string(st.threads));
  if (!th.empty()) st.threads = atoi(th.c_str());
  std::string cm = askLine("分块大小(MB)", std::to_string(st.chunkMB));
  if (!cm.empty()) st.chunkMB = atoi(cm.c_str());
  st.sitesCsv = askLine("启用的站点", st.sitesCsv);
  std::string tk = askLine("HF token(可留空)", st.token);
  if (!tk.empty()) st.token = tk;
  printf("(配置文件: %s)\n", iniPath.c_str());
  return true;
}

}  // namespace ui
