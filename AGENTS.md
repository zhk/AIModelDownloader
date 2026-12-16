# AGENTS.md — 给 AI 编码代理的工作说明

> 本文件是给任意 AI 代理（Claude Code / Codex / Cursor / Copilot / OpenCode 等）和跨机器接手的人看的。
> 其它入口文件：`CLAUDE.md`、`GEMINI.md`、`.cursor/rules/project.mdc`、`.github/copilot-instructions.md` 都指向本文件。
> 人类可读的功能说明见 `README.md`；编译排错见 `docs/BUILD.md`；测试细节见 `docs/TESTING.md`。

## 0. 这个项目是什么

Windows 原生 AI 大模型下载器：按 `org/仓库/文件`、`org/仓库`、`org/仓库/*.gguf`、直接 URL 四种写法，
从 HuggingFace / hf-mirror / 魔搭 ModelScope 等站点 **多线程 + 分块 + 多站点并行** 下载，支持断点续传与 sha256 校验。

- 纯 C++20，**只用 Windows 自带 API**：WinHTTP + bcrypt + Win32/公共控件。**禁止引入第三方库**（这是项目的核心约束）。
- 单个可执行文件：`build\amdlg.exe` — Win32 GUI 版（原生控件，无 GUI 库；界面不用对话框模板，只有一个很小的
  `res\app.rc` 放图标与版本信息）。**没有控制台版了**（旧的 `amdl.exe` / `src/main.cpp` / `src/ui.cpp` 已删除）；
  `--init` / `--list` / `--info` / `--help` 由 `amdlg.exe` 在不开窗口的模式下处理（见 §3.4）。
- 仅支持 Windows 10/11 + x64；没有 Linux/macOS 分支。
- 界面支持**中文 / English**（`src\i18n.cpp` 词条表 + `lang\*.ini` 覆盖，可自己加第三门语言），
  语言可在设置窗口切换、立即生效；安装包由 `make-installer.ps1` + `installer\setup.iss`（Inno Setup）生成。

## 1. 源码地图

| 路径 | 职责 |
| --- | --- |
| `src/util.{h,cpp}` | UTF-8/宽字符转换、路径与字符串工具、原子写文件、格式化（大小/速度/时长） |
| `src/json.{h,cpp}` | 极简 JSON 解析（站点 API 用） |
| `src/http.{h,cpp}` | WinHTTP 封装：HTTPS、代理、Range、重试、流式写文件 |
| `src/log.{h,cpp}` | 线程安全日志，同时进 `download.log` 与界面（`lg::since(seq)` 供界面增量取） |
| `src/config.{h,cpp}` | `Settings` 结构 + `settings.ini` 读写（`load()` / `toText()` / `sampleText()` / `saveTo()`） |
| `src/sites.{h,cpp}` | 站点注册表：解析仓库/rev/路径 → 下载 URL；tree/search API；自定义站点（`site.*` 键） |
| `src/download.{h,cpp}` | 下载引擎 `Engine`：分块调度、多站点轮转、断点续传（`.part` + `.state`）、sha256 校验与**本地台账跳过**（`sha256.txt` / `<名>.sha256.txt` / 硬链接复用）、`snapshot()`、可重入的 `run()` 与 `requeueStoppedFiles()` |
| `src/i18n.{h,cpp}` | 界面词条表（`{key, zh, en}`，唯一来源）+ `lang\<代号>.ini` 覆盖 + `detect/normalize/setLanguage/w/format/dump` |
| `src/gui.cpp` | GUI 入口 `wWinMain`、控件布局、下载线程、250ms 定时刷新、`retranslate()`（切换语言）、命令行解析与无窗口模式（`--init/--list/--info/--dump-lang`） |
| `res/app.rc`、`res/app.ico`、`res/resource.h` | 图标 + 版本信息；`IDI_APPICON = 101`；**安装包版本号也取自这里的 `FILEVERSION`** |
| `tools/make-icon.ps1` | 程序化绘制图标（GDI+），生成 `res\app.ico` |
| `build.ps1` | 主构建脚本（MSVC 优先，失败自动退回 clang++），自动 `rc` 资源 |
| `CMakeLists.txt` | 同样产出 `amdlg` |
| `test-gui.ps1` | 自动化自检脚本（GUI；`--init` 也由它生成测试配置） |
| `make-installer.ps1`、`installer/setup.iss` | 安装包：编译 → `--dump-lang` 生成 `lang\*.ini` → Inno Setup 打包（输出默认 `%TEMP%\opencode\amdl-installer`） |
| `docs/` | 截图与文档 |

## 2. 常用命令

