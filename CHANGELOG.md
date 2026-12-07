# 更新日志

格式参考 Keep a Changelog；版本号只在功能里程碑处递增。

## [未发布]

### 新增

- 纯文件名下载新增内置仓库规则：FastH3 的 `fastvideo_fasth3_8step_v2_pruned_*`、
  `fasth3_omniref_8step_pruned_*`、`fastvideo_fasth3_trim_8step_*` 直接定位到对应 ComfyUI 仓库，
  不再依赖 HF 仓库搜索（仓库名与权重文件名不一致时搜不到）；规则未命中仍走原搜索流程。
- 已知仓库的文件列表 API 全不可用时，按 `diffusion_models/` 等 ComfyUI 目录猜路径并探测直链。
- GUI 文件列表新增 `停止选中` / `取消选中`：只操作选中的那个文件，停止保留断点、取消删除 `.part/.state`，
  其它文件继续下载；输入框标题简化为“大模型名字（一行一个）”。
- `test-gui.ps1 -PerFileTest`：验证按文件停止/取消的退出码与断点文件状态。

### 变更

- GUI 界面重构：主窗口只保留模型输入、下载目录一行、开始/停止/清除、总进度、文件列表与日志；
  线程/分块/停止秒/过滤/token、站点与选项移到独立设置窗口，由 `文件 → 设置…` 打开，
  窗口内提供 `保存设置` / `载入设置` / `确定` / `取消`。
- 文件区域改为左右分栏：左侧是文件列表（状态、进度、速度、分块计数），右侧每个文件一个 Tab 页，页内显示该文件的
  详细分块（状态、进度、已下载、大小、来源站点、错误）；点击左侧行与右侧 Tab 双向同步；日志仍在最下方。
- `test-gui.ps1` 增加 `-MultiTabTest`（多文件左侧行数 = 右侧 Tab 页数）与 `-SettingsShot`（设置窗口截图）；
  截图改用 `PrintWindow`，主窗口/设置窗口控件分别枚举。
- 左侧文件列表扩到五列：`文件 / 状态 / 进度 / 速度 / 分块(已完成/总数)`，下载中每个文件的实时速度与分块数
  不用切到右侧 Tab 就能看到；左栏宽度相应加大（窗口太窄时优先保证右侧可见）。
- 同一信息只显示一次：右侧详情区标题行只留当前文件名（失败/跳过时附原因），状态栏去掉 `分块 已完成/总数`
  （已在左侧按文件显示），状态行只保留全局百分比、总大小、速度、连接数与剩余时间。
- 左侧列表的“进度”列改成自绘（`NM_CUSTOMDRAW`）：**只显示一条铺满单元格的彩色进度条**，不写百分比数字
  （蓝=下载中、绿=完成、灰=跳过、红=失败、橙=停止/取消），列表里只显示一次文件名与进度；分块列表的“进度”列只显示百分比，
  状态栏也不再拼 `█░` 字符进度条（字符进度条只保留在控制台版界面）。右侧详情区标题行不再显示文件名与进度条，
  只在失败/跳过时显示原因（`IDC_BAR_FILE` = 1470 这个控件随之停用，编号保留）。

### 修复

- 设置窗口用 `CW_USEDEFAULT` 定位，结果跑到显示器左上角；现在打开前居中到主窗口，并夹在当前显示器工作区内。
- 点“开始下载”后“停止”按钮被连带禁用（等于停不下来）；现在下载中“停止”可点，禁用的是
  “开始下载”、模型/目录输入框、`浏览…`、`最近…`、`清除列表`。
- 下载时右侧 Tab 页闪烁：分块列表每 250ms 被清空重建并反复 `ShowWindow`。现在按分块号固定行顺序
  （引擎把进行中的块排在前面，行会乱跳），行数不变时只写文本变了的单元格，显示/隐藏只在切换文件时做一次。
- 空闲状态下“停止”按钮初始是可点的（点了没作用）；现在窗口创建时就调用 `setRunningUi(false)`，
  只有下载进行中才可点。

## [1.1.0] - 2026-12-06

### 新增

- **Win32 图形界面版 `amdlg.exe`**：与控制台版共用下载引擎，原生控件（多行模型框、目录框 + `浏览…` + `打开目录`、
  线程/分块/停止秒/过滤/token、站点勾选、总进度条 + 状态栏、文件列表、分块列表（含来源站点）、日志窗格），
  菜单 `文件/下载/视图/帮助`，Per-Monitor v2 DPI 缩放，下载跑在 `std::thread`，停止用原子取消标志。
