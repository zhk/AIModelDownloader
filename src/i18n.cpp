// i18n.cpp - 界面词条表 + lang\<代号>.ini 覆盖
//
// 中文/英文词条都写在下表里（唯一来源），改文案只改这张表：
//   build\amdlg.exe --dump-lang build\lang    # 从表里导出 lang\zh-CN.ini / lang\en-US.ini
// 安装包带的 lang\*.ini 就是这个导出结果；用户改过之后不用重新编译，删掉就用回内置文案。
#include "i18n.h"

#include <windows.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "config.h"
#include "util.h"

namespace i18n {
namespace {

struct Entry {
  const char* key;
  const char* zh;
  const char* en;
};

// 词条表。{0} {1} 是占位符（i18n::format 替换），\n 由 ini 覆盖文件里的写法决定
const Entry kTable[] = {
    // ---------------- 窗口标题 ----------------
    {"app.title", "AI 模型多站点分块下载器", "AI Model Multi-Site Downloader"},
    {"win.settings", "设置", "Settings"},
    {"win.task", "添加下载任务", "Add Download Task"},

    // ---------------- 主窗口：下载目录那一行 ----------------
    {"main.outdir", "下载目录", "Download folder"},
    {"main.browse", "浏览…", "Browse…"},
    {"main.openout", "打开目录", "Open folder"},
    {"main.recent", "最近…", "Recent…"},
    {"main.addtask", "+ 添加下载任务", "+ Add download task"},
    {"main.stop", "停止", "Stop"},
    {"main.cancel", "取消", "Cancel"},
    {"main.resume", "继续", "Resume"},
    {"main.log", "日志", "Log"},

    // ---------------- 主窗口：整体信息那一行 ----------------
    {"main.idle", "尚未添加模型", "No models added yet"},
    {"main.pending", "已添加 {0} 个任务，状态见下方列表", "{0} task(s) added — see the list below"},
    {"main.summary", "整体速度 {0}   {1} / {2}   下载中 {3} / 全部 {4}",
     "Total {0}   {1} / {2}   downloading {3} / {4}"},
    {"main.stopped", "已停止 {0}", "stopped {0}"},

    // ---------------- 左侧文件列表的列名 ----------------
    {"col.file", "文件", "File"},
    {"col.status", "状态", "Status"},
    {"col.pct", "进度", "Progress"},
    {"col.speed", "速度", "Speed"},
    {"col.eta", "剩余", "Left"},
    {"col.chunks", "分块", "Chunks"},

    // ---------------- 右侧分块列表的列名 ----------------
    {"ccol.chunk", "分块", "Chunk"},
    {"ccol.done", "已下载", "Done"},
    {"ccol.size", "大小", "Size"},
    {"ccol.site", "站点", "Site"},
    {"ccol.err", "错误", "Error"},

    // ---------------- 文件 / 分块状态 ----------------
    {"st.skipped", "跳过", "Skipped"},
    {"st.cancelled", "已取消", "Cancelled"},
    {"st.stopped", "已停止", "Stopped"},
    {"st.failed", "失败", "Failed"},
    {"st.doneOk", "完成+校验", "Done+verified"},
    {"st.done", "完成", "Done"},
    {"st.verifying", "校验中", "Verifying"},
    {"st.downloading", "下载中", "Downloading"},
    {"st.waiting", "等待", "Waiting"},

    // ---------------- 解析占位行 ----------------
    {"pst.resolving", "正在解析…", "Resolving…"},
    {"pst.failed", "解析失败", "Resolve failed"},
    {"pst.task", "(任务)", "(task)"},

    // ---------------- 菜单栏 ----------------
    {"menu.file", "文件", "File"},
    {"menu.openDir", "选择下载目录…", "Choose download folder…"},
    {"menu.recent", "最近下载目录…", "Recent folders…"},
    {"menu.openOut", "打开下载目录", "Open download folder"},
    {"menu.settings", "设置…", "Settings…"},
    {"menu.exit", "退出", "Exit"},
    {"menu.download", "下载", "Download"},
    {"menu.addTask", "添加下载任务…", "Add download task…"},
    {"menu.resume", "继续已停止/失败的任务", "Resume stopped/failed tasks"},
    {"menu.view", "视图", "View"},
    {"menu.clearLog", "清空日志显示", "Clear log view"},
    {"menu.help", "帮助", "Help"},
    {"menu.about", "关于", "About"},

    // ---------------- 文件行右键菜单 ----------------
    {"fm.stop", "停止下载（保留断点）", "Stop (keep checkpoint)"},
    {"fm.resume", "继续下载（从断点接着传）", "Resume (from checkpoint)"},
    {"fm.cancel", "取消下载（删除断点）", "Cancel (drop checkpoint)"},
    {"fm.restart", "重新开始（清空断点重下）", "Restart (drop checkpoint, start over)"},
    {"fm.clear", "清除（从列表移除）", "Clear (remove from list)"},
    {"fm.locate", "在资源管理器中定位", "Show in File Explorer"},

    // ---------------- 提示框 / 对话框 ----------------
    {"msg.hint", "提示", "Notice"},
    {"msg.browseTitle", "选择下载目录", "Choose download folder"},
    {"msg.noRecent", "还没有记录过下载目录：用“浏览…”选一次就会自动记住",
     "No folder history yet — pick one with “Browse…” once and it is remembered"},
    {"msg.saveFailed", "保存配置失败", "Failed to save settings"},
    {"msg.busy", "下载进行中不能修改设置，请等当前任务结束。",
     "Settings can't be changed while a download is running — wait for it to finish."},
    {"msg.resumeNone",
     "没有可继续的文件。\n\n还在下载中的任务不用继续；用过“取消”的文件断点已被删除，需要重新“添加下载任务”。",
     "Nothing to resume.\n\nRunning tasks don't need it, and files you cancelled have lost their checkpoint — "
     "add the task again."},
    {"msg.resumeTitle", "继续下载", "Resume download"},
    {"msg.cancelTitle", "确认取消", "Confirm cancel"},
    {"msg.cancelText",
     "取消下载会删除该文件的断点文件（.part / .state），已下载的进度将丢失。\n\n确定要取消 {0} 吗？",
     "Cancelling deletes this file's checkpoint (.part / .state); the downloaded progress is lost.\n\n"
     "Cancel {0}?"},
    {"msg.noSpec", "请至少输入一个大模型名字（一行一个）", "Enter at least one model name (one per line)"},
    {"msg.noSite", "没有勾选任何站点，先去“设置”里勾一个", "No site is selected — tick one in Settings first"},
    {"msg.noPick", "检测到 {0} 个文件，但一个都没勾选。\n\n先勾上要下载的文件（或点“全选”）。",
     "{0} files found but none is ticked.\n\nTick the files you want (or click “Select all”)."},
    {"about.text",
     "AI 模型多站点分块下载器（图形界面）  版本 {0}\n"
     "支持 HuggingFace / hf-mirror / 魔搭 ModelScope\n"
     "多线程分块 · 多站点并行 · 断点续传 · sha256 校验\n"
     "纯 Win32 + WinHTTP，无第三方库\n"
     "MIT License  Copyright (c) 2026 Zhang Kun",
     "AI Model Multi-Site Downloader (GUI)  version {0}\n"
     "Supports HuggingFace / hf-mirror / ModelScope\n"
     "Multi-threaded chunks · parallel sites · resume · sha256 verify\n"
     "Plain Win32 + WinHTTP, no third-party libraries\n"
     "MIT License  Copyright (c) 2026 Zhang Kun"},

    // ---------------- 添加下载任务对话框 ----------------
    {"task.label",
     "模型名字（一行一个：org/仓库、org/仓库/*.gguf、直接 URL 都行；#sha256 用于校验）",
     "Model names (one per line: org/repo, org/repo/*.gguf or a direct URL; add #sha256 to verify)"},
    {"probe.button", "检测资源", "Probe"},
    {"probe.all", "全选", "Select all"},
    {"probe.none", "全不选", "Select none"},
    {"probe.ok", "确定并下载", "Download"},
    {"probe.running", "正在检测资源…（站点列表 API 有时要十几秒）",
     "Probing… (the site listing API can take 10+ seconds)"},
    {"probe.count", "检测到 {0} 个文件，已勾选 {1} 个", "{0} files found, {1} ticked"},
    {"probe.empty", "没有检测到文件：检查写法 / 站点 / token；不检测也可以直接按写法下载",
     "No files found: check the spec / sites / token (you can also download without probing)"},
    {"probe.idle", "先点“检测资源”看这次写法会下哪些文件（不检测就直接按写法下全部）",
     "Click “Probe” to see which files this spec would download (or just download them all)"},

    // ---------------- 设置窗口 ----------------
    // 内置站点的显示名（自定义站点 site.<id> 用 ini 里写的名字，不走词条表）
    {"site.hf.label", "HuggingFace", "HuggingFace"},
    {"site.hf-mirror.label", "HF镜像(hf-mirror)", "HF mirror (hf-mirror)"},
    {"site.modelscope.label", "魔搭ModelScope", "ModelScope"},
    {"site.aifasthub.label", "aifasthub镜像", "aifasthub mirror"},
    {"set.threads", "线程数", "Threads"},
    {"set.chunk", "分块MB", "Chunk MB"},
    {"set.maxtime", "停止秒", "Stop sec"},
    {"set.filter", "文件过滤", "File filter"},
    {"set.token", "HF token", "HF token"},
    {"set.sites", "站点:", "Sites:"},
    {"set.resume", "断点续传", "Resume support"},
    {"set.verify", "sha256 校验", "sha256 verify"},
    {"set.tree", "按仓库建子目录", "Subfolder per repo"},
    {"set.force", "覆盖已存在文件", "Overwrite existing"},
    {"set.hashskip", "sha256 台账跳过重复", "Skip duplicates (sha256 ledger)"},
    {"set.save", "保存设置", "Save settings"},
    {"set.load", "载入设置", "Load settings"},
    {"set.ok", "确定", "OK"},
    {"set.lang", "语言", "Language"},
    {"lang.auto", "自动（跟随系统）", "Auto (system)"},
    {"lang.zh", "中文", "中文"},
    {"lang.en", "English", "English"},
};

const int kCount = (int)(sizeof(kTable) / sizeof(kTable[0]));

std::string g_lang = "zh-CN";
std::map<std::string, std::wstring> g_text;  // 当前语言的 key -> 文案（宽字符）
std::map<std::string, std::string> g_utf8;   // 同上，UTF-8（导出/日志用）

const Entry* findEntry(const std::string& key) {
  for (int i = 0; i < kCount; ++i)
    if (key == kTable[i].key) return &kTable[i];
  return nullptr;
}

std::string langDir() {
  std::string d = Config::exeDir();
  if (d.empty()) d = ".";
  return u::pathJoin(d, "lang");
}

std::string langFile(const std::string& code) { return u::pathJoin(langDir(), code + ".ini"); }

// 值里的 \n \t 这类转义还原（ini 一行一条，多行文案只能这么写）
std::string unescape(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size()) {
      char c = s[++i];
      if (c == 'n') o += '\n';
      else if (c == 'r') o += '\r';
      else if (c == 't') o += '\t';
      else o += c;
    } else {
      o += s[i];
    }
  }
  return o;
}