```powershell
.\build.ps1                     # 产出 build\amdlg.exe（MSVC 优先）
.\build.ps1 -Clang              # 用 clang++        -Debug 调试编译   -OutDir <目录>
.\tools\make-icon.ps1           # 重新生成 res\app.ico（改图标时）
.\test-gui.ps1                  # GUI 回归（枚举控件、模拟点击、停止→续传→校验）
.\test-gui.ps1 -InspectOnly     # 枚举主窗口 + 设置窗口控件（看 ID / 类名 / 文本）
.\make-installer.ps1            # 编译 + 打安装包（Inno Setup；-SkipBuild 只打包，-OutDir 换输出）
build\amdlg.exe --init -o D:\models -t 12   # 命令行写 settings.ini（不开窗口）
build\amdlg.exe --list Qwen/Qwen2.5-0.5B-Instruct   # 只列文件，不下载
build\amdlg.exe --dump-lang build\lang      # 从词条表导出 lang\zh-CN.ini / lang\en-US.ini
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
  脚本里也一样：双引号字符串内部的 `“ ”` 会被当成定界符（`"  点“继续”之后"` 会断在 `“` 上，
  表达式语句里直接报 `UnexpectedToken`），单引号字符串里则没事 —— 写测试脚本时**表达式里的中文引号一律去掉**，
  用 `[继续]` 这种写法。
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
- 覆盖 exe 前先杀掉正在运行的 `amdlg.exe`，否则 `LNK1104`。

### 3.4 GUI 相关

- **控件 ID 是稳定的**：`test-gui.ps1` 里硬编码了 ID 映射（主窗 1001~1019、1100、1400~1402、1420+、1500；
  设置窗 1005~1009、1013/1014、1200~1204、1300+、1450/1451、1513/1514；任务对话框 1501~1504、1506~1510；菜单 2001~（2011 设置、2012 添加任务、2013 继续）；
  1470 已停用但编号保留，1505 也停用（原来的独立“继续”按钮，现在复用 1400）但编号保留、只当右键菜单命令号，
  1001/1010/1011/1012 是旧的模型框/开始/停止/清除，已移除但编号保留，1015/1016 是已移除的总进度条/状态栏）。
  新增控件请**追加到枚举末尾**，不要插队，否则测试脚本的映射全部错位。
- **界面文案一律走 `src\i18n.cpp` 的词条表**，`gui.cpp` 里不要再写中文界面字面量（`L"..."`）：
  取文案用 `Tr("key")`，带 `{0}` 占位符的用 `Trf("key", {…})`；返回的是 `std::map` 里的引用，
  `i18n::setLanguage()` 会清空重建，所以**每次现取、别把指针存起来**（`g.stopBtnText`/`g.summaryText`
  这类缓存要在 `retranslate()` 里清掉）。日志（`lg::`）与控制台输出**保持中文**，不要进词条表。
  加一条文案 = 在 `kTable` 里加一行 `{key, zh, en}`；漏翻时界面会直接显示 key（`w()` 的兜底），
  所以新增 key 一定把两种语言都写上。
- **`retranslate()` 只改文字、不重建窗口**：标题、菜单（`buildMainMenu()` 整条重建，命令号不变，先挂新的再删旧的）、
  statics、按钮、勾选框、`SysListView32` 列名（`fileCols/chunkCols` 的 `insert=false` 分支）、
  设置窗标签宽度（`layoutSettings()` 按 `textWidth(windowText(lbl))` 现算，英文比中文长）、
  站点勾选框（`buildSiteChecks()`，内置站点用 `site.<id>.label` 词条）、语言下拉框（`fillLangCombo()`）都要重写；
  最后 `updateFileButtons()` + `refreshProgress()`。设置窗点 `确定` 时 `closeSettings()` 比较
  `i18n::normalize(g.st.language)` 与当前 `i18n::language()`，变了才 `retranslate()`。
  **`g.fileCache` / `g.rowsPrev` 也要清**（状态列文字变了，缓存会挡住重写；清 `rowsPrev` 会强制重建左侧列表）。
- **语言来源**：`Settings::language`（`auto`/`zh-CN`/`en-US`/`lang\<代号>.ini` 的代号）→ `i18n::normalize()`
  （`auto`/空/未知 → `detect()`：`GetUserDefaultUILanguage()` 低字节 `0x04` = 中文，否则英文；仍未命中 → `zh-CN`）。
  窗口标题在 `WM_CREATE` 之前就要用，所以 `wWinMain` 先 `i18n::setLanguage(g_cli.lang.empty() ? "auto" : g_cli.lang)`，
  真正的语言由 `onCreate` 末尾的 `retranslate()` 按 ini 再校正一次。
- **`lang\*.ini` 不进仓库**：安装包与翻译用的那两份是 `amdlg.exe --dump-lang <目录>` 现导出的
  （`dump()` 从同一张表生成），所以表改了安装包就跟着变，不会各写一套。覆盖文件只认表里已有的 key，
  `lang.name` 是下拉框里的显示名；没写的 key 回退内置中文；删除文件即用回内置文案。
- **`test-gui.ps1` 的断言按中文文案写**：`New-TestIni` 一律带 `--lang zh-CN` 把 ini 钉死，
  否则在英文系统上跑会全部对不上。设置窗 / 任务窗的标题会跟语言变，**不能拿标题找窗口**，
  用 `[W]::FindByClassFor(类名, 主窗句柄)`（按类名 + 进程号）；`FindWindowW(类名, $null)` 在 PowerShell 里
  `$null` 会变成空串，找不到窗口。
- **刷新不要“清空重建”**（会造成 Tab 页闪烁）：`syncChunks()` 先把已完成（`state==2`）的分块过滤掉，
  再按 **下载中 → 等待 → 失败** 排序（同状态内按分块号 `stable_sort`，行不会每帧乱跳），行数不变时用
  `setCell()` 只写文本变了的单元格，并把一帧内的写入包在 `WM_SETREDRAW FALSE/TRUE` + 一次 `RedrawWindow`
  里（状态变化会让整列重排，一格一格刷会跳）；列表显示/隐藏只在切换文件时做一次（`g.shownChunk`）。
  左列表同理用 `g.fileCache`。右侧只显示未完成分块：完成的分块会从列表消失，行数随之减少。
- **进度显示**：主界面**没有进度条控件**（`IDC_BAR` 已移除、编号保留）；每个文件的进度画在左侧列表的“进度”列里
  （`onFileListDraw()` 处理 `NM_CUSTOMDRAW`：只画一条铺满单元格的彩色条、不写百分比数字，比例与颜色取自
  `g.fileFrac` / `g.fileKind`，只在数值变化时 `InvalidateRect` 那一格）。整体信息只有文件列表标题行（`IDC_LBL_FILES`）
  一行：整体速度 + 已完成/总大小 + 下载中/全部模型数。不要再为每个文件建进度条控件，
  也不要在列表里用 `█░` 拼字符进度条（进度条是自绘矩形，不是字符）。
  自绘格注意两点：选中行**不要**填 `COLOR_HIGHLIGHT`（会在进度条四周留下一圈假边框，用淡蓝 `#D8ECFA`）；
  `CDDS_ITEMPOSTPAINT` 要自己补画该格并返回 `CDRF_SKIPDEFAULT`，`selectFile()` 只设 `LVIS_SELECTED`
  不设 `LVIS_FOCUSED`，否则 ListView 画的焦点框会套在进度条外面。
