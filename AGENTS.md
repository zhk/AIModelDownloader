# AGENTS.md — 给 AI 编码代理的工作说明

> 本文件是给任意 AI 代理（Claude Code / Codex / Cursor / Copilot / OpenCode 等）和跨机器接手的人看的。
> 其它入口文件：`CLAUDE.md`、`GEMINI.md`、`.cursor/rules/project.mdc`、`.github/copilot-instructions.md` 都指向本文件。
> 人类可读的功能说明见 `README.md`；编译排错见 `docs/BUILD.md`；测试细节见 `docs/TESTING.md`。

## 0. 这个项目是什么

Windows 原生 AI 大模型下载器：按 `org/仓库/文件`、`org/仓库`、`org/仓库/*.gguf`、直接 URL 四种写法，
从 HuggingFace / hf-mirror / 魔搭 ModelScope 等站点 **多线程 + 分块 + 多站点并行** 下载，支持断点续传与 sha256 校验。

- 纯 C++20，**只用 Windows 自带 API**：WinHTTP + bcrypt + Win32/公共控件。**禁止引入第三方库**（这是项目的核心约束）。
- 两个可执行文件：
  - `build\amdl.exe` — 控制台版（ANSI/VT 实时刷新界面）
  - `build\amdlg.exe` — Win32 GUI 版（原生控件，无 GUI 库；界面不用对话框模板，只有一个很小的
    `res\app.rc` 放图标与版本信息）
- 仅支持 Windows 10/11 + x64；没有 Linux/macOS 分支。

## 1. 源码地图

| 路径 | 职责 |
| --- | --- |
| `src/util.{h,cpp}` | UTF-8/宽字符转换、路径与字符串工具、原子写文件、格式化（大小/速度/时长） |
| `src/json.{h,cpp}` | 极简 JSON 解析（站点 API 用） |
| `src/http.{h,cpp}` | WinHTTP 封装：HTTPS、代理、Range、重试、流式写文件 |
| `src/log.{h,cpp}` | 线程安全日志，同时进 `download.log` 与界面（`lg::since(seq)` 供界面增量取） |
| `src/config.{h,cpp}` | `Settings` 结构 + `settings.ini` 读写（`load()` / `toText()` / `sampleText()` / `saveTo()`） |
| `src/sites.{h,cpp}` | 站点注册表：解析仓库/rev/路径 → 下载 URL；tree/search API；自定义站点（`site.*` 键） |
| `src/download.{h,cpp}` | 下载引擎 `Engine`：分块调度、多站点轮转、断点续传（`.part` + `.state`）、sha256 校验、`snapshot()` |
| `src/ui.{h,cpp}` | 控制台界面（ANSI/VT） |
| `src/main.cpp` | 控制台入口、命令行解析 |
| `src/gui.cpp` | GUI 入口 `wWinMain`、控件布局、下载线程、250ms 定时刷新 |
| `res/app.rc`、`res/app.ico`、`res/resource.h` | 图标 + 版本信息（两个 exe 共用）；`IDI_APPICON = 101` |
| `tools/make-icon.ps1` | 程序化绘制图标（GDI+），生成 `res\app.ico` |
| `build.ps1` | 主构建脚本（MSVC 优先，失败自动退回 clang++），自动 `rc` 资源 |
| `CMakeLists.txt` | 同样产出 `amdl` + `amdlg` |
| `test-gui.ps1` / `test-cli.ps1` | 自动化自检脚本（GUI / 控制台） |
| `docs/` | 截图与文档 |

## 2. 常用命令

```powershell
.\build.ps1                     # 产出 build\amdl.exe + build\amdlg.exe（MSVC 优先）
.\build.ps1 -Gui                # 只编 GUI          -ConsoleOnly 只编控制台
.\build.ps1 -Clang              # 用 clang++        -Debug 调试编译   -OutDir <目录>
.\tools\make-icon.ps1           # 重新生成 res\app.ico（改图标时）
.\test-cli.ps1                  # 控制台版回归（含下载 + sha256 + 断点续传冒烟）
.\test-gui.ps1                  # GUI 版回归（枚举控件、模拟点击、停止→续传→校验）
.\test-gui.ps1 -InspectOnly     # 枚举主窗口 + 设置窗口控件（看 ID / 类名 / 文本）
```

CMake：`cmake -S . -B build_cmake` 然后 `cmake --build build_cmake --config Release`。

自检是否编译成功（也验证图标/版本信息已链接）：

