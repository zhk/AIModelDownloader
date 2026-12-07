// gui.cpp - Win32 GUI 前端（amdlg.exe）：复用控制台版的下载引擎，不依赖第三方库
#include <windows.h>

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>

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
#define APP_VERSION L"1.1.0"
#endif

#define WM_APP_FILES (WM_APP + 1)
#define WM_APP_DONE (WM_APP + 2)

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
  IDC_SITE_BASE = 1300,  // + 站点序号
  IDC_STOP_FILE = 1400,  // 文件列表：停止选中文件（保留断点）
  IDC_CANCEL_FILE,       // 文件列表：取消选中文件（删除断点）
};

enum {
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
  IDM_RECENT_BASE = 2100,  // + 最近目录序号
};

static const UINT_PTR kTimerRefresh = 1;

struct App {
  HWND hMain = nullptr;
  HWND hSpecs = nullptr, hOut = nullptr, hBrowse = nullptr, hOpenOut = nullptr, hRecent = nullptr;
  HWND hThreads = nullptr, hChunk = nullptr, hMaxTime = nullptr, hFilter = nullptr, hToken = nullptr;
  HWND hStart = nullptr, hStop = nullptr, hClear = nullptr, hSave = nullptr, hLoad = nullptr;
  HWND hStopFile = nullptr, hCancelFile = nullptr;
  HWND hBar = nullptr, hStatus = nullptr;
  HWND hFiles = nullptr, hChunks = nullptr, hLog = nullptr;
  HWND hLblModels = nullptr, hLblOut = nullptr, hLblThreads = nullptr, hLblChunk = nullptr;
  HWND hLblMaxTime = nullptr, hLblFilter = nullptr, hLblToken = nullptr;
  HWND hLblSite = nullptr, hLblFiles = nullptr, hLblChunks = nullptr, hLblLog = nullptr;
  HWND hOpt[4] = {};
  std::vector<HWND> siteChk;
  std::vector<std::string> siteIds;
  HFONT font = nullptr, mono = nullptr;

  Settings st;
  Settings runSt;
  std::string configPath;
  std::string savedOutDir;  // 已经写入 settings.ini 的下载目录（用于判断是否需要自动保存）
  std::string fileToken;    // settings.ini 里的 token（自动保存时保持不变，避免把环境变量写进文件）
  bool tokenDirty = false;  // 用户在输入框里改过 token
  bool autoSaveWarned = false;
  std::string revOverride;
  std::vector<std::string> specs;

  std::unique_ptr<SiteRegistry> reg;
  std::unique_ptr<Engine> engine;
  std::thread worker;
  std::atomic<bool> cancel{false};
  bool running = false;
  bool autostart = false;
  bool exitWhenDone = false;
  int resolveFail = 0;
  int lastRc = 0;

  unsigned long long logSeq = 0;
  float scale = 1.0f;
  int selFile = -1;
};

static App g;

// 前向声明（定义在文件后面）
static void applyCliOverrides();
static std::vector<std::string> specsFromEdit();
static void rememberDir(const std::string& dir);
static void autoSaveSettings();
static void autoSaveUi();

// ---------------------------------------------------------------- 小工具

static int Sc(int v) { return (int)(v * g.scale + 0.5f); }
static std::wstring W(const std::string& s) { return u::utf8ToWide(s); }
static std::string A(const std::wstring& s) { return u::wideToUtf8(s); }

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

static std::wstring barText(double frac, int width) {
  if (width < 4) width = 4;
  if (!(frac >= 0.0)) frac = 0.0;
  if (frac > 1.0) frac = 1.0;
  int filled = (int)(frac * width + 0.49);
  std::wstring s = L"[";
  for (int i = 0; i < width; ++i) s += (i < filled ? L"\x2588" : L"\x2591");
  s += L"]";
  return s;
}