- `setRunningUi()`：主界面已没有“开始/停止/清除”按钮，`+ 添加下载任务`（`IDC_ADD_TASK`=1500）常驻可用，
  下载中也可以追加任务；`停止`/`取消` 默认灰显，选中可操作的文件行才变亮。
- 设置窗口不能用 `CW_USEDEFAULT` 定位（会跑到显示器左上角），打开前调 `placeSettingsWindow()` 居中到主窗口。
- 三个注册的窗口类：`AmdlGuiWindowClass` / `AmdlSettingsWindowClass` / `AmdlAddTaskWindowClass`。
  设置窗平时隐藏，由菜单命令 `IDM_SETTINGS`（2011）显示并禁用主窗；`确定`=提交+自动保存，`取消`=还原快照。
  “添加下载任务”对话框（`IDM_ADD_TASK`=2012 / 按钮 1500）也是隐藏的顶层窗口，打开时禁用主窗，
  `确定并下载`（1503）= 读出多行 EDIT（1502）后立即 `addTask()`，`取消`/Esc（1504 / `IDCANCEL`）关闭。
  消息循环里要对可见的 `hTaskDlg` 调 `IsDialogMessageW()`，否则 Tab/Enter/Esc 不工作。
- **无窗口模式（`--help` / `--init` / `--list` / `--info`）**：`wWinMain` 在 `parseCmdLine()` 之后直接
  调 `runHeadless()` 返回，**不创建窗口**。`amdlg.exe` 是 `/SUBSYSTEM:WINDOWS`，从 cmd 启动时没有控制台，
  `ensureConsole()` 先 `AttachConsole(ATTACH_PARENT_PROCESS)`，再只对无效句柄 `freopen("CONOUT$")` ——
  **标准句柄已经有效（`> out.txt` 重定向）时不要 freopen**，否则重定向会被顶掉。
  `--init` 写 ini（配置文件路径：`--config` > exe 同目录 `settings.ini` > 当前目录 `settings.ini`）；
  `--list` / `--info` 直接调 `SiteRegistry`/`Resolver`/`listSiteFiles` 打印，退出码 `0/1`，参数不合法是 `2`。
  `test-gui.ps1` 用 `amdlg.exe --init` 生成测试配置，**必须 `Start-Process -Wait`**（GUI 子系统用 `&` 不会同步等待）。
- **对话框里的“检测资源”（1506）**：`startProbe()` 起一个 detached `std::thread`（`probeWorker`，
  自带 `Settings` 拷贝 + 自己的 `SiteRegistry`/`Resolver`，**不碰 `g.sessions`、不下载**），结果写进
  `shared_ptr<ProbeState>`（`items`/`logs`/`done`），跑完 `PostMessage(WM_APP_PROBE_DONE)`（`WM_APP + 3`）；
  `WndProc` 里拿 `WPARAM` 里的 `ProbeState*` 跟当前 `g_probe.get()` 比身份，**不一样就丢掉**（改了写法 /
  关过对话框的旧结果不许覆盖新的）。对话框控件：`1507` 状态行（`probeUpdateStatus()` 统一算
  `检测到 N 个文件，已勾选 M 个`）、`1508` 带勾选框的 ListView（`lParam` = `g_probe->items` 下标，
  `probeChecked()` 逐个读 `ListView_GetCheckState`）、`1509` 全选、`1510` 全不选。
  `1502` 的 `EN_CHANGE` 调 `probeDrop()`（`cancel` + 清清单 + 清 `g_probeSpecs`），`openAddTask()` 也调一次。
- **勾选结果直接当下载清单**：`closeAddTask(true)` 先判断 `fresh`（`g_probe->done` 且
  `windowText(hTaskSpecs) == g_probeSpecs`）；fresh 且勾了文件 → `addTaskPreset(specs, picked)` 写进
  `Session::preset`，`workerLoop` 开头看到 `preset` 非空就**不再解析写法**（日志 `按检测结果下载 N 个文件`）；
  fresh 但一个都没勾 → 弹提示留在对话框里；**不 fresh（没检测 / 写法改过）→ 退回老的 `addTask(specs)` 全解析** ——
  这两条路别合并，否则“不检测直接下载”的老用法会坏掉。`startProbe()` 里也要
  `u::makeDirs` + `lg::setLogFile`，否则只检测不下载时那些日志只进界面、不进 `download.log`。
  **跨进程测不出来**：`SetWindowTextW`/`GetWindowTextW` 对别的进程的 EDIT 都不生效（既不写也不读），
  `-ProbeTest` 因此用**命令行预填写法**启动 GUI。