```powershell
(Get-Item build\amdlg.exe).Length
[System.Diagnostics.FileVersionInfo]::GetVersionInfo("$PWD\build\amdlg.exe").ProductName  # 应为 AIModelDownloader
```

## 3. 硬性约定（踩过坑，务必遵守）

### 3.1 文件编码

- **绝不用 PowerShell 读写 `.cpp` / `.h`**（`Set-Content`、`Out-File`、`>` 重定向都会按 GBK 破坏 UTF-8 中文注释）。
  改源码只能用文本编辑工具（edit/write/apply_patch 之类）。
- **含中文的 `.ps1` 必须是 UTF-8 带 BOM**，否则 PowerShell 5.1 按 GBK 解析，报错信息会莫名其妙（变量丢失、行号错位）。
  用 write 工具新建的 `.ps1` 记得补 BOM：
  ```powershell
  $b = [IO.File]::ReadAllBytes($f); if ($b[0] -ne 0xEF) { [IO.File]::WriteAllBytes($f, ([byte[]](239,187,191) + $b)) }
  ```
- `.md` 文件用 UTF-8（BOM 可有可无）。
- **换行符**：仓库里有 `.gitattributes`（`* text=auto eol=lf`），源码与脚本统一 LF。别用会把文件转成 CRLF 的命令
  批量改写源码（例如 `git config core.autocrlf true` 之后重新签出 + 保存）。
- MSVC 编译**必须** `/utf-8`，否则中文注释触发 C1060/C2001 之类的怪错。

### 3.2 Shell 差异

- 这里的 shell 是 **PowerShell 5.1**：不支持 `&&`（用 `;` 或分两条），需要 cmd 语法时用 `cmd /c "..."`。
- **不要在命令行字符串里写中文智能引号（“ ”）**：PowerShell 会当字符串定界符，报 `UnexpectedToken`。
- 中文输出前先 `[Console]::OutputEncoding=[Text.Encoding]::UTF8`。

### 3.3 编译细节

- GUI 版需要：`/DUNICODE /D_UNICODE`（否则 `BROWSEINFOW`、`LoadCursorW` 等会走到 ANSI 版报错）、
  链接 `winhttp bcrypt comctl32 shell32 user32 gdi32 ole32`、`/SUBSYSTEM:WINDOWS,6.00 /ENTRY:wWinMainCRTStartup`。
- 视觉样式与控件 v6：靠 `src/gui.cpp` 里的 `#pragma comment(linker, "/manifestdependency:...Common-Controls v6...")`，
  **不要新增 .manifest，也不要用对话框模板 / .rc 搭界面**。`res\app.rc` 只放图标与 `VS_VERSION_INFO`，改图标请走
  `tools\make-icon.ps1`，不要在 .rc 里加界面资源。
- `cl` 不要传 `/Fo:"dir\"`（触发 D8003）。`build.ps1` 用 `cd /d <OutDir>` + `/Fe:` 的方式绕开。
- 资源编译：`rc /fo build\app.res res\app.rc`，需要 SDK 的 `rc.exe`（`build.ps1` 会自动找 vswhere / Windows Kits）。
  PowerShell 函数里赋值脚本级变量必须用 `$script:name = ...`，否则构建函数看不到（图标曾经因此没链接）。
- 覆盖 exe 前先杀掉正在运行的 `amdl.exe` / `amdlg.exe`，否则 `LNK1104`。

### 3.4 GUI 相关

- **控件 ID 是稳定的**：`test-gui.ps1` 里硬编码了 ID 映射（主窗 1001~1019、1100、1400~1402、1420+；
  设置窗 1005~1009、1013/1014、1200~1203、1300+、1450/1451；菜单 2001~；1470 已停用但编号保留）。
  新增控件请**追加到枚举末尾**，不要插队，否则测试脚本的映射全部错位。
- **刷新不要“清空重建”**（会造成 Tab 页闪烁）：`syncChunks()` 用 `chunkRowOrder()` 排序 **下载中 → 等待 → 失败 → 完成**
  （同状态内按分块号 `stable_sort`，行不会每帧乱跳），行数不变时用 `setCell()` 只写文本变了的单元格，
  并把一帧内的写入包在 `WM_SETREDRAW FALSE/TRUE` + 一次 `RedrawWindow` 里（状态变化会让整列重排，
  一格一格刷会跳）；列表显示/隐藏只在切换文件时做一次（`g.shownChunk`）。左列表同理用 `g.fileCache`。
