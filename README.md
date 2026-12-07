# AIModelDownloader (amdl)

AI 大模型文件下载工具：按模型文件名/仓库名，从 **HuggingFace / hf-mirror / 魔搭 ModelScope** 等多个站点
**多线程 + 分块 + 多站点并行**下载到指定目录。界面实时显示每个文件、每个分块的进度与整体进度。
提供 **控制台版 `amdl.exe`** 和 **Win32 图形界面版 `amdlg.exe`** 两个可执行文件。

- 语言：纯 C++20，**只依赖 Windows 自带 API**（WinHTTP + bcrypt + Win32/公共控件），无第三方库
- 断点续传：Ctrl+C / 停止按钮 / 断线后，重新运行同一命令（或再点一次“开始下载”）即可从中断的分块继续
- 多站点轮转：7 个分块会同时从 hf / hf-mirror / modelscope 拉取，哪个快用哪个；失败自动切换站点重试
- 完整性：自动使用站点提供的 sha256 校验（HF `lfs.oid` / ModelScope `Sha256`）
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
| `docs/gui-screenshot.png` | GUI 截图 |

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
msctls_progress32），不用任何 GUI 库；界面样式靠 `#pragma comment(linker, …Common-Controls v6…)` 启用视觉样式，
支持 Per-Monitor v2 DPI 缩放。资源文件只有一个很小的 `res\app.rc`（图标 + 版本信息），图标由
`tools\make-icon.ps1` 用 GDI+ 程序化生成（`res\app.ico`，含 16/20/24/32/48/64/128/256 八种尺寸）。

界面分区：

| 区域 | 内容 |
| --- | --- |
| 大模型名字 | 一行一个；提示只写“大模型名字”，实际仍兼容 `org/仓库/文件`、仓库、`*.gguf` 通配符和直接 URL |
| 下载目录 | 主界面唯一保留的设置行：目录输入框 + `浏览…`（SHBrowseForFolder）+ `最近…`（最近用过的 8 个目录）+ `打开目录`（explorer 打开） |
| 总进度 | 进度条 + 一行**全局**状态：百分比、已下载/总大小、平均速度、活动连接数、剩余时间（每个文件的速度与分块数只在左侧列表显示，不重复一遍） |
| 左侧文件列表 | 每个文件一行：文件名、状态、**进度（一条铺满单元格的彩色进度条，不写百分比数字）**、速度、分块 `已完成/总数`；**双击一行**在资源管理器中定位；标题行右侧有 `停止选中` / `取消选中` |
| 右侧分块详情 | 每个文件一个 Tab 页；页内是该文件的分块列表：`#序号`、状态、进度百分比、已下载、大小、**来源站点**、错误原因。**行按状态排序：下载中最前 → 等待居中 → 失败 → 完成放最后面**（同状态内按分块号，行不会每帧乱跳）；Tab 上方一行只在失败/跳过时显示原因（不重复文件名与进度） |
| 日志 | 最下方的只读文本框，实时追加（与 `download.log` 同一份日志） |

参数（线程数、分块MB（默认 64MB）、停止秒、文件过滤、HF token）、站点勾选和四个选项都移到了**独立设置窗口**，由 `文件 → 设置…` 打开，
窗口居中在主窗口上（不会跑到别的显示器角上）；窗口内提供 `保存设置`、`载入设置`、`确定`、`取消`。
下载中“停止”始终可点（之前会被一起禁用）；输入框、`开始下载`、`清除列表`、`最近…`、`浏览…` 在下载中锁定。

菜单：`文件`（选择/打开下载目录、设置…、退出）、`下载`（开始、停止）、`视图`（清空日志显示）、`帮助`（关于）。

命令行选项与控制台版同名，只用于预填界面（全部可选）：

```powershell
build\amdlg.exe                                        # 直接双击启动，在界面里填
build\amdlg.exe Qwen/Qwen2.5-0.5B-Instruct --out E:\models -t 12 -c 16
build\amdlg.exe TheBloke/Llama-2-7B-Chat-GGUF --include "*.gguf" --tree   # 预填后点“开始下载”
build\amdlg.exe Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json --autostart     # 启动即开始下载
build\amdlg.exe --config D:\cfg\settings.ini                              # 用指定配置启动
```

