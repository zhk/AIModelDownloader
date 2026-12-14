# AIModelDownloader (amdl)

AI 大模型文件下载工具：按模型文件名/仓库名，从 **HuggingFace / hf-mirror / 魔搭 ModelScope** 等多个站点
**多线程 + 分块 + 多站点并行**下载到指定目录。界面实时显示每个文件、每个分块的进度与整体进度。
提供 **控制台版 `amdl.exe`** 和 **Win32 图形界面版 `amdlg.exe`** 两个可执行文件。

- 语言：纯 C++20，**只依赖 Windows 自带 API**（WinHTTP + bcrypt + Win32/公共控件），无第三方库
- 断点续传：Ctrl+C / 点“停止” / 断线后，重新运行同一命令即可从中断的分块继续；图形界面**不用重新添加任务**，
  选中停下那一行，原地的 `停止` 按钮会变成 `继续`，点一下就在同一行接着下
- 多站点轮转：7 个分块会同时从 hf / hf-mirror / modelscope 拉取，哪个快用哪个；失败自动切换站点重试
- 完整性：自动使用站点提供的 sha256 校验（HF `lfs.oid` / ModelScope `Sha256`），写法后面还能挂 `#<sha256>` 手工指定
- **不重复下载同样的内容**：下载目录里的 sha256 台账（`sha256.txt` + 每个文件旁的 `<名>.sha256.txt`）先比对本地文件，
  改过名的同一份内容会直接硬链接过来而不是重新下载（默认开启，`--no-hash-skip` 可关）
- 记住上次：图形界面自动记住下载目录（最近 8 个）和上次输入的模型，下次启动直接填好
- 单文件 exe（`/MT` 静态 CRT），带图标与版本信息，可直接拷走使用

## 文档一览

| 文件 | 给谁看 |
| --- | --- |
| `README.md` | 功能与用法（本文件） |
| `AGENTS.md` | **AI 编码代理 / 换机器接手的人**：源码地图、命令、硬性约定与踩过的坑、完成定义 |
| `CLAUDE.md`、`GEMINI.md`、`.cursor/rules/project.mdc`、`.github/copilot-instructions.md` | 各家 AI 工具的入口，都指向 `AGENTS.md` |
| `docs/BUILD.md` | 环境要求、三种编译方式、常见报错对照表 |
| `docs/TESTING.md` | 自测脚本清单、退出码约定、sha256 基线、GUI 控件基线与跨进程读取限制 |
| `CHANGELOG.md` | 变更记录 |
| `LICENSE` | MIT 许可（Copyright © 2026 Zhang Kun） |
| `docs/gui-screenshot.png` | GUI 主界面截图 |
| `docs/gui-settings.png` | 独立设置窗口截图（参数 / 站点 / 选项） |
| `docs/gui-multi.png` | 多文件下载时的主界面（左侧多行 + 右侧 Tab） |

## 界面示例

```
AI 模型下载器  总进度 [████████████░░░░░░░░░░]  61.4%  962.1 MB/1.53 GB  14.2 MB/s  连接 8  分块 58/96  剩余 00:41
 下载 Qwen/Qwen2.5-0.5B-Instruct/model.safetensors [██████████░░░░░░░░░░]  52.3%  492.5 MB/942.1 MB  8.1 MB/s 分块 25/48 [hf,hf-mirror,modelscope]
   #01 [████████████████] 100.0% 16.00 MB/16.00 MB 完成 @hf
   #02 [████████████████] 100.0% 16.00 MB/16.00 MB 完成 @hf-mirror
   #03 [██████████░░░░░░]  63.1% 10.10 MB/16.00 MB 下载中 @modelscope
   … 还有 45 个分块未显示
 下载 Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json      [████████████████] 100.0% 6.71 MB/6.71 MB 2.1 MB/s 分块 7/7 [hf,hf-mirror]
   Ctrl+C 停止（已完成的分块会保存，可再次运行续传）
```

## 图形界面版（`build\amdlg.exe`）

![图形界面](docs/gui-screenshot.png)

同一个下载引擎（`sites/download/http/...`），前端换成原生 Win32 控件（EDIT / BUTTON / SysListView32 /
SysTabControl32 / SysLink），不用任何 GUI 库；每个文件的进度直接画在文件列表的“进度”列里（自绘，没有进度条控件）；
界面样式靠 `#pragma comment(linker, …Common-Controls v6…)` 启用视觉样式，
支持 Per-Monitor v2 DPI 缩放。资源文件只有一个很小的 `res\app.rc`（图标 + 版本信息），图标由
`tools\make-icon.ps1` 用 GDI+ 程序化生成（`res\app.ico`，含 16/20/24/32/48/64/128/256 八种尺寸）。

界面分区：