- **进度显示**：总进度用 `msctls_progress32`（`IDC_BAR`）；每个文件的进度画在左侧列表的“进度”列里
  （`onFileListDraw()` 处理 `NM_CUSTOMDRAW`：只画一条铺满单元格的彩色条、不写百分比数字，比例与颜色取自
  `g.fileFrac` / `g.fileKind`，只在数值变化时 `InvalidateRect` 那一格）。不要再为每个文件建进度条控件，
  也不要在状态栏/列表里用 `█░` 拼字符进度条（那是控制台版 `src/ui.cpp` 的做法）。
  自绘格注意两点：选中行**不要**填 `COLOR_HIGHLIGHT`（会在进度条四周留下一圈假边框，用淡蓝 `#D8ECFA`）；
  `CDDS_ITEMPOSTPAINT` 要自己补画该格并返回 `CDRF_SKIPDEFAULT`，`selectFile()` 只设 `LVIS_SELECTED`
  不设 `LVIS_FOCUSED`，否则 ListView 画的焦点框会套在进度条外面。
- `setRunningUi()`：下载中 `IDC_STOP` 必须 `EnableWindow(TRUE)`（曾被连带禁用导致停不下来）；
  下载中禁用的是 `IDC_START` / 输入框 / 目录框 / `浏览…` / `最近…` / `清除列表`。
- 设置窗口不能用 `CW_USEDEFAULT` 定位（会跑到显示器左上角），打开前调 `placeSettingsWindow()` 居中到主窗口。
- 主窗口与设置窗口是两个注册的窗口类：`AmdlGuiWindowClass` / `AmdlSettingsWindowClass`。
  设置窗平时隐藏，由菜单命令 `IDM_SETTINGS`（2011）显示并禁用主窗；`确定`=提交+自动保存，`取消`=还原快照。
- 主窗口下半区左侧是文件列表（`文件 / 状态 / 进度 / 速度 / 分块` 五列，`kFileCols = 5`，列号见 `enum FileCol`），
  右侧 `SysTabControl32` 每个文件一页，页内一个
  `SysListView32` 显示该文件的分块；`rebuildTabs()` 在文件数变化时重建，`selectFile()` 双向同步左侧行与 Tab。
  Tab 上方那行（`hLblChunks`）只在失败/跳过时显示原因，不重复文件名与进度。
- 主窗口初始尺寸 `Sc(1025) x Sc(740)`，`WM_GETMINMAXINFO` 里最小宽 `Sc(720)`；
  布局全部按客户区实时计算，改宽不需要动别处。列宽只有两处会自适应：左列表 `文件` 列（`layout()`）
  和分块列表 `错误` 列（`layoutChunkPanes()`）用 `LVM_SETCOLUMNWIDTH` 吸收剩余宽度，其余列固定。
- 文件列表标题行右侧的 `停止选中`/`取消选中` 调 `Engine::requestStopFile(idx, discard)`：停止保留 `.part/.state`，
  取消删除断点；只能影响选中的那一个文件，`saveStateAll()` 会跳过已取消删除的文件。
- 下载在 `std::thread` 里跑；UI 用 250ms `SetTimer` 调 `Engine::snapshot`；停止用 `std::atomic<bool> cancel` + `Engine::requestCancel()`。
- 自动化模式（`--autostart` / `--exit-done`）**不允许弹模态框**（会把脚本卡死），需要报错就走日志 + 退出码。
- 跨进程读取限制（写测试脚本时必须知道）：
  - 读不到：另一个进程的 **EDIT** 控件文本（`GetWindowTextW` 返回空）、`PBM_GETPOS`（恒 0）、UIA 找不到经典子控件。
  - 读得到：STATIC/状态栏文本、`LVM_GETITEMCOUNT`、控件类名与 ID。
  - 所以“进度条是否前进”只能靠截图（`PrintWindow(hwnd, hdc, 2)`，见 `test-gui.ps1`）。

### 3.5 约定与数据

- **退出码**：`0` 全部完成；`1` 存在失败项/无有效输入；`130` 被取消（可续传）。GUI 的退出码 = 引擎结果码。
- **断点文件**：下载目录下 `<文件名>.part` + `<文件名>.state`（JSON，记录每块状态）。删掉即从零重下。
  `.state` 里记了 `chunk` 大小，`Settings::chunkMB` **默认 64**（旧版 16），改分块大小后旧 `.state` 会被忽略并从头下载。
