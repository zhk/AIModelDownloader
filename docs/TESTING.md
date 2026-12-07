# 测试与验收基线

两个脚本都能反复跑，产物全部写到系统临时目录，不会污染仓库。

| 脚本 | 覆盖范围 | 是否联网 | 大概耗时 |
| --- | --- | --- | --- |
| `.\test-cli.ps1` | 控制台版：帮助 / `--init` / 下载 + sha256 / 跳过 / `--list` / `--info` / 错误路径 / `--tree` / 自定义站点 | 是（几 MB） | ~30 秒 |
| `.\test-cli.ps1 -ResumeTest` | 额外：418 MB 大文件中断 → 续传 → 校验 | 是（约 500 MB 流量） | 1~3 分钟 |
| `.\test-gui.ps1` | GUI 版：控件枚举 / 保存设置 / 开始下载 / 停止（130） / 断点续传 / 自动保存项 | 是（约 500 MB） | 1~2 分钟 |
| `.\test-gui.ps1 -InspectOnly` | 枚举主窗口 + 设置窗口控件（类名 / ID / 文本） | 否 | ~5 秒 |
| `.\test-gui.ps1 -Shot x.png` | 顺带保存主界面截图（`PrintWindow`） | 同上 | — |
| `.\test-gui.ps1 -SettingsShot s.png` | 顺带保存独立设置窗口截图 | 同上 | — |
| `.\test-gui.ps1 -PerFileTest` | 额外验证“停止选中 / 取消选中”的断点保留与删除 | 是 | ~1 分钟 |
| `.\test-gui.ps1 -MultiTabTest` | 额外验证多文件：左侧行数 = 右侧 Tab 页数 | 是 | ~1 分钟 |

## 退出码约定（脚本按此判定）

| 退出码 | 含义 |
| --- | --- |
| 0 | 全部完成（含“全部跳过”） |
| 1 | 存在失败项 / 无有效输入 |
| 2 | 命令行选项缺参数 |
| 130 | 被取消（Ctrl+C、停止按钮、`--max-time`）；`.part` + `.state` 已保存，可续传 |

## 网络基线（改了说明有问题，先查网络/站点波动）

| 目标 | 期望 sha256 | 大小 |
| --- | --- | --- |
| `Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json` | `c0382117ea329cdf097041132f6d735924b697924d6f6fc3945713e96ce87539` | 7 031 645 B |
| `Qwen/Qwen2.5-0.5B-Instruct/merges.txt` | `599bab54075088774b1733fde865d5bd747cbcc7a547c5bc12610e874e26f5e3` | 1 671 839 B |
| `Xenova/bert-base-uncased/onnx/model.onnx` | `92b66126e73e6667ef701c253d0a6be8e6709bb6a03436de226b4f64ff3cbf35` | 438 327 788 B |

校验命令：

```powershell
(certutil -hashfile <文件> SHA256 | Select-Object -Index 1) -replace ' ',''
```

## GUI 控件基线（`test-gui.ps1 -InspectOnly` 应看到）

主窗口（`AmdlGuiWindowClass`）：

```
Button x 8   Edit x 3   Static x 6   SysListView32 x 1   SysHeader32 x 1
SysTabControl32 x 1   msctls_progress32 x 1
```

设置窗口（`AmdlSettingsWindowClass`，由 `文件 → 设置…` / 菜单命令 2011 打开；平时隐藏）：

```
Button x 12（4 站点 + 4 选项 + 保存/载入/确定/取消）   Edit x 5   Static x 6
```

关键 ID（**新控件必须追加，不能插队**）：

```
主窗口：
1001 模型输入框  1002 下载目录  1003 浏览  1004 打开目录  1100 最近目录
1010 开始下载  1011 停止  1012 清除列表
1015 总进度条  1016 状态栏  1017 左侧文件列表  1019 日志窗格
1400 停止选中  1401 取消选中  1402 右侧 Tab  1420+ 每个文件的分块列表

设置窗口：
1005 线程数  1006 分块MB  1007 停止秒  1008 文件过滤  1009 token
1013 保存设置  1014 载入设置
1200~1203 断点续传/sha256/按仓库建子目录/覆盖   1300+ 站点勾选框
1450 设置-确定  1451 设置-取消

菜单：2001~（2008 = 清空日志显示，2011 = 设置…）
```

## 跨进程 UI 读取限制（写 GUI 自动化必须知道）

| 能读到 | 读不到 |
| --- | --- |
| STATIC / 状态栏文本、控件类名、控件 ID、`LVM_GETITEMCOUNT` | 另一进程 EDIT 的文本（返回空）、`PBM_GETPOS`（恒 0）、UIA 找不到经典子控件 |

所以：进度条是否前进只能靠截图（`PrintWindow(hwnd, hdc, 2)`，见 `test-gui.ps1` 的 `Save-Shot`）。
模拟点击用 `PostMessageW(hwnd, WM_COMMAND, id, 0)`（发给顶层窗口即可）。

## 手动 GUI 冒烟清单

1. 启动 `build\amdlg.exe`（无参数）→ 应回填上次的模型与目录（第一次运行时为空/默认 `models`）
2. `浏览…` 选一个新目录 → 立刻看 `settings.ini`：`out_dir`、`recent_dirs` 已更新（无需点“保存设置”）
3. `最近…` → 列出最近目录，可切换；底部“清除最近记录”可清空
4. `文件 → 设置…` → 确认参数/站点/选项都在独立窗口，改完点“确定”生效，点“取消”还原
5. 输入 `Xenova/bert-base-uncased/*.onnx` → 左侧文件列表出现多行，右侧 Tab 每页对应一个文件的分块（不同分块来源站点不同）
6. 下载中点“停止” → 日志提示可续传；下载目录留 `.part` + `.state`；再点“开始下载”应从断点继续（日志显示跳过已完成块）
7. 双击左侧文件列表某一行 → 资源管理器定位到该文件；选中行后右侧自动切到对应 Tab
8. 下载中点 `停止选中` / `取消选中` → 只影响该文件（前者保留断点，后者删除断点）
9. 下载结束（或 `--max-time 4`）→ 状态栏/日志给出结果；窗口关闭后进程退出码符合上表

## 判定“是不是 bug”的顺序

1. 换站点重跑（`-s hf-mirror` 或 GUI 只勾 hf-mirror）：站点 tree 列表偶发返回不全
2. 看 `download.log` 第一处 `错误`/`警告` 行，通常已写明原因（404 / 401 需要 token / 代理失败 / 校验不匹配）
3. 确认不是本地因素：代理、杀毒、只读目录（`settings.ini` 写不进去会在日志里提示一次）