- 多会话：每次“添加下载任务”生成一个 `Session`（`Settings` 拷贝 + `SiteRegistry` + `Engine` + `std::thread` + `cancel`），
  已有会话继续跑。界面用 `locateFile()/totalFileCount()/snapAt()` 把“全局文件序号”映射回某个会话，跨会话聚合文件列表、
  Tab、整体速度与“下载中 / 全部”计数；`workerLoop(Session*)` 完成时 `PostMessage(WM_APP_DONE, id, rc)`，`onDone()` 按 id 找会话并 join。
- 主窗口下半区左侧是文件列表（`文件 / 状态 / 进度 / 速度 / 剩余 / 分块` 六列，`kFileCols = 6`，列号见 `enum FileCol`），
  右侧 `SysTabControl32` 每个文件一页，页内一个
  `SysListView32` 显示该文件的分块（**只列未完成的块**）；`rebuildTabs()` 在文件数变化时重建，`selectFile()` 双向同步左侧行与 Tab。
  Tab 直接顶格，上方不再有提示行。
- 主窗口初始尺寸 `Sc(1075) x Sc(740)`，`WM_GETMINMAXINFO` 里最小宽 `Sc(720)`；
  布局全部按客户区实时计算，改宽不需要动别处。列宽只有两处会自适应：左列表 `文件` 列（`layout()`）
  和分块列表 `错误` 列（`layoutChunkPanes()`）用 `LVM_SETCOLUMNWIDTH` 吸收剩余宽度，其余列固定。
  左列表 `状态` 列是 `Sc(78)`（要放得下 `正在解析…` / `完成+校验`），改它必须同步 `layout()` 里
  `文件` 列那条 `leftW - Sc(78 + 64 + 84 + 56 + 56) - Sc(20)` 的减法，否则 `文件` 列宽会算错。
- 文件列表标题行右侧的 `停止`/`取消`（ID 1400/1401）调 `Engine::requestStopFile(idx, discard)`：停止保留
  `.part/.state`，取消先弹 `MB_YESNO | MB_DEFBUTTON2` 的“确认取消”框再删断点；只能影响选中的那一个文件，
  `saveStateAll()` 会跳过已取消删除的文件。右键行弹出同样的停止/继续/取消/定位菜单（`showFileMenu()`，`NM_RCLICK`）。
  **1400 是一个按钮复用两种动作**（用户明确要求：不要再单独放“继续”按钮）：`updateFileButtons()` 按选中行
  算 `canCancel` / `canResume` / `canStop = canCancel && !canResume`，`canResume` 为真时把按钮文字设成 `继续`
  （走 `g.stopBtnText` 缓存，避免每帧 `SetWindowText`），`WM_COMMAND` 的 `IDC_STOP_FILE` 分支用
  `selectedFileStalled()` 决定调 `resumeSelectedFile()` 还是 `stopSelectedFile(false)`。
  `canCancel` = 选中行且不是完成/跳过/已 `discarded`；`canResume` = `canCancel && (sf.canceled || sf.failed)`
  （断点还在就能续传）；所以“已停止”的行既能“继续”也能“取消”删断点。
  **“已停止”的行点“取消”必须真的删掉断点**：`Engine::requestStopFile()` 开头不能因为
  `f.cancelRequested` 已置位就 `return false`（用户报的 bug：按钮是亮的、确认框也弹了，但什么都没发生）；
  删 `.part/.state` 走 `Engine::discardBreakpoint()`（幂等：重复调用不会重复删/重复记日志），
  `finishFiles()` 也用同一个函数。停下的文件往往 `run()` 已经结束、`finishFiles()` 不会再跑，
  所以没有分块在写（`f.nRunning == 0`）时要**当场**删；有分块还在写就别硬删（Windows 删不掉正被打开写的文件），
  等 worker 退出后由 `finishFiles()` 收尾。**顺序**：一进函数就要把 `f.discardOnCancel = true` 置上，
  再判断 `nRunning`（以前只在“还没停止”的分支里赋值，`--max-time` 刚触发就去点“取消”时
  `finishFiles()` 看到的是 `false`，于是写下 `已停止，保留断点可续传`、断点没删 —— 实测踩过）。
  `saveStateAll()` 会跳过 `discarded` 的文件，`.state` 不会被写回来。
  删掉之后状态列变 `已取消`（`fileStatusText()` 读 `sf.discarded`），1400/1401 一起灰显；
  延迟删除是在引擎线程完成的，界面空闲那一拍要靠 `Engine::discardedFiles()`（`discardedFileCount()`）
  发现变化，再去 `refreshProgress()`，否则状态列还写着“已停止”。
  **右键菜单的“继续下载”必须用同一套判定**：以前写成 `canceled = sf.canceled || fileDiscarded(local)` 再
  `canResume = !canceled && ...`，结果“已停止”的行自己把“继续”灰掉了（用户报的 bug），要靠 `discarded`
  而不是 `canceled` 判断断点是否已删。
  `LVN_ITEMCHANGED` 里选中变化立即刷新（不等 250ms 定时刷新），取消所有选中会把 `g.selFile` 置回 -1；
  250ms 定时器在没有下载在跑时也会调一次 `updateFileButtons()`，让 1400 的文字跟着选中行变。
  **自动化脚本点“取消”后必须回答这个确认框**（找 `#32770` 标题“确认取消”，`PostMessage WM_COMMAND` + `IDYES`=6），
  见 `test-gui.ps1` 的 `Answer-Confirm`。