static std::wstring pctText(double f) {
  char b[24];
  snprintf(b, sizeof(b), "%5.1f%%", f * 100.0);
  return W(b);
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

// ---------------------------------------------------------------- 站点勾选

static void buildSiteChecks() {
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
    HWND c = mkCheck(g.hMain, IDC_SITE_BASE + i, W(s.label));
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
  buildSiteChecks();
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
  if (g.st.threads < 1) g.st.threads = 1;
  if (g.st.threads > 64) g.st.threads = 64;
  if (g.st.chunkMB < 1) g.st.chunkMB = 1;
  if (g.st.maxTimeSec < 0) g.st.maxTimeSec = 0;
  if (g.st.outDir.empty()) g.st.outDir = "models";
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
  if (sf.skipped) return L"跳过";
  if (sf.canceled) return sf.discarded ? L"已取消" : L"已停止";
  if (sf.failed) return L"失败";
  if (sf.complete) return sf.shaOk ? L"完成+校验" : L"完成";
  if (sf.hashing) return L"校验中";
  if (sf.done > 0) return L"下载中";
  return L"等待";
}

static void setRow(HWND list, int row, int col, const std::wstring& text) {
  ListView_SetItemText(list, row, col, (LPWSTR)text.c_str());
}

static void syncFiles() {
  if (!g.engine || !g.hFiles) return;
  size_t n = g.engine->fileCount();
  if ((size_t)ListView_GetItemCount(g.hFiles) != n) {
    ListView_DeleteAllItems(g.hFiles);
    for (size_t i = 0; i < n; ++i) {
      LVITEMW it{};
      it.mask = LVIF_TEXT | LVIF_PARAM;
      it.iItem = (int)i;
      it.lParam = (LPARAM)i;
      it.pszText = (LPWSTR)L"";
      ListView_InsertItem(g.hFiles, &it);
    }
    // 默认选中一个正在下载的文件，让分块列表立刻有内容
    if (g.selFile < 0) {
      size_t pick = 0;
      for (size_t i = 0; i < n; ++i) {
        SnapFile sf = g.engine->snapshot(i, 0);
        if (!sf.complete && !sf.skipped && !sf.failed) { pick = i; break; }
      }
      g.selFile = (int)pick;
      ListView_SetItemState(g.hFiles, (int)pick, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
  }
  for (size_t i = 0; i < n; ++i) {
    SnapFile sf = g.engine->snapshot(i, 0);
    double f = sf.size > 0 ? (double)sf.done / (double)sf.size : 0.0;
    int r = (int)i;
    setRow(g.hFiles, r, 0, fileStatusText(sf));
    setRow(g.hFiles, r, 1, F(sf.name));
    setRow(g.hFiles, r, 2, barText(f, 12) + L" " + pctText(f));
    setRow(g.hFiles, r, 3, F(u::fmtBytes((double)sf.done)));
    setRow(g.hFiles, r, 4, F(u::fmtBytes((double)sf.size)));
    setRow(g.hFiles, r, 5, F(u::fmtSpeed(sf.speed)));
    setRow(g.hFiles, r, 6, std::to_wstring(sf.completed) + L"/" + std::to_wstring(sf.total));
    setRow(g.hFiles, r, 7, F(sf.skipped ? sf.skipReason : sf.error));
  }
  if (g.hLblFiles) {
    SetWindowTextW(g.hLblFiles,
                   (L"文件列表：共 " + std::to_wstring(n) + L" 个文件（双击一行可在资源管理器中定位）").c_str());
  }
  bool canAct = g.running && g.selFile >= 0 && (size_t)g.selFile < n;
  if (canAct) {
    SnapFile sf = g.engine->snapshot((size_t)g.selFile, 0);
    canAct = !sf.skipped && !sf.complete && !sf.failed && !sf.canceled;
  }
  EnableWindow(g.hStopFile, canAct ? TRUE : FALSE);
  EnableWindow(g.hCancelFile, canAct ? TRUE : FALSE);
}

static void syncChunks() {
  ListView_DeleteAllItems(g.hChunks);
  if (g.selFile < 0 || !g.engine || (size_t)g.selFile >= g.engine->fileCount()) return;
  SnapFile sf = g.engine->snapshot((size_t)g.selFile, 100000);
  int total = 0, done = 0;
  for (auto& c : sf.chunks) {
    LVITEMW it{};
    it.mask = LVIF_TEXT;
    it.iItem = ListView_GetItemCount(g.hChunks);
    wchar_t idx[24];
    swprintf(idx, 24, L"#%02d", c.index + 1);
    it.pszText = idx;
    int row = ListView_InsertItem(g.hChunks, &it);
    const wchar_t* stt = c.state == 2 ? L"完成" : (c.state == 3 ? L"失败" : (c.state == 1 ? L"下载中" : L"等待"));
    double f = c.size > 0 ? (double)c.done / (double)c.size : 0.0;
    setRow(g.hChunks, row, 1, stt);
    setRow(g.hChunks, row, 2, barText(f, 12) + L" " + pctText(f));
    setRow(g.hChunks, row, 3, F(u::fmtBytes((double)c.done)));
    setRow(g.hChunks, row, 4, F(u::fmtBytes((double)c.size)));
    setRow(g.hChunks, row, 5, F(c.site));
    setRow(g.hChunks, row, 6, F(c.err));
    ++total;
    if (c.state == 2) ++done;
  }
  if (g.hLblChunks) {
    std::wstring lbl = L"选中文件的分块：共 " + std::to_wstring(total) + L" 块，已完成 " + std::to_wstring(done) +
                       L"（每块可能来自不同站点）";
    SetWindowTextW(g.hLblChunks, lbl.c_str());
  }
}

static void refreshProgress() {
  if (!g.engine) {
    SetWindowTextW(g.hStatus, L"未开始");
    SendMessageW(g.hBar, PBM_SETPOS, 0, 0);
    return;
  }
  long long ts = g.engine->totalSize();
  long long td = g.engine->totalDone();
  double frac = ts > 0 ? (double)td / (double)ts : 0.0;
  double speed = g.engine->totalSpeed();
  double eta = speed > 1.0 ? (double)(ts - td) / speed : -1.0;
  SendMessageW(g.hBar, PBM_SETPOS, (LPARAM)(int)(frac * 1000.0), 0);

  std::wstring s;
  if (g.running)
    s = L"下载中  ";
  else if (g.engine->cancelled())
    s = L"已停止  ";
  else if (g.lastRc == 0 && ts > 0 && td >= ts)
    s = L"全部完成  ";
  else
    s = L"就绪  ";
  s += barText(frac, 16) + L" " + pctText(frac);
  s += L"  " + F(u::fmtBytes((double)td)) + L" / " + F(u::fmtBytes((double)ts));
  s += L"  " + F(u::fmtSpeed(speed));
  s += L"  连接 " + std::to_wstring(g.engine->activeConnections());
  s += L"  分块 " + std::to_wstring(g.engine->totalChunksDone()) + L"/" +
       std::to_wstring(g.engine->totalChunks());
  if (eta >= 0) s += L"  剩余 " + F(u::fmtDuration(eta));
  SetWindowTextW(g.hStatus, s.c_str());
  syncFiles();
  if (g.selFile >= 0) syncChunks();
}

static void setRunningUi(bool running) {
  HWND fixed_[] = {g.hStart, g.hStop, g.hSpecs, g.hOut, g.hBrowse, g.hRecent, g.hLoad, g.hThreads, g.hChunk,
                   g.hMaxTime, g.hFilter, g.hToken};
  for (HWND h : fixed_) EnableWindow(h, !running);
  for (HWND h : g.siteChk) EnableWindow(h, !running);
  for (HWND h : g.hOpt) EnableWindow(h, !running);
}

// ---------------------------------------------------------------- 下载线程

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

static void workerLoop() {
  int rc = 0;
  do {
    if (!http::init(makeHttp(g.runSt))) {
      lg::error("HTTP 初始化失败(WinHTTP)");
      rc = 1;
      break;
    }
    Resolver rs(*g.reg, g.runSt);
    rs.revOverride = g.revOverride;
    for (auto& spec : g.specs) {
      if (g.cancel.load()) break;
      std::vector<std::string> notes;
      std::vector<Resolved> v = rs.resolve(spec, &g.cancel, &notes);
      for (auto& n : notes) lg::info(n);
      if (g.cancel.load()) {
        lg::warn("已取消（未开始下载）");
        break;
      }
      if (v.empty()) {
        lg::error("未解析到文件: " + spec);
        ++g.resolveFail;
        continue;
      }
      for (auto& r : v) {
        if (!r.ok()) {
          lg::error("无法下载 " + spec + ": " + r.error);
          ++g.resolveFail;
          continue;
        }
        std::vector<std::string> n2;
        if (!g.engine->addFile(std::move(r), &n2)) {
          for (auto& n : n2) lg::warn(n);
          ++g.resolveFail;
        }
      }
      PostMessageW(g.hMain, WM_APP_FILES, (WPARAM)g.engine->fileCount(), 0);
    }
    if (g.cancel.load() && g.engine->fileCount() == 0) {
      rc = 130;
      break;
    }
    if (g.engine->fileCount() == 0) {
      rc = g.resolveFail ? 1 : 0;
      break;
    }
    lg::info("开始下载 " + std::to_string(g.engine->fileCount()) + " 个文件，线程 " +
             std::to_string(g.runSt.threads) + "，分块 " + std::to_string(g.runSt.chunkMB) + "MB");
    rc = g.engine->run(&g.cancel);
    if (g.resolveFail && rc == 0) rc = 1;
  } while (false);
  PostMessageW(g.hMain, WM_APP_DONE, (WPARAM)rc, 0);
}

static void startRun() {
  if (g.running) return;
  readControlsToSettings();
  g.specs = specsFromEdit();
  if (g.specs.empty()) {
    // 自动化（--autostart / --exit-done）时不弹模态框，否则脚本会一直等
    if (g.autostart || g.exitWhenDone) {
      lg::error("模型输入框为空，未开始下载");
      g.lastRc = 1;
      if (g.exitWhenDone) PostMessageW(g.hMain, WM_CLOSE, 0, 0);
      return;
    }
    MessageBoxW(g.hMain, L"请先输入模型（一行一个）", L"提示", MB_ICONINFORMATION);
    return;
  }
  if (g.st.sitesCsv.empty()) {
    if (g.autostart || g.exitWhenDone) {
      lg::error("没有勾选任何站点，未开始下载");
      g.lastRc = 1;
      if (g.exitWhenDone) PostMessageW(g.hMain, WM_CLOSE, 0, 0);
      return;
    }
    MessageBoxW(g.hMain, L"请至少勾选一个站点", L"提示", MB_ICONINFORMATION);
    return;
  }
  u::makeDirs(g.st.outDir);
  lg::setLogFile(u::pathJoin(g.st.outDir, "download.log"));
  // 开始下载时自动记住这次用的目录和模型，下次启动直接填好
  rememberDir(g.st.outDir);
  g.st.lastModels = u::join(g.specs, "|");
  autoSaveSettings();
  g.savedOutDir = g.st.outDir;

  g.runSt = g.st;
  g.resolveFail = 0;
  g.lastRc = 0;
  g.selFile = -1;
  g.cancel.store(false);
  g.reg = std::make_unique<SiteRegistry>();
  g.reg->configure(g.runSt);
  g.engine = std::make_unique<Engine>(g.runSt, *g.reg);
  g.running = true;
  setRunningUi(true);
  ListView_DeleteAllItems(g.hFiles);
  ListView_DeleteAllItems(g.hChunks);
  SendMessageW(g.hBar, PBM_SETPOS, 0, 0);
  lg::info("界面开始: " + std::to_string(g.specs.size()) + " 个输入, 目录 " + g.st.outDir);
  g.worker = std::thread(workerLoop);
}

static void stopRun() {
  if (!g.running) return;
  g.cancel.store(true);
  if (g.engine) g.engine->requestCancel();
  lg::warn("正在停止…（已完成的分块会保存，可继续）");
}

// 只操作文件列表中选中的那一项；停止保留断点，取消删除断点
static void stopSelectedFile(bool discard) {
  if (!g.running || !g.engine || g.selFile < 0) return;
  size_t idx = (size_t)g.selFile;
  if (idx >= g.engine->fileCount()) return;
  SnapFile sf = g.engine->snapshot(idx, 0);
  if (!g.engine->requestStopFile(idx, discard)) return;
  lg::warn(std::string(discard ? "取消: " : "停止: ") + sf.name);
  syncFiles();
  syncChunks();
}

static void onDone(int rc) {
  g.running = false;
  g.lastRc = rc;
  if (g.worker.joinable()) g.worker.join();
  setRunningUi(false);
  refreshProgress();
  pumpLog();
  if (rc == 0)
    lg::info("全部完成");
  else if (rc == 130) {
    if (g.engine && g.engine->hasDiscardedFiles())
      lg::warn("已取消选中项，断点已删除");
    else
      lg::warn("已停止，再次点击“开始下载”可从断点继续");
  }
  else
    lg::error("结束，存在失败项 (代码 " + std::to_string(rc) + ")");
  if (g.exitWhenDone) PostMessageW(g.hMain, WM_CLOSE, 0, 0);
}

// ---------------------------------------------------------------- 动作

// 自动记住设置：改了下载目录 / 模型输入就写回 settings.ini，下次启动自动填好
static std::string configPathNow() {
  return g.configPath.empty() ? u::pathJoin(Config::exeDir(), "settings.ini") : g.configPath;
}

static std::vector<std::string> specsFromEdit() {
  std::vector<std::string> v;
  for (auto& line : u::split(A(editTextW(g.hSpecs)), '\n', false)) {
    std::string s = u::trim(line);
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
  g.st.lastModels = u::join(specsFromEdit(), "|");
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
  bi.lpszTitle = L"选择下载目录";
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
    MessageBoxW(g.hMain, L"还没有记录过下载目录：用“浏览…”选一次就会自动记住", L"提示", MB_ICONINFORMATION);
    return;
  }
  HMENU pm = CreatePopupMenu();
  for (size_t i = 0; i < g.st.recentDirs.size(); ++i)
    AppendMenuW(pm, MF_STRING, (UINT_PTR)(IDM_RECENT_BASE + (int)i), W(g.st.recentDirs[i]).c_str());
  AppendMenuW(pm, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(pm, MF_STRING, IDM_CLEAR_RECENT, L"清除最近记录");
  RECT r{};
  GetWindowRect(g.hRecent, &r);
  int cmd = (int)TrackPopupMenuEx(pm, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_BOTTOMALIGN, r.left, r.bottom, g.hMain,
                                  nullptr);
  DestroyMenu(pm);
  if (cmd >= IDM_RECENT_BASE && cmd < IDM_RECENT_BASE + (int)g.st.recentDirs.size()) {
    std::string d = g.st.recentDirs[(size_t)(cmd - IDM_RECENT_BASE)];
    setEdit(g.hOut, d);
    autoSaveUi();
    SetWindowTextW(g.hStatus, (L"已切换下载目录: " + W(d)).c_str());
  } else if (cmd == IDM_CLEAR_RECENT) {
    g.st.recentDirs.clear();
    autoSaveSettings();
    SetWindowTextW(g.hStatus, L"已清除最近目录记录");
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
  g.st.lastModels = u::join(specsFromEdit(), "|");
  Config cfg;
  cfg.s = g.st;
  std::string p = g.configPath.empty() ? u::pathJoin(Config::exeDir(), "settings.ini") : g.configPath;
  if (cfg.saveTo(p)) {
    g.configPath = p;
    g.fileToken = g.st.token;
    g.tokenDirty = false;
    g.savedOutDir = g.st.outDir;
    lg::info("已保存配置: " + p);
  } else {
    lg::error("保存配置失败: " + p);
    MessageBoxW(g.hMain, L"保存配置失败", L"提示", MB_ICONWARNING);
  }
}

static void clearList() {
  if (g.running) return;
  g.engine.reset();
  g.reg.reset();
  g.selFile = -1;
  ListView_DeleteAllItems(g.hFiles);
  ListView_DeleteAllItems(g.hChunks);
  SendMessageW(g.hBar, PBM_SETPOS, 0, 0);
  SetWindowTextW(g.hStatus, L"已清除列表");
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
  int labelH = Sc(16), rowH = Sc(24), editH = Sc(21), btnH = Sc(24), chkH = Sc(20);
  int bwBrowse = Sc(72), bwOpen = Sc(88), bwRecent = Sc(64);

  int y = m;
  MoveWindow(g.hLblModels, x, y, cw - 2 * x, labelH, TRUE);
  y += labelH + Sc(2);
  int specsH = Sc(56);
  MoveWindow(g.hSpecs, x, y, cw - 2 * x, specsH, TRUE);
  y += specsH + m;

  // 下载目录
  MoveWindow(g.hLblOut, x, y + Sc(3), Sc(60), labelH, TRUE);
  int outX = x + Sc(64);
  int outW = cw - outX - x - bwBrowse - bwOpen - bwRecent - 3 * m;
  if (outW < Sc(120)) outW = Sc(120);
  MoveWindow(g.hOut, outX, y, outW, editH, TRUE);
  MoveWindow(g.hRecent, cw - x - bwRecent - bwBrowse - bwOpen - 2 * m, y, bwRecent, btnH, TRUE);
  MoveWindow(g.hBrowse, cw - x - bwBrowse - bwOpen - m, y, bwBrowse, btnH, TRUE);
  MoveWindow(g.hOpenOut, cw - x - bwOpen, y, bwOpen, btnH, TRUE);
  y += rowH + m;

  // 参数
  int px = x;
  HWND lbls[] = {g.hLblThreads, g.hLblChunk, g.hLblMaxTime, g.hLblFilter, g.hLblToken};
  HWND edits[] = {g.hThreads, g.hChunk, g.hMaxTime, g.hFilter, g.hToken};
  int lws[] = {Sc(48), Sc(54), Sc(60), Sc(60), Sc(56)};
  int ews[] = {Sc(46), Sc(46), Sc(46), Sc(150), Sc(200)};
  for (int i = 0; i < 5; ++i) {
    if (px > cw - x - Sc(60)) break;
    MoveWindow(lbls[i], px, y + Sc(3), lws[i], labelH, TRUE);
    px += lws[i] + Sc(4);
    int w = ews[i];
    if (px + w > cw - x) w = cw - x - px;
    if (w < Sc(40)) break;
    MoveWindow(edits[i], px, y, w, editH, TRUE);
    px += w + m;
  }
  y += rowH + m;

  // 站点勾选（最多两行）
  MoveWindow(g.hLblSite, x, y + Sc(2), Sc(40), labelH, TRUE);
  int sx = x + Sc(46), sy = y, rowWrap = Sc(22);
  for (HWND c : g.siteChk) {
    int w = textWidth(c, windowText(c)) + Sc(24);
    if (sx + w > cw - x && sx > x + Sc(46)) {
      if (sy + rowWrap <= y + rowWrap * 2) {
        sx = x + Sc(46);
        sy += rowWrap;
      } else {
        w = (cw - x - sx) > 0 ? (cw - x - sx) : w;
      }
    }
    MoveWindow(c, sx, sy, w, chkH, TRUE);
    sx += w + Sc(8);
  }
  y = sy + chkH + m;

  // 选项勾选
  int ox = x;
  for (HWND c : g.hOpt) {
    if (!c) continue;
    int w = textWidth(c, windowText(c)) + Sc(24);
    if (ox + w > cw - x) {
      ox = x;
      y += chkH;
    }
    MoveWindow(c, ox, y, w, chkH, TRUE);
    ox += w + Sc(10);
  }
  y += chkH + m;

  // 按钮
  int bx = x;
  MoveWindow(g.hStart, bx, y, Sc(96), btnH, TRUE);
  bx += Sc(96) + m;
  MoveWindow(g.hStop, bx, y, Sc(72), btnH, TRUE);
  bx += Sc(72) + m;
  MoveWindow(g.hClear, bx, y, Sc(88), btnH, TRUE);
  bx += Sc(88) + m;
  MoveWindow(g.hSave, bx, y, Sc(88), btnH, TRUE);
  bx += Sc(88) + m;
  MoveWindow(g.hLoad, bx, y, Sc(88), btnH, TRUE);
  y += btnH + m;

  // 总进度
  int barw = Sc(220);
  MoveWindow(g.hBar, x, y + Sc(3), barw, Sc(18), TRUE);
  MoveWindow(g.hStatus, x + barw + m, y, cw - x - barw - m - x, Sc(22), TRUE);
  y += Sc(26) + m;

  // 三个列表
  int lblH = Sc(17), gap = Sc(6);
  int fileRowH = btnH > lblH ? btnH : lblH;  // 文件列表标题行放“停止选中/取消选中”
  int avail = ch - y - Sc(8) - (fileRowH + lblH * 2) - 3 * gap;
  int fh = (int)(avail * 0.44f), cph = (int)(avail * 0.24f), lh = avail - fh - cph;
  if (fh < Sc(80)) fh = Sc(80);
  if (cph < Sc(60)) cph = Sc(60);
  if (lh < Sc(60)) lh = Sc(60);
  MoveWindow(g.hLblFiles, x, y, Sc(300), fileRowH, TRUE);
  int fileBtnW = Sc(84);
  int fx = cw - x - fileBtnW * 2 - m;
  MoveWindow(g.hStopFile, fx, y, fileBtnW, fileRowH, TRUE);
  MoveWindow(g.hCancelFile, fx + fileBtnW + m, y, fileBtnW, fileRowH, TRUE);
  y += fileRowH + gap;
  MoveWindow(g.hFiles, x, y, cw - 2 * x, fh, TRUE);
  y += fh + gap;
  MoveWindow(g.hLblChunks, x, y, Sc(420), lblH, TRUE);
  y += lblH + gap;
  MoveWindow(g.hChunks, x, y, cw - 2 * x, cph, TRUE);
  y += cph + gap;
  MoveWindow(g.hLblLog, x, y, Sc(420), lblH, TRUE);
  y += lblH + gap;
  MoveWindow(g.hLog, x, y, cw - 2 * x, lh, TRUE);
}

// ---------------------------------------------------------------- 窗口过程

static void onCreate(HWND h) {
  g.hMain = h;
  g.font = guiFont();
  g.mono = monoFont();
  updateDpiScale();

  mkStatic(h, &g.hLblModels, IDC_LBL_MODELS, L"大模型名字（一行一个）");
  g.hSpecs = mkEdit(h, IDC_SPECS, ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN);
  SendMessageW(g.hSpecs, EM_SETLIMITTEXT, (WPARAM)200000, 0);  // 默认只有 30000 字
  SendMessageW(g.hSpecs, WM_SETFONT, (WPARAM)g.mono, TRUE);

  mkStatic(h, &g.hLblOut, IDC_LBL_OUT, L"下载目录");
  g.hOut = mkEdit(h, IDC_OUT, 0);
  g.hBrowse = mkButton(h, IDC_BROWSE, L"浏览…", false);
  g.hOpenOut = mkButton(h, IDC_OPENOUT, L"打开目录", false);
  g.hRecent = mkButton(h, IDC_RECENT, L"最近…", false);

  mkStatic(h, &g.hLblThreads, IDC_LBL_THREADS, L"线程数");
  g.hThreads = mkEdit(h, IDC_THREADS, 0);
  mkStatic(h, &g.hLblChunk, IDC_LBL_CHUNK, L"分块MB");
  g.hChunk = mkEdit(h, IDC_CHUNK, 0);
  mkStatic(h, &g.hLblMaxTime, IDC_LBL_MAXTIME, L"停止秒");
  g.hMaxTime = mkEdit(h, IDC_MAXTIME, 0);
  mkStatic(h, &g.hLblFilter, IDC_LBL_FILTER, L"文件过滤");
  g.hFilter = mkEdit(h, IDC_FILTER, 0);
  mkStatic(h, &g.hLblToken, IDC_LBL_TOKEN, L"HF token");
  g.hToken = mkEdit(h, IDC_TOKEN, ES_PASSWORD);

  mkStatic(h, &g.hLblSite, IDC_LBL_SITE, L"站点:");

  g.hOpt[0] = mkCheck(h, IDC_OPT_RESUME, L"断点续传");
  g.hOpt[1] = mkCheck(h, IDC_OPT_VERIFY, L"sha256 校验");
  g.hOpt[2] = mkCheck(h, IDC_OPT_TREE, L"按仓库建子目录");
  g.hOpt[3] = mkCheck(h, IDC_OPT_FORCE, L"覆盖已存在文件");

  g.hStart = mkButton(h, IDC_START, L"开始下载", true);
  g.hStop = mkButton(h, IDC_STOP, L"停止", false);
  g.hClear = mkButton(h, IDC_CLEAR, L"清除列表", false);
  g.hSave = mkButton(h, IDC_SAVE, L"保存设置", false);
  g.hLoad = mkButton(h, IDC_LOAD, L"载入设置", false);

  g.hBar = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD | WS_VISIBLE | PBS_SMOOTH, 0, 0, 10, 10, h,
                           (HMENU)(INT_PTR)IDC_BAR, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(g.hBar, PBM_SETRANGE32, 0, 1000);
  g.hStatus = CreateWindowExW(0, L"STATIC", L"未开始", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 10, 10, h,
                              (HMENU)(INT_PTR)IDC_STATUS, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(g.hStatus, WM_SETFONT, (WPARAM)g.font, TRUE);

  mkStatic(h, &g.hLblFiles, IDC_LBL_FILES, L"文件列表（双击一行可在资源管理器中定位）");
  g.hStopFile = mkButton(h, IDC_STOP_FILE, L"停止选中", false);
  g.hCancelFile = mkButton(h, IDC_CANCEL_FILE, L"取消选中", false);
  EnableWindow(g.hStopFile, FALSE);
  EnableWindow(g.hCancelFile, FALSE);
  g.hFiles = mkList(h, IDC_FILES, g.mono);
  addCol(g.hFiles, 0, L"状态", 84);
  addCol(g.hFiles, 1, L"文件", 270);
  addCol(g.hFiles, 2, L"进度", 150);
  addCol(g.hFiles, 3, L"已下载", 90);
  addCol(g.hFiles, 4, L"大小", 90);
  addCol(g.hFiles, 5, L"速度", 90);
  addCol(g.hFiles, 6, L"分块", 66);
  addCol(g.hFiles, 7, L"说明", 240);

  mkStatic(h, &g.hLblChunks, IDC_LBL_CHUNKS, L"选中文件的分块（每个分块可能来自不同站点）");
  g.hChunks = mkList(h, IDC_CHUNKS, g.mono);
  addCol(g.hChunks, 0, L"分块", 60);
  addCol(g.hChunks, 1, L"状态", 84);
  addCol(g.hChunks, 2, L"进度", 150);
  addCol(g.hChunks, 3, L"已下载", 90);
  addCol(g.hChunks, 4, L"大小", 90);
  addCol(g.hChunks, 5, L"站点", 130);
  addCol(g.hChunks, 6, L"错误", 260);

  mkStatic(h, &g.hLblLog, IDC_LBL_LOG, L"日志");
  g.hLog = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                           WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL, 0,
                           0, 10, 10, h, (HMENU)(INT_PTR)IDC_LOG, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(g.hLog, WM_SETFONT, (WPARAM)g.mono, TRUE);
  // 普通多行 EDIT 有 64KB 上限，这里取 3 万字并在超长时裁剪开头
  SendMessageW(g.hLog, EM_SETLIMITTEXT, (WPARAM)32000, 0);

  HMENU bar = CreateMenu();
  HMENU m1 = CreatePopupMenu();
  AppendMenuW(m1, MF_STRING, IDM_OPEN_DIR, L"选择下载目录…");
  AppendMenuW(m1, MF_STRING, (UINT_PTR)IDC_RECENT, L"最近下载目录…");
  AppendMenuW(m1, MF_STRING, IDM_OPEN_OUT, L"打开下载目录");
  AppendMenuW(m1, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m1, MF_STRING, IDM_SAVE, L"保存设置");
  AppendMenuW(m1, MF_STRING, IDM_LOAD, L"载入设置");
  AppendMenuW(m1, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(m1, MF_STRING, IDM_EXIT, L"退出");
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)m1, L"文件");
  HMENU m2 = CreatePopupMenu();
  AppendMenuW(m2, MF_STRING, IDM_START, L"开始下载");
  AppendMenuW(m2, MF_STRING, IDM_STOP, L"停止");
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)m2, L"下载");
  HMENU m3 = CreatePopupMenu();
  AppendMenuW(m3, MF_STRING, IDM_CLEARLOG, L"清空日志显示");
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)m3, L"视图");
  HMENU m4 = CreatePopupMenu();
  AppendMenuW(m4, MF_STRING, IDM_ABOUT, L"关于");
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)m4, L"帮助");
  SetMenu(h, bar);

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
  if (!g.specs.empty())
    setEdit(g.hSpecs, u::join(g.specs, "\r\n"));
  else if (!g.st.lastModels.empty()) {  // 没有命令行参数时，回填上次输入的模型
    std::vector<std::string> last;
    for (auto& p : u::split(g.st.lastModels, '|', false)) {
      std::string s = u::trim(p);
      if (!s.empty()) last.push_back(s);
    }
    if (!last.empty()) {
      setEdit(g.hSpecs, u::join(last, "\r\n"));
      lg::info("已载入上次的模型输入（" + std::to_string(last.size()) + " 行）");
    }
  }
  g.fileToken = g.st.token;
  g.savedOutDir = u::trim(editText(g.hOut));
  g.logSeq = lg::seqNow();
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
      return 0;
    }
    case WM_TIMER:
      if (wp == kTimerRefresh) {
        pumpLog();
        if (g.running) refreshProgress();
      }
      return 0;
    case WM_APP_FILES:
      syncFiles();
      return 0;
    case WM_APP_DONE:
      onDone((int)wp);
      return 0;
    case WM_COMMAND: {
      int id = LOWORD(wp);
      UINT code = HIWORD(wp);
      // 输入框失去焦点 / 勾选变化 -> 自动写回 settings.ini（记住目录、模型、参数、站点）
      bool paramEdit = code == EN_KILLFOCUS && (id == IDC_OUT || id == IDC_THREADS || id == IDC_CHUNK ||
                                                id == IDC_MAXTIME || id == IDC_FILTER || id == IDC_TOKEN ||
                                                id == IDC_SPECS);
      bool optClick = code == BN_CLICKED && (id == IDC_OPT_RESUME || id == IDC_OPT_VERIFY || id == IDC_OPT_TREE ||
                                             id == IDC_OPT_FORCE || (id >= IDC_SITE_BASE && id < IDC_SITE_BASE + 100));
      if (paramEdit || optClick) {
        if (id == IDC_TOKEN) g.tokenDirty = u::trim(editText(g.hToken)) != g.fileToken;
        autoSaveUi();
        return 0;
      }
      switch (id) {
        case IDC_START:
        case IDM_START:
          startRun();
          break;
        case IDC_STOP:
        case IDM_STOP:
          stopRun();
          break;
        case IDC_STOP_FILE:
          stopSelectedFile(false);
          break;
        case IDC_CANCEL_FILE:
          stopSelectedFile(true);
          break;
        case IDC_CLEAR:
          clearList();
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
        case IDC_SAVE:
        case IDM_SAVE:
          saveConfig();
          break;
        case IDC_LOAD:
        case IDM_LOAD:
          loadConfig(g.configPath.empty() ? Config::defaultPath() : g.configPath);
          break;
        case IDM_CLEARLOG:
          SetWindowTextW(g.hLog, L"");
          break;
        case IDM_EXIT:
          PostMessageW(h, WM_CLOSE, 0, 0);
          break;
        case IDM_ABOUT:
          MessageBoxW(h,
                      L"AI 模型多站点分块下载器（图形界面）  版本 " APP_VERSION L"\n"
                      L"支持 HuggingFace / hf-mirror / 魔搭 ModelScope\n"
                      L"多线程分块 · 多站点并行 · 断点续传 · sha256 校验\n"
                      L"纯 Win32 + WinHTTP，无第三方库\n"
                      L"MIT License  Copyright (c) 2026 Zhang Kun",
                      L"关于", MB_ICONINFORMATION);
          break;
      }
      return 0;
    }
    case WM_NOTIFY: {
      NMHDR* nm = (NMHDR*)lp;
      if (nm->idFrom == IDC_FILES && nm->hwndFrom == g.hFiles) {
        if (nm->code == LVN_ITEMCHANGED) {
          NMLISTVIEW* lv = (NMLISTVIEW*)lp;
          if ((lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED)) {
            g.selFile = (int)lv->lParam;
            syncChunks();
          }
        } else if (nm->code == NM_DBLCLK) {
          NMLISTVIEW* lv = (NMLISTVIEW*)lp;
          if (g.engine && (size_t)lv->lParam < g.engine->fileCount()) {
            SnapFile sf = g.engine->snapshot((size_t)lv->lParam, 0);
            openOutDir(sf.outPath);
          }
        }
      }
      return 0;
    }
    case WM_CLOSE: {
      autoSaveUi();  // 退出前把当前目录/模型写回 settings.ini
      if (g.running) {
        g.cancel.store(true);
        if (g.engine) g.engine->requestCancel();
        if (g.worker.joinable()) g.worker.join();
        g.running = false;
      }
      KillTimer(h, kTimerRefresh);
      DestroyWindow(h);
      return 0;
    }
    case WM_DESTROY:
      if (g.worker.joinable()) g.worker.join();
      g.engine.reset();
      g.reg.reset();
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

