// gui.cpp - Win32 GUI 前端（amdlg.exe）：WinHTTP + Win32 公共控件，不依赖第三方库
#include <windows.h>

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "config.h"
#include "download.h"
#include "http.h"
#include "i18n.h"
#include "log.h"
#include "sites.h"
#include "util.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((DPI_AWARENESS_CONTEXT)-4)
#endif

// 图标资源 ID（与 res\resource.h、res\app.rc 一致；rc 由 tools\make-icon.ps1 生成）
#define IDI_APPICON 101
// 界面显示用的版本号；改它时同步 res\app.rc 的 FILEVERSION / FileVersion / ProductVersion
#ifndef APP_VERSION
#define APP_VERSION L"1.2.0"
#endif

#define WM_APP_FILES (WM_APP + 1)
#define WM_APP_DONE (WM_APP + 2)
// 添加下载任务对话框里“检测资源”的后台线程跑完了（结果在 g_probe 里）
#define WM_APP_PROBE_DONE (WM_APP + 3)

enum {
  IDC_SPECS = 1001,
  IDC_OUT,
  IDC_BROWSE,
  IDC_OPENOUT,
  IDC_THREADS,
  IDC_CHUNK,
  IDC_MAXTIME,
  IDC_FILTER,
  IDC_TOKEN,
  IDC_START,
  IDC_STOP,
  IDC_CLEAR,
  IDC_SAVE,
  IDC_LOAD,
  IDC_BAR,
  IDC_STATUS,
  IDC_FILES,
  IDC_CHUNKS,
  IDC_LOG,
  IDC_LBL_MODELS,
  IDC_LBL_OUT,
  IDC_LBL_THREADS,
  IDC_LBL_CHUNK,
  IDC_LBL_MAXTIME,
  IDC_LBL_FILTER,
  IDC_LBL_TOKEN,
  IDC_LBL_SITE,
  IDC_LBL_FILES,
  IDC_LBL_CHUNKS,
  IDC_LBL_LOG,
  IDC_RECENT = 1100,  // 最近用过的下载目录（放在末尾，避免改变已有控件 ID）
  IDC_OPT_RESUME = 1200,
  IDC_OPT_VERIFY,
  IDC_OPT_TREE,
  IDC_OPT_FORCE,
  IDC_OPT_HASHSKIP,  // sha256 台账跳过重复下载
  IDC_SITE_BASE = 1300,  // + 站点序号
  IDC_STOP_FILE = 1400,  // 文件列表：停止选中文件（保留断点）
  IDC_CANCEL_FILE,       // 文件列表：取消选中文件（删除断点，需确认）
  IDC_TABS,              // 右侧：每个文件一个 Tab 页
  IDC_CHUNKS_BASE = 1420,  // + 文件序号：每个 Tab 页自己的分块列表
  IDC_SETTINGS_OK = 1450,
  IDC_SETTINGS_CANCEL,
  IDC_BAR_FILE = 1470,  // 已停用（进度改在左侧列表单元格里自绘），保留编号避免已有控件 ID 变动
  // 添加下载任务对话框 & 主界面按钮（追加在末尾，避免与 1420+i 的分块列表撞号）
  IDC_ADD_TASK = 1500,  // 主窗口按钮
  IDC_TASK_LABEL,       // 对话框里的静态提示
  IDC_TASK_SPECS,
  IDC_TASK_OK,
  IDC_TASK_CANCEL,
  IDC_RESUME,  // 已不再做成主界面按钮（1400 会切成“继续”），只作右键菜单“继续下载”的命令号，编号保留
  // 添加下载任务对话框里的“检测资源”相关控件（追加在末尾，别插队，test-gui.ps1 里有 ID 映射）
  IDC_TASK_PROBE,   // 1506 检测资源
  IDC_TASK_STATUS,  // 1507 检测状态（静态文本）
  IDC_TASK_LIST,    // 1508 解析出来的资源列表（带勾选框）
  IDC_TASK_ALL,     // 1509 全选
  IDC_TASK_NONE,    // 1510 全不选
  // 右键菜单命令号（已“取消”的行）：重新开始 / 清除（不再是控件，编号仍然追加在末尾）
  IDC_RESTART_FILE,  // 1511 重新开始：清空断点、按原解析结果从零重下
  IDC_CLEAR_FILE,    // 1512 清除：只把这一行从任务列表里移掉
  // 设置窗口的界面语言（追加在末尾；别插队，test-gui.ps1 里有 ID 映射）
  IDC_LANG,      // 1513 语言下拉框
  IDC_LBL_LANG,  // 1514 语言标签
};

enum {
  IDM_ADD_TASK = 2012,  // 下载 -> 添加下载任务…
  IDM_RESUME = 2013,    // 下载 -> 继续已停止/失败的任务
  IDM_OPEN_DIR = 2001,
  IDM_OPEN_OUT,
  IDM_SAVE,
  IDM_LOAD,
  IDM_EXIT,
  IDM_START,
  IDM_STOP,
  IDM_CLEARLOG,
  IDM_ABOUT,
  IDM_CLEAR_RECENT,     // 清除最近目录记录
  IDM_SETTINGS,         // 打开独立设置窗口
  IDM_RECENT_BASE = 2100,  // + 最近目录序号
};

static const UINT_PTR kTimerRefresh = 1;
// “继续”点早了（那一行已经显示“已停止”，可分块还在中断中）时自动补一次重试
static const UINT_PTR kTimerResumeRetry = 3;

// 一次“添加下载任务”对应一个独立会话：自己的解析结果、引擎、线程与取消标志。
// 多个会话并发下载，界面跨会话聚合文件列表 / 速度 / 进度。
struct Session {
  uint64_t id = 0;
  Settings st;
  std::string revOverride;
  std::vector<std::string> specs;
  // 非空 = 用户在“添加下载任务”里先“检测资源”并勾好了要下载的文件：workerLoop 直接按这份清单
  // 建文件，不再重新解析（否则勾选就没意义了）。空的走原来的“按写法解析”流程。
  std::vector<Resolved> preset;
  // --sha256：写法只解析出一个文件时用它当期望哈希（多文件写法请写 写法#sha256）
  std::string shaOverride;
  std::unique_ptr<SiteRegistry> reg;
  std::unique_ptr<Engine> engine;
  std::thread worker;
  std::atomic<bool> cancel{false};
  int resolveFail = 0;
  int lastRc = 0;
  bool running = false;
  bool done = false;
  // 这个任务的文件全被右键“清除”掉了：左侧列表不再给它留“已取消”占位行（列表里彻底没有它）
  bool cleared = false;
};

// 左侧列表的一行：file >= 0 是聚合后的全局文件序号；file < 0 是某个会话“还在解析/解析失败”的占位行
struct RowRef {
  int file = -1;
  int sess = -1;  // 对应的 g.sessions 下标（占位行要用它取任务名）
};

struct App {
  HWND hMain = nullptr;
  HWND hOut = nullptr, hBrowse = nullptr, hOpenOut = nullptr, hRecent = nullptr;
  HWND hThreads = nullptr, hChunk = nullptr, hMaxTime = nullptr, hFilter = nullptr, hToken = nullptr;
  HWND hSave = nullptr, hLoad = nullptr;
  HWND hAddTask = nullptr;
  HWND hTaskDlg = nullptr, hTaskSpecs = nullptr;
  // “检测资源”：解析出来的资源列表（带勾选）、状态行、检测按钮、全选/全不选
  HWND hTaskList = nullptr, hTaskStatus = nullptr, hTaskProbe = nullptr;
  HWND hTaskAll = nullptr, hTaskNone = nullptr, hTaskLabel = nullptr;
  // 文件列表标题行右侧的两个按钮：1400 会按选中行切换“停止”/“继续”（不再单独放“继续”按钮）
  HWND hStopFile = nullptr, hCancelFile = nullptr;
  std::wstring stopBtnText;  // 1400 上次的文字，避免每帧 SetWindowText
  std::wstring summaryText;  // 整体信息那一行（1028）上次的文字，同上
  int summaryStopped = -1;   // 上一次写进汇总行的“已停止 N”，没有下载在跑时靠它判断要不要重写
  int summaryDiscarded = -1;  // 上一次统计到的“断点已被删掉”的会话数，同上（延迟删除时靠它发现变化）
  int resumeRetryUsed = 0;   // 这一次点“继续”已经自动重试过几次（分块还没退出时）
  int resumeRetrySel = -1;   // 重试对应的文件序号；用户换了选中行就放弃重试
  // 点“继续”时任务正在收尾（--max-time 到点 / 刚点过停止，监视循环已收摊）：
  // 记下会话与文件，run() 一结束（WM_APP_DONE）自动补上那次继续，用户不用再点一遍
  uint64_t resumePendSess = 0;
  size_t resumePendLocal = (size_t)-1;
  bool resumePendAll = false;  // true = 继续该会话里所有停止过的文件（菜单“继续”按下的）
  HWND hFiles = nullptr, hTabs = nullptr, hLog = nullptr;
  HWND hSettings = nullptr;
  std::vector<std::unique_ptr<Session>> sessions;
  std::vector<HWND> chunkLists;  // 与 Tab 页一一对应，每个文件一个分块列表
  std::vector<int> tabFiles;     // Tab 页 -> 文件序号
  // 刷新时只改变化的单元格，避免每次清空重建（否则 Tab 页会闪烁）
  std::vector<std::vector<std::wstring>> chunkCache;  // [Tab 页][行*列+列] 上次写入的文本
  std::vector<std::wstring> fileCache;                // 左侧文件列表，扁平 [行*列+列]
  std::vector<RowRef> rows;                           // 左侧列表行 -> 文件/占位（行号不再等于文件序号）
  std::vector<RowRef> rowsPrev;                       // 上一次写进列表的行结构：结构变了就重建（含 lParam/Tab）
  // 左侧“进度”列自绘用：每行的完成比例与颜色类别（NM_CUSTOMDRAW 读它）
  std::vector<float> fileFrac;
  std::vector<int> fileKind;  // 0 等待 1 下载中 2 完成 3 跳过 4 失败 5 停止/取消 6 正在解析（占位行）
  int shownChunk = -1;  // 当前显示的分块列表下标，-1 = 全部隐藏
  HWND hLblOut = nullptr, hLblThreads = nullptr, hLblChunk = nullptr;
  HWND hLblMaxTime = nullptr, hLblFilter = nullptr, hLblToken = nullptr;
  HWND hLblSite = nullptr, hLblFiles = nullptr, hLblLog = nullptr;
  HWND hLblLang = nullptr, hLang = nullptr;  // 设置窗口：界面语言（IDC_LBL_LANG / IDC_LANG）
  HWND hOpt[5] = {};
  std::vector<HWND> siteChk;
  std::vector<std::string> siteIds;
  HFONT font = nullptr, mono = nullptr;

  Settings st;
  std::string configPath;
  std::string savedOutDir;  // 已经写入 settings.ini 的下载目录（用于判断是否需要自动保存）
  std::string fileToken;    // settings.ini 里的 token（自动保存时保持不变，避免把环境变量写进文件）
  bool tokenDirty = false;  // 用户在输入框里改过 token
  bool autoSaveWarned = false;
  Settings settingsBackup;  // 打开设置窗口时的快照，用于“取消”
  bool syncingSelection = false;
  std::vector<std::string> specs;  // 命令行给出的任务（若有 --autostart，启动后直接添加）
  std::string revOverride;         // --rev：固定使用某个 revision
  uint64_t nextSessionId = 1;
  bool httpReady = false;
  bool autostart = false;
  bool exitWhenDone = false;
  int lastRc = 0;

  unsigned long long logSeq = 0;
  float scale = 1.0f;
  int selFile = -1;
};

static App g;

// “检测资源”的后台解析状态：“添加下载任务”里点一次检测，后台线程把写法解析成文件清单，
// 结果发 WM_APP_PROBE_DONE 回来填到列表里给用户勾选。界面关掉对话框时会 cancel，
// 线程自己发现就收摊（结果没人要就丢），所以用 shared_ptr 而不是裸指针。
struct ProbeState {
  std::atomic<bool> cancel{false};
  std::atomic<bool> done{false};  // 探测线程写完 items/logs 之后 release 置位，界面 acquire 读
  std::vector<Resolved> items;    // 检测到的文件（可能来自多个写法）
  std::vector<std::string> logs;  // 站点 notes / 警告，done 之后一次性写进日志窗
  std::string error;              // 整体失败原因（没勾站点、HTTP 起不来…）
};
static std::shared_ptr<ProbeState> g_probe;  // 最近一次（或正在跑的）检测
static bool g_probeFilled = false;           // 这份结果已经填进列表了吗
static std::wstring g_probeSpecs;            // 检测时用的写法文本：写法改过就作废旧结果

// 命令行参数（GUI 与无窗口模式共用；参数优先于 settings.ini）
struct CliOver {
  std::string outDir, sitesCsv, includeGlob, token;
  std::string sha256;    // --sha256：只对“只解析出一个文件”的写法生效
  std::string logPath;   // --log：日志文件路径（默认 <下载目录>\download.log）
  std::string repo, file;  // --repo / --file：等价于把 repo/file 当成一个写法
  std::string lang;       // --lang：界面语言（auto / zh-CN / en-US）
  std::string dumpLang;   // --dump-lang DIR：把词条表导出成 DIR\zh-CN.ini、DIR\en-US.ini
  bool dumpLangSet = false;
  int threads = 0, chunkMB = 0, maxTimeSec = 0;
  bool tree = false, force = false, noResume = false, noVerify = false, noHashSkip = false;
  bool help = false, initCfg = false, listOnly = false, infoOnly = false;
  std::string error;  // 参数本身不合法（例如 --sha256 不是 64 位十六进制）
};
static CliOver g_cli;
static bool g_consoleAttached = false;

// 前向声明（定义在文件后面）
static void applyCliOverrides();
static void rememberDir(const std::string& dir);
static void autoSaveSettings();
static void autoSaveUi();
static LRESULT CALLBACK SettingsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
static void closeSettings(bool commit);
static void layoutSettings(HWND h, int cw, int ch);
static LRESULT CALLBACK AddTaskProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
static void openAddTask();
static void retranslate();  // 切换界面语言：按当前语言重写所有控件/菜单/列名
static size_t totalFileCount();
static SnapFile snapAt(size_t idx, size_t maxChunks);
static Session* locateFile(size_t idx, size_t* local);
static bool anyRunning();
static void openOutDir(const std::string& selectPath);

// ---------------------------------------------------------------- 小工具

static int Sc(int v) { return (int)(v * g.scale + 0.5f); }
static std::wstring W(const std::string& s) { return u::utf8ToWide(s); }
static std::string A(const std::wstring& s) { return u::wideToUtf8(s); }

// 界面文案都走这里：key 见 src\i18n.cpp 的词条表，Trf 顺带替换 {0} {1} 占位符。
// 切换语言时 i18n::setLanguage() 会清空重建词条表，所以每次都要重新取（别把指针存起来）。
static const wchar_t* Tr(const char* key) { return i18n::w(key).c_str(); }
static std::wstring Trf(const char* key, std::vector<std::wstring> args) {
  return i18n::format(key, std::move(args));
}

static std::wstring editTextW(HWND h) {
  if (!h) return std::wstring();
  int n = (int)SendMessageW(h, WM_GETTEXTLENGTH, 0, 0);
  std::wstring w((size_t)n + 16, L'\0');
  SendMessageW(h, WM_GETTEXT, (WPARAM)w.size(), (LPARAM)&w[0]);
  w.resize(wcslen(w.c_str()));
  return w;
}

static std::string editText(HWND h) { return A(editTextW(h)); }

static void setEdit(HWND h, const std::string& s) {
  if (h) SetWindowTextW(h, W(s).c_str());
}

static int editInt(HWND h, int def) {
  std::string s = u::trim(editText(h));
  if (s.empty()) return def;
  return atoi(s.c_str());
}

static std::wstring F(const std::string& utf8) { return W(utf8); }

static std::wstring pctText(double f) {
  char b[24];
  snprintf(b, sizeof(b), "%5.1f%%", f * 100.0);
  return W(b);
}

// 剩余时间估计：按该文件自己的速度算（没速度/已完成显示 --）
static std::wstring etaText(const SnapFile& sf) {
  if (sf.complete || sf.skipped || sf.canceled || sf.failed) return L"--";
  if (sf.speed > 1.0 && sf.size > sf.done)
    return F(u::fmtDuration((double)(sf.size - sf.done) / sf.speed));
  return L"--";
}

static HFONT guiFont() {
  NONCLIENTMETRICSW ncm{};
  ncm.cbSize = sizeof(ncm);
  if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
    return CreateFontIndirectW(&ncm.lfMessageFont);
  return (HFONT)GetStockObject(DEFAULT_GUI_FONT);
}

static HFONT monoFont() {
  NONCLIENTMETRICSW ncm{};
  ncm.cbSize = sizeof(ncm);
  int h = -12;
  if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0) && ncm.lfMessageFont.lfHeight)
    h = ncm.lfMessageFont.lfHeight;
  return CreateFontW(h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                     CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
}

static int textWidth(HWND hParent, const std::wstring& s) {
  HDC dc = GetDC(hParent);
  HFONT f = (HFONT)SendMessageW(hParent, WM_GETFONT, 0, 0);
  HFONT old = f ? (HFONT)SelectObject(dc, f) : nullptr;
  SIZE sz{};
  GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &sz);
  if (old) SelectObject(dc, old);
  ReleaseDC(hParent, dc);
  return sz.cx;
}

static std::wstring windowText(HWND h) {
  wchar_t buf[256] = {};
  GetWindowTextW(h, buf, 256);
  return buf;
}

