# GEMINI.md

本仓库的统一代理说明在 **[`AGENTS.md`](AGENTS.md)**，请先完整阅读并遵守。其它入口：`CLAUDE.md`、
`.cursor/rules/project.mdc`、`.github/copilot-instructions.md`。

必须记住的 5 条：

1. 只用 C++20 + Windows 自带 API（WinHTTP / bcrypt / Win32 公共控件），**不得引入第三方库**。
2. 构建 `.\build.ps1`（`build\amdl.exe` 控制台 + `build\amdlg.exe` GUI），MSVC 必须 `/utf-8`；测试 `.\test-cli.ps1`、`.\test-gui.ps1`。
3. **不要用 Shell 命令读写 `.cpp` / `.h`**（PowerShell 按 GBK 破坏 UTF-8 中文注释）；含中文的 `.ps1` 必须 UTF-8 带 BOM。
4. PowerShell 5.1：不支持 `&&`；命令行字符串里不要出现中文智能引号。
5. 汇报必须带实测数据（退出码 0/1/130、sha256、文件大小、控件枚举），网络失败先区分站点波动 / token / 代理。