// ---------------------------------------------------------------- 命令行

struct CliOver {
  std::string outDir, sitesCsv, includeGlob, token;
  int threads = 0, chunkMB = 0, maxTimeSec = 0;
  bool tree = false, force = false, noResume = false, noVerify = false;
};
static CliOver g_cli;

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
}

static void parseCmdLine(const std::vector<std::string>& args) {
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    auto nxt = [&](std::string* out) {
      if (i + 1 < args.size()) *out = args[++i];
    };
    if (a == "-o" || a == "--out") {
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
    } else if (a == "--token") {
      nxt(&g_cli.token);
    } else if (a == "--rev") {
      nxt(&g.revOverride);
    } else if (a == "--config") {
      nxt(&g.configPath);
    } else if (a == "--tree") {
      g_cli.tree = true;
    } else if (a == "--force") {
      g_cli.force = true;
    } else if (a == "--no-resume") {
      g_cli.noResume = true;
    } else if (a == "--no-verify") {
      g_cli.noVerify = true;
    } else if (a == "--max-time") {
      std::string v;
      nxt(&v);
      if (!v.empty()) g_cli.maxTimeSec = atoi(v.c_str());
    } else if (a == "--autostart") {
      g.autostart = true;
    } else if (a == "--exit-done" || a == "--exit-when-done") {
      g.exitWhenDone = true;
    } else if (!a.empty() && a[0] == '-' && a.size() > 1) {
      // GUI 版忽略未知选项
    } else {
      g.specs.push_back(a);
    }
  }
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

  {
    float s = 1.0f;
    if (FARPROC f2 = GetProcAddress(user, "GetProcessDpi")) {
      typedef UINT WINAPI GetProcessDpiFn();
      UINT dpi = ((GetProcessDpiFn*)f2)();
      if (dpi > 0) s = (float)dpi / 96.0f;
    }
    g.scale = s;
  }

  HWND h = CreateWindowExW(0, wc.lpszClassName, L"AI 模型多站点分块下载器",
                           WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, Sc(1060),
                           Sc(740), nullptr, nullptr, mod, nullptr);
  if (!h) return 1;
  g.hMain = h;
  SendMessageW(h, WM_SETICON, ICON_BIG, (LPARAM)hBig);
  SendMessageW(h, WM_SETICON, ICON_SMALL, (LPARAM)hSmall);
  ShowWindow(h, show == 0 ? SW_SHOWNORMAL : show);
  UpdateWindow(h);

  if (g.autostart) startRun();

  MSG m{};
  while (GetMessageW(&m, nullptr, 0, 0)) {
    if (IsDialogMessageW(h, &m)) continue;
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
  return g.lastRc;
}