- **已取消（`discarded`）的行右键还能“重新开始 / 清除”**（`IDC_RESTART_FILE`=1511 / `IDC_CLEAR_FILE`=1512，
  只作命令号、不是控件；`showFileMenu()` 里按 `discarded` 决定是否可用，`WM_COMMAND` 也接了这两个编号，
  自动化脚本直接 `WM_COMMAND` 就能触发）：
  - `重新开始（清空断点重下）` → `Engine::restartFile(idx, &notes)`：删掉 `.part/.state`、复位
    `discarded/canceled/failedFlag/complete/done/nDone/nRunning` 与站点封禁表，`chunks.clear()` 后重新
    `planChunks()`（所以一定是按当前 `chunk_mb` 从头下）。会话还在正常收任务就 `pushChunksLocked()` 塞回
    当前队列；会话已停就由界面 `resumeWorkerLoop()` 再跑一遍 `run()`（同一行原地开始，不新建任务）。
    实现细节：复位前先把 `cancelRequested` 置 true 再清 `q_` 里属于它的任务，最后才清零标志、再排队 ——
    否则正在收尾的分块 worker 会把重试任务塞回队列，同一块被下发两次。`planChunks()` 失败（建不出
    `.part`）时标记回 `discarded`，用户还能清除或再试。
  - `清除（从列表移除）` → `Engine::removeFile(idx)`：只允许 `discarded` 且 `nRunning==0` 的行；`jobs_.erase()`
    之后**必须把 `q_` 里排着的任务下标一起前移**（`jobs_` 下标就是任务里的文件号，不移会下错文件），
    并 `remaining_--`；顺手清掉 `plannedOut_` 里的路径。界面把 `g.selFile` 置 -1、清 `resumeRetrySel`
    （序号整体前移，定时器不能再按旧序号找行）；**任务里一个文件都不剩时把 `Session::cleared` 置真**，
    `buildRows()` 与 `isPendingSession()` 都跳过它 —— 左侧列表里这条任务彻底消失（不再留“已取消”占位行，
    汇总行回到 `尚未添加模型`），`sessionNeedsResume()` 也排除它，不会点“继续”又把它拉出来。
  `-RestartCancelTest` 覆盖这两条路（.part 重新出现 + 1400 回到 `停止`、清除后左侧行数归 0、退出码 130）。
- **左侧列表的行号 ≠ 全局文件序号**：`App::rows` 是 `RowRef{file, sess}` 数组（`file < 0` 表示这一行是
  某个会话的“正在解析 / 解析失败 / 已取消”占位行，`sess` 是 `g.sessions` 下标），`buildRows()` 按会话顺序生成，
  `rowForFile()` / `fileAtRow()` 互查；`lParam` 存文件序号（占位行 -1），`LVN_ITEMCHANGED` / `NM_DBLCLK` /
  `showFileMenu(行号)` 都靠它。**行结构（不只是行数）变化时必须重建列表 + Tab**：`rowsEqual(g.rowsPrev, g.rows)`
  判变化，重建时要同时清 `fileCache/fileFrac/fileKind`。踩过的坑：占位行换成文件行时**行数不变**，
  只比行数会让 `lParam` 停在 -1，于是选中、停止/取消、分块 Tab 全失效（现象：列表有行但 1400 一直灰显、
  分块列表 0 行、Tab 页没建出来）。
- **解析状态写在列表里，不写在汇总行**：会话还没有文件行（`engine->fileCount()==0`）时 `isPendingSession()`
  为真，左侧列表给它一行：文件列 = 写法本身（`taskLabel()`，去掉 `#sha256`，多个写法加 ` +N`），状态列 =
  `正在解析…` / `解析失败` / `已取消`（`pendingStatusText()`），进度格用 `fileKind = 6`（淡蓝）画满格底条。
  汇总行（1028）在没有文件时只写 `已添加 N 个任务，状态见下方列表`，**不要**再写“正在解析模型…”
  （下载中途可以追加任务，那种写法会把正在下载的任务的信息盖掉）。
- **“继续”不要另起一个新任务**（`IDM_RESUME`=2013 菜单 / 右键菜单用 `IDC_RESUME`=1505 作命令号，
  1505 已不做成控件、编号保留）：直接在原 `Session` 上重跑。
  `sessionNeedsResume()` 判定（会话不在跑 + `engine->idle()` + 有 `stoppedFiles()` / `cancelled()` / `lastRc==1`），
  `resumeStoppedSessions()` / `resumeSelectedFile()` 按 `Engine::queueAccepting()`（= `running_>0 && !stopWorkers_`）
  分三种情况：① 队列还在正常收任务（同会话别的文件在下）→ 把分块塞回当前队列；② 会话已完全停下来 →
  `s->cancel=false` + 起 `resumeWorkerLoop()` 线程再跑一遍 `Engine::run()`；③ **run() 还在跑但监视循环已收摊
  （`stopWorkers_` 置位，即 `--max-time` 到点 / 点过“停止”的收尾期）→ ①②都不能做**：`requeueJobLocked()`
  会把“已停止”的标志清掉，而塞回队列的分块没人消费，那一行既不显示“已停止”也没人下载（实测踩过，
  菜单和按钮两条路都会中招）。所以 `requeueStoppedFile()/requeueStoppedFiles()` 在这种情况下直接返回
  false/0，界面走情况 ③ 的“记下意图、等收尾”分支。
  `Engine::run()` 是可重入的：开头 `running_.fetch_add(1)` + RAII 归零，并清掉 `q_/remaining_/stopWorkers_/globalMeter_`
  （`running_` 计数就是靠它区分 live/idle，`idle()` 决定排队方式）。汇总行（1028）末尾追加 `   已停止 N`；
  `stoppedFileCount()` 只用于汇总行。用过“取消”的文件 `discarded`，不会被重新排队（断点已删）。
  **界面上那一行在分块还没退出时就已经是“已停止”**（`--max-time` 到点当场置位），所以 1400 会提前亮成
  `继续`，点一下可能被 `requeueJobLocked()`（`nRunning > 0` 时拒绝）挡掉。实测 418MB + `-c 4` + 6 线程时
  收尾要 4~9 秒（分块 worker 只有 WinHTTP 同步读取之间能查 cancel，没有中断在途请求的 API），
  只重试 4 次 700ms 不够 —— `-ResumeTest` 抓到过 4 项 FAIL。现在两条兜底：情况 ① 用
  `SetTimer(kTimerResumeRetry=3, 700ms)` 一路重试（`g.resumeRetryUsed` 上限 120 次≈80 秒，
  `g.resumeRetrySel` 记当时的文件序号，用户换行就放弃，`WM_CLOSE` 要 `KillTimer`）；情况 ③ 记下
  `g.resumePendSess/Local/All`，等 `WM_APP_DONE`（run() 真的结束）由 `startSessionResume()` 自动补上那次
  “继续”，日志写“收尾完成，已自动继续”。用户中途点“停止/取消”必须 `clearResumePending()`，
  否则被取消（断点已删）的文件会被自动续传复活。别把重试写成同步循环/sleep（会把 UI 线程卡住）。