| 区域 | 内容 |
| --- | --- |
| 添加下载任务 | 主界面只有 `+ 添加下载任务` 一个入口：点开后弹出对话框，大模型名字一行一个（可一次填多个）。对话框里有 **`检测资源`**：不用先下载，就能把写法解析成文件清单（`文件 / 大小 / sha256`），**一个写法解析出多个文件时可以逐个勾选要下载哪些**（默认全勾，另有 `全选` / `全不选`，状态行实时显示 `检测到 N 个文件，已勾选 M 个`）；点 `确定并下载` 只下勾上的文件（日志 `按勾选的 N 个文件添加任务` / `按检测结果下载 N 个文件`）。**不点检测也没关系**，直接 `确定并下载` 就是老行为（按写法把解析出来的全下）；勾选之后又改了写法，旧清单会自动作废。下载中途也能点，新任务解析、下载都不影响正在跑的任务 |
| 下载目录 | 目录输入框 + `浏览…`（SHBrowseForFolder）+ `最近…`（最近用过的 8 个目录）+ `打开目录`（explorer 打开）；默认是 **exe 所在目录下的 `downloads`** |
| 整体信息 | 文件列表标题行一行显示：**整体速度 + 已完成大小 / 总大小 + 下载中模型数 / 全部模型数**，有停下来的文件时末尾再追加 `已停止 N`（主界面不再有进度条，也不再单独占一行状态文本；**解析状态不写在这一行**，见下一行） |
| 左侧文件列表 | 每个文件一行：文件名、状态、**进度（一条铺满单元格的彩色进度条，不写百分比数字）**、速度、**剩余时间**、分块 `已完成/总数`；任务还在解析（还没有文件行）时，这个任务自己先占一行，状态列写 `正在解析…`（解析不出来变 `解析失败`），这样中途追加的多个任务各占各的行、不会互相盖掉信息。标题行右侧是 `停止` / `取消` 两个按钮：**`停止` 会按选中行换文字**（正在下载/等待/校验中的行 = `停止`，已停止或失败且断点还在的行 = `继续`，点一下就从断点接着传），`取消` 删除断点（**会先弹确认框**；已经停止 / 失败的行也能取消，断点当时就被删掉、状态列变 `已取消`）；没有选中可操作的行时两个按钮灰显，选中后立刻变亮；也可以**右键某一行**直接 停止 / 继续 / 取消 / 定位文件；**双击一行**在资源管理器中定位 |
| 右侧分块详情 | 每个文件一个 Tab 页；页内只列出**未完成**的分块（下载中 / 等待 / 失败），已完成的分块自动从列表消失；列包括 `#序号`、状态、进度百分比、已下载、大小、**来源站点**、错误原因。**行按状态排序：下载中最前 → 等待居中 → 失败最后**（同状态内按分块号，行不会每帧乱跳） |
| 日志 | 最下方的只读文本框，实时追加（与 `download.log` 同一份日志） |

参数（线程数、分块MB（默认 64MB）、停止秒、文件过滤、HF token）、站点勾选和五个选项（断点续传、sha256 校验、按仓库建子目录、覆盖已存在文件、**sha256 台账跳过重复**）都移到了**独立设置窗口**，由 `文件 → 设置…` 打开，
窗口居中在主窗口上（不会跑到别的显示器角上）；窗口内提供 `保存设置`、`载入设置`、`确定`、`取消`。
下载进行中不能修改设置；`+ 添加下载任务` 始终可用，因此可以一边下载一边追加新任务（每个任务独立解析、独立线程、互不影响）。

![设置窗口](docs/gui-settings.png)

多个文件同时下载时（例如 `Xenova/bert-base-uncased/*.onnx` 解析出 6 个文件），左侧 6 行、右侧 6 个 Tab 一一对应：

![多文件](docs/gui-multi.png)

菜单：`文件`（选择/打开下载目录、设置…、退出）、`下载`（添加下载任务…、继续已停止/失败的任务）、`视图`（清空日志显示）、`帮助`（关于）。

命令行选项与控制台版同名，只用于预填界面（全部可选）：

```powershell
build\amdlg.exe                                        # 直接双击启动，点“添加下载任务”输入模型
build\amdlg.exe Qwen/Qwen2.5-0.5B-Instruct --out E:\models -t 12 -c 16
build\amdlg.exe TheBloke/Llama-2-7B-Chat-GGUF --include "*.gguf" --tree   # 预填任务对话框，点“确定并下载”
build\amdlg.exe Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json --autostart     # 启动即开始下载
build\amdlg.exe --config D:\cfg\settings.ini                              # 用指定配置启动
```

- `--autostart`：启动后直接把命令行里的模型加入下载任务并开始（没有命令行模型时用“记住的上次模型”）；`--exit-done`：下载结束后自动关窗
  （退出码 = 结果码，便于脚本 / 计划任务）；两者同时用时若模型为空不会弹框，直接以退出码 1 结束