std::string escape(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 8);
  for (char c : s) {
    if (c == '\\') o += "\\\\";
    else if (c == '\n') o += "\\n";
    else if (c == '\t') o += "\\t";
    else if (c == '\r') continue;
    else o += c;
  }
  return o;
}

// lang\<code>.ini：UTF-8（可带 BOM）；[section] 行忽略；key = value
bool loadOverride(const std::string& code, std::map<std::string, std::string>& out) {
  std::string text;
  if (!u::readFileAll(langFile(code), text)) return false;
  if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
      (unsigned char)text[2] == 0xBF)
    text.erase(0, 3);
  for (auto& raw : u::split(text, '\n', true)) {
    std::string line = u::trim(raw);
    if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string key = u::trim(line.substr(0, eq));
    if (key.empty()) continue;
    out[key] = unescape(u::trim(line.substr(eq + 1)));
  }
  return true;
}

}  // namespace

std::string detect() {
  LANGID id = GetUserDefaultUILanguage();
  // 中文（简体/繁体/香港）都用简体界面；其余按英文
  if ((id & 0xFF) == 0x04) return "zh-CN";
  return "en-US";
}

bool builtin(const std::string& code) { return code == "zh-CN" || code == "en-US"; }

std::string normalize(const std::string& code) {
  std::string c = u::trim(code);
  if (c.empty() || u::iequals(c, "auto") || u::iequals(c, "system")) return detect();
  std::string lc = u::lower(c);
  if (lc == "zh" || u::startsWith(lc, "zh-")) return "zh-CN";
  if (lc == "en" || u::startsWith(lc, "en-")) return "en-US";
  if (u::fileExists(langFile(c))) return c;  // lang\<代号>.ini 存在：当第三门语言
  return "zh-CN";
}

