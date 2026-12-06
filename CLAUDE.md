# CLAUDE.md

本仓库的统一代理说明在 **[`AGENTS.md`](AGENTS.md)**，请先完整阅读并遵守（构建、测试、编码与 Shell 坑、目录约定都在里面）。

最短版本（详细规则以 `AGENTS.md` 为准）：

1. 纯 C++20 + Windows 自带 API（WinHTTP / bcrypt / Win32 公共控件）。**不要引入第三方库**，不要加 .rc 界面资源或 manifest。
2. 构建：`.\build.ps1`（产出 `build\amdl.exe` 控制台版 + `build\amdlg.exe` GUI 版）；也可用 CMake。MSVC 必须 `/utf-8`。
3. 测试：`.\test-cli.ps1`、`.\test-gui.ps1`（`-InspectOnly` 只枚举控件）。改完代码必须两个都跑，并用实测数据汇报。
4. **绝不用 PowerShell 读写 `.cpp` / `.h`**（会按 GBK 破坏 UTF-8 中文注释）；含中文的 `.ps1` 必须 UTF-8 **带 BOM**。
5. PowerShell 5.1：不支持 `&&`；字符串里不要出现中文智能引号（会被当成定界符）。
6. GUI 控件 ID 只能追加不能插队（`test-gui.ps1` 有硬编码 ID 映射）；`--autostart/--exit-done` 路径下不得弹模态框。
7. 退出码约定：`0` 成功 / `1` 有失败 / `130` 已取消（可续传）。下载产物与日志写到临时目录，不写进仓库。