- `--out / -t / -c / -s / -i / --token / --rev / --tree / --force / --no-resume / --no-verify / --max-time`
  都会预填到设置窗口的对应控件，打开 `文件 → 设置…` 后仍可手工修改（`--sha256` / `--no-hash-skip`
  是控制台专属；GUI 用设置窗口的 `sha256 台账跳过重复` 勾选框或 ini 里的 `hash_skip`）
- 每个文件单独控制：在文件列表里选中某一行再点 `停止`（保留 `.part/.state` 可续传），或点 `取消`
  删除它的 `.part/.state`（**会先弹确认框，默认按钮是“否”**）；两个按钮平时灰显，选中可操作的行才变亮；
  右键菜单提供同样两项。**已经停止 / 失败的文件照样可以 `取消`**（断点当时就被删掉、状态列变 `已取消`、
  两个按钮同时灰显），其它文件和其它批次的任务不受影响
- **停止之后不用重新添加任务**：选中停下那一行，标题行右侧那个按钮的文字就从 `停止` 变成 `继续`，
  点一下按 `.part/.state` 从断点接着传，列表里的行不重建、进度接着涨，可以反复“停止-继续”；
  选中正在下载的行时它又变回 `停止`。菜单 `下载 → 继续已停止/失败的任务` 一次继续所有停下的文件，
  右键某一行的“继续下载（从断点接着传）”只继续那一个文件。停下了多少个文件写在标题行的整体信息里
  （`已停止 N`）。用过 `取消` 的文件断点已被删除，只能重新添加任务
- 点 `继续` 的时候如果任务其实还在收尾（`停止秒` / `--max-time` 到点、或刚点过 `停止`，手上那几块数据
  还没中断下来，慢站点上要几秒到几十秒），日志会写 `任务正在收尾（分块正在中断），收尾完成后自动继续这一项`，
  收尾一结束就自动接着传，**不用再点一遍**；这期间改点别的行或点了 `停止`/`取消` 就放弃那次自动继续
- 关闭窗口时若仍在下载，会先取消所有任务并等待下载线程结束再退出（不会留下损坏文件）
- 自测脚本：`.\test-gui.ps1`（枚举主窗口/设置窗口/添加任务对话框控件、模拟新增任务、按文件停止、检查 `.part/.state` 与断点续传、检查保存的设置，
  末尾打印每一项检查的 `OK/FAIL` 与总退出码）；
  `-PerFileTest` 验证 `停止`（保留断点）/ `取消`（删除断点，含确认框自动应答）；`-StopCancelTest` 验证**已经停止的文件也能 `取消`**
  （断点在进程还活着时就被删掉、两个按钮灰显、日志 `已取消并删除断点`）；`-MultiTabTest` 验证多文件左侧行数与右侧 Tab 页数一致；
  `-ResumeTest` 验证 `停止`/`继续` 复用同一个按钮（文字来回切换、断点不丢）；`-ResolveRowTest` 验证“正在解析…”写在左侧列表那一行、
  整体信息行不写解析状态；`-ProbeTest` 验证“检测资源”：清单列出解析出来的多个文件、默认全勾、`全不选` 后点确定被拦下、
  `全选` 后按勾选建出的任务数与清单一致（日志 `按勾选的 N 个文件添加任务` / `按检测结果下载 N 个文件`）

### 自动记住下载目录 / 模型（无需点“保存设置”）

界面会在这些时机自动把当前设置写回 `settings.ini`（`--config` 指定过就写那个文件，否则写 exe 同目录）：

- 用 `浏览…` 选好目录、或在目录输入框里改完离开焦点
- 点“添加下载任务”并开始下载时、以及关窗退出时

线程数 / 分块MB / 停止秒 / 文件过滤 / token / 站点 / 选项这些参数，在设置窗口里点 `确定` 或 `保存设置` 时写回。

同时维护两项记录（`settings.ini` 里用 `|` 分隔）：

```ini
# 最近用过的下载目录（最多 8 个，最新的在最前）
recent_dirs = D:\models|E:\下载\models
# 上次输入的模型
last_models = Qwen/Qwen2.5-0.5B-Instruct|TheBloke/Llama-2-7B-Chat-GGUF
```

- 下次启动：下载目录自动填好；没有命令行参数时，“添加下载任务”对话框自动回填上次的模型
- `最近…` 按钮（和 `文件` 菜单里的“最近下载目录…”）弹出列表可直接切换目录，列表底部有“清除最近记录”
- 只有当你在设置窗口里改过 HF token 并确认时才会写入 token；
  从环境变量 `HF_TOKEN` 读到的 token 不会被写进文件（想存进文件请在设置窗口点一次“保存设置”）

## 编译

只需要 Visual Studio（MSVC）或 LLVM（clang++）+ Windows SDK：