static void mkStatic(HWND h, HWND* dst, int id, const wchar_t* text) {
  *dst = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 10, 10, h,
                         (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(*dst, WM_SETFONT, (WPARAM)g.font, TRUE);
}

static HWND mkEdit(HWND h, int id, DWORD extra) {
  HWND e = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extra, 0, 0, 10, 10, h,
                           (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(e, WM_SETFONT, (WPARAM)g.font, TRUE);
  return e;
}

static HWND mkButton(HWND h, int id, const wchar_t* text, bool def) {
  HWND b = CreateWindowExW(0, L"BUTTON", text,
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | (def ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), 0, 0,
                           10, 10, h, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(b, WM_SETFONT, (WPARAM)g.font, TRUE);
  return b;
}

static HWND mkCheck(HWND h, int id, const std::wstring& text) {
  HWND c = CreateWindowExW(0, L"BUTTON", text.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0,
                           0, 10, 10, h, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(c, WM_SETFONT, (WPARAM)g.font, TRUE);
  return c;
}

static HWND mkList(HWND h, int id, HFONT f) {
  HWND l = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                           0, 0, 10, 10, h, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(l, WM_SETFONT, (WPARAM)f, TRUE);
  ListView_SetExtendedListViewStyle(l, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
  return l;
}

static void addCol(HWND list, int i, const wchar_t* name, int w) {
  LVCOLUMNW c{};
  c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
  c.pszText = (LPWSTR)name;
  c.cx = Sc(w);
  c.iSubItem = i;
  ListView_InsertColumn(list, i, &c);
}

static void setColText(HWND list, int i, const wchar_t* name) {
  LVCOLUMNW c{};
  c.mask = LVCF_TEXT;
  c.pszText = (LPWSTR)name;
  ListView_SetColumn(list, i, &c);
}

// 左侧文件列表 / 分块列表的列名：建表时 insert=true 插入，切换语言时 insert=false 只改文字
static void fileCols(HWND lv, bool insert) {
  const char* keys[] = {"col.file", "col.status", "col.pct", "col.speed", "col.eta", "col.chunks"};
  int w[] = {146, 78, 64, 84, 56, 56};  // 状态列要放得下“正在解析…”/“完成+校验”
  for (int i = 0; i < 6; ++i) {
    if (insert) addCol(lv, i, Tr(keys[i]), w[i]);
    else setColText(lv, i, Tr(keys[i]));
  }
}

static void chunkCols(HWND lv, bool insert) {
  const char* keys[] = {"ccol.chunk", "col.status", "col.pct", "ccol.done", "ccol.size", "ccol.site", "ccol.err"};
  int w[] = {44, 52, 56, 70, 70, 104, 160};
  for (int i = 0; i < 7; ++i) {
    if (insert) addCol(lv, i, Tr(keys[i]), w[i]);
    else setColText(lv, i, Tr(keys[i]));
  }
}

// ---------------------------------------------------------------- 站点勾选

static void buildSiteChecks() {
  if (!g.hSettings) return;
  for (HWND h : g.siteChk)
    if (h) DestroyWindow(h);
  g.siteChk.clear();
  g.siteIds.clear();

  SiteRegistry r;
  r.configure(g.st);
  int i = 0;
  for (auto& s : r.sites) {
    if (i > 30) break;
    g.siteIds.push_back(s.id);
    // 勾选框的显示名：内置站点先看词条表（site.<id>.label），自定义站点 / 漏翻的用注册表里的名字
    std::string key = "site." + s.id + ".label";
    std::wstring text = i18n::w(key.c_str());
    if (text == W(key)) text = W(s.label);
    HWND c = mkCheck(g.hSettings, IDC_SITE_BASE + i, text);
    SendMessageW(c, BM_SETCHECK, s.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    g.siteChk.push_back(c);
    ++i;
  }
}

static std::string sitesCsvFromChecks() {
  std::vector<std::string> v;
  for (size_t i = 0; i < g.siteChk.size(); ++i)
    if (SendMessageW(g.siteChk[i], BM_GETCHECK, 0, 0) == BST_CHECKED) v.push_back(g.siteIds[i]);
  return u::join(v, ",");
}

// ---------------------------------------------------------------- 配置 <-> 控件

static bool optGet(int id) {
  for (HWND h : g.hOpt)
    if (h && GetDlgCtrlID(h) == id) return SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED;
  return false;
}

static void optSet(int id, bool v) {
  for (HWND h : g.hOpt)
    if (h && GetDlgCtrlID(h) == id) SendMessageW(h, BM_SETCHECK, v ? BST_CHECKED : BST_UNCHECKED, 0);
}

// 设置窗口的语言下拉框：第 0 项是“自动（跟随系统）”，其余是可用语言代号
static std::vector<std::string> g_langChoices;  // 下拉框条目 -> settings 里的 language 值

static void fillLangCombo() {
  if (!g.hLang) return;
  g_langChoices.clear();
  g_langChoices.push_back("auto");
  for (auto& c : i18n::languages()) g_langChoices.push_back(c);
  SendMessageW(g.hLang, CB_RESETCONTENT, 0, 0);
  for (size_t i = 0; i < g_langChoices.size(); ++i) {
    std::wstring label = i == 0 ? std::wstring(Tr("lang.auto")) : W(i18n::displayName(g_langChoices[i]));
    SendMessageW(g.hLang, CB_ADDSTRING, 0, (LPARAM)label.c_str());
  }
  std::string want = u::trim(g.st.language);
  int sel = 0;
  if (!u::iequals(want, "auto") && !want.empty()) {
    // ini 里写的代号找不到时按 normalize() 的结果选（例如写了 "zh" → 选“中文”）
    std::string resolved = i18n::normalize(want);
    for (size_t i = 1; i < g_langChoices.size(); ++i) {
      if (u::iequals(g_langChoices[i], want)) { sel = (int)i; break; }
      if (sel == 0 && u::iequals(g_langChoices[i], resolved)) sel = (int)i;
    }
  }
  SendMessageW(g.hLang, CB_SETCURSEL, (WPARAM)sel, 0);
}

static std::string langFromCombo() {
  if (!g.hLang) return g.st.language;
  int i = (int)SendMessageW(g.hLang, CB_GETCURSEL, 0, 0);
  if (i >= 0 && (size_t)i < g_langChoices.size()) return g_langChoices[(size_t)i];
  return "auto";
}

static void applySettingsToControls() {
  setEdit(g.hOut, g.st.outDir);
  setEdit(g.hThreads, std::to_string(g.st.threads));
  setEdit(g.hChunk, std::to_string(g.st.chunkMB));
  setEdit(g.hMaxTime, g.st.maxTimeSec > 0 ? std::to_string(g.st.maxTimeSec) : std::string("0"));
  setEdit(g.hFilter, g.st.includeGlob);
  setEdit(g.hToken, g.st.token);
  optSet(IDC_OPT_RESUME, g.st.resume);
  optSet(IDC_OPT_VERIFY, g.st.verifySha256);
  optSet(IDC_OPT_TREE, g.st.treeLayout);
  optSet(IDC_OPT_FORCE, g.st.force);
  optSet(IDC_OPT_HASHSKIP, g.st.hashSkip);
  fillLangCombo();
  buildSiteChecks();
  if (g.hSettings) {
    RECT rc{};
    GetClientRect(g.hSettings, &rc);
    layoutSettings(g.hSettings, rc.right, rc.bottom);
  }
}

static void readControlsToSettings() {
  g.st.outDir = u::trim(editText(g.hOut));
  g.st.threads = editInt(g.hThreads, g.st.threads);
  g.st.chunkMB = editInt(g.hChunk, g.st.chunkMB);
  g.st.maxTimeSec = editInt(g.hMaxTime, 0);
  g.st.includeGlob = u::trim(editText(g.hFilter));
  g.st.token = u::trim(editText(g.hToken));
  g.st.sitesCsv = sitesCsvFromChecks();
  g.st.resume = optGet(IDC_OPT_RESUME);
  g.st.verifySha256 = optGet(IDC_OPT_VERIFY);
  g.st.treeLayout = optGet(IDC_OPT_TREE);
  g.st.force = optGet(IDC_OPT_FORCE);
  g.st.hashSkip = optGet(IDC_OPT_HASHSKIP);
  if (g.hLang) g.st.language = langFromCombo();
  if (g.st.threads < 1) g.st.threads = 1;
  if (g.st.threads > 64) g.st.threads = 64;
  if (g.st.chunkMB < 1) g.st.chunkMB = 1;
  if (g.st.maxTimeSec < 0) g.st.maxTimeSec = 0;
  if (g.st.outDir.empty()) g.st.outDir = defaultDownloadDir();
  if (!u::pathIsAbsolute(g.st.outDir)) g.st.outDir = u::makeAbsolute(g.st.outDir);
  if (g.st.token.empty()) {
    wchar_t buf[4096];
    DWORD n = GetEnvironmentVariableW(L"HF_TOKEN", buf, (DWORD)(sizeof(buf) / sizeof(wchar_t)));
    if (n > 0 && n < (DWORD)(sizeof(buf) / sizeof(wchar_t))) g.st.token = A(std::wstring(buf, n));
  }
}

static void loadConfig(const std::string& path) {
  Config cfg;
  if (!path.empty() && cfg.load(path)) {
    g.st = cfg.s;
    g.configPath = path;
    g.fileToken = g.st.token;
    g.tokenDirty = false;
    for (auto& e : cfg.errors) lg::warn("配置提示: " + e);
  } else {
    lg::warn("未能读取配置文件: " + path);
  }
  applySettingsToControls();
}

// ---------------------------------------------------------------- 多会话聚合

// 全局文件序号 -> 所属会话与会话内序号
static Session* locateFile(size_t idx, size_t* local) {
  for (auto& sp : g.sessions) {
    if (!sp->engine) continue;
    size_t n = sp->engine->fileCount();
    if (idx < n) {
      if (local) *local = idx;
      return sp.get();
    }
    idx -= n;
  }
  return nullptr;
}

static size_t totalFileCount() {
  size_t n = 0;
  for (auto& s : g.sessions)
    if (s->engine) n += s->engine->fileCount();
  return n;
}

static SnapFile snapAt(size_t idx, size_t maxChunks) {
  size_t local = 0;
  Session* s = locateFile(idx, &local);
  return s ? s->engine->snapshot(local, maxChunks) : SnapFile();
}

static bool anyRunning() {
  for (auto& s : g.sessions)
    if (s->running) return true;
  return false;
}

// 跑完了但没全部成功：停止过（断点还在）或有失败项。这种会话点“继续”就能接着传
static bool sessionNeedsResume(const Session* s) {
  if (!s || s->running || s->cleared || !s->engine || !s->engine->idle()) return false;
  if (s->engine->stoppedFiles() > 0) return true;
  if (s->engine->cancelled()) return true;
  return s->lastRc == 1;
}

// 处于“已停止”状态（保留断点、可以继续）的文件数
static int stoppedFileCount() {
  int n = 0;
  for (auto& sp : g.sessions)
    if (sp->engine) n += sp->engine->stoppedFiles();
  return n;
}

// 断点已经被“取消”删掉的文件数：取消时如果还有分块没退出，删除是在引擎里延迟发生的，
// 空闲的那一拍要靠它的变化发现“现在真的删掉了”，然后重写那一行的状态列
static int discardedFileCount() {
  int n = 0;
  for (auto& sp : g.sessions)
    if (sp->engine) n += sp->engine->discardedFiles();
  return n;
}

// 还没有任何文件行的会话（正在解析，或解析完全失败）：在左侧列表里占一行，
// 这样中途添加任务时“正在解析…”显示在自己的那一行，不去占用整体信息那一行。
// 文件被右键“清除”干净的会话（cleared）不算：用户就是要把这一条从列表里去掉
static bool isPendingSession(const Session* s) {
  return s && s->engine && !s->cleared && s->engine->fileCount() == 0;
}

static int pendingSessionCount() {
  int n = 0;
  for (auto& sp : g.sessions)
    if (isPendingSession(sp.get())) ++n;
  return n;
}

// 占位行显示用的任务名：取写法本身（去掉 #sha256 后缀），多个输入时标出个数
static std::wstring taskLabel(const Session& s) {
  std::string first = s.specs.empty() ? std::string("(无输入)") : Engine::stripHashSpec(s.specs[0], nullptr);
  std::wstring w = W(first);
  if (w.size() > 60) w = w.substr(0, 58) + L"…";
  if (s.specs.size() > 1) w += L"  +" + std::to_wstring(s.specs.size() - 1);
  return w;
}

static const wchar_t* pendingStatusText(const Session& s) {
  if (s.running) return Tr("pst.resolving");
  if (s.lastRc == 130) return Tr("st.cancelled");
  return Tr("pst.failed");
}

// 按会话顺序生成左侧列表的行：解析中的会话先占一行，紧接着是它自己的文件。
// 文件全被“清除”掉的会话一行都不留（否则清完了还会挂一条“已取消”的空条目）
static void buildRows() {
  g.rows.clear();
  int gidx = 0;
  for (size_t si = 0; si < g.sessions.size(); ++si) {
    Session* s = g.sessions[si].get();
    if (!s->engine) continue;
    size_t n = s->engine->fileCount();
    if (n == 0) {
      if (!s->cleared) g.rows.push_back(RowRef{-1, (int)si});
      continue;
    }
    for (size_t i = 0; i < n; ++i) g.rows.push_back(RowRef{gidx++, (int)si});
  }
}

// 全局文件序号 -> 列表行号（-1 = 没有这一行）
static int rowForFile(int fileIdx) {
  if (fileIdx < 0) return -1;
  for (size_t r = 0; r < g.rows.size(); ++r)
    if (g.rows[r].file == fileIdx) return (int)r;
  return -1;
}

// 列表行号 -> 全局文件序号（-1 = 这一行是解析占位行）
static int fileAtRow(int row) {
  if (row < 0 || row >= (int)g.rows.size()) return -1;
  return g.rows[(size_t)row].file;
}

// 选中行是不是“停下来等着续传”的状态（这时 1400 按钮显示“继续”）
static bool selectedFileStalled() {
  if (g.selFile < 0 || (size_t)g.selFile >= totalFileCount()) return false;
  size_t local = 0;
  Session* s = locateFile((size_t)g.selFile, &local);
  if (!s || !s->engine) return false;
  if (s->engine->fileDiscarded(local)) return false;
  SnapFile sf = s->engine->snapshot(local, 0);
  return (sf.canceled || sf.failed) && !sf.complete && !sf.skipped;
}

// ---------------------------------------------------------------- 界面刷新

static void pumpLog() {
  auto lines = lg::since(g.logSeq);
  if (lines.empty() || !g.hLog) return;
  std::wstring all;
  for (auto& l : lines) {
    all += F(l);
    all += L"\r\n";
  }
  // 多行 EDIT 有 64KB 上限：先裁剪开头，保证新日志一定能写入
  int len = (int)SendMessageW(g.hLog, WM_GETTEXTLENGTH, 0, 0);
  if (len + (int)all.size() > 31000) {
    int cut = len > 12000 ? 10000 : len / 2;
    SendMessageW(g.hLog, EM_SETSEL, 0, (WPARAM)cut);
    SendMessageW(g.hLog, EM_REPLACESEL, FALSE, (LPARAM)L"");
  }
  SendMessageW(g.hLog, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
  SendMessageW(g.hLog, EM_REPLACESEL, FALSE, (LPARAM)all.c_str());
  // 滚到末尾
  SendMessageW(g.hLog, EM_SCROLLCARET, 0, 0);
}

static const wchar_t* fileStatusText(const SnapFile& sf) {
  if (sf.skipped) return Tr("st.skipped");
  if (sf.canceled) return sf.discarded ? Tr("st.cancelled") : Tr("st.stopped");
  if (sf.failed) return Tr("st.failed");
  if (sf.complete) return sf.shaOk ? Tr("st.doneOk") : Tr("st.done");
  if (sf.hashing) return Tr("st.verifying");
  if (sf.done > 0) return Tr("st.downloading");
  return Tr("st.waiting");
}

// 列表刷新时只写“变了的单元格”：每 250ms 全量重写会让 Tab 页里的分块列表闪烁
static const int kFileCols = 6;
static const int kChunkCols = 7;

static void setRow(HWND list, int row, int col, const std::wstring& text) {
  ListView_SetItemText(list, row, col, (LPWSTR)text.c_str());
}

// 返回 true = 这一格真的写了（用于统计一帧里改动多少，决定要不要整体重绘）
static bool setCell(HWND list, int row, int col, const std::wstring& text, std::vector<std::wstring>& cache) {
  size_t k = (size_t)row * (size_t)kChunkCols + (size_t)col;
  if (k >= cache.size()) cache.resize(k + 1);
  if (cache[k] == text) return false;
  cache[k] = text;
  ListView_SetItemText(list, row, col, (LPWSTR)text.c_str());
  return true;
}

// 分块行的显示顺序：下载中最前 → 等待居中 → 失败 → 完成放最后面
static int chunkRowOrder(int state) {
  switch (state) {
    case 1: return 0;  // 下载中
    case 0: return 1;  // 等待
    case 3: return 2;  // 失败
    default: return 3; // 完成
  }
}

// 左侧文件列表的列号（列宽在 onCreate 里设置）
enum FileCol { kColName = 0, kColStatus = 1, kColPct = 2, kColSpeed = 3, kColEta = 4, kColChunks = 5 };

static COLORREF fileBarColor(int kind) {
  switch (kind) {
    case 1: return RGB(0x2F, 0x7F, 0xD8);  // 下载中：蓝
    case 2: return RGB(0x2E, 0xA0, 0x4F);  // 完成：绿
    case 3: return RGB(0x9A, 0x9A, 0x9A);  // 跳过：灰
    case 4: return RGB(0xC0, 0x39, 0x2B);  // 失败：红
    case 5: return RGB(0xC8, 0x86, 0x2B);  // 停止/取消：橙
    case 6: return RGB(0x8F, 0xB4, 0xD4);  // 正在解析（占位行）：淡蓝
    default: return RGB(0x2E, 0xA0, 0x4F);
  }
}

// 画“进度”列那一格：一条基本铺满单元格的彩色条（不写百分比数字）
static void drawFileBarCell(HDC dc, int row, const RECT& rc) {
  bool sel = (ListView_GetItemState(g.hFiles, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
  float frac = row < (int)g.fileFrac.size() ? g.fileFrac[(size_t)row] : 0.f;
  int kind = row < (int)g.fileKind.size() ? g.fileKind[(size_t)row] : 0;
  if (kind == 2 || kind == 3) frac = 1.f;  // 完成/跳过：条画满，别停在 99.9%
  if (!(frac >= 0.f)) frac = 0.f;
  if (frac > 1.f) frac = 1.f;

  // 选中行用淡蓝底（不用 COLOR_HIGHLIGHT，否则高亮色会在进度条四周形成一圈怪边框）
  HBRUSH bg = CreateSolidBrush(sel ? RGB(0xD8, 0xEC, 0xFA) : GetSysColor(COLOR_WINDOW));
  FillRect(dc, &rc, bg);
  DeleteObject(bg);

  RECT rb = rc;
  rb.left += Sc(3);
  rb.right -= Sc(3);
  rb.top += Sc(3);
  rb.bottom -= Sc(3);
  HBRUSH track = CreateSolidBrush(GetSysColor(COLOR_WINDOW));
  FillRect(dc, &rb, track);
  DeleteObject(track);
  int w = rb.right - rb.left;
  int fw = (int)(w * frac + 0.5f);
  if (fw > w) fw = w;
  if (fw > 0) {
    RECT rf = rb;
    rf.right = rb.left + fw;
    HBRUSH bar = CreateSolidBrush(fileBarColor(kind));
    FillRect(dc, &rf, bar);
    DeleteObject(bar);
  }
  HPEN pen = CreatePen(PS_SOLID, 1, RGB(0xC4, 0xC4, 0xC4));
  HPEN oldPen = (HPEN)SelectObject(dc, pen);
  HBRUSH oldBr = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
  Rectangle(dc, rb.left, rb.top, rb.right + 1, rb.bottom + 1);
  SelectObject(dc, oldPen);
  SelectObject(dc, oldBr);
  DeleteObject(pen);
}

// 自绘左侧“进度”列；postpaint 再补画一次，盖掉控件自己画的焦点框
static LRESULT onFileListDraw(NMLVCUSTOMDRAW* cd) {
  switch (cd->nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
      return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT:
      return CDRF_NOTIFYSUBITEMDRAW | CDRF_NOTIFYPOSTPAINT;
    case CDDS_ITEMPOSTPAINT: {
      // 自己补画这一格并跳过控件的 postpaint（否则控件会在上面画一个焦点框）
      int row = (int)cd->nmcd.dwItemSpec;
      RECT rc{};
      if (ListView_GetSubItemRect(g.hFiles, row, kColPct, LVIR_BOUNDS, &rc))
        drawFileBarCell(cd->nmcd.hdc, row, rc);
      return CDRF_SKIPDEFAULT;
    }
    case CDDS_ITEMPREPAINT | CDDS_SUBITEM:
      break;
    default:
      return CDRF_DODEFAULT;
  }
  if (cd->iSubItem != kColPct) return CDRF_DODEFAULT;
  int row = (int)cd->nmcd.dwItemSpec;
  RECT rc{};
  if (!ListView_GetSubItemRect(g.hFiles, row, kColPct, LVIR_BOUNDS, &rc)) return CDRF_DODEFAULT;
  drawFileBarCell(cd->nmcd.hdc, row, rc);
  return CDRF_SKIPDEFAULT;
}

static std::wstring tabLabel(const std::string& name) {
  std::wstring s = W(name);
  size_t slash = s.find_last_of(L"\\/");
  if (slash != std::wstring::npos && slash + 1 < s.size()) s = s.substr(slash + 1);
  if (s.size() > 26) s = s.substr(0, 24) + L"…";
  return s;
}

static int findTabForFile(int fileIdx) {
  for (size_t i = 0; i < g.tabFiles.size(); ++i)
    if (g.tabFiles[i] == fileIdx) return (int)i;
  return -1;
}

static void layoutChunkPanes() {
  if (!g.hTabs || g.chunkLists.empty()) return;
  RECT rc{};
  GetClientRect(g.hTabs, &rc);
  TabCtrl_AdjustRect(g.hTabs, FALSE, &rc);
  MapWindowPoints(g.hTabs, g.hMain, (POINT*)&rc, 2);
  int w = rc.right - rc.left, h = rc.bottom - rc.top;
  // “错误”列吸收右栏多余宽度（其余列固定），窗口加宽时错误原因不用被截断
  int errW = w - Sc(44 + 52 + 56 + 70 + 70 + 104) - Sc(20);  // 20 留给竖直滚动条
  if (errW < Sc(80)) errW = Sc(80);
  for (HWND lv : g.chunkLists) {
    MoveWindow(lv, rc.left, rc.top, w, h, TRUE);
    SendMessageW(lv, LVM_SETCOLUMNWIDTH, 6, (LPARAM)errW);
  }
}

// 文件数变化时重建 Tab：每个文件一个分页和一个分块列表
static void rebuildTabs() {
  int n = (int)totalFileCount();
  if (n == (int)g.tabFiles.size() && n == TabCtrl_GetItemCount(g.hTabs)) return;
  for (HWND lv : g.chunkLists) DestroyWindow(lv);
  g.chunkLists.clear();
  g.tabFiles.clear();
  g.chunkCache.clear();
  g.shownChunk = -1;
  TabCtrl_DeleteAllItems(g.hTabs);
  TCITEMW ti{};
  ti.mask = TCIF_TEXT | TCIF_PARAM;
  for (int i = 0; i < n; ++i) {
    std::wstring label = tabLabel(snapAt((size_t)i, 0).name);
    ti.pszText = const_cast<LPWSTR>(label.c_str());
    ti.lParam = (LPARAM)i;
    TabCtrl_InsertItem(g.hTabs, i, &ti);
    HWND lv = mkList(g.hMain, IDC_CHUNKS_BASE + i, g.mono);
    chunkCols(lv, true);
    ShowWindow(lv, SW_HIDE);  // 只显示当前文件那一页，避免多个列表叠在一起
    g.chunkLists.push_back(lv);
    g.tabFiles.push_back(i);
  }
  g.chunkCache.assign((size_t)n, {});
  layoutChunkPanes();
}

static void syncChunks() {
  int want = -1;
  if (g.selFile >= 0 && (size_t)g.selFile < totalFileCount()) want = findTabForFile(g.selFile);
  if (want >= (int)g.chunkLists.size()) want = -1;
  if (g.chunkCache.size() < g.chunkLists.size()) g.chunkCache.resize(g.chunkLists.size());
  if (want != g.shownChunk) {  // 只在切换文件时显示/隐藏；每帧都 ShowWindow 会闪烁
    if (g.shownChunk >= 0 && g.shownChunk < (int)g.chunkLists.size())
      ShowWindow(g.chunkLists[(size_t)g.shownChunk], SW_HIDE);
    if (want >= 0) ShowWindow(g.chunkLists[(size_t)want], SW_SHOW);
    g.shownChunk = want;
  }
  if (want < 0) return;
  HWND list = g.chunkLists[(size_t)want];
  std::vector<std::wstring>& cache = g.chunkCache[(size_t)want];
  SnapFile sf = snapAt((size_t)g.selFile, 100000);
  // 右侧只显示未完成的分块（下载中 / 等待 / 失败），完成的分块直接从列表消失
  std::vector<const SnapChunk*> visible;
  visible.reserve(sf.chunks.size());
  for (auto& c : sf.chunks)
    if (c.state != 2) visible.push_back(&c);
  // 排序：下载中 → 等待 → 失败（同状态内按分块号，行才稳定，不会每帧乱跳）
  std::stable_sort(visible.begin(), visible.end(), [](const SnapChunk* a, const SnapChunk* b) {
    int ka = chunkRowOrder(a->state), kb = chunkRowOrder(b->state);
    if (ka != kb) return ka < kb;
    return a->index < b->index;
  });

  int rows = (int)visible.size();
  int have = ListView_GetItemCount(list);
  if (have != rows) {  // 只有行数变化时才增删行，其余情况原地改文本
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    for (int i = have - 1; i >= rows; --i) ListView_DeleteItem(list, i);
    for (int i = have; i < rows; ++i) {
      LVITEMW it{};
      it.mask = LVIF_TEXT;
      it.iItem = i;
      it.pszText = (LPWSTR)L"";
      ListView_InsertItem(list, &it);
    }
    cache.clear();
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(list, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
  }
  // 状态变化会让整列重排，一次改很多格：关掉重绘批量写完再整体刷一次，避免一格一格跳
  int changed = 0;
  SendMessageW(list, WM_SETREDRAW, FALSE, 0);
  for (int r = 0; r < rows; ++r) {
    const SnapChunk& c = *visible[(size_t)r];
    wchar_t idx[24];
    swprintf(idx, 24, L"#%02d", c.index + 1);
    const wchar_t* stt = c.state == 3 ? Tr("st.failed") : (c.state == 1 ? Tr("st.downloading") : Tr("st.waiting"));
    double f = c.size > 0 ? (double)c.done / (double)c.size : 0.0;
    changed += setCell(list, r, 0, idx, cache) ? 1 : 0;
    changed += setCell(list, r, 1, stt, cache) ? 1 : 0;
    changed += setCell(list, r, 2, pctText(f), cache) ? 1 : 0;
    changed += setCell(list, r, 3, F(u::fmtBytes((double)c.done)), cache) ? 1 : 0;
    changed += setCell(list, r, 4, F(u::fmtBytes((double)c.size)), cache) ? 1 : 0;
    changed += setCell(list, r, 5, F(c.site), cache) ? 1 : 0;
    changed += setCell(list, r, 6, F(c.err), cache) ? 1 : 0;
  }
  SendMessageW(list, WM_SETREDRAW, TRUE, 0);
  if (changed) RedrawWindow(list, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

// 停止/取消按钮：默认灰显，选中一个仍可操作的文件后才变亮
// 停止只对“还在跑”的文件有意义；已停止/失败的文件仍然可以“取消”（删掉断点重来）
// 1400 那个按钮按选中行的状态切换“停止”/“继续”：正在下的显示停止，已停止/失败（断点还在）的显示继续
static void updateFileButtons() {
  BOOL canStop = FALSE, canResume = FALSE, canCancel = FALSE;
  if (g.selFile >= 0 && (size_t)g.selFile < totalFileCount()) {
    size_t local = 0;
    Session* s = locateFile((size_t)g.selFile, &local);
    if (s && s->engine) {
      SnapFile sf = s->engine->snapshot(local, 0);
      bool discarded = s->engine->fileDiscarded(local);
      // “取消”（删断点）对“已停止 / 失败但断点还在”的行也有意义，所以只排除完成/跳过/已取消
      canCancel = (!sf.skipped && !sf.complete && !discarded) ? TRUE : FALSE;
      canResume = (canCancel && (sf.canceled || sf.failed)) ? TRUE : FALSE;
      canStop = (canCancel && !canResume) ? TRUE : FALSE;
    }
  }
  if (g.hStopFile) {
    EnableWindow(g.hStopFile, (canStop || canResume) ? TRUE : FALSE);
    std::wstring t = canResume ? i18n::w("main.resume") : i18n::w("main.stop");
    if (t != g.stopBtnText) {
      g.stopBtnText = t;
      SetWindowTextW(g.hStopFile, t.c_str());
    }
  }
  if (g.hCancelFile) EnableWindow(g.hCancelFile, canCancel);
}

// 左侧列表 / 右侧 Tab 双向同步
static void selectFile(int idx, bool fromList) {
  if (g.syncingSelection) return;
  g.syncingSelection = true;
  g.selFile = idx;
  if (!fromList && g.hFiles) {
    ListView_SetItemState(g.hFiles, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    int row = rowForFile(idx);  // 列表里可能还有“正在解析”的占位行，行号 != 文件序号
    if (row >= 0) {
      // 只设选中、清掉 LVIS_FOCUSED：否则 ListView 会在聚焦行画一个焦点框，进度条外面套一圈很难看
      ListView_SetItemState(g.hFiles, row, LVIS_SELECTED, LVIS_SELECTED | LVIS_FOCUSED);
      ListView_EnsureVisible(g.hFiles, row, FALSE);
    }
  }
  int tab = findTabForFile(idx);
  if (tab >= 0 && g.hTabs) TabCtrl_SetCurSel(g.hTabs, tab);
  syncChunks();
  updateFileButtons();
  g.syncingSelection = false;
}

// 行结构变了（占位行变文件行、新任务加入、会话被移除）就得重建列表：光比“行数”不够，
// 占位行换成文件行时行数不变，但 lParam/Tab 页必须重建，否则选中与分块页会全部错位
static bool rowsEqual(const std::vector<RowRef>& a, const std::vector<RowRef>& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (a[i].file != b[i].file || a[i].sess != b[i].sess) return false;
  return true;
}

static void syncFiles() {
  if (!g.hFiles) return;
  buildRows();
  size_t n = g.rows.size();
  size_t nFiles = totalFileCount();
  if ((size_t)ListView_GetItemCount(g.hFiles) != n || !rowsEqual(g.rowsPrev, g.rows)) {
    g.rowsPrev = g.rows;
    ListView_DeleteAllItems(g.hFiles);
    g.fileCache.clear();
    g.fileFrac.clear();
    g.fileKind.clear();  // 行结构变了：同一行可能换成另一个文件，自绘的进度格要重画
    for (size_t i = 0; i < n; ++i) {
      LVITEMW it{};
      it.mask = LVIF_TEXT | LVIF_PARAM;
      it.iItem = (int)i;
      it.lParam = (LPARAM)g.rows[i].file;  // 占位行的 lParam = -1
      it.pszText = (LPWSTR)L"";
      ListView_InsertItem(g.hFiles, &it);
    }
    rebuildTabs();
    if (g.selFile < 0 || g.selFile >= (int)nFiles) {
      size_t pick = nFiles;
      for (size_t i = 0; i < nFiles; ++i) {
        SnapFile sf = snapAt(i, 0);
        if (!sf.complete && !sf.skipped && !sf.failed) { pick = i; break; }
      }
      if (pick >= nFiles) pick = 0;
      selectFile(nFiles ? (int)pick : -1, false);  // 只有“正在解析”行时不选中任何文件
    } else {
      selectFile(g.selFile, false);
    }
  }
  g.fileCache.resize(n * (size_t)kFileCols);
  g.fileFrac.resize(n);
  g.fileKind.resize(n);
  std::vector<int> redraw;
  for (size_t i = 0; i < n; ++i) {
    std::wstring cells[kFileCols];
    float f = 0.f;
    int kind = 0;
    if (g.rows[i].file < 0) {
      // 解析占位行：文件列写这次的写法，状态列写 正在解析… / 解析失败 / 已取消
      Session* s = (size_t)g.rows[i].sess < g.sessions.size() ? g.sessions[(size_t)g.rows[i].sess].get() : nullptr;
      cells[0] = s ? taskLabel(*s) : std::wstring(Tr("pst.task"));
      cells[1] = s ? pendingStatusText(*s) : Tr("pst.resolving");
      cells[2] = L"";
      cells[3] = L"--";
      cells[4] = L"--";
      cells[5] = L"--";
      kind = (s && !s->running) ? 4 : 6;  // 解析失败标红，还在解析用淡蓝
    } else {
      SnapFile sf = snapAt((size_t)g.rows[i].file, 0);  // total / completed 是引擎里的分块计数，不取分块明细
      double d = sf.size > 0 ? (double)sf.done / (double)sf.size : 0.0;
      cells[0] = F(sf.name);
      cells[1] = fileStatusText(sf);
      cells[2] = pctText(d);
      cells[3] = F(sf.complete || sf.skipped || sf.canceled ? "--" : u::fmtSpeed(sf.speed));
      cells[4] = etaText(sf);
      cells[5] = std::to_wstring(sf.completed) + L"/" + std::to_wstring(sf.total);
      kind = sf.failed ? 4 : (sf.skipped ? 3 : (sf.canceled ? 5 : (sf.complete ? 2 : ((sf.done > 0 || sf.hashing) ? 1 : 0))));
      f = (float)d;
    }
    size_t k = i * (size_t)kFileCols;
    for (int col = 0; col < kFileCols; ++col) {
      if (g.fileCache[k + (size_t)col] == cells[col]) continue;
      g.fileCache[k + (size_t)col] = cells[col];
      setRow(g.hFiles, (int)i, col, cells[col]);
    }
    // “进度”列是自绘的：比例或状态变了才重画那一格（列表已开 DOUBLEBUFFER，不会闪）
    if (g.fileFrac[i] != f || g.fileKind[i] != kind) {
      g.fileFrac[i] = f;
      g.fileKind[i] = kind;
      redraw.push_back((int)i);
    }
  }
  for (int row : redraw) {
    RECT rc{};
    if (ListView_GetSubItemRect(g.hFiles, row, kColPct, LVIR_BOUNDS, &rc))
      InvalidateRect(g.hFiles, &rc, TRUE);
  }
  updateFileButtons();
}

// 整体信息那一行（文件列表标题）：速度 + 已完成/总大小 + 下载中/全部（+ 已停止 N）。
// 只在文字真的变了时才 SetWindowTextW：250ms 定时器也会调它，避免反复重设 STATIC 造成闪烁
static void updateSummaryLine() {
  if (!g.hLblFiles) return;
  size_t nFiles = totalFileCount();
  std::wstring stat;
  if (nFiles == 0) {
    // 整体信息那一行不放“正在解析…”：中途也能添加任务，这一行留给已在下载的任务，
    // 解析状态显示在左侧列表里属于该任务自己的那一行（见 syncFiles 的占位行）
    int pending = pendingSessionCount();
    stat = pending > 0 ? Trf("main.pending", {std::to_wstring(pending)}) : std::wstring(Tr("main.idle"));
    g.summaryStopped = 0;
    g.summaryDiscarded = discardedFileCount();
  } else {
    long long ts = 0, td = 0;
    double speed = 0;
    int downloading = 0;
    for (auto& sp : g.sessions) {
      if (!sp->engine) continue;
      ts += sp->engine->totalSize();
      td += sp->engine->totalDone();
      speed += sp->engine->totalSpeed();
      for (size_t i = 0; i < sp->engine->fileCount(); ++i) {
        SnapFile f = sp->engine->snapshot(i, 0);
        if (!f.complete && !f.skipped && !f.canceled && !f.failed) ++downloading;
      }
    }
    // 只保留一行整体信息：速度 + 已完成/总大小 + 下载中/全部（进度条已移除）
    stat = Trf("main.summary", {F(u::fmtSpeed(speed)), F(u::fmtBytes((double)td)), F(u::fmtBytes((double)ts)),
                                std::to_wstring(downloading), std::to_wstring(nFiles)});
    // “已停止 N”只数断点还在的文件：用过“取消”的（discarded）已经被从 stoppedFiles() 里排掉了
    int stopped = stoppedFileCount();
    if (stopped > 0) stat += L"   " + Trf("main.stopped", {std::to_wstring(stopped)});
    g.summaryStopped = stopped;
    g.summaryDiscarded = discardedFileCount();
  }
  if (stat == g.summaryText) return;
  g.summaryText = stat;
  SetWindowTextW(g.hLblFiles, stat.c_str());
}

static void refreshProgress() {
  updateSummaryLine();
  syncFiles();
  if (g.selFile >= 0) syncChunks();
}

static void setRunningUi(bool running) {
  // 添加任务按钮常驻可用（下载中也能继续添加任务）；下载目录/设置入口按需锁定
  (void)running;
  EnableWindow(g.hAddTask, TRUE);
}

// ---------------------------------------------------------------- 下载线程

// 日志文件：--log 优先，否则 <下载目录>\download.log
static std::string logFilePath() {
  return g_cli.logPath.empty() ? u::pathJoin(g.st.outDir, "download.log") : g_cli.logPath;
}

static http::Config makeHttp(const Settings& st) {
  http::Config hc;
  hc.verifyTls = st.verifyTls;
  hc.systemProxy = st.systemProxy;
  hc.proxy = st.proxy;
  hc.proxyBypass = st.proxyBypass;
  hc.connectTimeoutMs = st.connectTimeoutSec * 1000;
  hc.receiveTimeoutMs = st.readTimeoutSec * 1000;
  if (!st.userAgent.empty()) hc.userAgent = st.userAgent;
  return hc;
}

static void workerLoop(Session* s) {
  int rc = 0;
  do {
    if (!g.httpReady) {
      lg::error("HTTP 初始化失败(WinHTTP)");
      rc = 1;
      break;
    }
    Resolver rs(*s->reg, s->st);
    rs.revOverride = s->revOverride;
    if (!s->preset.empty()) {
      // 用户在“添加下载任务”里先“检测资源”并勾好了要下的文件：直接用这份清单，
      // 不再按写法解析（否则用户取消掉的勾选又会被重新解析出来）
      lg::info("按检测结果下载 " + std::to_string(s->preset.size()) + " 个文件");
      for (auto& r : s->preset) {
        if (s->cancel.load()) break;
        if (!r.ok()) {
          lg::error("无法下载 " + r.spec + ": " + r.error);
          ++s->resolveFail;
          continue;
        }
        std::vector<std::string> n2;
        if (!s->engine->addFile(std::move(r), &n2)) {
          for (auto& n : n2) lg::warn(n);
          ++s->resolveFail;
        } else {
          for (auto& n : n2) lg::info(n);
        }
      }
      PostMessageW(g.hMain, WM_APP_FILES, 0, 0);
    } else
      // 老流程：没检测过（或检测后又改了写法）就按写法逐个解析
    for (auto& specRaw : s->specs) {
      if (s->cancel.load()) break;
      // 写法后面的 "#sha256" 只用来比对/校验，不参与站点解析
      std::string userSha, spec = Engine::stripHashSpec(specRaw, &userSha);
      if (!userSha.empty()) lg::info("按填写的 sha256 比对: " + u::lower(userSha).substr(0, 16) + "…");
      std::vector<std::string> notes;
      std::vector<Resolved> v = rs.resolve(spec, &s->cancel, &notes);
      for (auto& n : notes) lg::info(n);
      if (s->cancel.load()) {
        lg::warn("已取消（未开始下载）");
        break;
      }
      if (v.empty()) {
        lg::error("未解析到文件: " + spec);
        ++s->resolveFail;
        continue;
      }
      // --sha256 只对“这个写法只解析出一个文件”有意义；多文件请写成 写法#sha256
      if (userSha.empty() && !s->shaOverride.empty()) {
        if (v.size() == 1) {
          userSha = s->shaOverride;
          lg::info("按 --sha256 比对: " + userSha.substr(0, 16) + "…");
        } else {
          lg::warn("--sha256 对“" + specRaw + "”不起作用：它解析出 " + std::to_string(v.size()) +
                   " 个文件，请写成 写法#sha256");
        }
      }
      for (auto& r : v) {
        if (!r.ok()) {
          lg::error("无法下载 " + spec + ": " + r.error);
          ++s->resolveFail;
          continue;
        }
        if (!userSha.empty()) {
          if (!r.sha256.empty() && u::lower(r.sha256) != u::lower(userSha))
            lg::warn(r.fileName() + " 站点给的 sha256 与你写的不同，按你写的校验");
          r.sha256 = userSha;
        }
        std::vector<std::string> n2;
        if (!s->engine->addFile(std::move(r), &n2)) {
          for (auto& n : n2) lg::warn(n);
          ++s->resolveFail;
        } else {
          for (auto& n : n2) lg::info(n);
        }
      }
      PostMessageW(g.hMain, WM_APP_FILES, 0, 0);
    }
    if (s->cancel.load() && s->engine->fileCount() == 0) {
      rc = 130;
      break;
    }
    if (s->engine->fileCount() == 0) {
      rc = s->resolveFail ? 1 : 0;
      break;
    }
    lg::info("开始下载 " + std::to_string(s->engine->fileCount()) + " 个文件，线程 " +
             std::to_string(s->st.threads) + "，分块 " + std::to_string(s->st.chunkMB) + "MB");
    rc = s->engine->run(&s->cancel);
    if (s->resolveFail && rc == 0) rc = 1;
  } while (false);
  PostMessageW(g.hMain, WM_APP_DONE, (WPARAM)s->id, (LPARAM)rc);
}

// 真正建一个下载会话并起线程。preset 非空 = 用户已经“检测资源”并勾好了要下载的文件。
// specs 只用于日志/记忆（last_models），没了也可以（preset 模式下可能没改写法）。
static void startSession(std::vector<std::string> specs, std::vector<Resolved> preset) {
  if (specs.empty() && preset.empty()) {
    lg::error("模型列表为空，未添加任务");
    if (g.exitWhenDone) PostMessageW(g.hMain, WM_CLOSE, 0, 0);
    return;
  }
  if (g.st.sitesCsv.empty()) {
    lg::error("没有勾选任何站点，未添加任务");
    if (g.exitWhenDone) PostMessageW(g.hMain, WM_CLOSE, 0, 0);
    return;
  }
  if (!g.httpReady) {
    if (!http::init(makeHttp(g.st))) {
      lg::error("HTTP 初始化失败(WinHTTP)");
      if (g.exitWhenDone) PostMessageW(g.hMain, WM_CLOSE, 0, 0);
      return;
    }
    g.httpReady = true;
  }
  u::makeDirs(g.st.outDir);
  lg::setLogFile(logFilePath());
  rememberDir(g.st.outDir);
  if (!specs.empty()) g.st.lastModels = u::join(specs, "|");
  autoSaveSettings();
  g.savedOutDir = g.st.outDir;

  auto sp = std::make_unique<Session>();
  sp->id = g.nextSessionId++;
  sp->st = g.st;
  sp->revOverride = g.revOverride;
  sp->specs = std::move(specs);
  sp->preset = std::move(preset);
  sp->shaOverride = g_cli.sha256;
  sp->reg = std::make_unique<SiteRegistry>();
  sp->reg->configure(sp->st);
  sp->engine = std::make_unique<Engine>(sp->st, *sp->reg);
  sp->running = true;
  lg::info("添加任务 #" + std::to_string(sp->id) + ": " + std::to_string(sp->specs.size()) +
           " 个输入" + (sp->preset.empty() ? "" : "，已勾选 " + std::to_string(sp->preset.size()) + " 个文件") +
           ", 目录 " + g.st.outDir);
  Session* raw = sp.get();
  g.sessions.push_back(std::move(sp));
  setRunningUi(true);
  syncFiles();
  raw->worker = std::thread(workerLoop, raw);
}

// 启动一批新任务：每个任务一个独立会话，确定后立刻开始下载；已有任务继续跑
static void addTask(const std::vector<std::string>& specs) { startSession(specs, {}); }

// 按“检测资源”里勾选的文件建会话：不再解析写法，日志里会写“按检测结果下载 N 个文件”
static void addTaskPreset(const std::vector<std::string>& specs, std::vector<Resolved> files) {
  startSession(specs, std::move(files));
}

// “检测资源”的后台线程：把写法解析成文件清单，不建会话、不下载。
// 结果写进 ps->items/logs，done 置位后由界面（WM_APP_PROBE_DONE）填到列表框里给用户勾选。
static void probeWorker(const std::shared_ptr<ProbeState>& ps, Settings st, std::vector<std::string> specs,
                        std::string revOverride) {
  SiteRegistry reg;
  reg.configure(st);
  Resolver rs(reg, st);
  rs.revOverride = revOverride;
  for (auto& specRaw : specs) {
    if (ps->cancel.load()) return;
    std::string userSha, spec = Engine::stripHashSpec(specRaw, &userSha);
    std::vector<std::string> notes;
    std::vector<Resolved> v = rs.resolve(spec, &ps->cancel, &notes);
    for (auto& n : notes) ps->logs.push_back(n);
    if (ps->cancel.load()) return;
    if (v.empty()) {
      ps->logs.push_back("未解析到文件: " + spec);
      continue;
    }
    for (auto& r : v) {
      if (!r.ok()) {
        ps->logs.push_back("无法下载 " + spec + ": " + r.error);
        continue;
      }
      if (!userSha.empty()) {
        if (!r.sha256.empty() && u::lower(r.sha256) != u::lower(userSha))
          ps->logs.push_back(r.fileName() + " 站点给的 sha256 与你写的不同，按你写的校验");
        r.sha256 = userSha;
      }
      ps->items.push_back(std::move(r));
    }
  }
  ps->done.store(true, std::memory_order_release);
}

// 断点还在（.part/.state）：在原会话上把 run() 再跑一遍，列表里的行不变，进度接着涨
static void resumeWorkerLoop(Session* s) {
  int rc = 130;
  if (!s->cancel.load()) rc = s->engine->run(&s->cancel);
  PostMessageW(g.hMain, WM_APP_DONE, (WPARAM)s->id, (LPARAM)rc);
}

// “继续”：把停止过（或有失败项）的文件重新排队。会话已结束就重新跑 run()，
// 还在跑（同会话里别的文件在下）就直接塞回当前队列
static void resumeStoppedSessions() {
  int started = 0, requeued = 0, files = 0, pending = 0;
  for (auto& sp : g.sessions) {
    Session* s = sp.get();
    if (!s->engine) continue;
    if (s->engine->queueAccepting()) {
      // 会话还在正常下载（同会话还有别的文件在下）：立即塞回当前队列
      int q = s->engine->requeueStoppedFiles();
      if (q > 0) {
        files += q;
        ++requeued;
      }
      continue;
    }
    if (s->running) {
      // 正在收尾（--max-time 到点、或刚点过“停止”）：这时候队列已经收摊，塞进去没人消费，
      // 而且会把“已停止”的标志清掉，那一行就既不再显示已停止也没人下载。记下意图，
      // run() 一结束（WM_APP_DONE）自动继续
      if (s->engine->stoppedFiles() == 0) continue;
      g.resumePendSess = s->id;
      g.resumePendLocal = (size_t)-1;
      g.resumePendAll = true;
      ++pending;
      lg::info("任务正在收尾（分块正在中断），收尾完成后自动继续");
      continue;
    }
    if (!sessionNeedsResume(s)) continue;
    int q = s->engine->requeueStoppedFiles();
    if (q <= 0) continue;
    s->cancel.store(false);
    s->done = false;
    s->running = true;
    ++started;
    files += q;
    s->worker = std::thread(resumeWorkerLoop, s);
  }
  if (started == 0 && requeued == 0 && pending == 0) {
    lg::warn("没有可继续的文件：要么还在下载中，要么都已经下完，要么断点已删除（需重新添加任务）");
    if (!g.exitWhenDone)
      MessageBoxW(g.hMain, Tr("msg.resumeNone"), Tr("msg.resumeTitle"), MB_OK | MB_ICONINFORMATION);
    return;
  }
  if (started + requeued > 0)
    lg::info("继续 " + std::to_string(started + requeued) + " 个任务里的 " + std::to_string(files) +
             " 个文件（按断点续传）");
  refreshProgress();
  pumpLog();
}

// 会话停下来之后把断点重新排队，并把 run() 再跑一遍（列表里的行不变，进度接着涨）。
// local == (size_t)-1 表示“这个会话里所有停止过的文件”
static bool startSessionResume(Session* s, size_t local) {
  if (!s || !s->engine || s->running) return false;
  int q = local == (size_t)-1 ? s->engine->requeueStoppedFiles()
                              : (s->engine->requeueStoppedFile(local) ? 1 : 0);
  if (q <= 0) return false;
  s->cancel.store(false);
  s->done = false;
  s->running = true;
  setRunningUi(true);
  s->worker = std::thread(resumeWorkerLoop, s);
  return true;
}

// 丢掉“等收尾完成后自动继续”的意图（用户又点了停止/取消，或者已经补上了）
static void clearResumePending() {
  g.resumePendSess = 0;
  g.resumePendLocal = (size_t)-1;
  g.resumePendAll = false;
}

// 只操作文件列表中选中的那一项；停止保留断点，取消删除断点
static void stopSelectedFile(bool discard) {
  if (g.selFile < 0 || (size_t)g.selFile >= totalFileCount()) return;
  size_t local = 0;
  Session* s = locateFile((size_t)g.selFile, &local);
  if (!s || !s->engine) return;
  SnapFile sf = s->engine->snapshot(local, 0);
  if (sf.complete || sf.skipped) return;  // 下完/跳过的没什么可停
  if (discard) {
    if (s->engine->fileDiscarded(local)) return;
    // 取消会删掉断点文件，先让用户确认（默认按钮在“否”上，误按回车不会丢进度）
    std::wstring msg = Trf("msg.cancelText", {W(sf.name)});
    if (MessageBoxW(g.hMain, msg.c_str(), Tr("msg.cancelTitle"), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
      return;
  }
  if (!s->engine->requestStopFile(local, discard)) return;
  // 这一行刚记下过“等收尾完成后自动继续”，现在用户又要停/取消它：把那个意图丢掉
  if (g.resumePendSess == s->id && (g.resumePendAll || g.resumePendLocal == local)) clearResumePending();
  lg::warn(std::string(discard ? "取消: " : "停止: ") + sf.name);
  refreshProgress();  // 行、分块页、按钮、整体信息（“已停止 N”）全都跟着变
}

// 只继续选中的那一个文件。三种情况分开处理：
//   1) 队列还在正常收任务（同会话还有别的文件在下）→ 直接把断点塞回当前队列
//   2) 任务正在收尾（--max-time 到点 / 刚点过“停止”，监视循环已收摊）→ 记下意图，等 run()
//      结束的 WM_APP_DONE 自动继续；这时候往队列里塞东西没人消费，还会把标志清掉，
//      结果那一行既不显示“已停止”也没人下载（以前踩过这个坑）
//   3) 会话已经完全停下来 → 重新排队 + 再跑一遍 run()
static void resumeSelectedFile() {
  int idx = g.selFile;
  if (idx < 0 || (size_t)idx >= totalFileCount()) return;
  size_t local = 0;
  Session* s = locateFile((size_t)idx, &local);
  if (!s || !s->engine) return;
  if (s->engine->queueAccepting()) {
    if (s->engine->requeueStoppedFile(local)) {
      g.resumeRetrySel = -1;
      g.resumeRetryUsed = 0;
      refreshProgress();  // 行不变、分块页回来、整体信息里的“已停止 N”减掉
      return;
    }
    // requeueJobLocked 会拒：分块还在中断中（nRunning > 0）。连接卡住时这一步可能要十几秒，
    // 所以不限定几次而是继续重试到约 80 秒；这期间用户随时可以改点别的行（换行就放弃重试）
    SnapFile sf = s->engine->snapshot(local, 0);
    bool stillWindingDown = !sf.complete && !sf.skipped && !s->engine->fileDiscarded(local) &&
                            (sf.canceled || sf.failed || sf.running > 0);
    if (stillWindingDown && g.resumeRetryUsed < 120) {
      if (g.resumeRetryUsed == 0) lg::info("这个文件的分块还在中断中，会自动接着试“继续”");
      ++g.resumeRetryUsed;
      g.resumeRetrySel = idx;
      SetTimer(g.hMain, kTimerResumeRetry, 700, nullptr);
      return;
    }
    lg::warn("这个文件现在不能继续：要么已在下载中/已完成/断点已删除，要么分块还没退出（稍等一两秒再点一次）");
    g.resumeRetrySel = -1;
    g.resumeRetryUsed = 0;
    return;
  }
  if (s->running) {
    g.resumePendSess = s->id;
    g.resumePendLocal = local;
    lg::info("任务正在收尾（分块正在中断），收尾完成后自动继续这一项");
    return;
  }
  if (!startSessionResume(s, local)) {
    lg::warn("这个文件现在不能继续：要么已在下载中/已完成，要么断点已删除（要重下请重新添加任务）");
    return;
  }
  g.resumeRetrySel = -1;
  g.resumeRetryUsed = 0;
  refreshProgress();
}

// 右键菜单：重新开始。用于已经“取消”（断点已删）或失败/停止的行 —— 清空断点按原解析结果从零重下
static void restartSelectedFile() {
  int idx = g.selFile;
  if (idx < 0 || (size_t)idx >= totalFileCount()) return;
  size_t local = 0;
  Session* s = locateFile((size_t)idx, &local);
  if (!s || !s->engine) return;
  SnapFile sf = s->engine->snapshot(local, 0);
  std::vector<std::string> notes;
  if (!s->engine->restartFile(local, &notes)) {
    for (auto& n : notes) lg::warn(n);
    lg::warn("这个文件现在不能重新开始：要么正在下载 / 已完成，要么分块还没退出（稍等一两秒再试）");
    return;
  }
  for (auto& n : notes) lg::info(n);
  g.resumeRetrySel = -1;
  g.resumeRetryUsed = 0;
  if (s->running) {
    // 会话还在跑（同会话别的文件在下）：分块已经塞回当前队列
    lg::info("重新开始: " + sf.name + "（已塞回下载队列）");
  } else {
    // 会话已经结束：断点重新排好，再把 run() 跑一遍，列表里的行不变
    s->cancel.store(false);
    s->done = false;
    s->running = true;
    setRunningUi(true);
    s->worker = std::thread(resumeWorkerLoop, s);
    lg::info("重新开始: " + sf.name);
  }
  refreshProgress();
}

// 右键菜单：清除。只把这一行从任务列表里移掉（断点早在“取消”时删了），不动已下好的文件
static void clearSelectedFile() {
  int idx = g.selFile;
  if (idx < 0 || (size_t)idx >= totalFileCount()) return;
  size_t local = 0;
  Session* s = locateFile((size_t)idx, &local);
  if (!s || !s->engine) return;
  SnapFile sf = s->engine->snapshot(local, 0);
  if (!s->engine->removeFile(local)) {
    lg::warn("这一行现在不能清除：只有已经“取消”（断点已删）的文件才能清除");
    return;
  }
  if (g.resumePendSess == s->id && (g.resumePendAll || g.resumePendLocal == local)) clearResumePending();
  g.resumeRetrySel = -1;  // 后面的文件序号整体前移了，别让重试定时器再找错行
  g.resumeRetryUsed = 0;
  g.selFile = -1;
  // 这个任务的文件全清光了：连“已取消”占位行也不再显示（列表里彻底看不到这个任务）
  if (s->engine->fileCount() == 0) s->cleared = true;
  lg::info("已从列表清除: " + sf.name);
  refreshProgress();
}

// 右键文件行：停止 / 继续 / 取消（每个文件单独控制）。传进来的是列表行号，可能是“正在解析”的占位行
static void showFileMenu(int row) {
  int idx = fileAtRow(row);
  if (idx < 0 || (size_t)idx >= totalFileCount()) return;  // 占位行没有可操作的文件
  selectFile(idx, true);
  SnapFile sf = snapAt((size_t)idx, 0);
  size_t local = 0;
  Session* s = locateFile((size_t)idx, &local);
  bool discarded = s && s->engine && s->engine->fileDiscarded(local);
  // 取消（删断点）对“已停止/失败但断点还在”的行也有意义，所以只排除完成/跳过/已删除断点
  bool canCancel = !sf.skipped && !sf.complete && !discarded;
  bool canResume = canCancel && (sf.canceled || sf.failed);  // 已停止或失败，断点还在
  bool canStop = canCancel && !canResume;
  HMENU pm = CreatePopupMenu();
  AppendMenuW(pm, MF_STRING | (canStop ? MF_ENABLED : MF_GRAYED), (UINT_PTR)IDC_STOP_FILE, Tr("fm.stop"));
  AppendMenuW(pm, MF_STRING | (canResume ? MF_ENABLED : MF_GRAYED), (UINT_PTR)IDC_RESUME, Tr("fm.resume"));
  AppendMenuW(pm, MF_STRING | (canCancel ? MF_ENABLED : MF_GRAYED), (UINT_PTR)IDC_CANCEL_FILE, Tr("fm.cancel"));
  // 已经“取消”（断点已删）的行：可以就地重新开始，或者只把这一行从列表里清掉
  AppendMenuW(pm, MF_STRING | (discarded ? MF_ENABLED : MF_GRAYED), (UINT_PTR)IDC_RESTART_FILE, Tr("fm.restart"));
  AppendMenuW(pm, MF_STRING | (discarded ? MF_ENABLED : MF_GRAYED), (UINT_PTR)IDC_CLEAR_FILE, Tr("fm.clear"));
  AppendMenuW(pm, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(pm, MF_STRING, (UINT_PTR)IDM_OPEN_OUT, Tr("fm.locate"));
  POINT pt{};
  GetCursorPos(&pt);
  int cmd = (int)TrackPopupMenuEx(pm, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, g.hMain, nullptr);
  DestroyMenu(pm);
  if (cmd == IDC_STOP_FILE)
    stopSelectedFile(false);
  else if (cmd == IDC_RESUME)
    resumeSelectedFile();
  else if (cmd == IDC_CANCEL_FILE)
    stopSelectedFile(true);
  else if (cmd == IDC_RESTART_FILE)
    restartSelectedFile();
  else if (cmd == IDC_CLEAR_FILE)
    clearSelectedFile();
  else if (cmd == IDM_OPEN_OUT)
    openOutDir(sf.outPath);
}

static void onDone(uint64_t id, int rc) {
  Session* done = nullptr;
  for (auto& sp : g.sessions)
    if (sp->id == id) { done = sp.get(); break; }
  if (!done) return;
  if (done->worker.joinable()) done->worker.join();
  done->running = false;
  done->done = true;
  done->lastRc = rc;
  if (rc == 0)
    lg::info("任务 #" + std::to_string(id) + " 完成");
  else if (rc == 130) {
    if (done->engine && done->engine->hasDiscardedFiles())
      lg::warn("任务 #" + std::to_string(id) + " 已取消选中项，断点已删除（要重下请重新添加任务）");
    if (done->engine && done->engine->stoppedFiles() > 0)
      lg::warn("任务 #" + std::to_string(id) + " 已停止 " + std::to_string(done->engine->stoppedFiles()) +
               " 个文件，选中那一行后按钮会变成“继续”，点一下可从断点接着下");
  } else {
    // 一个文件都没解析出来（写法写错 / 需要 token）时，“继续”是救不回来的：
    // 断点根本不存在，只能改好写法重新添加任务
    size_t nf = done->engine ? done->engine->fileCount() : 0;
    if (nf == 0)
      lg::error("任务 #" + std::to_string(id) + " 存在失败项 (代码 " + std::to_string(rc) +
                ")，没有解析出可下载的文件：检查写法是否正确、是否需要 token，改好后重新添加任务");
    else
      lg::error("任务 #" + std::to_string(id) + " 存在失败项 (代码 " + std::to_string(rc) +
                ")，选中那一行后按钮会变成“继续”，点一下可重试");
  }

  g.lastRc = rc ? rc : g.lastRc;
  // 之前点“继续”的时候这个任务还在收尾（队列已收摊），当时只记下了意图；
  // 现在 run() 真的结束了，补上那一次继续，用户不用再点一遍
  if (g.resumePendSess == done->id) {
    size_t local = g.resumePendLocal;
    bool all = g.resumePendAll;
    clearResumePending();
    if (startSessionResume(done, all ? (size_t)-1 : local)) {
      lg::info("收尾完成，已自动继续（按断点续传）");
      refreshProgress();
      pumpLog();
      return;  // 还在下载，不能走下面“没有下载在跑就退出”的路
    }
  }
  refreshProgress();
  pumpLog();
  if (g.exitWhenDone && !anyRunning()) PostMessageW(g.hMain, WM_CLOSE, 0, 0);
}

// ---------------------------------------------------------------- 动作

// 自动记住设置：改了下载目录 / 模型输入就写回 settings.ini，下次启动自动填好
static std::string configPathNow() {
  return g.configPath.empty() ? u::pathJoin(Config::exeDir(), "settings.ini") : g.configPath;
}

static std::vector<std::string> specsFromEdit(HWND edit) {
  std::vector<std::string> v;
  if (!edit) return v;
  for (auto& line : u::split(A(editTextW(edit)), '\n', false)) {
    std::string s = u::trim(line);
    if (!s.empty()) v.push_back(s);
  }
  return v;
}

// settings.ini 里记住的上次模型列表（用 | 分隔）
static std::vector<std::string> lastModelsFromSettings() {
  std::vector<std::string> v;
  for (auto& p : u::split(g.st.lastModels, '|', false)) {
    std::string s = u::trim(p);
    if (!s.empty()) v.push_back(s);
  }
  return v;
}

static std::string normDir(std::string s) {
  while (s.size() > 3 && (s.back() == '\\' || s.back() == '/')) s.pop_back();
  return s;
}

static void rememberDir(const std::string& dir) {
  std::string d = normDir(dir);
  if (d.empty()) return;
  auto same = [&](const std::string& other) {
    std::string b = normDir(other);
    if (b.size() != d.size()) return false;
    for (size_t i = 0; i < d.size(); ++i)
      if (std::tolower((unsigned char)b[i]) != std::tolower((unsigned char)d[i])) return false;
    return true;
  };
  std::vector<std::string>& v = g.st.recentDirs;
  for (size_t i = 0; i < v.size();)
    if (same(v[i])) v.erase(v.begin() + (ptrdiff_t)i);
    else ++i;
  v.insert(v.begin(), d);
  while (v.size() > 8) v.pop_back();
}

static void autoSaveSettings() {
  Config cfg;
  cfg.s = g.st;
  // 用户没改过 token 输入框时，保留文件里原有的值（不要把 HF_TOKEN 环境变量写进文件）
  if (!g.tokenDirty) cfg.s.token = g.fileToken;
  std::string p = configPathNow();
  if (cfg.saveTo(p))
    g.configPath = p;
  else if (!g.autoSaveWarned) {
    g.autoSaveWarned = true;
    lg::warn("自动保存设置失败（该目录可能不可写）: " + p);
  }
}

// 控件 -> 设置，记住目录与模型，写回 ini（不弹框）
static void autoSaveUi() {
  readControlsToSettings();
  rememberDir(g.st.outDir);
  autoSaveSettings();
  if (g.savedOutDir != g.st.outDir) {
    lg::info("已记住下载目录: " + g.st.outDir);
    g.savedOutDir = g.st.outDir;
  }
}

static int CALLBACK browseProc(HWND hDlg, UINT msg, LPARAM, LPARAM data) {
  if (msg == BFFM_INITIALIZED && data) SendMessageW(hDlg, BFFM_SETSELECTIONW, TRUE, data);
  return 0;
}

static void browseFolder() {
  std::wstring cur = editTextW(g.hOut);
  BROWSEINFOW bi{};
  bi.hwndOwner = g.hMain;
  bi.lpszTitle = Tr("msg.browseTitle");
  bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_EDITBOX | BIF_STATUSTEXT;
  bi.lpfn = browseProc;
  bi.lParam = (LPARAM)(cur.empty() ? nullptr : cur.c_str());
  LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
  if (!pidl) return;
  wchar_t path[2048] = {};
  BOOL ok = SHGetPathFromIDListW(pidl, path);
  CoTaskMemFree(pidl);
  if (ok) {
    setEdit(g.hOut, A(path));
    autoSaveUi();  // 选好目录立刻记住（含最近目录列表）
  }
}

static void showRecentMenu() {
  if (g.st.recentDirs.empty()) {
    MessageBoxW(g.hMain, Tr("msg.noRecent"), Tr("msg.hint"), MB_ICONINFORMATION);
    return;
  }
  HMENU pm = CreatePopupMenu();
  for (size_t i = 0; i < g.st.recentDirs.size(); ++i)
    AppendMenuW(pm, MF_STRING, (UINT_PTR)(IDM_RECENT_BASE + (int)i), W(g.st.recentDirs[i]).c_str());
  AppendMenuW(pm, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(pm, MF_STRING, IDM_CLEAR_RECENT, Tr("menu.clearRecent"));
  RECT r{};
  GetWindowRect(g.hRecent, &r);
  int cmd = (int)TrackPopupMenuEx(pm, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_BOTTOMALIGN, r.left, r.bottom, g.hMain,
                                  nullptr);
  DestroyMenu(pm);
  if (cmd >= IDM_RECENT_BASE && cmd < IDM_RECENT_BASE + (int)g.st.recentDirs.size()) {
    std::string d = g.st.recentDirs[(size_t)(cmd - IDM_RECENT_BASE)];
    setEdit(g.hOut, d);
    autoSaveUi();
    lg::info("已切换下载目录: " + d);
  } else if (cmd == IDM_CLEAR_RECENT) {
    g.st.recentDirs.clear();
    autoSaveSettings();
    lg::info("已清除最近目录记录");
  }
}

static void openOutDir(const std::string& selectPath) {
  std::string dir = u::trim(editText(g.hOut));
  if (dir.empty()) return;
  if (!u::pathIsAbsolute(dir)) dir = u::makeAbsolute(dir);
  if (!selectPath.empty() && u::fileExists(selectPath)) {
    std::wstring arg = L"/select,\"" + W(selectPath) + L"\"";
    ShellExecuteW(g.hMain, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    return;
  }
  if (!u::fileExists(dir)) u::makeDirs(dir);
  ShellExecuteW(g.hMain, L"open", W(dir).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

static void saveConfig() {
  readControlsToSettings();
  rememberDir(g.st.outDir);
  Config cfg;
  cfg.s = g.st;
  std::string p = g.configPath.empty() ? u::pathJoin(Config::exeDir(), "settings.ini") : g.configPath;
  if (cfg.saveTo(p)) {
    g.configPath = p;
    g.fileToken = g.st.token;
    g.tokenDirty = false;
    g.savedOutDir = g.st.outDir;
    g.settingsBackup = g.st;
    lg::info("已保存配置: " + p);
  } else {
    lg::error("保存配置失败: " + p);
    MessageBoxW(g.hMain, Tr("msg.saveFailed"), Tr("msg.hint"), MB_ICONWARNING);
  }
}

// ---------------------------------------------------------------- 独立设置窗口

// 设置窗口居中到主窗口（并夹在所在显示器的工作区内）。
// 不能用 CW_USEDEFAULT：那样会跑到显示器左上角，离应用很远。
static void placeSettingsWindow() {
  if (!g.hSettings || !g.hMain) return;
  RECT rc{};
  GetWindowRect(g.hMain, &rc);
  RECT wa = rc;
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (GetMonitorInfoW(MonitorFromWindow(g.hMain, MONITOR_DEFAULTTONEAREST), &mi)) wa = mi.rcWork;
  int w = Sc(620), ht = Sc(290);
  if (w > wa.right - wa.left - Sc(24)) w = wa.right - wa.left - Sc(24);
  if (ht > wa.bottom - wa.top - Sc(24)) ht = wa.bottom - wa.top - Sc(24);
  int x = rc.left + ((rc.right - rc.left) - w) / 2;
  int y = rc.top + ((rc.bottom - rc.top) - ht) / 2;
  if (x > wa.right - Sc(8) - w) x = wa.right - Sc(8) - w;
  if (y > wa.bottom - Sc(8) - ht) y = wa.bottom - Sc(8) - ht;
  if (x < wa.left + Sc(8)) x = wa.left + Sc(8);
  if (y < wa.top + Sc(8)) y = wa.top + Sc(8);
  SetWindowPos(g.hSettings, HWND_TOP, x, y, w, ht, SWP_NOACTIVATE);
}

static void openSettings() {
  if (anyRunning()) {
    MessageBoxW(g.hMain, Tr("msg.busy"), Tr("msg.hint"), MB_ICONINFORMATION);
    return;
  }
  if (!g.hSettings) return;
  g.settingsBackup = g.st;
  applySettingsToControls();
  placeSettingsWindow();
  ShowWindow(g.hSettings, SW_SHOW);
  EnableWindow(g.hMain, FALSE);
  SetForegroundWindow(g.hSettings);
  SetFocus(g.hThreads);
}

static void closeSettings(bool commit) {
  if (!IsWindow(g.hSettings)) return;
  if (commit) {
    std::string langBefore = i18n::language();
    autoSaveUi();
    g.settingsBackup = g.st;
    // 语言换了就立刻重写界面（不用重启）；没换就不动，省得列表重建
    if (i18n::normalize(g.st.language) != langBefore) retranslate();
  } else {
    g.st = g.settingsBackup;
    applySettingsToControls();
  }
  ShowWindow(g.hSettings, SW_HIDE);
  EnableWindow(g.hMain, TRUE);
  SetForegroundWindow(g.hMain);
}

// ---------------------------------------------------------------- 添加下载任务对话框

static void placeAddTaskWindow() {
  if (!g.hTaskDlg || !g.hMain) return;
  RECT rc{};
  GetWindowRect(g.hMain, &rc);
  RECT wa = rc;
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (GetMonitorInfoW(MonitorFromWindow(g.hMain, MONITOR_DEFAULTTONEAREST), &mi)) wa = mi.rcWork;
  int w = Sc(720), ht = Sc(560);
  if (w > wa.right - wa.left - Sc(24)) w = wa.right - wa.left - Sc(24);
  if (ht > wa.bottom - wa.top - Sc(24)) ht = wa.bottom - wa.top - Sc(24);
  int x = rc.left + ((rc.right - rc.left) - w) / 2;
  int y = rc.top + ((rc.bottom - rc.top) - ht) / 2;
  if (x > wa.right - Sc(8) - w) x = wa.right - Sc(8) - w;
  if (y > wa.bottom - Sc(8) - ht) y = wa.bottom - Sc(8) - ht;
  if (x < wa.left + Sc(8)) x = wa.left + Sc(8);
  if (y < wa.top + Sc(8)) y = wa.top + Sc(8);
  SetWindowPos(g.hTaskDlg, HWND_TOP, x, y, w, ht, SWP_NOACTIVATE);
}

// ---------------------------------------------------------------- 添加下载任务：检测资源

// 列表里一行 = g_probe->items[lParam]；勾选用 ListView 的 checkbox（LVS_EX_CHECKBOXES），默认全勾
static void probeUpdateStatus() {
  if (!g.hTaskStatus) return;
  int total = g.hTaskList ? ListView_GetItemCount(g.hTaskList) : 0;
  int checked = 0;
  for (int i = 0; i < total; ++i)
    if (ListView_GetCheckState(g.hTaskList, i)) ++checked;
  std::wstring t;
  if (g_probe && !g_probe->done.load())
    t = Tr("probe.running");
  else if (g_probe && !g_probe->error.empty())
    t = W(g_probe->error);
  else if (total > 0)
    t = Trf("probe.count", {std::to_wstring(total), std::to_wstring(checked)});
  else if (g_probe && g_probe->done.load())
    t = Tr("probe.empty");
  else
    t = Tr("probe.idle");
  SetWindowTextW(g.hTaskStatus, t.c_str());
}

static void probeFillList() {
  if (!g.hTaskList) return;
  ListView_DeleteAllItems(g.hTaskList);
  if (!g_probe) return;
  for (size_t i = 0; i < g_probe->items.size(); ++i) {
    const Resolved& r = g_probe->items[i];
    std::wstring name = W(r.repo.empty() ? r.path : (r.repo + "/" + r.path));
    std::wstring size = r.size >= 0 ? F(u::fmtBytes((double)r.size)) : std::wstring(L"?");
    std::wstring sha = r.sha256.empty() ? std::wstring(L"") : W(u::lower(r.sha256).substr(0, 8)) + L"…";
    LVITEMW it{};
    it.mask = LVIF_TEXT | LVIF_PARAM;
    it.iItem = (int)i;
    it.lParam = (LPARAM)i;  // g_probe->items 下标
    it.pszText = (LPWSTR)name.c_str();
    ListView_InsertItem(g.hTaskList, &it);
    ListView_SetItemText(g.hTaskList, (int)i, 1, (LPWSTR)size.c_str());
    ListView_SetItemText(g.hTaskList, (int)i, 2, (LPWSTR)sha.c_str());
    ListView_SetCheckState(g.hTaskList, (int)i, TRUE);  // 默认全勾，用户取消掉不要的
  }
}

// 当前勾选的文件（按列表顺序）
static std::vector<Resolved> probeChecked() {
  std::vector<Resolved> out;
  if (!g.hTaskList || !g_probe) return out;
  int n = ListView_GetItemCount(g.hTaskList);
  for (int i = 0; i < n; ++i) {
    if (!ListView_GetCheckState(g.hTaskList, i)) continue;
    LVITEMW it{};
    it.mask = LVIF_PARAM;
    it.iItem = i;
    if (!SendMessageW(g.hTaskList, LVM_GETITEM, 0, (LPARAM)&it)) continue;  // 这个 SDK 里没有 LVM_GETITEMDATA
    int idx = (int)it.lParam;
    if (idx >= 0 && (size_t)idx < g_probe->items.size()) out.push_back(g_probe->items[(size_t)idx]);
  }
  return out;
}

// 结果作废（第一次检测、写法改过、关对话框、点确定）：后台线程看 cancel 自己收摊
static void probeDrop() {
  if (g_probe) g_probe->cancel.store(true);
  g_probe.reset();
  g_probeFilled = false;
  g_probeSpecs.clear();
  if (g.hTaskList) ListView_DeleteAllItems(g.hTaskList);
  if (g.hTaskProbe) EnableWindow(g.hTaskProbe, TRUE);
  probeUpdateStatus();
}

// “检测资源”按钮：后台解析（不建会话、不下载），结果发 WM_APP_PROBE_DONE
static void startProbe() {
  if (!g.hTaskDlg) return;
  if (g_probe && !g_probe->done.load()) return;  // 上一次还在跑
  std::vector<std::string> specs = specsFromEdit(g.hTaskSpecs);
  if (specs.empty()) {
    MessageBoxW(g.hTaskDlg, Tr("msg.noSpec"), Tr("msg.hint"), MB_ICONINFORMATION);
    SetFocus(g.hTaskSpecs);
    return;
  }
  if (g.st.sitesCsv.empty()) {
    MessageBoxW(g.hTaskDlg, Tr("msg.noSite"), Tr("msg.hint"), MB_ICONINFORMATION);
    return;
  }
  if (!g.httpReady) {
    if (!http::init(makeHttp(g.st))) {
      lg::error("HTTP 初始化失败(WinHTTP)");
      return;
    }
    g.httpReady = true;
  }
  // 检测的日志也要落在 download.log 里（日志文件平时是“开始任务”时才打开的，
  // 只点检测、还没开始下载时那些行以前只进界面、不进文件）
  u::makeDirs(g.st.outDir);
  lg::setLogFile(logFilePath());
  auto ps = std::make_shared<ProbeState>();
  g_probe = ps;
  g_probeFilled = false;
  g_probeSpecs = windowText(g.hTaskSpecs);
  if (g.hTaskList) ListView_DeleteAllItems(g.hTaskList);
  EnableWindow(g.hTaskProbe, FALSE);
  probeUpdateStatus();
  lg::info("检测资源: " + std::to_string(specs.size()) + " 个写法…");
  Settings st = g.st;
  std::string rev = g.revOverride;
  ProbeState* raw = ps.get();  // 只用来做身份比对（不 deref），见 WM_APP_PROBE_DONE
  std::thread([ps, st, specs = std::move(specs), rev, raw]() mutable {
    probeWorker(ps, st, std::move(specs), rev);
    PostMessageW(g.hMain, WM_APP_PROBE_DONE, (WPARAM)raw, 0);
  }).detach();
}

// 探测线程回来了：填列表、写日志（只处理还属于“当前这一轮”的结果）
static void probeApply(ProbeState* which) {
  if (g.hTaskProbe) EnableWindow(g.hTaskProbe, TRUE);
  if (!g_probe || g_probe.get() != which) return;  // 已被关窗/重新检测作废
  if (!g_probe->done.load()) return;
  if (!g_probeFilled) {
    g_probeFilled = true;
    for (auto& l : g_probe->logs) {
      if (l.rfind("未解析到文件", 0) == 0 || l.rfind("无法下载", 0) == 0) lg::warn(l);
      else lg::info(l);
    }
    probeFillList();
    lg::info("检测到 " + std::to_string(g_probe->items.size()) + " 个文件，勾选后点“确定并下载”");
  }
  probeUpdateStatus();
}

static void closeAddTask(bool commit) {
  if (!IsWindow(g.hTaskDlg)) return;
  if (commit) {
    std::vector<std::string> specs = specsFromEdit(g.hTaskSpecs);
    // 检测过、写法没改过 → 只下勾选的那些文件
    bool fresh = g_probe && g_probe->done.load() && windowText(g.hTaskSpecs) == g_probeSpecs;
    std::vector<Resolved> picked = fresh ? probeChecked() : std::vector<Resolved>();
    if (fresh && picked.empty()) {
      std::wstring msg = Trf("msg.noPick", {std::to_wstring(g_probe->items.size())});
      MessageBoxW(g.hTaskDlg, msg.c_str(), Tr("msg.hint"), MB_ICONINFORMATION);
      return;
    }
    if (specs.empty() && picked.empty()) {
      MessageBoxW(g.hTaskDlg, Tr("msg.noSpec"), Tr("msg.hint"), MB_ICONINFORMATION);
      return;
    }
    SetWindowTextW(g.hTaskSpecs, L"");
    probeDrop();
    ShowWindow(g.hTaskDlg, SW_HIDE);
    EnableWindow(g.hMain, TRUE);
    SetForegroundWindow(g.hMain);
    if (!picked.empty()) {
      lg::info("按勾选的 " + std::to_string(picked.size()) + " 个文件添加任务");
      addTaskPreset(specs, std::move(picked));
    } else {
      addTask(specs);
    }
    return;
  }
  // 取消：保留输入内容，重新打开还能接着改；检测结果作废
  probeDrop();
  ShowWindow(g.hTaskDlg, SW_HIDE);
  EnableWindow(g.hMain, TRUE);
  SetForegroundWindow(g.hMain);
}

static void openAddTask() {
  if (!g.hTaskDlg) return;
  probeDrop();  // 上次的结果别留在新开的对话框里
  placeAddTaskWindow();
  ShowWindow(g.hTaskDlg, SW_SHOW);
  EnableWindow(g.hMain, FALSE);
  SetForegroundWindow(g.hTaskDlg);
  SetFocus(g.hTaskSpecs);
}

static void layoutAddTask(HWND h, int cw, int ch) {
  int x = Sc(12), m = Sc(8), btnH = Sc(26), labelH = Sc(18), gap = Sc(4);
  MoveWindow(GetDlgItem(h, IDC_TASK_LABEL), x, m, cw - 2 * x, labelH, TRUE);
  int top = m + labelH + gap;
  int editH = Sc(84);
  MoveWindow(g.hTaskSpecs, x, top, cw - 2 * x, editH, TRUE);
  int probeY = top + editH + gap;
  MoveWindow(g.hTaskProbe, x, probeY, Sc(104), btnH, TRUE);
  MoveWindow(g.hTaskStatus, x + Sc(112), probeY + Sc(5), cw - 2 * x - Sc(112), labelH, TRUE);
  int listTop = probeY + btnH + gap;
  int bottom = ch - btnH - m;
  MoveWindow(g.hTaskList, x, listTop, cw - 2 * x, bottom - listTop - m, TRUE);
  if (g.hTaskList) {
    int w0 = cw - 2 * x - Sc(90) - Sc(96) - Sc(8);
    if (w0 < Sc(120)) w0 = Sc(120);
    ListView_SetColumnWidth(g.hTaskList, 0, w0);
  }
  MoveWindow(g.hTaskAll, x, bottom, Sc(78), btnH, TRUE);
  MoveWindow(g.hTaskNone, x + Sc(84), bottom, Sc(78), btnH, TRUE);
  MoveWindow(GetDlgItem(h, IDC_TASK_OK), cw - x - Sc(196), bottom, Sc(118), btnH, TRUE);
  MoveWindow(GetDlgItem(h, IDC_TASK_CANCEL), cw - x - Sc(74), bottom, Sc(74), btnH, TRUE);
}

static LRESULT CALLBACK AddTaskProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      mkStatic(h, &g.hTaskLabel, IDC_TASK_LABEL, Tr("task.label"));
      g.hTaskSpecs = mkEdit(h, IDC_TASK_SPECS, ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN);
      SendMessageW(g.hTaskSpecs, EM_SETLIMITTEXT, (WPARAM)200000, 0);
      SendMessageW(g.hTaskSpecs, WM_SETFONT, (WPARAM)g.mono, TRUE);
      g.hTaskProbe = mkButton(h, IDC_TASK_PROBE, Tr("probe.button"), false);
      mkStatic(h, &g.hTaskStatus, IDC_TASK_STATUS, L"");
      g.hTaskList = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS, 0, 0, 10,
                                    10, h, (HMENU)(INT_PTR)IDC_TASK_LIST, GetModuleHandleW(nullptr), nullptr);
      SendMessageW(g.hTaskList, WM_SETFONT, (WPARAM)g.font, TRUE);
      ListView_SetExtendedListViewStyle(g.hTaskList,
                                        LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES |
                                            LVS_EX_DOUBLEBUFFER);
      addCol(g.hTaskList, 0, Tr("col.file"), Sc(300));
      addCol(g.hTaskList, 1, Tr("ccol.size"), Sc(90));
      addCol(g.hTaskList, 2, L"sha256", Sc(90));
      g.hTaskAll = mkButton(h, IDC_TASK_ALL, Tr("probe.all"), false);
      g.hTaskNone = mkButton(h, IDC_TASK_NONE, Tr("probe.none"), false);
      mkButton(h, IDC_TASK_OK, Tr("probe.ok"), true);
      mkButton(h, IDC_TASK_CANCEL, Tr("main.cancel"), false);
      RECT rc{};
      GetClientRect(h, &rc);
      layoutAddTask(h, rc.right, rc.bottom);
      probeUpdateStatus();
      return 0;
    }
    case WM_SIZE:
      layoutAddTask(h, LOWORD(lp), HIWORD(lp));
      return 0;
    case WM_NOTIFY: {
      NMHDR* nm = (NMHDR*)lp;
      if (nm && nm->idFrom == IDC_TASK_LIST && nm->code == LVN_ITEMCHANGED) probeUpdateStatus();
      return 0;
    }
    case WM_COMMAND: {
      int id = LOWORD(wp);
      UINT code = HIWORD(wp);
      if (code == BN_CLICKED) {
        if (id == IDC_TASK_OK) { closeAddTask(true); return 0; }
        if (id == IDC_TASK_CANCEL) { closeAddTask(false); return 0; }
        if (id == IDC_TASK_PROBE) { startProbe(); return 0; }
        if (id == IDC_TASK_ALL || id == IDC_TASK_NONE) {
          int n = g.hTaskList ? ListView_GetItemCount(g.hTaskList) : 0;
          for (int i = 0; i < n; ++i) ListView_SetCheckState(g.hTaskList, i, id == IDC_TASK_ALL);
          probeUpdateStatus();
          return 0;
        }
      }
      // 写法改过：之前检测出来的清单就不作数了（否则勾选的和写法的对不上）
      if (id == IDC_TASK_SPECS && code == EN_CHANGE && g_probe) {
        if (windowText(g.hTaskSpecs) != g_probeSpecs) probeDrop();
        return 0;
      }
      if (id == IDOK) {  // Enter：IsDialogMessage 会发 IDOK
        closeAddTask(true);
        return 0;
      }
      if (id == IDCANCEL) {  // Esc（IsDialogMessage 会发 IDCANCEL）
        closeAddTask(false);
        return 0;
      }
      return 0;
    }
    case WM_CLOSE:
      closeAddTask(false);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

static LRESULT CALLBACK SettingsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
      mkStatic(h, &g.hLblThreads, IDC_LBL_THREADS, Tr("set.threads"));
      g.hThreads = mkEdit(h, IDC_THREADS, 0);
      mkStatic(h, &g.hLblChunk, IDC_LBL_CHUNK, Tr("set.chunk"));
      g.hChunk = mkEdit(h, IDC_CHUNK, 0);
      mkStatic(h, &g.hLblMaxTime, IDC_LBL_MAXTIME, Tr("set.maxtime"));
      g.hMaxTime = mkEdit(h, IDC_MAXTIME, 0);
      mkStatic(h, &g.hLblFilter, IDC_LBL_FILTER, Tr("set.filter"));
      g.hFilter = mkEdit(h, IDC_FILTER, 0);
      mkStatic(h, &g.hLblToken, IDC_LBL_TOKEN, Tr("set.token"));
      g.hToken = mkEdit(h, IDC_TOKEN, ES_PASSWORD);
      mkStatic(h, &g.hLblLang, IDC_LBL_LANG, Tr("set.lang"));
      // 语言下拉框（1503）：条目在 fillLangCombo() 里按可用语言填
      g.hLang = CreateWindowExW(0, WC_COMBOBOXW, L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0, 10, 10,
                                h, (HMENU)(INT_PTR)IDC_LANG, GetModuleHandleW(nullptr), nullptr);
      SendMessageW(g.hLang, WM_SETFONT, (WPARAM)g.font, TRUE);
      mkStatic(h, &g.hLblSite, IDC_LBL_SITE, Tr("set.sites"));
      g.hOpt[0] = mkCheck(h, IDC_OPT_RESUME, Tr("set.resume"));
      g.hOpt[1] = mkCheck(h, IDC_OPT_VERIFY, Tr("set.verify"));
      g.hOpt[2] = mkCheck(h, IDC_OPT_TREE, Tr("set.tree"));
      g.hOpt[3] = mkCheck(h, IDC_OPT_FORCE, Tr("set.force"));
      g.hOpt[4] = mkCheck(h, IDC_OPT_HASHSKIP, Tr("set.hashskip"));
      g.hSave = mkButton(h, IDC_SAVE, Tr("set.save"), false);
      g.hLoad = mkButton(h, IDC_LOAD, Tr("set.load"), false);
      mkButton(h, IDC_SETTINGS_OK, Tr("set.ok"), true);
      mkButton(h, IDC_SETTINGS_CANCEL, Tr("main.cancel"), false);
      RECT rc{};
      GetClientRect(h, &rc);
      layoutSettings(h, rc.right, rc.bottom);
      return 0;
    }
    case WM_SIZE:
      layoutSettings(h, LOWORD(lp), HIWORD(lp));
      return 0;
    case WM_COMMAND: {
      int id = LOWORD(wp);
      UINT code = HIWORD(wp);
      if (code == EN_CHANGE && id == IDC_TOKEN) g.tokenDirty = true;
      if (code == BN_CLICKED) {
        if (id == IDC_SAVE) {
          saveConfig();
          return 0;
        }
        if (id == IDC_LOAD) {
          loadConfig(g.configPath.empty() ? Config::defaultPath() : g.configPath);
          g.settingsBackup = g.st;
          return 0;
        }
        if (id == IDC_SETTINGS_OK) {
          closeSettings(true);
          return 0;
        }
        if (id == IDC_SETTINGS_CANCEL) {
          closeSettings(false);
          return 0;
        }
      }
      return 0;
    }
    case WM_CLOSE:
      closeSettings(false);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(h, msg, wp, lp);
}


static void updateDpiScale() {
  float s = 1.0f;
  HMODULE user = GetModuleHandleW(L"user32.dll");
  if (FARPROC f = GetProcAddress(user, "GetDpiForWindow")) {
    typedef UINT WINAPI GetDpiForWindowFn(HWND);
    UINT dpi = ((GetDpiForWindowFn*)f)(g.hMain);
    if (dpi > 0) s = (float)dpi / 96.0f;
  }
  g.scale = s;
}

// ---------------------------------------------------------------- 布局

static void layout(HWND h, int cw, int ch) {
  (void)h;
  int x = Sc(10), m = Sc(8);
  int labelH = Sc(16), rowH = Sc(24), editH = Sc(21), btnH = Sc(24);
  int bwBrowse = Sc(72), bwOpen = Sc(88), bwRecent = Sc(64);

  int y = m;
  // 下载目录：主界面保留这一行，其余选项移到设置窗口
  MoveWindow(g.hLblOut, x, y + Sc(3), Sc(60), labelH, TRUE);
  int outX = x + Sc(64);
  int outW = cw - outX - x - bwBrowse - bwOpen - bwRecent - 3 * m;
  if (outW < Sc(120)) outW = Sc(120);
  MoveWindow(g.hOut, outX, y, outW, editH, TRUE);
  MoveWindow(g.hRecent, cw - x - bwRecent - bwBrowse - bwOpen - 2 * m, y, bwRecent, btnH, TRUE);
  MoveWindow(g.hBrowse, cw - x - bwBrowse - bwOpen - m, y, bwBrowse, btnH, TRUE);
  MoveWindow(g.hOpenOut, cw - x - bwOpen, y, bwOpen, btnH, TRUE);
  y += rowH + m;

  // 添加下载任务（唯一入口，点开对话框输入模型名，确定后立即开始下载）
  // 续传不再单独放按钮：文件列表标题行那个“停止”按钮会按选中行变成“继续”
  MoveWindow(g.hAddTask, x, y, Sc(148), btnH, TRUE);
  y += btnH + m;

  // 下半区：左文件列表 / 右文件详情 Tab + 底部日志
  int gap = Sc(6), lblH = Sc(17), fileRowH = btnH;
  int rem = ch - y - Sc(8);
  int splitH = (int)((rem - lblH - 2 * gap) * 0.62f);
  if (splitH < Sc(160)) splitH = Sc(160);
  int listH = splitH - fileRowH - gap;
  if (listH < Sc(60)) {
    listH = Sc(60);
    splitH = fileRowH + gap + listH;
  }
  int logH = rem - splitH - 2 * gap - lblH;
  if (logH < Sc(50)) logH = Sc(50);

  int availW = cw - 2 * x - m;
  // 左侧要显示 文件/状态/进度/速度/剩余/分块 六列，分多一点宽度
  int leftW = (int)(availW * 0.50f);
  if (leftW < Sc(480)) leftW = Sc(480);
  if (leftW > availW - Sc(300)) leftW = availW - Sc(300);
  if (leftW < Sc(220)) leftW = Sc(220);
  int rx = x + leftW + m;
  int rightW = cw - x - rx;

  int fileBtnW = Sc(64);  // 只有“停止”“取消”两个字，按钮不用太宽
  int fx = x + leftW - fileBtnW * 2 - m;
  // “文件”列吸收左栏多余宽度（其余列固定），窗口加宽时文件名不用被截断
  int nameW = leftW - Sc(78 + 64 + 84 + 56 + 56) - Sc(20);  // 20 留给竖直滚动条
  if (nameW < Sc(100)) nameW = Sc(100);
  SendMessageW(g.hFiles, LVM_SETCOLUMNWIDTH, (WPARAM)kColName, (LPARAM)nameW);
  MoveWindow(g.hLblFiles, x, y, fx - x - m, fileRowH, TRUE);
  MoveWindow(g.hStopFile, fx, y, fileBtnW, fileRowH, TRUE);
  MoveWindow(g.hCancelFile, fx + fileBtnW + m, y, fileBtnW, fileRowH, TRUE);
  MoveWindow(g.hFiles, x, y + fileRowH + gap, leftW, listH, TRUE);

  // 右侧 Tab 从标题行顶部开始（这一行已不再单独放提示文字）
  MoveWindow(g.hTabs, rx, y, rightW, listH + fileRowH + gap, TRUE);
  layoutChunkPanes();

  int logY = y + splitH + gap;
  MoveWindow(g.hLblLog, x, logY, Sc(300), lblH, TRUE);
  MoveWindow(g.hLog, x, logY + lblH + gap, cw - 2 * x, logH, TRUE);
}

static void layoutSettings(HWND h, int cw, int ch) {
  (void)h;
  int x = Sc(12), m = Sc(8);
  int labelH = Sc(16), rowH = Sc(24), editH = Sc(21), btnH = Sc(24), chkH = Sc(20);
  int colW = (cw - 2 * x - m) / 2;
  int y = m;

  HWND lbls[] = {g.hLblThreads, g.hLblChunk, g.hLblMaxTime, g.hLblFilter, g.hLblToken, g.hLblLang};
  HWND edits[] = {g.hThreads, g.hChunk, g.hMaxTime, g.hFilter, g.hToken, g.hLang};
  int ews[] = {Sc(60), Sc(60), Sc(60), Sc(150), Sc(200), Sc(130)};
  // 标签宽度按文字量算（英文比中文长），整列统一对齐，不然换语言就会把标签截掉
  int labW = Sc(44);
  for (HWND l : lbls) {
    if (!l) continue;
    int t = textWidth(l, windowText(l)) + Sc(8);
    if (t > labW) labW = t;
  }
  if (labW > Sc(110)) labW = Sc(110);
  for (int i = 0; i < 6; ++i) {
    int cx = x + (i % 2) * (colW + m);
    int cy = y + (i / 2) * (rowH + m);
    MoveWindow(lbls[i], cx, cy + Sc(3), labW, labelH, TRUE);
    int w = ews[i];
    if (cx + labW + Sc(4) + w > cw - x) w = cw - x - cx - labW - Sc(4);
    if (w < Sc(40)) w = Sc(40);
    // 最后一个是下拉框：高度给足才放得下展开的列表（折叠时只占 editH）
    MoveWindow(edits[i], cx + labW + Sc(4), cy, w, i == 5 ? Sc(180) : editH, TRUE);
  }
  y += 3 * (rowH + m);

  MoveWindow(g.hLblSite, x, y + Sc(2), Sc(40), labelH, TRUE);
  int sx = x + Sc(46), sy = y;
  for (HWND c : g.siteChk) {
    int w = textWidth(c, windowText(c)) + Sc(24);
    if (sx + w > cw - x && sx > x + Sc(46)) {
      sx = x + Sc(46);
      sy += chkH + Sc(2);
    }
    MoveWindow(c, sx, sy, w, chkH, TRUE);
    sx += w + Sc(8);
  }
  y = sy + chkH + m;

  int ox = x;
  for (HWND c : g.hOpt) {
    if (!c) continue;
    int w = textWidth(c, windowText(c)) + Sc(24);
    if (ox + w > cw - x) {
      ox = x;
      y += chkH + Sc(2);
    }
    MoveWindow(c, ox, y, w, chkH, TRUE);
    ox += w + Sc(10);
  }

  int by = ch - btnH - m;
  MoveWindow(g.hSave, x, by, Sc(90), btnH, TRUE);
  MoveWindow(g.hLoad, x + Sc(90) + m, by, Sc(90), btnH, TRUE);
  MoveWindow(GetDlgItem(h, IDC_SETTINGS_OK), cw - x - Sc(148), by, Sc(70), btnH, TRUE);
  MoveWindow(GetDlgItem(h, IDC_SETTINGS_CANCEL), cw - x - Sc(70), by, Sc(70), btnH, TRUE);
}

// ---------------------------------------------------------------- 窗口过程

// 菜单栏：建一次，切换语言时整条重建（命令号不变，WM_COMMAND 不用改）
static void buildMainMenu(HWND h) {
  HMENU bar = CreateMenu();
  HMENU m1 = CreatePopupMenu();
  AppendMenuW(m1, MF_STRING, IDM_OPEN_DIR, Tr("menu.openDir"));
  AppendMenuW(m1, MF_STRING, (UINT_PTR)IDC_RECENT, Tr("menu.recent"));
  AppendMenuW(m1, MF_STRING, IDM_OPEN_OUT, Tr("menu.openOut"));
  AppendMenuW(m1, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m1, MF_STRING, IDM_SETTINGS, Tr("menu.settings"));
  AppendMenuW(m1, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m1, MF_STRING, IDM_EXIT, Tr("menu.exit"));
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)m1, Tr("menu.file"));
  HMENU m2 = CreatePopupMenu();
  AppendMenuW(m2, MF_STRING, IDM_ADD_TASK, Tr("menu.addTask"));
  AppendMenuW(m2, MF_STRING, IDM_RESUME, Tr("menu.resume"));
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)m2, Tr("menu.download"));
  HMENU m3 = CreatePopupMenu();
  AppendMenuW(m3, MF_STRING, IDM_CLEARLOG, Tr("menu.clearLog"));
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)m3, Tr("menu.view"));
  HMENU m4 = CreatePopupMenu();
  AppendMenuW(m4, MF_STRING, IDM_ABOUT, Tr("menu.about"));
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)m4, Tr("menu.help"));
  HMENU old = GetMenu(h);
  SetMenu(h, bar);
  DrawMenuBar(h);
  if (old) DestroyMenu(old);  // 先挂新的再删旧的：窗口不会短暂没有菜单
}

// 切换语言：把已经建出来的控件、列名、菜单、标题全部按当前语言重写一遍。
// 不碰输入框内容（下载目录/线程数那些是用户填的），也不重建窗口，所以选中行/滚动位置都还在。
static void retranslate() {
  i18n::setLanguage(i18n::normalize(g.st.language));
  if (g.hMain) {
    SetWindowTextW(g.hMain, Tr("app.title"));
    buildMainMenu(g.hMain);
    SetWindowTextW(g.hLblOut, Tr("main.outdir"));
    SetWindowTextW(g.hBrowse, Tr("main.browse"));
    SetWindowTextW(g.hOpenOut, Tr("main.openout"));
    SetWindowTextW(g.hRecent, Tr("main.recent"));
    SetWindowTextW(g.hAddTask, Tr("main.addtask"));
    SetWindowTextW(g.hCancelFile, Tr("main.cancel"));
    SetWindowTextW(g.hLblLog, Tr("main.log"));
    fileCols(g.hFiles, false);
    for (HWND lv : g.chunkLists) chunkCols(lv, false);
    // 下面这些是按语言算出来的文本，清掉缓存让它们下一拍重写
    g.stopBtnText.clear();
    g.summaryText.clear();
    g.fileCache.clear();
    g.rowsPrev.clear();                    // 行结构“变了”：强制重建左侧列表（顺便把 selFile 选中恢复）
    g.fileFrac.assign(g.fileFrac.size(), -1.0f);
    g.fileKind.assign(g.fileKind.size(), -1);
  }
  if (g.hSettings) {
    SetWindowTextW(g.hSettings, Tr("win.settings"));
    SetWindowTextW(g.hLblThreads, Tr("set.threads"));
    SetWindowTextW(g.hLblChunk, Tr("set.chunk"));
    SetWindowTextW(g.hLblMaxTime, Tr("set.maxtime"));
    SetWindowTextW(g.hLblFilter, Tr("set.filter"));
    SetWindowTextW(g.hLblToken, Tr("set.token"));
    SetWindowTextW(g.hLblLang, Tr("set.lang"));
    SetWindowTextW(g.hLblSite, Tr("set.sites"));
    const char* optKeys[] = {"set.resume", "set.verify", "set.tree", "set.force", "set.hashskip"};
    for (int i = 0; i < 5; ++i)
      if (g.hOpt[i]) SetWindowTextW(g.hOpt[i], Tr(optKeys[i]));
    SetWindowTextW(g.hSave, Tr("set.save"));
    SetWindowTextW(g.hLoad, Tr("set.load"));
    SetWindowTextW(GetDlgItem(g.hSettings, IDC_SETTINGS_OK), Tr("set.ok"));
    SetWindowTextW(GetDlgItem(g.hSettings, IDC_SETTINGS_CANCEL), Tr("main.cancel"));
    fillLangCombo();  // 下拉框里“自动（跟随系统）/中文/English”这些条目也要跟着换
    buildSiteChecks();  // 站点勾选框的显示名（内置站点在词条表里有翻译）
    RECT rc{};
    GetClientRect(g.hSettings, &rc);
    layoutSettings(g.hSettings, rc.right, rc.bottom);
  }
  if (g.hTaskDlg) {
    SetWindowTextW(g.hTaskDlg, Tr("win.task"));
    SetWindowTextW(g.hTaskLabel, Tr("task.label"));
    SetWindowTextW(g.hTaskProbe, Tr("probe.button"));
    SetWindowTextW(g.hTaskAll, Tr("probe.all"));
    SetWindowTextW(g.hTaskNone, Tr("probe.none"));
    SetWindowTextW(GetDlgItem(g.hTaskDlg, IDC_TASK_OK), Tr("probe.ok"));
    SetWindowTextW(GetDlgItem(g.hTaskDlg, IDC_TASK_CANCEL), Tr("main.cancel"));
    setColText(g.hTaskList, 0, Tr("col.file"));
    setColText(g.hTaskList, 1, Tr("ccol.size"));
    probeUpdateStatus();
  }
  if (g.hMain) {
    updateFileButtons();
    refreshProgress();
    InvalidateRect(g.hMain, nullptr, TRUE);
  }
}

static void onCreate(HWND h) {
  g.hMain = h;
  g.font = guiFont();
  g.mono = monoFont();
  updateDpiScale();

  // 独立设置窗口：拥有者为主窗口，平时隐藏，由“文件 → 设置…”打开
  g.hSettings = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, L"AmdlSettingsWindowClass",
                                Tr("win.settings"), WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, Sc(620), Sc(290), h, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
  // 添加下载任务对话框：拥有者为主窗口，平时隐藏，点按钮弹出
  g.hTaskDlg = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, L"AmdlAddTaskWindowClass",
                               Tr("win.task"), WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
                               CW_USEDEFAULT, CW_USEDEFAULT, Sc(520), Sc(300), h, nullptr,
                               GetModuleHandleW(nullptr), nullptr);

  mkStatic(h, &g.hLblOut, IDC_LBL_OUT, Tr("main.outdir"));
  g.hOut = mkEdit(h, IDC_OUT, 0);
  g.hBrowse = mkButton(h, IDC_BROWSE, Tr("main.browse"), false);
  g.hOpenOut = mkButton(h, IDC_OPENOUT, Tr("main.openout"), false);
  g.hRecent = mkButton(h, IDC_RECENT, Tr("main.recent"), false);

  g.hAddTask = mkButton(h, IDC_ADD_TASK, Tr("main.addtask"), true);

  mkStatic(h, &g.hLblFiles, IDC_LBL_FILES, Tr("main.idle"));
  // 1400 会随选中行切换文字：正在下的显示“停止”，已停止/失败的显示“继续”
  g.hStopFile = mkButton(h, IDC_STOP_FILE, Tr("main.stop"), false);
  g.hCancelFile = mkButton(h, IDC_CANCEL_FILE, Tr("main.cancel"), false);
  EnableWindow(g.hStopFile, FALSE);
  EnableWindow(g.hCancelFile, FALSE);
  g.hFiles = mkList(h, IDC_FILES, g.mono);
  fileCols(g.hFiles, true);

  g.hTabs = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_TABSTOP, 0, 0,
                            10, 10, h, (HMENU)(INT_PTR)IDC_TABS, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(g.hTabs, WM_SETFONT, (WPARAM)g.font, TRUE);

  mkStatic(h, &g.hLblLog, IDC_LBL_LOG, Tr("main.log"));
  g.hLog = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                           WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL, 0,
                           0, 10, 10, h, (HMENU)(INT_PTR)IDC_LOG, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(g.hLog, WM_SETFONT, (WPARAM)g.mono, TRUE);
  // 普通多行 EDIT 有 64KB 上限，这里取 3 万字并在超长时裁剪开头
  SendMessageW(g.hLog, EM_SETLIMITTEXT, (WPARAM)32000, 0);

  buildMainMenu(h);

  if (!g.configPath.empty()) {
    loadConfig(g.configPath);
  } else {
    std::string d = Config::defaultPath();
    if (u::fileExists(d))
      loadConfig(d);
    else if (u::fileExists("settings.ini"))
      loadConfig("settings.ini");
    else
      applySettingsToControls();
  }
  applyCliOverrides();
  applySettingsToControls();
  retranslate();  // 语言可能来自 settings.ini / --lang：把刚建好的控件按它重写一遍
  if (!g.specs.empty()) {
    // 命令行给了模型：预填到“添加下载任务”对话框，点确定即开始（--autostart 则启动后直接开始）
    setEdit(g.hTaskSpecs, u::join(g.specs, "\r\n"));
    lg::info("命令行预填模型 " + std::to_string(g.specs.size()) + " 个");
  } else {
    // 没有命令行任务时，把上次的模型填进“添加下载任务”对话框，点按钮即可复用
    std::vector<std::string> last = lastModelsFromSettings();
    if (!last.empty()) {
      setEdit(g.hTaskSpecs, u::join(last, "\r\n"));
      lg::info("已载入上次的模型列表（" + std::to_string(last.size()) + " 个，点“添加下载任务”可复用）");
    }
  }
  g.fileToken = g.st.token;
  g.savedOutDir = u::trim(editText(g.hOut));
  g.logSeq = lg::seqNow();
  setRunningUi(false);  // “停止/取消”默认灰显，选中可操作的文件行才变亮
  refreshProgress();    // 初始状态显示“尚未添加模型”
  lg::info("图形界面已启动");
  SetTimer(h, kTimerRefresh, 250, nullptr);
}

static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE:
      onCreate(h);
      return 0;
    case WM_SIZE:
      layout(h, LOWORD(lp), HIWORD(lp));
      return 0;
    case WM_GETMINMAXINFO: {
      MINMAXINFO* mmi = (MINMAXINFO*)lp;
      mmi->ptMinTrackSize.x = Sc(720);
      mmi->ptMinTrackSize.y = Sc(520);
      return 0;
    }
    case WM_DPICHANGED: {
      RECT* r = (RECT*)lp;
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      updateDpiScale();
      layout(h, r->right - r->left, r->bottom - r->top);
      if (IsWindow(g.hSettings)) {
        RECT sr{};
        GetClientRect(g.hSettings, &sr);
        layoutSettings(g.hSettings, sr.right, sr.bottom);
      }
      return 0;
    }
    case WM_TIMER:
      if (wp == kTimerResumeRetry) {
        // 之前那次“继续”点早了：现在再试一次（用户换了选中行就不管了）
        KillTimer(h, kTimerResumeRetry);
        if (g.resumeRetrySel >= 0 && g.selFile == g.resumeRetrySel) resumeSelectedFile();
        else {
          g.resumeRetrySel = -1;
          g.resumeRetryUsed = 0;
        }
        return 0;
      }
      if (wp == kTimerRefresh) {
        pumpLog();
        // 还在解析（只有占位行）时也要刷界面；没在下载时也要跟上按钮文字/灰显，
        // 并且“已停止 N”或有文件的断点刚被删掉时，重写整体信息那一行 + 刷列表（状态列要变“已取消”）
        if (anyRunning() || pendingSessionCount() > 0) refreshProgress();
        else if (stoppedFileCount() != g.summaryStopped || discardedFileCount() != g.summaryDiscarded)
          refreshProgress();
        else
          updateFileButtons();
      }
      return 0;
    case WM_APP_FILES:
      // 引擎解析出新文件：列表和整体信息那一行必须在同一拍更新，
      // 否则会出现“下面那行已经在下载（1400 都亮了）、上面还写着状态见下方列表”
      syncFiles();
      updateSummaryLine();
      return 0;
    case WM_APP_PROBE_DONE:
      // “检测资源”的后台解析跑完了（结果还属于当前这一轮才用）
      probeApply((ProbeState*)wp);
      return 0;
    case WM_APP_DONE:
      onDone((uint64_t)wp, (int)lp);
      return 0;
    case WM_COMMAND: {
      int id = LOWORD(wp);
      UINT code = HIWORD(wp);
      // 主界面只自动记住下载目录；其它参数在设置窗口里确认
      bool paramEdit = code == EN_KILLFOCUS && id == IDC_OUT;
      if (paramEdit) {
        autoSaveUi();
        return 0;
      }
      switch (id) {
        case IDC_ADD_TASK:
        case IDM_ADD_TASK:
          openAddTask();
          break;
        case IDM_RESUME:  // 菜单：把各会话里“已停止/失败”的文件一次性重新排队
          resumeStoppedSessions();
          break;
        case IDC_STOP_FILE:  // 同一个按钮：正在下的停止，已停止/失败的接着传
          if (selectedFileStalled())
            resumeSelectedFile();
          else
            stopSelectedFile(false);
          break;
        case IDC_CANCEL_FILE:
          stopSelectedFile(true);
          break;
        // 右键菜单里的两项：也走 WM_COMMAND，脚本/键盘触发才能生效
        case IDC_RESTART_FILE:
          restartSelectedFile();
          break;
        case IDC_CLEAR_FILE:
          clearSelectedFile();
          break;
        case IDC_BROWSE:
        case IDM_OPEN_DIR:
          browseFolder();
          break;
        case IDC_OPENOUT:
        case IDM_OPEN_OUT:
          openOutDir("");
          break;
        case IDC_RECENT:
          showRecentMenu();
          break;
        case IDM_SETTINGS:
          openSettings();
          break;
        case IDM_CLEARLOG:
          SetWindowTextW(g.hLog, L"");
          break;
        case IDM_EXIT:
          PostMessageW(h, WM_CLOSE, 0, 0);
          break;
        case IDM_ABOUT: {
          std::wstring about = Trf("about.text", {std::wstring(APP_VERSION)});
          MessageBoxW(h, about.c_str(), Tr("menu.about"), MB_ICONINFORMATION);
          break;
        }
      }
      return 0;
    }
    case WM_NOTIFY: {
      NMHDR* nm = (NMHDR*)lp;
      if (nm->hwndFrom == g.hTabs && nm->idFrom == IDC_TABS && nm->code == TCN_SELCHANGE) {
        int tab = TabCtrl_GetCurSel(g.hTabs);
        if (tab >= 0 && tab < (int)g.tabFiles.size()) selectFile(g.tabFiles[(size_t)tab], false);
      } else if (nm->idFrom == IDC_FILES && nm->hwndFrom == g.hFiles) {
        if (nm->code == NM_CUSTOMDRAW) {
          return onFileListDraw((NMLVCUSTOMDRAW*)lp);
        } else if (nm->code == LVN_ITEMCHANGED) {
          NMLISTVIEW* lv = (NMLISTVIEW*)lp;
          if ((lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED)) {
            selectFile((int)lv->lParam, true);
          } else if (!(lv->uNewState & LVIS_SELECTED) && (lv->uOldState & LVIS_SELECTED) &&
                     ListView_GetSelectedCount(g.hFiles) == 0) {
            selectFile(-1, true);  // 没有选中行了：按钮回到灰显
          }
        } else if (nm->code == NM_DBLCLK) {
          NMLISTVIEW* lv = (NMLISTVIEW*)lp;
          if (lv->lParam >= 0 && (size_t)lv->lParam < totalFileCount()) {
            SnapFile sf = snapAt((size_t)lv->lParam, 0);
            openOutDir(sf.outPath);
          }
        } else if (nm->code == NM_RCLICK) {
          NMLISTVIEW* lv = (NMLISTVIEW*)lp;
          if (lv->iItem >= 0) showFileMenu(lv->iItem);
        }
      }
      return 0;
    }
    case WM_CLOSE: {
      if (IsWindow(g.hTaskDlg) && IsWindowVisible(g.hTaskDlg)) closeAddTask(false);
      if (IsWindow(g.hSettings) && IsWindowVisible(g.hSettings)) closeSettings(false);  // 丢弃未确认的设置
      autoSaveUi();  // 退出前把当前目录/模型写回 settings.ini
      // 先通知所有会话停止，再统一 join；HTTP 请求会因 cancel 标志尽快返回
      for (auto& sp : g.sessions) {
        if (!sp->running) continue;
        sp->cancel.store(true);
        if (sp->engine) sp->engine->requestCancel();
      }
      for (auto& sp : g.sessions)
        if (sp->worker.joinable()) sp->worker.join();
      KillTimer(h, kTimerRefresh);
      KillTimer(h, kTimerResumeRetry);
      DestroyWindow(h);
      return 0;
    }
    case WM_DESTROY:
      for (auto& sp : g.sessions)
        if (sp->worker.joinable()) sp->worker.join();
      g.sessions.clear();
      http::shutdown();
      if (g.font) DeleteObject(g.font);
      if (g.mono) DeleteObject(g.mono);
      PostQuitMessage(g.lastRc);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

// ---------------------------------------------------------------- 命令行 / 无窗口模式

// 命令行参数优先于 settings.ini
static void applyCliOverrides() {
  if (!g_cli.outDir.empty()) g.st.outDir = g_cli.outDir;
  if (!g_cli.sitesCsv.empty()) g.st.sitesCsv = g_cli.sitesCsv;
  if (!g_cli.includeGlob.empty()) g.st.includeGlob = g_cli.includeGlob;
  if (!g_cli.token.empty()) g.st.token = g_cli.token;
  if (g_cli.threads > 0) g.st.threads = g_cli.threads;
  if (g_cli.chunkMB > 0) g.st.chunkMB = g_cli.chunkMB;
  if (g_cli.maxTimeSec > 0) g.st.maxTimeSec = g_cli.maxTimeSec;
  if (g_cli.tree) g.st.treeLayout = true;
  if (g_cli.force) g.st.force = true;
  if (g_cli.noResume) g.st.resume = false;
  if (g_cli.noVerify) g.st.verifySha256 = false;
  if (g_cli.noHashSkip) g.st.hashSkip = false;
  if (!g_cli.lang.empty()) g.st.language = g_cli.lang;
}

// amdlg.exe 是 /SUBSYSTEM:WINDOWS：从 cmd 启动时本来没有控制台，
// --help / --init / --list / --info 要打印就先挂到父进程的控制台上（双击启动时挂不上，静默）。
// 已经被重定向（> file）时标准句柄是有效的，这时不要 freopen("CONOUT$")，否则会把重定向顶掉。
static void ensureConsole() {
  if (g_consoleAttached) return;
  if (GetConsoleCP() == 0) AttachConsole(ATTACH_PARENT_PROCESS);
  FILE* f = nullptr;
  HANDLE ho = GetStdHandle(STD_OUTPUT_HANDLE);
  if (!ho || ho == INVALID_HANDLE_VALUE) {
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONOUT$", "w", stderr);
  }
  HANDLE hi = GetStdHandle(STD_INPUT_HANDLE);
  if (!hi || hi == INVALID_HANDLE_VALUE) freopen_s(&f, "CONIN$", "r", stdin);
  u::enableUtf8Console();
  g_consoleAttached = true;
}

static void usage() {
  printf(
      "AI 模型多站点分块下载器（图形界面版 amdlg.exe）\n"
      "用法: amdlg.exe [选项] [模型文件...]\n\n"
      "不带 --init/--list/--info 时打开图形界面；给了模型就预填到“添加下载任务”对话框。\n\n"
      "模型文件写法:\n"
      "  org/仓库/路径/文件.ext         例: Qwen/Qwen2.5-0.5B-Instruct/model.safetensors\n"
      "  org/仓库                       下载整个仓库的模型文件(可用 --include 过滤)\n"
      "  org/仓库/*.safetensors         通配符\n"
      "  https://...                    任意直接 URL\n"
      "  文件名.ext                     按文件名搜索（含常见重打包仓库规则）\n"
      "  仓库名@修订版/文件             例: org/repo@main/config.json\n"
      "  任意写法#sha256                例: org/repo/model.gguf#c038...（64 位十六进制）\n\n"
      "选项:\n"
      "  -o, --out DIR        下载目录 (默认 <exe 所在目录>\\downloads 或 settings.ini 的 out_dir)\n"
      "  -t, --threads N      并发线程数 (默认 8)\n"
      "  -c, --chunk-mb N     分块大小 MB (默认 512；小文件会自动按线程数细分)\n"
      "  -s, --sites A,B      站点列表 (默认 hf,hf-mirror,modelscope)\n"
      "  -i, --include GLOBS  目录/通配符下载时的文件过滤，逗号分隔\n"
      "  -r, --repo REPO      指定仓库 (配合 --file)\n"
      "  -f, --file PATH      指定仓库内文件路径\n"
      "      --rev REV        指定修订版 (main/master/commit)\n"
      "      --token T        HF token，或环境变量 HF_TOKEN\n"
      "      --tree           按 仓库/路径 建立子目录\n"
      "      --force          覆盖已存在文件\n"
      "      --no-resume      不使用断点续传\n"
      "      --no-verify      不校验站点提供的 sha256\n"
      "      --sha256 H       指定要比对/校验的 sha256(64 位十六进制)，本地已有同样内容就不再下载\n"
      "                       （只对只解析出一个文件的写法有效；多文件请写成 写法#sha256）\n"
      "      --no-hash-skip   关掉本地 sha256 台账比对（默认开启；--force 会强制重下）\n"
      "      --max-time N     N 秒后自动停止(分块进度保存，可续传)\n"
      "      --log PATH       日志文件 (默认 <下载目录>\\download.log)\n"
      "      --autostart      启动后直接开始下载命令行给的模型\n"
      "      --exit-done      下载结束后自动退出（配合 --autostart，自动化用）\n"
      "      --list           只列出仓库文件，不下载（不开窗口）\n"
      "      --info           只探测文件与各站点情况（不开窗口）\n"
      "      --init           写出 settings.ini（当前设置，可被命令行选项覆盖）\n"
      "      --config PATH    使用指定配置文件\n"
      "      --lang CODE      界面语言 auto/zh-CN/en-US（默认 auto = 跟随系统）\n"
      "      --dump-lang DIR  把界面词条导出成 DIR\\zh-CN.ini、DIR\\en-US.ini（翻译用）\n"
      "  -h, --help           显示帮助\n\n"
      "示例:\n"
      "  amdlg.exe Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json -o E:\\models -t 12 -c 8\n"
      "  amdlg.exe --list Qwen/Qwen2.5-0.5B-Instruct\n"
      "  amdlg.exe --init -o E:\\models -t 12\n");
}

static std::string repoFromSpec(const std::string& spec) {
  std::string s = u::trim(spec);
  while (!s.empty() && (s.front() == '/' || s.back() == '/')) {
    if (s.front() == '/') s.erase(s.begin());
    if (!s.empty() && s.back() == '/') s.pop_back();
  }
  auto seg = u::split(s, '/', true);
  if (seg.size() < 2) return s;
  return seg[0] + "/" + seg[1];
}

// --init / --list / --info：不开窗口，写完/打印完就退出
static int runHeadless() {
  // --dump-lang DIR：把内置词条表导出成 ini（安装包/翻译用），不读配置、不联网
  if (g_cli.dumpLangSet) {
    std::string dir = g_cli.dumpLang.empty() ? u::pathJoin(Config::exeDir(), "lang") : g_cli.dumpLang;
    if (!u::makeDirs(dir)) {
      printf("无法创建目录: %s\n", dir.c_str());
      return 1;
    }
    for (const char* code : {"zh-CN", "en-US"}) {
      std::string p = u::pathJoin(dir, std::string(code) + ".ini");
      if (!u::writeFileAtomic(p, i18n::dump(code))) {
        printf("写出词条失败: %s\n", p.c_str());
        return 1;
      }
      printf("已写出词条: %s\n", p.c_str());
    }
    return 0;
  }

  std::string path = g.configPath;
  if (path.empty()) {
    std::string d = Config::defaultPath();
    if (u::fileExists(d))
      path = d;
    else if (u::fileExists("settings.ini"))
      path = "settings.ini";
  }
  Config cfg;
  cfg.s = g.st;
  if (!path.empty()) {
    if (cfg.load(path)) {
      g.st = cfg.s;
      g.configPath = path;
      for (auto& e : cfg.errors) printf("配置提示: %s\n", e.c_str());
    } else if (!g_cli.initCfg) {
      printf("未能读取配置文件: %s\n", path.c_str());
    }
  }
  if (g.st.token.empty()) {
    wchar_t buf[4096];
    DWORD n = GetEnvironmentVariableW(L"HF_TOKEN", buf, (DWORD)(sizeof(buf) / sizeof(wchar_t)));
    if (n > 0 && n < (DWORD)(sizeof(buf) / sizeof(wchar_t))) g.st.token = A(std::wstring(buf, n));
  }
  applyCliOverrides();
  if (g.st.outDir.empty()) g.st.outDir = defaultDownloadDir();
  if (!u::pathIsAbsolute(g.st.outDir)) g.st.outDir = u::makeAbsolute(g.st.outDir);
  if (g.st.threads < 1) g.st.threads = 1;
  if (g.st.threads > 64) g.st.threads = 64;
  if (g.st.chunkMB < 1) g.st.chunkMB = 1;
  if (g.st.maxTimeSec < 0) g.st.maxTimeSec = 0;

  if (g_cli.initCfg) {
    std::string p = g.configPath.empty() ? "settings.ini" : g.configPath;
    cfg.s = g.st;
    cfg.path = p;
    if (cfg.saveTo(p))
      printf("已写出配置文件: %s\n", p.c_str());
    else
      printf("写出配置失败: %s\n", p.c_str());
    return 0;
  }

  // --list / --info 要联网
  if (!http::init(makeHttp(g.st))) {
    printf("初始化 HTTP 失败 (WinHTTP)\n");
    return 1;
  }
  SiteRegistry reg;
  reg.configure(g.st);
  Resolver rs(reg, g.st);
  rs.revOverride = g.revOverride;
  printf("站点:");
  for (auto* s : reg.active()) printf(" %s", s->label.c_str());
  printf("\n");

  int failures = 0;
  for (auto& specRaw : g.specs) {
    std::string userSha, spec = Engine::stripHashSpec(specRaw, &userSha);
    if (g_cli.listOnly) {
      std::string repo = repoFromSpec(spec);
      printf("\n仓库 %s 的文件:\n", repo.c_str());
      bool any = false;
      std::vector<std::string> globs = u::splitComma(g_cli.includeGlob.empty() ? g.st.includeGlob : g_cli.includeGlob);
      for (auto* s : reg.active()) {
        if (s->treeTpl.empty()) continue;
        std::string err;
        auto files = listSiteFiles(*s, repo, g.revOverride, g.st.token, nullptr, &err);
        if (files.empty()) {
          printf("  %s: %s\n", s->label.c_str(), err.empty() ? "无结果" : err.c_str());
          continue;
        }
        any = true;
        printf("  %s: %zu 个文件\n", s->label.c_str(), files.size());
        for (auto& f : files) {
          bool keep = globs.empty();
          for (auto& g2 : globs)
            if (u::wildcardMatch(g2, f.path)) keep = true;
          if (!keep) continue;
          printf("    %-52s %10s  %s\n", f.path.c_str(), u::fmtBytes((double)f.size).c_str(),
                 f.sha256.empty() ? "" : f.sha256.substr(0, 16).c_str());
        }
        break;
      }
      if (!any) ++failures;
      continue;
    }

    std::vector<std::string> notes;
    auto resolved = rs.resolve(spec, nullptr, &notes);
    for (auto& n : notes) printf("  · %s\n", n.c_str());
    if (resolved.empty()) {
      printf("未解析到文件: %s\n", spec.c_str());
      ++failures;
      continue;
    }
    if (userSha.empty() && !g_cli.sha256.empty()) {
      if (resolved.size() == 1)
        userSha = g_cli.sha256;
      else
        printf("  · --sha256 对“%s”不起作用：它解析出 %zu 个文件，请写成 写法#sha256\n", specRaw.c_str(),
               resolved.size());
    }
    for (auto& r : resolved) {
      if (!userSha.empty() && !r.sha256.empty() && u::lower(r.sha256) != u::lower(userSha))
        printf("  · 注意：站点给的 sha256 与你写的不同，按你写的校验\n");
      if (!userSha.empty()) r.sha256 = userSha;
      printf("\n%s (%s)\n", r.path.c_str(), u::fmtBytes((double)r.size).c_str());
      if (!r.error.empty()) printf("  错误: %s\n", r.error.c_str());
      if (!r.sha256.empty()) printf("  sha256: %s\n", r.sha256.c_str());
      for (auto& s : r.sources)
        printf("  [%s] %s %s\n", s.siteId.c_str(), s.ranges ? "支持分块" : "不支持分块",
               u::fmtBytes((double)s.size).c_str());
    }
  }
  http::shutdown();
  return failures ? 1 : 0;
}

static void parseCmdLine(const std::vector<std::string>& args) {
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    auto nxt = [&](std::string* out) {
      if (i + 1 < args.size()) *out = args[++i];
    };
    if (a == "-h" || a == "--help") {
      g_cli.help = true;
    } else if (a == "-o" || a == "--out") {
      nxt(&g_cli.outDir);
    } else if (a == "-t" || a == "--threads") {
      std::string v;
      nxt(&v);
      if (!v.empty()) g_cli.threads = atoi(v.c_str());
    } else if (a == "-c" || a == "--chunk-mb") {
      std::string v;
      nxt(&v);
      if (!v.empty()) g_cli.chunkMB = atoi(v.c_str());
    } else if (a == "-s" || a == "--sites") {
      nxt(&g_cli.sitesCsv);
    } else if (a == "-i" || a == "--include") {
      nxt(&g_cli.includeGlob);
    } else if (a == "-r" || a == "--repo") {
      nxt(&g_cli.repo);
    } else if (a == "-f" || a == "--file") {
      nxt(&g_cli.file);
    } else if (a == "--token") {
      nxt(&g_cli.token);
    } else if (a == "--rev") {
      nxt(&g.revOverride);
    } else if (a == "--config") {
      nxt(&g.configPath);
    } else if (a == "--log") {
      nxt(&g_cli.logPath);
    } else if (a == "--sha256") {
      std::string v, chk;
      nxt(&v);
      if (Engine::stripHashSpec("x#" + v, &chk).size() != 1 || chk.empty())
        g_cli.error = "--sha256 需要 64 位十六进制哈希（收到: " + v + "）";
      else
        g_cli.sha256 = u::lower(chk);
    } else if (a == "--tree") {
      g_cli.tree = true;
    } else if (a == "--force") {
      g_cli.force = true;
    } else if (a == "--no-resume") {
      g_cli.noResume = true;
    } else if (a == "--no-verify") {
      g_cli.noVerify = true;
    } else if (a == "--no-hash-skip") {
      g_cli.noHashSkip = true;
    } else if (a == "--max-time") {
      std::string v;
      nxt(&v);
      if (!v.empty()) g_cli.maxTimeSec = atoi(v.c_str());
    } else if (a == "--init") {
      g_cli.initCfg = true;
    } else if (a == "--lang") {
      std::string v;
      nxt(&v);
      if (!v.empty()) g_cli.lang = v;
    } else if (a == "--dump-lang") {
      std::string v;
      nxt(&v);
      g_cli.dumpLangSet = true;
      g_cli.dumpLang = v;  // 不给目录就导出到 <exe 同目录>\lang
    } else if (a == "--list") {
      g_cli.listOnly = true;
    } else if (a == "--info") {
      g_cli.infoOnly = true;
    } else if (a == "--autostart") {
      g.autostart = true;
    } else if (a == "--exit-done" || a == "--exit-when-done") {
      g.exitWhenDone = true;
    } else if (!a.empty() && a[0] == '-' && a.size() > 1) {
      // 未知选项：忽略（GUI 里也没什么可提示的）
    } else {
      g.specs.push_back(a);
    }
  }
  if (!g_cli.file.empty())
    g.specs.push_back(g_cli.repo.empty() ? g_cli.file : g_cli.repo + "/" + g_cli.file);
  else if (!g_cli.repo.empty())
    g.specs.push_back(g_cli.repo);
}

int APIENTRY wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int show) {
  HMODULE user = GetModuleHandleW(L"user32.dll");
  if (FARPROC f = GetProcAddress(user, "SetProcessDpiAwarenessContext")) {
    typedef BOOL WINAPI SetDpiFn(DPI_AWARENESS_CONTEXT);
    ((SetDpiFn*)f)(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  } else {
    SetProcessDPIAware();
  }

  INITCOMMONCONTROLSEX icc{sizeof(icc),
                           ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&icc);

  std::vector<std::string> args;
  int na = 0;
  LPWSTR* av = CommandLineToArgvW(GetCommandLineW(), &na);
  if (av) {
    for (int i = 1; i < na; ++i) args.push_back(u::wideToUtf8(av[i]));
    LocalFree(av);
  }
  parseCmdLine(args);

  if (!g_cli.error.empty()) {
    ensureConsole();
    fprintf(stderr, "%s\n", g_cli.error.c_str());
    return 2;
  }
  if (g_cli.help || g_cli.initCfg || g_cli.listOnly || g_cli.infoOnly || g_cli.dumpLangSet) {
    ensureConsole();
    if (g_cli.help) {
      usage();
      return 0;
    }
    return runHeadless();  // --init / --list / --info / --dump-lang：不开窗口
  }

  HMODULE mod = GetModuleHandleW(nullptr);
  HICON hBig = (HICON)LoadImageW(mod, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                 GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
  if (!hBig) hBig = LoadIconW(mod, MAKEINTRESOURCEW(IDI_APPICON));
  if (!hBig) hBig = LoadIconW(nullptr, IDI_APPLICATION);
  HICON hSmall = (HICON)LoadImageW(mod, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
  if (!hSmall) hSmall = hBig;

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = WndProc;
  wc.hInstance = mod;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
  wc.lpszClassName = L"AmdlGuiWindowClass";
  wc.hIcon = hBig;
  wc.hIconSm = hSmall;
  RegisterClassExW(&wc);

  WNDCLASSEXW sc = wc;
  sc.lpfnWndProc = SettingsProc;
  sc.lpszClassName = L"AmdlSettingsWindowClass";
  sc.hIcon = hSmall;
  sc.hIconSm = hSmall;
  RegisterClassExW(&sc);

  WNDCLASSEXW tc = wc;
  tc.lpfnWndProc = AddTaskProc;
  tc.lpszClassName = L"AmdlAddTaskWindowClass";
  tc.hIcon = hSmall;
  tc.hIconSm = hSmall;
  RegisterClassExW(&tc);

  {
    float s = 1.0f;
    if (FARPROC f2 = GetProcAddress(user, "GetProcessDpi")) {
      typedef UINT WINAPI GetProcessDpiFn();
      UINT dpi = ((GetProcessDpiFn*)f2)();
      if (dpi > 0) s = (float)dpi / 96.0f;
    }
    g.scale = s;
  }

  // 先把界面语言定下来（窗口标题在 WM_CREATE 之前就要用）：--lang 优先，否则跟随系统；
  // 真正的语言还是以 settings.ini 里的 language 为准，onCreate 里 retranslate() 会再校正一次
  i18n::setLanguage(g_cli.lang.empty() ? std::string("auto") : g_cli.lang);

  HWND h = CreateWindowExW(0, wc.lpszClassName, i18n::w("app.title").c_str(),
                           WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, Sc(1075),
                           Sc(740), nullptr, nullptr, mod, nullptr);
  if (!h) return 1;
  g.hMain = h;
  SendMessageW(h, WM_SETICON, ICON_BIG, (LPARAM)hBig);
  SendMessageW(h, WM_SETICON, ICON_SMALL, (LPARAM)hSmall);
  ShowWindow(h, show == 0 ? SW_SHOWNORMAL : show);
  UpdateWindow(h);

  if (g.autostart) {
    // 命令行给了模型就用命令行的；否则沿用上次记住的模型（没有就等用户点“添加下载任务”）
    std::vector<std::string> specs = g.specs.empty() ? lastModelsFromSettings() : g.specs;
    if (!specs.empty()) {
      addTask(specs);
    } else if (g.exitWhenDone) {  // 自动化模式没有任务就没必要干等
      g.lastRc = 1;
      PostMessageW(h, WM_CLOSE, 0, 0);
    }
  }

  MSG m{};
  while (GetMessageW(&m, nullptr, 0, 0)) {
    if (g.hTaskDlg && IsWindowVisible(g.hTaskDlg) && IsDialogMessageW(g.hTaskDlg, &m)) continue;
    if (g.hSettings && IsDialogMessageW(g.hSettings, &m)) continue;
    if (IsDialogMessageW(h, &m)) continue;
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
  return g.lastRc;
}