std::vector<std::string> languages() {
  std::vector<std::string> v{"zh-CN", "en-US"};
  std::string pat = u::pathJoin(langDir(), "*.ini");
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileW(u::utf8ToWide(pat).c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    std::vector<std::string> extra;
    do {
      std::string name = u::wideToUtf8(fd.cFileName);
      if (name.size() <= 4 || !u::endsWith(u::lower(name), ".ini")) continue;
      std::string code = name.substr(0, name.size() - 4);
      if (u::iequals(code, "zh-CN") || u::iequals(code, "en-US")) continue;
      extra.push_back(code);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(extra.begin(), extra.end());
    v.insert(v.end(), extra.begin(), extra.end());
  }
  return v;
}

std::string displayName(const std::string& code) {
  if (code == "zh-CN") return "中文";
  if (code == "en-US") return "English";
  std::map<std::string, std::string> over;
  if (loadOverride(code, over)) {
    auto it = over.find("lang.name");
    if (it != over.end() && !it->second.empty()) return it->second;
  }
  return code;
}

void setLanguage(const std::string& code) {
  std::string c = normalize(code);
  g_lang = c;
  g_utf8.clear();
  g_text.clear();
  const bool en = (c == "en-US");
  for (int i = 0; i < kCount; ++i) {
    const std::string key = kTable[i].key;
    g_utf8[key] = en ? kTable[i].en : kTable[i].zh;
  }
  // 覆盖文件里只认表里有的 key（写错 key 不会让界面出现野字符串）
  std::map<std::string, std::string> over;
  if (loadOverride(c, over))
    for (auto& kv : over)
      if (findEntry(kv.first)) g_utf8[kv.first] = kv.second;
  for (auto& kv : g_utf8) g_text[kv.first] = u::utf8ToWide(kv.second);
}

const std::string& language() { return g_lang; }

const std::wstring& w(const char* key) {
  std::string k = key ? key : "";
  auto it = g_text.find(k);
  if (it != g_text.end()) return it->second;
  return g_text.emplace(k, u::utf8ToWide(k)).first->second;  // 漏翻：界面直接显示 key
}

const std::string& str(const char* key) {
  std::string k = key ? key : "";
  auto it = g_utf8.find(k);
  if (it != g_utf8.end()) return it->second;
  return g_utf8.emplace(k, k).first->second;
}

std::wstring format(const char* key, const std::vector<std::wstring>& args) {
  std::wstring t = w(key);
  for (size_t i = 0; i < args.size() && i < 10; ++i) {
    std::wstring ph = L"{" + std::to_wstring(i) + L"}";
    for (size_t p = t.find(ph); p != std::wstring::npos;) {
      t.replace(p, ph.size(), args[i]);
      p = t.find(ph, p + args[i].size());
    }
  }
  return t;
}

std::string dump(const std::string& code) {
  std::string c = code.empty() ? std::string("zh-CN") : code;
  const bool en = (c == "en-US");
  std::map<std::string, std::string> over;
  loadOverride(c, over);
  std::string t;
  t += "# AIModelDownloader 界面词条 / UI strings: " + c + "\n";
  t += "# 放到 amdlg.exe 同目录的 lang\\ 下即可覆盖内置文案；删掉这个文件就用回内置文案。\n";
  t += "# 值里的 \\n 表示换行；lang.name 是设置窗口下拉框里显示的名字。\n";
  t += "[UI]\n";
  auto nameIt = over.find("lang.name");
  t += "lang.name = " + escape(nameIt != over.end() && !nameIt->second.empty() ? nameIt->second : c) + "\n";
  for (int i = 0; i < kCount; ++i) {
    const std::string key = kTable[i].key;
    std::string val = en ? kTable[i].en : kTable[i].zh;
    auto it = over.find(key);
    if (it != over.end()) val = it->second;
    t += key + " = " + escape(val) + "\n";
  }
  return t;
}

}  // namespace i18n