```powershell
.\build.ps1              # 一次编译两个：build\amdl.exe（控制台）+ build\amdlg.exe（图形界面）
.\build.ps1 -Gui         # 只编译图形界面版
.\build.ps1 -ConsoleOnly # 只编译控制台版
.\build.ps1 -Clang       # 指定 clang++（默认优先 cl.exe，失败自动改用 clang++）
.\build.ps1 -Debug       # 调试编译
```

产物：`build\amdl.exe`（控制台）、`build\amdlg.exe`（GUI，`/SUBSYSTEM:WINDOWS` + `wWinMain`），两个都带图标和版本信息。

图标（`res\app.ico`，蓝色下载箭头 + 底部三段分块）由脚本程序化绘制，不需要任何图像工具：

```powershell
.\tools\make-icon.ps1                      # 重新生成 res\app.ico（16/20/24/32/48/64/128/256）
.\tools\make-icon.ps1 -PreviewDir x        # 顺便输出各尺寸 PNG，便于肉眼检查
```

`build.ps1` 会自动调用 SDK 的 `rc.exe` 把 `res\app.rc` 编成 `build\app.res` 并链接进两个 exe（找不到 `rc.exe`
时只影响图标和版本信息，功能照常编译）。

手动编译（clang++，两个目标；在“开发者命令提示符”里执行最省事）：

```
clang++ -std=c++20 -O2 -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DUNICODE -D_UNICODE -o build\amdl.exe  src\util.cpp src\json.cpp src\http.cpp src\log.cpp src\config.cpp src\sites.cpp src\download.cpp src\ui.cpp src\main.cpp build\app.res -lwinhttp -lbcrypt

clang++ -std=c++20 -O2 -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DUNICODE -D_UNICODE -o build\amdlg.exe src\util.cpp src\json.cpp src\http.cpp src\log.cpp src\config.cpp src\sites.cpp src\download.cpp src\gui.cpp build\app.res -lwinhttp -lbcrypt -lcomctl32 -lshell32 -luser32 -lgdi32 -lole32 -Xlinker /SUBSYSTEM:WINDOWS,6.00 -Xlinker /ENTRY:wWinMainCRTStartup
```

（`build\app.res` 由 `rc /fo build\app.res res\app.rc` 生成，可省略，省略后只是没有图标和版本信息。）

手动编译（MSVC cl，**必须加 `/utf-8`**，否则中文注释会被 GBK 代码页误解；GUI 版加 `/SUBSYSTEM:WINDOWS,6.00 /ENTRY:wWinMainCRTStartup`）：

```
cl /nologo /std:c++20 /EHsc /utf-8 /O2 /MT /W3 /DNDEBUG /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE ^
   /Fe:build\amdlg.exe src\gui.cpp src\util.cpp src\json.cpp src\http.cpp src\log.cpp src\config.cpp src\sites.cpp src\download.cpp build\app.res ^
   /link /SUBSYSTEM:WINDOWS,6.00 /ENTRY:wWinMainCRTStartup winhttp.lib bcrypt.lib comctl32.lib shell32.lib user32.lib gdi32.lib ole32.lib
```

CMake（会同时生成 `amdl` 与 `amdlg`）：

```powershell
cmake -S . -B build_cmake
cmake --build build_cmake --config Release
```

### 自测脚本

```powershell
.\test-cli.ps1                  # 控制台版回归：帮助 / --init / 下载+sha256 / 跳过 / --list / --info / 错误路径 / --tree / 自定义站点 / sha256 台账
.\test-cli.ps1 -ResumeTest      # 额外做 418MB 大文件“中断 -> 续传 -> 校验”（耗流量）
.\test-gui.ps1                  # GUI 回归：枚举控件 / 保存设置 / 添加任务 / 按文件停止(130) / 续传 / 自动保存项
.\test-gui.ps1 -InspectOnly     # 枚举主窗口 + 设置窗口 + 添加下载任务对话框控件（看 ID、类名、文本）
.\test-gui.ps1 -Shot gui.png    # 顺带保存主界面截图（PrintWindow）
.\test-gui.ps1 -SettingsShot settings.png -PerFileTest -MultiTabTest
                                # 设置窗口截图 + 按文件停止/取消 + 多文件 Tab 分页校验
.\test-gui.ps1 -ResumeTest -StopCancelTest -HashSkipTest
                                # 停止后 `停止` 按钮变 `继续`、点一下接着传 + 已停止的文件也能 `取消`（断点当场删）
                                # + 写法带 #sha256 时改名过的文件不重下
.\test-gui.ps1 -ResolveRowTest  # 解析中的任务在左侧列表占一行（正在解析…），整体信息行不写解析状态
.\test-gui.ps1 -ProbeTest       # 添加下载任务里“检测资源”：清单出来后可勾选，只下勾上的文件
```

两个脚本都把下载物写到系统临时目录，退出码 `0` 表示全部用例通过。细节与基线见 `docs\TESTING.md`。

## 用法（控制台版 `build\amdl.exe`）