- **列表与汇总行必须同一拍更新**：引擎解析出新文件时 `workerLoop` 会 `PostMessage(WM_APP_FILES)`，
  那个分支不能只调 `syncFiles()`，要紧接着 `updateSummaryLine()`，否则会出现下面已经在下载
  （1400 都亮了、分块页都建好了）而上面还写着 `已添加 N 个任务，状态见下方列表` 的半拍状态
  （`test-gui.ps1` 的 `解析那一拍（列表里只有占位行）1400 不亮` 就是抓这个的）。
- **汇总行那一行统一由 `updateSummaryLine()` 生成**（`refreshProgress()` 调它；文字缓存在 `g.summaryText`，
  没变就不 `SetWindowTextW`，免得 250ms 定时器把那一行刷得闪）。`WM_TIMER` 里“没有下载在跑”的那一拍只调
  `updateFileButtons()`，但 `stoppedFileCount() != g.summaryStopped` 时要补一次 `updateSummaryLine()`：
  否则给“已停止”的行点了“取消”，`已停止 N` 会一直挂在屏幕上（实测踩过，`-StopCancelTest` 有断言）。
  `stopSelectedFile()` / `resumeSelectedFile()` 收尾直接调 `refreshProgress()`（它包含 `syncFiles()` →
  `updateFileButtons()`），别只调 `syncFiles()` + `syncChunks()`，那样汇总行不会立刻变。
- 下载在 `std::thread` 里跑；UI 用 250ms `SetTimer` 调 `Engine::snapshot`；单文件停止用 `FileJob::cancelRequested`，
  会话停止用 `std::atomic<bool> cancel` + `Engine::requestCancel()`。`Engine::jobs_` 会被解析线程追加、界面同时读快照，
  所以容器由 `jobsMu_` 保护（读写都要拿锁，`Jobs` 里的 `FileJob` 本身指针稳定）。
  **锁只能一层**：`addFile()` 全程持有 `jobsMu_`，它调用的哈希函数（`ensureLedger/loadKnownSha256/checkLocalSha256/
  reuseFromLedger`）绝不能再拿 `jobsMu_` —— `std::mutex` 非递归，会 `system_error` 死锁并让进程 fast-fail
  （退出码 `-1073740791`，日志只留下一行“开始”）。哈希表 `knownHash_` 用独立的 `hashMu_`，要读 `jobs_` 的
  辅助函数（`requeueJobLocked`/`pushChunksLocked`）名字里就带 `Locked`，表示调用方已持锁。
  **任何要遍历 `jobs_` 的函数都要先在 `jobsMu_` 下取一份 `FileJob*` 快照再放手**（`cancelAllJobs` /
  `workerLoop` 取任务 / `queueAll` / `saveStateAll` / `finishFiles` 都已这么写）——解析线程 `addFile()`
  会让 vector 重分配，不拿锁就是野指针。锁顺序统一 `jobsMu_ → qMu_ → f.mu`，别反向。
- 自动化模式（`--autostart` / `--exit-done`）**不允许弹模态框**（会把脚本卡死），需要报错就走日志 + 退出码。
- 跨进程读取限制（写测试脚本时必须知道）：
  - 读不到：另一个进程的 **EDIT** 控件文本（`GetWindowTextW` 返回空）、`PBM_GETPOS`（恒 0）、UIA 找不到经典子控件。
  - 读得到：STATIC 文本、`LVM_GETITEMCOUNT`、控件类名与 ID。
  - 所以“是否在下载”只能靠 STATIC 汇总行文本（`IDC_LBL_FILES`=1028）+ 截图（`PrintWindow`，见 `test-gui.ps1`）。

### 3.5 约定与数据

- **退出码**：`0` 全部完成；`1` 存在失败项/无有效输入；`130` 被取消（可续传）。GUI 的退出码 = 引擎结果码。
  无窗口模式（`--init/--list/--info`）也按这个约定：`--info` 有解析失败项时退出码 1，参数不合法（例如
  `--sha256 zz`）退出码 2。
- **断点文件**：下载目录下 `<文件名>.part` + `<文件名>.state`（JSON，记录每块状态）。删掉即从零重下。
  `.state` 里记了 `chunk` 大小，`Settings::chunkMB` **默认 512**（旧版 64 / 16），改分块大小后旧 `.state` 会被忽略并从头下载。
  文件较小时 `planChunks()` 会自动按线程数细分（`wantBlocks = threads*3`），所以调大默认值不会让小文件退化成单连接。