- `--autostart`：启动后自动点“开始下载”（没有命令行模型时会自动用上“记住的上次模型”）；`--exit-done`：下载结束后自动关窗
  （退出码 = 结果码，便于脚本 / 计划任务）；两者同时用时若模型为空不会弹框，直接以退出码 1 结束
- `--out / -t / -c / -s / -i / --token / --rev / --tree / --force / --no-resume / --no-verify / --max-time`
  都会预填到设置窗口的对应控件，打开 `文件 → 设置…` 后仍可手工修改
- 点“停止”停止全部文件；在文件列表里选中某一行再点 `停止选中` 只停该文件，保留 `.part/.state` 可续传；
  点 `取消选中` 则停该文件并删除它的 `.part/.state`（其它文件不受影响）
- 关闭窗口时若仍在下载，会先取消并等待下载线程结束再退出（不会留下损坏文件）
- 自测脚本：`.\test-gui.ps1`（枚举主窗口/设置窗口控件、模拟点击开始/停止、检查 `.part/.state` 与断点续传、检查保存的设置）；
  `-PerFileTest` 验证 `停止选中`（保留断点）/ `取消选中`（删除断点）；`-MultiTabTest` 验证多文件左侧行数与右侧 Tab 页数一致

### 自动记住下载目录 / 模型（无需点“保存设置”）

界面会在这些时机自动把当前设置写回 `settings.ini`（`--config` 指定过就写那个文件，否则写 exe 同目录）：

- 用 `浏览…` 选好目录、或在目录输入框里改完离开焦点
- 模型输入框离开焦点时
- 点“开始下载”时、以及关窗退出时

线程数 / 分块MB / 停止秒 / 文件过滤 / token / 站点 / 选项这些参数，在设置窗口里点 `确定` 或 `保存设置` 时写回。

同时维护两项记录（`settings.ini` 里用 `|` 分隔）：

```ini
# 最近用过的下载目录（最多 8 个，最新的在最前）
recent_dirs = D:\models|E:\下载\models
# 上次输入的模型
last_models = Qwen/Qwen2.5-0.5B-Instruct|TheBloke/Llama-2-7B-Chat-GGUF
```

- 下次启动：下载目录自动填好；没有命令行参数时，模型输入框自动回填上次的模型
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
.\test-cli.ps1                  # 控制台版回归：帮助 / --init / 下载+sha256 / 跳过 / --list / --info / 错误路径 / --tree / 自定义站点
.\test-cli.ps1 -ResumeTest      # 额外做 418MB 大文件“中断 -> 续传 -> 校验”（耗流量）
.\test-gui.ps1                  # GUI 回归：枚举控件 / 保存设置 / 开始下载 / 停止(130) / 续传 / 自动保存项
.\test-gui.ps1 -InspectOnly     # 枚举主窗口 + 设置窗口控件（看 ID、类名、文本）
.\test-gui.ps1 -Shot gui.png    # 顺带保存主界面截图（PrintWindow）
.\test-gui.ps1 -SettingsShot settings.png -PerFileTest -MultiTabTest
                                # 设置窗口截图 + 按文件停止/取消 + 多文件 Tab 分页校验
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
```

无参数运行进入交互模式（逐项询问模型名、目录、线程数、分块大小、站点）。

### 常用选项

```
-o, --out DIR        下载目录
-t, --threads N      并发线程数（= 同时进行的分块数），默认 8
-c, --chunk-mb N     分块大小 MB，默认 64（并发连接数 = 分块数，小于 64MB 的文件只有 1 块，
                     想给中小文件更多连接就调小，例如 -c 8）