```powershell
build\amdl.exe [选项] [模型文件...]
```

模型文件支持 4 种写法：

| 写法 | 含义 |
| --- | --- |
| `Qwen/Qwen2.5-0.5B-Instruct/model.safetensors` | 指定仓库内的文件（自动在所有站点探测） |
| `Qwen/Qwen2.5-0.5B-Instruct` | 下载整个仓库（默认只取模型与配置文件） |
| `Qwen/Qwen2.5-0.5B-Instruct/*.safetensors` | 通配符筛选仓库文件 |
| `https://...` | 任意直接下载地址（同样分块、多连接） |

任何写法后面都可以再挂一个 `#sha256`（64 位十六进制）：`org/仓库/文件#599bab…`。
这份哈希会当作“期望值”去比对本地文件与下载结果，**本地（包括改过名的）已经有同样内容的文件就不再下载**，
详见下面《跳过重复下载（sha256 台账）》。

一次给多个模型：重复写参数即可，界面会显示每个文件与总进度。

```powershell
# 单个文件，12 线程（默认 64MB 分块）
build\amdl.exe Qwen/Qwen2.5-0.5B-Instruct/model.safetensors -o E:\models -t 12

# 整个仓库里的 gguf，只用镜像站 + 魔搭
build\amdl.exe TheBloke/Llama-2-7B-Chat-GGUF --include "*.gguf" -s hf-mirror,modelscope -o D:\gguf

# 多个模型 + 总进度
build\amdl.exe Qwen/Qwen2.5-0.5B-Instruct/model.safetensors Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json -o E:\models

# 先看看仓库里有什么 / 各站点是否可用
build\amdl.exe --list  Qwen/Qwen2.5-0.5B-Instruct
build\amdl.exe --info  Qwen/Qwen2.5-0.5B-Instruct/model.safetensors

# 只给文件名：先按内置规则定位仓库（如 FastH3 重打包权重），再回退到文件名搜索
build\amdl.exe --info  fastvideo_fasth3_8step_v2_pruned_int8_convrot.safetensors

# 只下载 HuggingFace 上需要 token 的模型
build\amdl.exe meta-llama/Llama-3.2-1B --token hf_xxx     # 或设环境变量 HF_TOKEN

# 已经下过一遍（哪怕文件改过名）就不重复下载：把已知 sha256 一起写上
build\amdl.exe "Qwen/Qwen2.5-0.5B-Instruct/merges.txt#599bab54075088774b1733fde865d5bd747cbcc7a547c5bc12610e874e26f5e3" -o E:\models
build\amdl.exe Qwen/Qwen2.5-0.5B-Instruct/merges.txt --sha256 599bab54075088774b1733fde865d5bd747cbcc7a547c5bc12610e874e26f5e3 -o E:\models
```

无参数运行进入交互模式（逐项询问模型名、目录、线程数、分块大小、站点）。

### 常用选项

```
-o, --out DIR        下载目录（默认 <exe 所在目录>\downloads）
-t, --threads N      并发线程数（= 同时进行的分块数），默认 8
-c, --chunk-mb N     分块大小 MB，默认 64（并发连接数 = 分块数，小于 64MB 的文件只有 1 块，
                     想给中小文件更多连接就调小，例如 -c 8）
-s, --sites A,B      站点列表，默认 hf,hf-mirror,modelscope
-i, --include GLOBS  仓库/通配符下载时的文件过滤，逗号分隔
    --tree           按 仓库/路径 建子目录（默认扁平存放，同名冲突自动改目录）
    --force          覆盖已存在文件
    --no-resume      不使用断点续传
    --no-verify      不校验 sha256
    --sha256 H       指定期望的 sha256（64 位十六进制）：本地已有同样内容的文件就不再下载。
                     只对“这个写法只解析出一个文件”的情况生效，多文件写法请在每一项后面写 #sha256
    --no-hash-skip   关掉本地 sha256 台账比对（默认开启；关掉后只有同名同大小的文件会被跳过）
    --max-time N     N 秒后自动停止（用于定时下载，进度已保存可续传）
    --list / --info  只列文件 / 只探测站点，不下载
    --ui / --no-ui   强制/禁用刷新式界面（脚本、日志里建议 --no-ui）
    --init           写出 settings.ini（含当前设置，命令行选项会先覆盖默认值）
```

### 配置文件 `settings.ini`

```powershell
build\amdl.exe  --init                      # 在当前目录写出 settings.ini
build\amdl.exe  --init -o E:\models -t 12   # 先覆盖再写出
build\amd*.exe  --config path\to\settings.ini ...
```

GUI 版设置窗口里的“保存设置 / 载入设置”按钮读写同一个文件，写出的就是界面上当前生效的值。

