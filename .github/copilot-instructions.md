# Copilot 自定义指令

本仓库的统一说明在 [`AGENTS.md`](../AGENTS.md)，请先读它。给代码补全/生成时的硬约束：

- 语言与依赖：C++20，只用 Windows 自带 API（WinHTTP、bcrypt、Win32/公共控件）。**不得引入第三方库**（含 STL 之外的任何东西），
  不得新增 `.manifest`、界面 `.rc`、`vcpkg.json`。
- 源文件编码 UTF-8，注释用中文；MSVC 编译固定带 `/utf-8`。不要在代码里依赖 `system()`、`popen()`、注册表或外部进程（打开目录用 `ShellExecuteW`）。
- 控制台前端在 `src/ui.cpp`（ANSI/VT），GUI 前端在 `src/gui.cpp`（原生控件 + 250ms 定时器读 `Engine::snapshot`），
  两者共用 `src/download.cpp` 的 `Engine`、`src/sites.cpp` 的 `SiteRegistry`、`src/log.cpp` 的 `lg::`。新功能只写一份在共用层。
- GUI 控件 ID 追加在枚举末尾（`test-gui.ps1` 有硬编码 ID 映射，不要重排）。
- 跨进程 UI 自动化读不到 EDIT 文本和 `PBM_GETPOS`，写测试脚本时改用 STATIC 文本 / `LVM_GETITEMCOUNT` / 截图。
- 错误处理：所有对外错误用中文日志（`lg::error/warn`），退出码 `0` / `1` / `130`（已取消，可续传）。
- 提交前自检：`.\build.ps1`、`.\test-cli.ps1`、`.\test-gui.ps1` 全通过。