-s, --sites A,B      站点列表，默认 hf,hf-mirror,modelscope
-i, --include GLOBS  仓库/通配符下载时的文件过滤，逗号分隔
    --tree           按 仓库/路径 建子目录（默认扁平存放，同名冲突自动改目录）
    --force          覆盖已存在文件
    --no-resume      不使用断点续传
    --no-verify      不校验 sha256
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
`max_chunk_lines`、`max_time_sec`、`ascii_ui`、`ui_color`、`proxy`、`system_proxy`、`verify_tls`、`user_agent`，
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

## 测试结论（本机实测）

| 场景 | 结果 |
| --- | --- |
| 三站点分块下载 `tokenizer.json`（6.71MB / 7 块） | 完成，分块分别来自 hf、hf-mirror、modelscope |
| sha256 与 `certutil` + ModelScope API 对比 | 三者一致 `c0382117…87539` |
| 418MB `model.onnx`，105 块（`-c 4`；默认 64MB 时 7 块），3 秒中断 → 续传 | 中断 8.86MB，续传后完成并通过 sha256 校验 |
| 106MB `model_quantized.onnx`（直接文件写法） | 自动 sha256 校验通过 |
| 整仓库 + 默认过滤 / `--include "*.json"` / `--tree` | 计划正确，目录布局正确 |
| 已存在同大小文件 | 自动跳过（`--force` 覆盖） |
| 不存在的文件 | 三个站点都报告 `HTTP 404 未找到`，退出码 1 |
| 自定义站点（`site.hf2 = …`、`site.x.tree = …`） | 探测、列文件与下载均正常 |
| 仅魔搭站点下载 195MB `pytorch_model.bin`（8 分块并行） | 完成，sha256 与站点一致 |
| 直接 URL 写法 + `--ascii` 界面 | 正常 |
| 交互模式（逐项输入模型名/目录/线程/分块） | 正常 |
| cl(MSVC, `/utf-8`) / clang++ / CMake 三种编译 | 均通过（两个 exe 都生成） |
| **GUI**：主窗口 + 独立设置窗口控件 | 主窗口保留模型/目录/3 按钮/进度/左侧列表/Tab/日志；设置窗口含 5 参数 + 站点 + 4 选项 + 4 按钮；Per-Monitor v2 缩放正常 |
| **GUI**：脚本发 `WM_COMMAND` 模拟点“开始下载”“停止” | 停止后退出码 130，`.part/.state` 保留 |
| **GUI**：停止后重启续传 418MB `model.onnx`（105 块） | 续传完成，sha256 `92b66126…3cbf35` |
| **GUI**：自动记住目录/模型（不点“保存设置”） | `out_dir` / `recent_dirs` / `last_models` 自动写入；下次启动无参数也能续用（退出码 0） |
| **GUI**：换第二个目录后 `recent_dirs` | 两个目录都在，最新的在前 |
| **GUI**：设置窗口里取消勾选 hf-mirror、勾选 aifasthub → “保存设置” | `sites = hf,modelscope,aifasthub`，与勾选一致 |
| **GUI**：`--max-time 4` 自动停止 | 退出码 130，日志提示可续传 |
| **GUI**：右侧分块 Tab | 同一文件的分块分别标注 hf / hf-mirror 来源，进度独立刷新 |
| **GUI**：通配符 `Xenova/bert-base-uncased/*.onnx` | 解析出 8 个文件，左侧 8 行 / 右侧 8 个 Tab 一一对应 |
| 图标/版本信息：MSVC、clang、CMake 三种编译 | `res\app.rc` 都成功链接，标题栏/任务栏显示自定义图标，`ProductName = AIModelDownloader` |
| 一键脚本 `.\test-cli.ps1` | 20 项用例全通过（帮助 / `--init` 6 项 / 下载 + 两个 sha256 / 跳过 / `--list` / `--info` / 纯文件名定位 / 失败路径 / `--tree` / 自定义站点） |
| 一键脚本 `.\test-gui.ps1` | 退出码 0：主窗口/设置窗口控件齐全 → 保存设置 → 下载 → 停止(130) → 续传 + sha256 → 检查自动保存的 `out_dir` / `recent_dirs` / `last_models`；`-PerFileTest` 验证停止选中/取消选中，`-MultiTabTest` 验证多文件 Tab 分页 |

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