- **sha256 台账**（`Settings::hashSkip`，ini 键 `hash_skip = 1`，默认开）：下完一个文件就把哈希写进
  文件旁的 `<文件名>.sha256.txt` 和下载目录汇总的 `sha256.txt`（`<sha256>  <文件名>` 一行一条）。
  下载前 `ensureLedger()`（懒加载，只读台账文件，**不读 `jobs_`**）+ `scanLocalHashes()`
  （≤ `kMaxAutoHashBytes`=32MB 的本地文件现场算哈希，改过名也能认出；`kMaxLedgerHashBytes`=1GB 以上不写台账）。
  同名文件用 `checkLocalSha256()` 比对；不同名但同哈希同大小用 `reuseFromLedger()`（先 `CreateHardLinkW`，
  失败退回 `CopyFileW`；台账缺哈希时按大小补算，上限 16 个 / 8 GiB）。
  期望哈希来自写法后缀 `org/仓库/文件#<64位十六进制>`（`Engine::stripHashSpec()`，`gui.cpp::workerLoop` 要调它）、
  `--sha256 <hex>`（只对单文件写法生效，见 `Session::shaOverride`）、站点自带的 `lfs.oid` / `Sha256`。
  `--no-hash-skip` / 取消勾选设置里的“sha256 台账跳过重复”= 完全不做台账比对、也不写台账。
- **日志**：下载目录下的 `download.log`，与界面日志同源。
- **`settings.ini`**：`amdlg.exe --init` 写出当前设置（不开窗口）；GUI 在下载目录/模型变化（含“添加下载任务”开始下载）、
  关窗时自动写回，参数/站点/选项在设置窗口点 `确定` 或 `保存设置` 时写回（`--config` 指定过就写那个文件，否则写 exe 同目录）。
  列表型键用 `|` 分隔：`recent_dirs`、`last_models`。界面语言是 `language` 键（`auto` / `zh-CN` / `en-US` / 自定义代号，
  也接受别名 `lang`）；安装包在全新安装时只写这一行，让程序打开就是安装向导选的语言。
- **安装包**：`.\make-installer.ps1`（Inno Setup 6.3+ / 7，本机 `C:\Program Files\Inno Setup 7`）。
  版本号唯一来源是 `res\app.rc` 的 `FILEVERSION`；暂存目录只放 `amdlg.exe` + `--dump-lang` 现生成的两份 `lang\*.ini`，
  输出默认 `%TEMP%\opencode\amdl-installer`（**不要放进仓库**）。`installer\setup.iss` 里
  `AppId` 固定不能改（升级/卸载靠它识别）；安装/卸载用窗口类名 `AmdlGuiWindowClass` 判断程序是否在跑，
  静默模式下的提示一律用 `SuppressibleMsgBox`（普通 `MsgBox` 会把 `/VERYSILENT` 卡死等输入）。
- **测试用的临时目录**：一律放系统临时目录（例如 `%TEMP%\opencode\amdl-*`），**不要把下载物、日志、exe 写进仓库**。
  `.gitignore` 已忽略 `build*/`、`*.exe`、`settings.ini`、`*.log`、`models/`、`downloads/`。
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
- 新命令行选项：`src/gui.cpp::parseCmdLine` + `CliOver` + `applyCliOverrides()`（命令行优先于 ini）。
  无窗口模式（`--init/--list/--info`）的实现在 `runHeadless()`，新增同类选项就加在那里 + `wWinMain` 的分发。
- 新设置项：`Settings` 字段 → `config.cpp::load()` 解析 → `serialize()` 输出 → `gui.cpp` 的 `applySettingsToControls()` / `readControlsToSettings()`。
- 引擎能力（例如新快照字段）：`Engine::snapshot` + `SnapFile`/`SnapChunk`，GUI 侧由 `syncFiles()/syncChunks()` 消费。
- 哈希/跳过：写法后缀统一走 `Engine::stripHashSpec()`（`gui.cpp::workerLoop` 要调，
  拆出来的哈希覆盖到 `Resolved::sha256`）；台账读写全在 `download.cpp`（`ensureLedger/loadKnownSha256/scanLocalHashes/
  recordKnownHash/checkLocalSha256/reuseFromLedger/sidecarPathFor`），开关是 `Settings::hashSkip`（`--no-hash-skip`、
  设置窗 `IDC_OPT_HASHSKIP`=1204）。`--sha256` 走 `Session::shaOverride`。
- 任务级操作（例如“继续”）：菜单 `IDM_*` 与按钮 `IDC_*` 共用一个 `WM_COMMAND` 分支；跨会话聚合统计写在
  `stoppedFileCount()/sessionNeedsResume()` 这类小函数里，界面灰显与汇总行都读它们。同一个按钮要按选中行
  换动作/换文字时，文字变化写进缓存字段（`g.stopBtnText`）再 `SetWindowTextW`，别每帧重设。
- 左侧列表要加“不是文件”的行（例如解析占位行）：只改 `buildRows()` 的生成规则，行↔文件映射、`lParam`、
  `rowForFile()/fileAtRow()`、`rowsEqual()` 重建判定都已经在那儿，别再用“行号 == 文件序号”的假设。
- 新界面文案：**只在 `src\i18n.cpp` 的 `kTable` 里加 `{key, zh, en}`**（两种语言都要写），
  界面代码用 `Tr("key")` / `Trf("key", {…})` 取；新建控件后记得把它的文字也加进 `retranslate()`，
  否则切到英文时那一处还是旧语言。