关键项：`out_dir`、`threads`、`chunk_mb`、`sites`、`include`、`token`、
`max_retries`、`connect_timeout_sec`、`read_timeout_sec`、`verify_sha256`、`resume`、`skip_existing`、`tree_layout`、
`hash_skip`、`max_chunk_lines`、`max_time_sec`、`ascii_ui`、`ui_color`、`proxy`、`system_proxy`、`verify_tls`、`user_agent`，
以及自定义站点：

```ini
sites = hf-mirror,mymirror,modelscope
site.mymirror = https://my-fast-mirror.example.com/{repo}/resolve/{rev}/{path}
site.mymirror.tree = https://my-fast-mirror.example.com/api/models/{repo}/tree/{rev}?recursive=true
```

## 断点续传的文件

下载中会看到：

```
tokenizer.json.part     预分配好的完整大小，分块直接写入对应偏移
tokenizer.json.state    JSON：{size, chunk, [[分块号, 状态, 已写字节], ...]}
```

完成后自动改名为 `tokenizer.json` 并删除 `.part/.state`。
中断后重新运行相同命令：已完成的分块跳过，进行中的分块从已写入字节处继续（测试中 418MB 文件 3 秒中断后续传，最终 sha256 与站点一致）。

> `.state` 里记着 `chunk` 大小：换 `--chunk-mb` / 改 `chunk_mb` 之后旧的 `.state` 会被判定不匹配而忽略（从头下载，
> `.part` 里的预分配空间仍然复用）。默认值是 **64MB**（旧版 16MB 会让大文件出现上百个分块，界面与 `.state` 都很啰嗦）。

GUI 里点 `停止`（或填了 `停止秒` / `--max-time` 到点自动停）之后，**不需要重新添加任务**：选中停下那一行，
标题行右侧按钮的文字就变成 `继续`，点一下同一行文件还在原地、进度接着往涨（已完成的分块不会重复下载，
日志里写 `准备继续: <文件>（已完成 x/y 块）`）；这个按钮可以在 `停止` / `继续` 之间来回点。
用过 `取消` 的文件断点已被删除，只能重新添加任务。

## 跳过重复下载（sha256 台账）

同样的内容不该下一次就下一遍。默认开启的 sha256 台账做三件事：

1. **下完就记哈希**：每个文件下完（且 sha256 校验通过）后，哈希会写两处 —— 文件旁边的 `<文件名>.sha256.txt`
   和下载目录汇总的 `sha256.txt`（`<sha256>  <文件名>` 一行一条，可以直接拿去 `sha256sum -c`）。
2. **下载前先比对本地**：开始下载前会读台账、并把下载目录里的本地文件哈希补全（**≤ 32MB 的文件直接算哈希**，
   更大的只认台账 / `.sha256.txt`）。同名文件哈希一致就跳过；哈希不一致（比如站点换了版本）会重新下载并校验。
3. **改过名也算下过**：如果同一份内容在本地叫别的名字（台账里有它的哈希、大小也对得上），
   直接 `CreateHardLinkW` 硬链接过来（同卷不占空间、瞬间完成），硬链接失败退回复制；日志里写
   `跳过下载，已硬链接本地同样的文件 …\renamed.json（tokenizer.json）`。台账里没有哈希、但大小相同的本地文件，
   会补算哈希（最多 16 个 / 8 GiB）写回台账，下次直接命中。

怎么告诉程序期望的 sha256：

| 途径 | 写法 |
| --- | --- |
| 控制台写法后缀 | `org/仓库/文件#<64位十六进制>`，例：`Qwen/…/merges.txt#599bab…f5e3`（GUI 的任务输入框同样支持，一行一个） |
| 控制台选项 | `--sha256 <hex>`（只对该写法解析出的那一个文件生效） |
| 不用写哈希 | 站点自己给了 sha256（HF `lfs.oid` / ModelScope `Sha256`）时会自动利用；没给哈希的文件下完自己算一遍记进台账 |

关闭这一机制：设置窗口取消勾选 `sha256 台账跳过重复`，控制台加 `--no-hash-skip`，ini 里 `hash_skip = 0`。
关掉之后只剩“同名 + 同大小就跳过”的旧行为，也不再写台账。`--force` / `覆盖已存在文件` 无论如何都会重下。

## 测试结论（本机实测）