- **日志**：下载目录下的 `download.log`，与界面日志同源。
- **`settings.ini`**：控制台 `--init` 写出当前设置；GUI 只在目录/模型变化、开始下载、关窗时自动写回，
  参数/站点/选项在设置窗口点 `确定` 或 `保存设置` 时写回（`--config` 指定过就写那个文件，否则写 exe 同目录）。
  列表型键用 `|` 分隔：`recent_dirs`、`last_models`。
- **测试用的临时目录**：一律放系统临时目录（例如 `%TEMP%\opencode\amdl-*`），**不要把下载物、日志、exe 写进仓库**。
  `.gitignore` 已忽略 `build*/`、`*.exe`、`settings.ini`、`*.log`、`models/`。
- **许可**：MIT（`LICENSE`，Copyright (c) 2026 Zhang Kun）。`res\app.rc` 里的 `LegalCopyright` 要与之一致；
  该文件保持**纯 ASCII**（rc.exe 的代码页不可控）。版本号同时改 `FILEVERSION`/`PRODUCTVERSION` 与两处字符串，并与 `CHANGELOG.md` 对齐。

## 4. 网络测试基线（用于验证正确性，别改动）

| 目标 | 期望 sha256 |
| --- | --- |
| `Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json` | `c0382117ea329cdf097041132f6d735924b697924d6f6fc3945713e96ce87539` |
| `Qwen/Qwen2.5-0.5B-Instruct/merges.txt` | `599bab54075088774b1733fde865d5bd747cbcc7a547c5bc12610e874e26f5e3` |
| `Xenova/bert-base-uncased/onnx/model.onnx`（418 MB） | `92b66126e73e6667ef701c253d0a6be8e6709bb6a03436de226b4f64ff3cbf35` |

- 站点列表 API 偶发返回不全（同一 glob 有时 1 个文件、有时 8 个）。出现“文件数不对”先重跑或换 `-s hf-mirror` 再判断是不是代码问题。
- 测试大文件时加 `--max-time <秒>` 让程序自己停（退出码 130），再用第二次运行验证续传，避免带宽浪费。

## 5. 加功能的惯用位置

- 新站点：`src/sites.cpp` 的内置站点表 + `settings.ini` 的 `site.<id>` / `site.<id>.tree` / `site.<id>.search`（GUI 会自动多出一个勾选框）。
- 新命令行选项：`src/main.cpp`（控制台）与 `src/gui.cpp::parseCmdLine` + `CliOver` + `applyCliOverrides()`（GUI 预填，命令行优先于 ini）。
- 新设置项：`Settings` 字段 → `config.cpp::load()` 解析 → `serialize()` 输出 → `gui.cpp` 的 `applySettingsToControls()` / `readControlsToSettings()`。
- 引擎能力（例如新快照字段）：`Engine::snapshot` + `SnapFile`/`SnapChunk`，控制台 `src/ui.cpp` 与 GUI `syncFiles()/syncChunks()` 各自消费。

## 6. 完成定义（改完代码必须做的事）

1. `.\build.ps1` 两个 exe 都编译成功（尽量也过一遍 `-Clang` 与 CMake）。
2. `.\test-cli.ps1`、`.\test-gui.ps1 -PerFileTest -MultiTabTest` 通过（GUI 用例含：停止退出码 130 → 续传 → sha256 正确；
   停止选中保留断点、取消选中删除断点；多文件左侧行数与右侧 Tab 页数一致）。
3. 改了行为就更新 `README.md`（用法/选项表）与 `CHANGELOG.md`；改了界面可更新 `docs\gui-screenshot.png`。
4. 汇报时给出**实测数据**（退出码、sha256、文件大小、控件枚举结果），不要只说“应该可以”。
5. 网络相关失败先区分：站点波动 / 需要 token / 代理，再改代码。

## 7. 已知限制（别当成 bug）

- 纯文件名先查 `src/sites.cpp` 的 `kKnownRepoRules`（ComfyUI 重打包仓库名与文件名不一致，HF 仓库搜索搜不到），
  未命中才走 hf/hf-mirror 的搜索 API；ModelScope 无公开搜索。
- `--list` / `--info` 只在控制台版有，GUI 版没有。
- 只支持 HTTPS（WinHTTP）；私有/gated 仓库需 `--token`，ModelScope 登录态不支持。
- GUI 没有 ANSI 刷新界面，进度靠列表 + 日志窗格 + 状态栏。