- 新语言（翻译）：复制 `build\amdlg.exe --dump-lang` 导出的 `en-US.ini` 改成 `lang\xx-XX.ini`，
  `lang.name` 写显示名，`settings.ini` 里 `language = xx-XX`；**不用改代码、不用重新编译**，
  目录里多出的每个 `lang\*.ini` 都会自动出现在设置窗口的下拉框里。

## 6. 完成定义（改完代码必须做的事）

1. `.\build.ps1` 编译成功（尽量也过一遍 `-Clang` 与 CMake）。
2. `.\test-gui.ps1 -PerFileTest -StopCancelTest -RestartCancelTest -MultiTabTest -ResumeTest -HashSkipTest -ResolveRowTest -ProbeTest -LangTest` 通过
   （GUI 用例含：停止退出码 130 → 续传 → sha256 正确；停止保留断点、取消删除断点（脚本会自动点“确认取消”框的【是】）；
   `-StopCancelTest` 验证**已经停止的行也能“取消”**（进程还活着时断点就消失、1400/1401 灰显、汇总行的 `已停止 N` 减掉）；
   `-RestartCancelTest` 验证已取消的行右键 `重新开始`（.part 重新出现、1400 回到 `停止`）与 `清除`（文件行消失）；
   多文件左侧行数与右侧 Tab 页数一致；停止后 1400 按钮文字变 `继续`、点一下在同一行上接着下、断点还在、
   可以反复停止-继续；写法带 `#sha256` 时改名过的本地文件不再重下；`-ResolveRowTest` 验证解析期间左侧有
   “正在解析”占位行、汇总行不出现“正在解析”、解析失败退出码 1；`-ProbeTest` 验证对话框里的“检测资源 + 勾选下载”；
   `-LangTest` 验证英文界面文案（主窗/任务对话框/设置窗）+ 设置里切回中文立即生效并写回 ini）。
   418MB 大文件的中断续传由 `-ResumeTest` / 主流程（`--max-time`）覆盖，网络极快时脚本会自动把 `--max-time`
   压到 1 秒制造中断。
   `test-gui.ps1` 现在把每项检查记进 `Check`，末尾打印 `=== 结果汇总 ===`（`共 N 项检查，M 项不符合期望`），
   **任何一项 FAIL 退出码就是 1**；别把断言写成只 `Write-Host !! …` 的软提示（日志一长就看不出来）。
   主界面的“下载中”采样窗口给到 44 秒并在 `1400` 亮起 + 分块列表有条目后**立刻**去点停止
   （站点列表 API 偶尔要十几秒才解析出来，采样窗口太短会误判成“没有可停止的文件”，实测踩过）。
3. 改了行为就更新 `README.md`（用法/选项表）与 `CHANGELOG.md`；改了界面可更新 `docs\gui-screenshot.png`。
4. 改了界面文案 / 版本号时顺手打一次安装包验证：`.\make-installer.ps1`（产物在 `%TEMP%\opencode\amdl-installer`，
   **不要提交进仓库**），确认 `SETUP_OK` 与 `SHA256` 两行都有；版本号改动必须同时改 `res\app.rc` 的
   `FILEVERSION`/`PRODUCTVERSION` 与两处字符串、`CHANGELOG.md` 的版本标题。
5. 汇报时给出**实测数据**（退出码、sha256、文件大小、控件枚举结果、安装包大小），不要只说“应该可以”。
6. 网络相关失败先区分：站点波动 / 需要 token / 代理，再改代码。

## 7. 已知限制（别当成 bug）

- 纯文件名先查 `src/sites.cpp` 的 `kKnownRepoRules`（ComfyUI 重打包仓库名与文件名不一致，HF 仓库搜索搜不到），
  未命中才走 hf/hf-mirror 的搜索 API；ModelScope 无公开搜索。
- `--list` / `--info` / `--init` 由 `amdlg.exe` 的无窗口模式处理：从 cmd 启动时先 `AttachConsole(ATTACH_PARENT_PROCESS)`
  才看得到输出（双击启动没有控制台，静默）；重定向（`> out.txt`）时不会去 `freopen("CONOUT$")`。
- 只支持 HTTPS（WinHTTP）；私有/gated 仓库需 `--token`，ModelScope 登录态不支持。
- 没有控制台实时刷新界面（`amdl.exe` 已删除），进度靠 GUI 左侧列表（自绘进度条）+ 文件列表标题汇总行 + 日志窗格。
- sha256 台账只在**下载目录内**找文件，且**只有 ≤ 32MB 的新本地文件会现场算哈希**：用户手动放进来的
  大模型（几百 MB、没有台账记录）认不出来，会照样下一遍 —— 这是有意的（扫盘算哈希太慢）。
  同名文件本来就有“同大小即跳过”的旧行为兜底；台账里记过的文件（自己下过的）换名也能复用。
  硬链接要求同一卷，跨卷自动退回复制（会多占空间，日志里写“已复制本地同样的文件”）。
- “继续”只能救断点还在的文件：用过 `取消` 的文件 `.part/.state` 已删，右键 `重新开始` 会按原解析结果从零重下
  （或 `清除` 把那一行移掉）；断点没了就救不回来，不是 bug。
- 界面语言只影响界面文案：`download.log`、`--help` / `--list` / `--info` 的控制台输出仍是中文
  （脚本/测试按中文输出写断言，不随界面语言变）。
- 第三门语言（`lang\xx-XX.ini`）里**没写的词条回退成内置中文**（不是英文）：词条表的基准是中文，
  只翻你要的那几条也能用；想完整翻译就照 `--dump-lang` 导出的模板逐条补。
