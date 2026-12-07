// gui.cpp - Win32 GUI 前端（amdlg.exe）：复用控制台版的下载引擎，不依赖第三方库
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
  IDC_TABS,              // 右侧：每个文件一个 Tab 页
  IDC_CHUNKS_BASE = 1420,  // + 文件序号：每个 Tab 页自己的分块列表
  IDC_SETTINGS_OK = 1450,
  IDC_SETTINGS_CANCEL,
  IDC_BAR_FILE = 1470,  // 已停用（进度改在左侧列表单元格里自绘），保留编号避免已有控件 ID 变动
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
  IDM_SETTINGS,         // 打开独立设置窗口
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
  HWND hFiles = nullptr, hTabs = nullptr, hLog = nullptr;
  HWND hSettings = nullptr;
  std::vector<HWND> chunkLists;  // 与 Tab 页一一对应，每个文件一个分块列表
  std::vector<int> tabFiles;     // Tab 页 -> 文件序号
  // 刷新时只改变化的单元格，避免每次清空重建（否则 Tab 页会闪烁）
  std::vector<std::vector<std::wstring>> chunkCache;  // [Tab 页][行*列+列] 上次写入的文本
  std::vector<std::wstring> fileCache;                // 左侧文件列表，扁平 [行*列+列]
  // 左侧“进度”列自绘用：每行的完成比例与颜色类别（NM_CUSTOMDRAW 读它）
  std::vector<float> fileFrac;
  std::vector<int> fileKind;  // 0 等待 1 下载中 2 完成 3 跳过 4 失败 5 停止/取消
  int shownChunk = -1;  // 当前显示的分块列表下标，-1 = 全部隐藏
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
  Settings settingsBackup;  // 打开设置窗口时的快照，用于“取消”
  bool syncingSelection = false;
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
static LRESULT CALLBACK SettingsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
static void closeSettings(bool commit);
static void layoutSettings(HWND h, int cw, int ch);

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

static std::wstring pctText(double f) {
  char b[24];
  snprintf(b, sizeof(b), "%5.1f%%", f * 100.0);
  return W(b);
}