| 场景 | 结果 |
| --- | --- |
| 三站点分块下载 `tokenizer.json`（6.71MB / 7 块） | 完成，分块分别来自 hf、hf-mirror、modelscope |
| sha256 与 `certutil` + ModelScope API 对比 | 三者一致 `c0382117…87539` |
| 418MB `model.onnx`，105 块（`-c 4`；默认 64MB 时 7 块），3 秒中断 → 续传 | 中断 8.86MB，续传后完成并通过 sha256 校验 |
| 106MB `model_quantized.onnx`（直接文件写法） | 自动 sha256 校验通过 |
| 整仓库 + 默认过滤 / `--include "*.json"` / `--tree` | 计划正确，目录布局正确 |
| 已存在同大小文件 | 自动跳过（`--force` 覆盖） |
| **sha256 台账**：`tokenizer.json` 下完后再跑一次 | 退出码 0，日志 `已存在，跳过`，并生成 `sha256.txt` + `tokenizer.json.sha256.txt` |
| **sha256 台账**：把文件改名成 `tok-renamed.json` 再跑（写法带 `#sha256`） | 退出码 0，日志 `跳过下载，已硬链接本地同样的文件 …\tok-renamed.json`，不再产生新的 `.part` |
| **sha256 台账**：418MB 文件改名 + 删掉旁边 `.sha256.txt`（台账里有哈希） | 日志 `补算台账:` 后硬链接复用，退出码 0 |
| **sha256 台账**：写法给错误的哈希 | 退出码 1（校验不符） |
| 不存在的文件 | 三个站点都报告 `HTTP 404 未找到`，退出码 1 |
| 自定义站点（`site.hf2 = …`、`site.x.tree = …`） | 探测、列文件与下载均正常 |
| 仅魔搭站点下载 195MB `pytorch_model.bin`（8 分块并行） | 完成，sha256 与站点一致 |
| 直接 URL 写法 + `--ascii` 界面 | 正常 |
| 交互模式（逐项输入模型名/目录/线程/分块） | 正常 |
| cl(MSVC, `/utf-8`) / clang++ / CMake 三种编译 | 均通过（两个 exe 都生成） |
| **GUI**：主窗口 + 独立设置窗口控件 | 主窗口 **6** 个 Button（`浏览…` / `打开目录` / `最近…` / `+ 添加下载任务` / `停止`(选中停止行会变 `继续`) / `取消`) + 2 Edit + 3 Static + 1 ListView + 1 Tab，**已经没有独立的“继续”按钮**；设置窗口含 5 参数 + 站点勾选 + 5 选项 + 保存/载入/确定/取消；Per-Monitor v2 缩放正常 |
| **GUI**：脚本发 `WM_COMMAND` 模拟“添加下载任务 → 确定并下载” | 确定后立即开始，汇总行显示整体速度、已完成/总大小与 `下载中 x / 全部 y`；按文件停止后退出码 130，`.part/.state` 保留 |
| **GUI**：停止后重启续传 418MB `model.onnx`（105 块） | 续传完成，sha256 `92b66126…3cbf35` |
| **GUI**：自动记住目录/模型（不点“保存设置”） | `out_dir` / `recent_dirs` / `last_models` 自动写入；下次启动无参数也能续用（退出码 0） |
| **GUI**：换第二个目录后 `recent_dirs` | 两个目录都在，最新的在前 |
| **GUI**：设置窗口里取消勾选 hf-mirror、勾选 aifasthub → “保存设置” | `sites = hf,modelscope,aifasthub`，与勾选一致 |
| **GUI**：`--max-time 4` 自动停止 | 退出码 130，日志提示可续传 |
| **GUI**：停止后原地续传（`-ResumeTest`） | `--max-time 6` 停在 `22/105` 块 → 1400 的文字变成 `继续`（可用）、汇总行 `已停止 1`；点一下汇总行变回 `下载中 1`、1400 回到 `停止`、左侧还是同一行、`.part/.state` 保留、日志 `准备继续: model.onnx（已完成 22/105 块）`；再停一次 1400 又变回 `继续`（可反复），退出码 130、断点仍在 |
| **GUI**：写法带 `#sha256` + 文件改名（`-HashSkipTest`） | 退出码 0，日志含 `按填写的 sha256` 与 `跳过下载，已硬链接…`，无新增 `.part` |
| **GUI**：`sha256 台账跳过重复` 与复用按钮 | `-InspectOnly` 看到设置窗 `1204 sha256 台账跳过重复`；主窗只有 `1400 停止`（选中停下那一行后同一按钮文字变 `继续`），枚举里**不再出现 1505** |
| **GUI**：解析状态写在列表里（`-ResolveRowTest`，用一条不存在的写法） | 解析期间左侧 `LVM_GETITEMCOUNT(1017) = 1`（那一行是占位行，状态列 `正在解析…`），1028 汇总行只写 `已添加 1 个任务，状态见下方列表`、**任何一拍都不出现“正在解析”**；任务失败退出码 1，那一行留在列表里，日志写 `没有解析出可下载的文件：检查写法…`（不再提示去点“继续”） |
| **GUI**：左侧列表“剩余”列 | 下载中按每个文件自己的速度估算（如 `00:20`），完成/停止显示 `--` |
| **GUI**：右侧分块 Tab | 同一文件的分块分别标注 hf / hf-mirror 来源，进度独立刷新 |
| **GUI**：通配符 `Xenova/bert-base-uncased/*.onnx` | 解析出 6 个文件，左侧 6 行 / 右侧 6 个 Tab 一一对应 |
| **GUI**：对话框里“检测资源”再勾选（`-ProbeTest`，写法 `Xenova/bert-base-uncased/*.json`） | 点 `检测资源` 后清单 **6 行**、状态行 `检测到 6 个文件，已勾选 6 个`（默认全勾）；点 `全不选` → `已勾选 0 个`，此时点 `确定并下载` 弹提示、对话框不关、主列表 0 行；点 `全选` 回到 `已勾选 6 个`，再点 `确定并下载` → 主列表 **6 行**，日志 `按勾选的 6 个文件添加任务` + `按检测结果下载 6 个文件`，6 个 json 全部完成（`tokenizer.json` 695 KB），退出码 0 |
| 图标/版本信息：MSVC、clang、CMake 三种编译 | `res\app.rc` 都成功链接，标题栏/任务栏显示自定义图标，`ProductName = AIModelDownloader` |
| 一键脚本 `.\test-cli.ps1` | **退出码 0，46 项 `[通过]` 全部通过**：帮助（含新选项）/ `--init`（含 `hash_skip = 1`）/ 下载 + 两个 sha256（`c0382117…`、`599bab54…`）/ 再次运行跳过 / `--list` / `--info` / 纯文件名定位 / 失败路径 / `--tree` / 自定义站点 / 第 9 组台账与改名硬链接复用 / 第 9b 组 `#sha256`、`--sha256`、`--no-hash-skip` |
| 一键脚本 `.\test-cli.ps1 -ResumeTest` | 退出码 0：418MB 文件 `--max-time 4` 中断 → 退出码 130、`.part/.state` 保留 → 续传退出码 0、sha256 与基线一致 |
| 一键脚本 `.\test-gui.ps1` | **退出码 0**，末尾打印每一项检查的 `OK/FAIL` 汇总：主窗口（6 个 Button、无 1505）/ 设置窗口 / 任务对话框控件齐全（含 `1204 sha256 台账跳过重复`）→ 保存设置 → 添加任务开始下载（解析期汇总行只写 `已添加 N 个任务，状态见下方列表`）→ 停止(130) → 续传 + sha256 → 检查自动保存的 `out_dir` / `recent_dirs` / `last_models` |
| 一键脚本 `.\test-gui.ps1 -PerFileTest -StopCancelTest -MultiTabTest -ResumeTest -HashSkipTest -ResolveRowTest -ProbeTest` | **退出码 0，66 项检查全 OK**：停止保留断点 / 取消删除断点（脚本自动点“确认取消”的【是】）；已停止的行也能取消（断点当场删）；`--max-time` 停止后 `1400` 文字变 `继续` 且可用、汇总行 `已停止 1`，点一下接着下、1400 回到 `停止`、行不重建、断点还在、可反复停止-继续；左侧 6 行 = 右侧 6 个 Tab；写法带 `#sha256` 时改过名的文件走 `跳过下载，已硬链接…`（7 031 645 字节）、退出码 0、无 `.part`；解析中的写法在左侧占一行、汇总行不写“正在解析”、失败退出码 1；`检测资源` 清单 6 个 json 全勾 → `全不选` 被拦下 → `全选` 后按勾选建 6 个任务（日志 `按勾选的 6 个文件添加任务` / `按检测结果下载 6 个文件`） |