- **自动记住下载目录与模型**：目录变化 / 参数失焦 / 勾选 / 开始下载 / 关窗时自动写回 `settings.ini`；
  新增 `recent_dirs`（最近 8 个目录，`|` 分隔）与 `last_models`（上次模型）；下次启动自动回填。
  新增 `最近…` 按钮与 `文件 → 最近下载目录…` 菜单（含“清除最近记录”）。
- **HF token 保护**：只有用户在 token 框里改过时才落盘；从 `HF_TOKEN` 环境变量读到的值不会写进 `settings.ini`。
- **应用程序图标与版本信息**：`tools\make-icon.ps1` 用 GDI+ 程序化生成 `res\app.ico`（16/20/24/32/48/64/128/256），
  `res\app.rc` + `res\resource.h` 提供图标与 `VS_VERSION_INFO`；MSVC / clang / CMake 三条编译路径都会链接资源。
- **控制台 `--init` 改为写出当前设置**（含命令行覆盖值），GUI 的“保存设置”写出的也是界面上生效的值；
  新增 `Config::toText()`。
- **构建脚本支持两个目标**：`build.ps1` 一次产出 `amdl.exe` + `amdlg.exe`，新增 `-Gui` / `-ConsoleOnly` / `-OutDir`；
  `CMakeLists.txt` 拆出 `AMDL_CORE` 并新增 `amdlg`（WIN32）。
- **自测脚本**：`test-gui.ps1`（控件枚举 / 模拟点击 / 停止+续传 / 自动保存项检查 / `-InspectOnly` / `-Shot` 截图）、
  `test-cli.ps1`（帮助、`--init`、下载 + sha256、跳过、`--list`、`--info`、错误路径、`--tree`、自定义站点、`-ResumeTest`）。
- **文档**：`AGENTS.md`（跨机器 / 跨 AI 的代理工作说明）、`CLAUDE.md`、`GEMINI.md`、`.cursor/rules/project.mdc`、
  `.github/copilot-instructions.md`、`docs/BUILD.md`、`docs/TESTING.md`、本文件。
- **LICENSE**：MIT，Copyright (c) 2026 Zhang Kun；`res\app.rc` 的 `LegalCopyright` 同步，版本号升到 `1.1.0.0`。

### 修复

- `Config::saveTo` 之前固定写出默认模板，导致 GUI “保存设置”存不下界面上的实际值。
- `CMakeLists.txt` 里目标名拼错（`amd`），CMake 无法配置。
- GUI 日志窗格受 EDIT 控件默认文本上限限制 → 提高上限并在超限时裁剪开头，保证新日志始终可见。
- 解析阶段点“停止”被当成失败（退出码 1）→ 正确返回 130 并提示可续传。
- 分块列表默认无选中行 → 自动选中正在下载的文件，分块进度立即可见。
- `--autostart` / `--exit-done` 下模型为空会弹模态框（自动化脚本被卡死）→ 改为记日志并以退出码 1 结束。
- `build.ps1` 中资源路径变量在函数内赋值成了局部变量，导致图标资源其实没链接进 exe（改 `$script:`）。
- `res\app.rc` 关键字 `FILEFLAGMASK` 写法错误（应为 `FILEFLAGS`）；GUI 弹出菜单误用 Win32s 时代的
  `TrackPopupMenu` 7 参签名（改 `TrackPopupMenuEx`）。

## [1.0.0] - 2026-12-06

### 新增

- 控制台版 `amdl.exe`：多站点（hf / hf-mirror / modelscope + 自定义 `site.*`）轮转分块下载、
  多线程、断点续传（`.part` + `.state`）、站点 sha256 校验、ANSI/VT 实时界面（文件与每个分块的进度）。
- 输入形式：`org/仓库/文件`、`org/仓库`、`org/仓库/*.gguf` 通配符、直接 URL、`仓库@rev/文件`。
- 选项：`-o/-t/-c/-s/-i/-r/-f/--rev/--token/--tree/--force/--no-resume/--no-verify/--max-time/--list/--info/`
  `--init/--config/--ascii/--ui/--no-ui/--no-color/--yes/--log`；无参数时进入交互模式。
- 底层模块：`util`（UTF-8/宽字符、路径、原子写、格式化）、`json`、`http`（WinHTTP：HTTPS/Range/重试/代理）、
  `log`、`config`、`sites`、`download`（引擎与快照接口）。
- 构建：`build.ps1`（MSVC 优先，失败自动改用 clang++）与 `CMakeLists.txt`；`/MT` 静态 CRT，单文件 exe。