static std::wstring pctShortText(double f) {
  char b[24];
  snprintf(b, sizeof(b), "%.1f%%", f * 100.0);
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
    HWND c = mkCheck(g.hSettings, IDC_SITE_BASE + i, W(s.label));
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

// 列表刷新时只写“变了的单元格”：每 250ms 全量重写会让 Tab 页里的分块列表闪烁
static const int kFileCols = 5;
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
enum FileCol { kColName = 0, kColStatus = 1, kColPct = 2, kColSpeed = 3, kColChunks = 4 };

static COLORREF fileBarColor(int kind) {
  switch (kind) {
    case 1: return RGB(0x2F, 0x7F, 0xD8);  // 下载中：蓝
    case 2: return RGB(0x2E, 0xA0, 0x4F);  // 完成：绿
    case 3: return RGB(0x9A, 0x9A, 0x9A);  // 跳过：灰
    case 4: return RGB(0xC0, 0x39, 0x2B);  // 失败：红
    case 5: return RGB(0xC8, 0x86, 0x2B);  // 停止/取消：橙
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
  int errW = w - Sc(48 + 60 + 62 + 80 + 80 + 90) - Sc(20);  // 20 留给竖直滚动条
  if (errW < Sc(80)) errW = Sc(80);
  for (HWND lv : g.chunkLists) {
    MoveWindow(lv, rc.left, rc.top, w, h, TRUE);
    SendMessageW(lv, LVM_SETCOLUMNWIDTH, 6, (LPARAM)errW);
  }
}

// 文件数变化时重建 Tab：每个文件一个分页和一个分块列表
static void rebuildTabs() {
  int n = g.engine ? (int)g.engine->fileCount() : 0;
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
    std::wstring label = tabLabel(g.engine->snapshot((size_t)i, 0).name);
    ti.pszText = const_cast<LPWSTR>(label.c_str());
    ti.lParam = (LPARAM)i;
    TabCtrl_InsertItem(g.hTabs, i, &ti);
    HWND lv = mkList(g.hMain, IDC_CHUNKS_BASE + i, g.mono);
    addCol(lv, 0, L"分块", 48);
    addCol(lv, 1, L"状态", 60);
    addCol(lv, 2, L"进度", 62);
    addCol(lv, 3, L"已下载", 80);
    addCol(lv, 4, L"大小", 80);
    addCol(lv, 5, L"站点", 90);
    addCol(lv, 6, L"错误", 160);
    ShowWindow(lv, SW_HIDE);  // 只显示当前文件那一页，避免多个列表叠在一起
    g.chunkLists.push_back(lv);
    g.tabFiles.push_back(i);
  }
  g.chunkCache.assign((size_t)n, {});
  layoutChunkPanes();
}

static void syncChunks() {
  int want = -1;
  if (g.selFile >= 0 && g.engine && (size_t)g.selFile < g.engine->fileCount()) want = findTabForFile(g.selFile);
  if (want >= (int)g.chunkLists.size()) want = -1;
  if (g.chunkCache.size() < g.chunkLists.size()) g.chunkCache.resize(g.chunkLists.size());
  if (want != g.shownChunk) {  // 只在切换文件时显示/隐藏；每帧都 ShowWindow 会闪烁
    if (g.shownChunk >= 0 && g.shownChunk < (int)g.chunkLists.size())
      ShowWindow(g.chunkLists[(size_t)g.shownChunk], SW_HIDE);
    if (want >= 0) ShowWindow(g.chunkLists[(size_t)want], SW_SHOW);
    g.shownChunk = want;
  }
  if (want < 0) {
    if (g.hLblChunks) SetWindowTextW(g.hLblChunks, L"");
    return;
  }
  HWND list = g.chunkLists[(size_t)want];
  std::vector<std::wstring>& cache = g.chunkCache[(size_t)want];
  SnapFile sf = g.engine->snapshot((size_t)g.selFile, 100000);
  // 排序：下载中 → 等待 → 失败 → 完成（同状态内按分块号，行才稳定，不会每帧乱跳）
  std::stable_sort(sf.chunks.begin(), sf.chunks.end(), [](const SnapChunk& a, const SnapChunk& b) {
    int ka = chunkRowOrder(a.state), kb = chunkRowOrder(b.state);
    if (ka != kb) return ka < kb;
    return a.index < b.index;
  });

  int rows = (int)sf.chunks.size();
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
    const SnapChunk& c = sf.chunks[(size_t)r];
    wchar_t idx[24];
    swprintf(idx, 24, L"#%02d", c.index + 1);
    const wchar_t* stt = c.state == 2 ? L"完成" : (c.state == 3 ? L"失败" : (c.state == 1 ? L"下载中" : L"等待"));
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
  if (g.hLblChunks) {
    // 名字/进度都归左侧列表，这一行只在失败或跳过时给出原因
    std::wstring lbl;
    if (!sf.error.empty() || !sf.skipReason.empty()) lbl = F(sf.skipped ? sf.skipReason : sf.error);
    SetWindowTextW(g.hLblChunks, lbl.c_str());
  }
}

// 左侧列表 / 右侧 Tab 双向同步
static void selectFile(int idx, bool fromList) {
  if (g.syncingSelection) return;
  g.syncingSelection = true;
  g.selFile = idx;
  if (!fromList && g.hFiles) {
    ListView_SetItemState(g.hFiles, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    if (idx >= 0) {
      // 只设选中、清掉 LVIS_FOCUSED：否则 ListView 会在聚焦行画一个焦点框，进度条外面套一圈很难看
      ListView_SetItemState(g.hFiles, idx, LVIS_SELECTED, LVIS_SELECTED | LVIS_FOCUSED);
      ListView_EnsureVisible(g.hFiles, idx, FALSE);
    }
  }
  int tab = findTabForFile(idx);
  if (tab >= 0 && g.hTabs) TabCtrl_SetCurSel(g.hTabs, tab);
  syncChunks();
  g.syncingSelection = false;
}

static void syncFiles() {
  if (!g.engine || !g.hFiles) return;
  size_t n = g.engine->fileCount();
  if ((size_t)ListView_GetItemCount(g.hFiles) != n) {
    ListView_DeleteAllItems(g.hFiles);
    g.fileCache.clear();
    for (size_t i = 0; i < n; ++i) {
      LVITEMW it{};
      it.mask = LVIF_TEXT | LVIF_PARAM;
      it.iItem = (int)i;
      it.lParam = (LPARAM)i;
      it.pszText = (LPWSTR)L"";
      ListView_InsertItem(g.hFiles, &it);
    }
    rebuildTabs();
    if (g.selFile < 0 || (size_t)g.selFile >= n) {
      size_t pick = 0;
      for (size_t i = 0; i < n; ++i) {
        SnapFile sf = g.engine->snapshot(i, 0);
        if (!sf.complete && !sf.skipped && !sf.failed) { pick = i; break; }
      }
      selectFile((int)pick, false);
    } else {
      selectFile(g.selFile, false);
    }
  }
  g.fileCache.resize(n * (size_t)kFileCols);
  g.fileFrac.resize(n);
  g.fileKind.resize(n);
  std::vector<int> redraw;
  for (size_t i = 0; i < n; ++i) {
    SnapFile sf = g.engine->snapshot(i, 0);  // total / completed 是引擎里的分块计数，不取分块明细
    double f = sf.size > 0 ? (double)sf.done / (double)sf.size : 0.0;
    std::wstring cells[kFileCols] = {
        F(sf.name),
        fileStatusText(sf),
        pctText(f),
        F(sf.complete || sf.skipped || sf.canceled ? "--" : u::fmtSpeed(sf.speed)),
        std::to_wstring(sf.completed) + L"/" + std::to_wstring(sf.total),
    };
    size_t k = i * (size_t)kFileCols;
    for (int col = 0; col < kFileCols; ++col) {
      if (g.fileCache[k + (size_t)col] == cells[col]) continue;
      g.fileCache[k + (size_t)col] = cells[col];
      setRow(g.hFiles, (int)i, col, cells[col]);
    }
    // “进度”列是自绘的：比例或状态变了才重画那一格（列表已开 DOUBLEBUFFER，不会闪）
    int kind = sf.failed ? 4 : (sf.skipped ? 3 : (sf.canceled ? 5 : (sf.complete ? 2 : ((sf.done > 0 || sf.hashing) ? 1 : 0))));
    float frac = (float)f;
    if (g.fileFrac[i] != frac || g.fileKind[i] != kind) {
      g.fileFrac[i] = frac;
      g.fileKind[i] = kind;
      redraw.push_back((int)i);
    }
  }
  for (int row : redraw) {
    RECT rc{};
    if (ListView_GetSubItemRect(g.hFiles, row, kColPct, LVIR_BOUNDS, &rc))
      InvalidateRect(g.hFiles, &rc, TRUE);
  }
  if (g.hLblFiles) {
    SetWindowTextW(g.hLblFiles, (L"文件列表：" + std::to_wstring(n) + L" 个（双击定位）").c_str());
  }
  bool canAct = g.running && g.selFile >= 0 && (size_t)g.selFile < n;
  if (canAct) {
    SnapFile sf = g.engine->snapshot((size_t)g.selFile, 0);
    canAct = !sf.skipped && !sf.complete && !sf.failed && !sf.canceled;
  }
  EnableWindow(g.hStopFile, canAct ? TRUE : FALSE);
  EnableWindow(g.hCancelFile, canAct ? TRUE : FALSE);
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
  s += pctShortText(frac);  // 进度条控件已经在旁边，状态行里不再拼字符进度条
  s += L"  " + F(u::fmtBytes((double)td)) + L" / " + F(u::fmtBytes((double)ts));
  s += L"  " + F(u::fmtSpeed(speed));
  s += L"  连接 " + std::to_wstring(g.engine->activeConnections());
  // “分块 已完成/总数”已在左侧文件列表按文件显示，这里不再重复一遍
  if (eta >= 0) s += L"  剩余 " + F(u::fmtDuration(eta));
  SetWindowTextW(g.hStatus, s.c_str());
  syncFiles();
  if (g.selFile >= 0) syncChunks();
}

static void setRunningUi(bool running) {
  // 下载中锁住输入相关控件；“停止”必须在下载中可点（以前被一起禁用了，等于没法停）
  HWND offWhileRunning[] = {g.hStart, g.hSpecs, g.hOut, g.hBrowse, g.hRecent, g.hClear};
  for (HWND h : offWhileRunning) EnableWindow(h, !running);
  EnableWindow(g.hStop, running);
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
  rebuildTabs();
  syncChunks();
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
    g.settingsBackup = g.st;
    lg::info("已保存配置: " + p);
  } else {
    lg::error("保存配置失败: " + p);
    MessageBoxW(g.hMain, L"保存配置失败", L"提示", MB_ICONWARNING);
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
  if (g.running) {
    MessageBoxW(g.hMain, L"下载进行中不能修改设置，请先停止。", L"提示", MB_ICONINFORMATION);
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
    autoSaveUi();
    g.settingsBackup = g.st;
  } else {
    g.st = g.settingsBackup;
    applySettingsToControls();
  }
  ShowWindow(g.hSettings, SW_HIDE);
  EnableWindow(g.hMain, TRUE);
  SetForegroundWindow(g.hMain);
}

static LRESULT CALLBACK SettingsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE: {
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
      g.hSave = mkButton(h, IDC_SAVE, L"保存设置", false);
      g.hLoad = mkButton(h, IDC_LOAD, L"载入设置", false);
      mkButton(h, IDC_SETTINGS_OK, L"确定", true);
      mkButton(h, IDC_SETTINGS_CANCEL, L"取消", false);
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

static void clearList() {
  if (g.running) return;
  g.engine.reset();
  g.reg.reset();
  g.selFile = -1;
  ListView_DeleteAllItems(g.hFiles);
  rebuildTabs();
  syncChunks();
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
  int labelH = Sc(16), rowH = Sc(24), editH = Sc(21), btnH = Sc(24);
  int bwBrowse = Sc(72), bwOpen = Sc(88), bwRecent = Sc(64);

  int y = m;
  MoveWindow(g.hLblModels, x, y, cw - 2 * x, labelH, TRUE);
  y += labelH + Sc(2);
  int specsH = Sc(56);
  MoveWindow(g.hSpecs, x, y, cw - 2 * x, specsH, TRUE);
  y += specsH + m;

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

  // 主操作按钮
  MoveWindow(g.hStart, x, y, Sc(96), btnH, TRUE);
  MoveWindow(g.hStop, x + Sc(96) + m, y, Sc(72), btnH, TRUE);
  MoveWindow(g.hClear, x + Sc(96) + m + Sc(72) + m, y, Sc(88), btnH, TRUE);
  y += btnH + m;

  // 总进度
  int barw = Sc(220);
  MoveWindow(g.hBar, x, y + Sc(3), barw, Sc(18), TRUE);
  MoveWindow(g.hStatus, x + barw + m, y, cw - x - barw - m - x, Sc(22), TRUE);
  y += Sc(26) + m;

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
  // 左侧要显示 文件/状态/进度/速度/分块 五列，分多一点宽度
  int leftW = (int)(availW * 0.44f);
  if (leftW < Sc(420)) leftW = Sc(420);
  if (leftW > availW - Sc(300)) leftW = availW - Sc(300);
  if (leftW < Sc(220)) leftW = Sc(220);
  int rx = x + leftW + m;
  int rightW = cw - x - rx;

  int fileBtnW = Sc(84);
  int fx = x + leftW - fileBtnW * 2 - m;
  // “文件”列吸收左栏多余宽度（其余列固定），窗口加宽时文件名不用被截断
  int nameW = leftW - Sc(58 + 88 + 78 + 60) - Sc(20);  // 20 留给竖直滚动条
  if (nameW < Sc(100)) nameW = Sc(100);
  SendMessageW(g.hFiles, LVM_SETCOLUMNWIDTH, (WPARAM)kColName, (LPARAM)nameW);
  MoveWindow(g.hLblFiles, x, y, fx - x - m, fileRowH, TRUE);
  MoveWindow(g.hStopFile, fx, y, fileBtnW, fileRowH, TRUE);
  MoveWindow(g.hCancelFile, fx + fileBtnW + m, y, fileBtnW, fileRowH, TRUE);
  MoveWindow(g.hFiles, x, y + fileRowH + gap, leftW, listH, TRUE);

  // 这一行只在失败/跳过时显示原因（名字与进度都归左侧列表）
  MoveWindow(g.hLblChunks, rx, y, rightW, fileRowH, TRUE);
  MoveWindow(g.hTabs, rx, y + fileRowH + gap, rightW, listH, TRUE);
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

  HWND lbls[] = {g.hLblThreads, g.hLblChunk, g.hLblMaxTime, g.hLblFilter, g.hLblToken};
  HWND edits[] = {g.hThreads, g.hChunk, g.hMaxTime, g.hFilter, g.hToken};
  int lws[] = {Sc(48), Sc(54), Sc(60), Sc(60), Sc(56)};
  int ews[] = {Sc(60), Sc(60), Sc(60), Sc(150), Sc(200)};
  for (int i = 0; i < 5; ++i) {
    int cx = x + (i % 2) * (colW + m);
    int cy = y + (i / 2) * (rowH + m);
    MoveWindow(lbls[i], cx, cy + Sc(3), lws[i], labelH, TRUE);
    int w = ews[i];
    if (cx + lws[i] + Sc(4) + w > cw - x) w = cw - x - cx - lws[i] - Sc(4);
    if (w < Sc(40)) w = Sc(40);
    MoveWindow(edits[i], cx + lws[i] + Sc(4), cy, w, editH, TRUE);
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

static void onCreate(HWND h) {
  g.hMain = h;
  g.font = guiFont();
  g.mono = monoFont();
  updateDpiScale();

  // 独立设置窗口：拥有者为主窗口，平时隐藏，由“文件 → 设置…”打开
  g.hSettings = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, L"AmdlSettingsWindowClass", L"设置",
                                WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, CW_USEDEFAULT,
                                CW_USEDEFAULT, Sc(620), Sc(290), h, nullptr, GetModuleHandleW(nullptr), nullptr);
  mkStatic(h, &g.hLblModels, IDC_LBL_MODELS, L"大模型名字（一行一个）");
  g.hSpecs = mkEdit(h, IDC_SPECS, ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN);
  SendMessageW(g.hSpecs, EM_SETLIMITTEXT, (WPARAM)200000, 0);  // 默认只有 30000 字
  SendMessageW(g.hSpecs, WM_SETFONT, (WPARAM)g.mono, TRUE);

  mkStatic(h, &g.hLblOut, IDC_LBL_OUT, L"下载目录");
  g.hOut = mkEdit(h, IDC_OUT, 0);
  g.hBrowse = mkButton(h, IDC_BROWSE, L"浏览…", false);
  g.hOpenOut = mkButton(h, IDC_OPENOUT, L"打开目录", false);
  g.hRecent = mkButton(h, IDC_RECENT, L"最近…", false);

  g.hStart = mkButton(h, IDC_START, L"开始下载", true);
  g.hStop = mkButton(h, IDC_STOP, L"停止", false);
  g.hClear = mkButton(h, IDC_CLEAR, L"清除列表", false);

  g.hBar = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD | WS_VISIBLE | PBS_SMOOTH, 0, 0, 10, 10, h,
                           (HMENU)(INT_PTR)IDC_BAR, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(g.hBar, PBM_SETRANGE32, 0, 1000);
  g.hStatus = CreateWindowExW(0, L"STATIC", L"未开始", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 10, 10, h,
                              (HMENU)(INT_PTR)IDC_STATUS, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(g.hStatus, WM_SETFONT, (WPARAM)g.font, TRUE);

  mkStatic(h, &g.hLblFiles, IDC_LBL_FILES, L"文件列表（双击定位）");
  g.hStopFile = mkButton(h, IDC_STOP_FILE, L"停止选中", false);
  g.hCancelFile = mkButton(h, IDC_CANCEL_FILE, L"取消选中", false);
  EnableWindow(g.hStopFile, FALSE);
  EnableWindow(g.hCancelFile, FALSE);
  g.hFiles = mkList(h, IDC_FILES, g.mono);
  addCol(g.hFiles, kColName, L"文件", 146);
  addCol(g.hFiles, kColStatus, L"状态", 58);
  addCol(g.hFiles, kColPct, L"进度", 88);  // 自绘：一条铺满单元格的彩色进度条（见 onFileListDraw）
  addCol(g.hFiles, kColSpeed, L"速度", 78);
  addCol(g.hFiles, kColChunks, L"分块", 60);

  mkStatic(h, &g.hLblChunks, IDC_LBL_CHUNKS, L"");
  g.hTabs = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_TABSTOP, 0, 0,
                            10, 10, h, (HMENU)(INT_PTR)IDC_TABS, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(g.hTabs, WM_SETFONT, (WPARAM)g.font, TRUE);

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
  AppendMenuW(m1, MF_STRING, IDM_SETTINGS, L"设置…");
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
  setRunningUi(false);  // 空闲时“停止”先禁用，下载中才变亮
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
      // 主界面只自动记住下载目录和模型输入；其它参数在设置窗口里确认
      bool paramEdit = code == EN_KILLFOCUS && (id == IDC_OUT || id == IDC_SPECS);
      if (paramEdit) {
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
        case IDM_SETTINGS:
          openSettings();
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
      if (IsWindow(g.hSettings) && IsWindowVisible(g.hSettings)) closeSettings(false);  // 丢弃未确认的设置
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

  WNDCLASSEXW sc = wc;
  sc.lpfnWndProc = SettingsProc;
  sc.lpszClassName = L"AmdlSettingsWindowClass";
  sc.hIcon = hSmall;
  sc.hIconSm = hSmall;
  RegisterClassExW(&sc);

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
                           WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, Sc(1025),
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
    if (g.hSettings && IsDialogMessageW(g.hSettings, &m)) continue;
    if (IsDialogMessageW(h, &m)) continue;
    TranslateMessage(&m);
    DispatchMessageW(&m);
  }
  return g.lastRc;
}