## 说明与限制

- 纯文件名先匹配内置仓库规则（FastH3 的 `*_8step_v2_pruned_*` / `fasth3_omniref_8step_pruned_*` /
  `fastvideo_fasth3_trim_8step_*`），可以直接定位到 `FastVideo/FastVideo-FastH3-Comfy` 等仓库；
  规则未命中时才走 HuggingFace 搜索 API（ModelScope 无公开搜索接口），此时纯文件名搜索只在 hf/hf-mirror 生效
- `--list` 只显示第一个可用站点的文件列表（各站点内容基本一致）
- 私有/gated 仓库需要 `--token`；魔搭私有仓库暂不支持其登录态
- 只支持 HTTPS（WinHTTP），代理默认跟随系统设置（`system_proxy = 0` 可关闭）
- GUI 版与控制台版共用同一个下载引擎，功能一致；差别是 GUI 没有 `--list / --info`（要看仓库内容请用控制台版），
  日志同时写到下载目录下的 `download.log`
- GUI 的“停止秒”对应控制台的 `--max-time`；填 0 表示不限时
- 两个 exe 都是静态 CRT（`/MT`），不依赖 VC 运行库；GUI 版靠系统 common controls v6，Windows 10/11 自带
- 自动保存写的是 `settings.ini`（exe 同目录，或 `--config` 指定的那个文件）；exe 放在只读目录时只会在日志里提示一次

## 许可

MIT License — 见 [`LICENSE`](LICENSE)。Copyright © 2026 Zhang Kun。
可自由使用、修改、再分发（包含商用），保留版权声明即可。下载的内容本身请遵守各站点的模型许可协议。

