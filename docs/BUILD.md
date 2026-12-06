# 编译与环境（换机器时看这份）

项目零第三方依赖，只要 Windows 上有 C++20 编译器 + Windows SDK 就能编译。

## 1. 需要什么

| 项目 | 要求 | 说明 |
| --- | --- | --- |
| 操作系统 | Windows 10 / 11 x64 | 运行与编译都是 |
| 编译器（任选其一） | Visual Studio 2019+（“使用 C++ 的桌面开发”工作负载）或 LLVM/clang 14+ | `build.ps1` 会先找 MSVC（vswhere 定位 `vcvars64.bat`），失败自动改用 `clang++` |
| Windows SDK | 10.0.19041+ | 提供 `winhttp.lib`、`bcrypt.lib`、`comctl32.lib` 与 `rc.exe` |
| CMake（可选） | ≥ 3.16 | 只用 CMake 时才需要 |
| PowerShell | 5.1 或 7.x | 构建与自测脚本 |

不需要：vcpkg、Python、Node、任何 GUI 框架、任何网络库（用系统 WinHTTP）。

## 2. 新机器上手（三步）

```powershell
git clone <本仓库> ; cd AIModelDownloader
.\build.ps1                                  # 或 .\build.ps1 -Clang
.\build.ps1 | Out-Null; .\test-cli.ps1       # 冒烟（会联网下载几 MB）
```

只想编 GUI 版：`.\build.ps1 -Gui`。输出目录改到别处：`.\build.ps1 -OutDir D:\out`。

## 3. 三种编译方式

```powershell
# A. 脚本（推荐，MSVC 优先，自动 rc 资源）
.\build.ps1 [-Gui] [-ConsoleOnly] [-Clang] [-Debug] [-OutDir <目录>]

# B. CMake
cmake -S . -B build_cmake
cmake --build build_cmake --config Release    # 产物在 build_cmake\Release\

# C. 手写命令（见 README.md「编译」一节）
```

关键编译期定义：

- 两个目标都要：`WIN32_LEAN_AND_MEAN`、`NOMINMAX`、`UNICODE`、`_UNICODE`；MSVC 还要 `/utf-8`、`/MT`、`/EHsc`
- 链接库：`winhttp` `bcrypt`（共用）+ `comctl32` `shell32` `user32` `gdi32` `ole32`（GUI）
- GUI 链接选项：`/SUBSYSTEM:WINDOWS,6.00 /ENTRY:wWinMainCRTStartup`

## 4. 图标与版本信息

```powershell
.\tools\make-icon.ps1                    # 重新生成 res\app.ico（16~256 全尺寸，纯 GDI+ 绘制）
.\tools\make-icon.ps1 -PreviewDir out    # 顺便输出 PNG 便于肉眼检查
```

- `res\app.rc` 引用 `res\resource.h`（`IDI_APPICON = 101`），内含图标 + `VS_VERSION_INFO`
- `build.ps1` 会用 SDK 的 `rc.exe` 编出 `build\app.res` 并传给链接器；CMake 里由 `enable_language(RC)` 处理
- 验证是否链接成功：

```powershell
[System.Diagnostics.FileVersionInfo]::GetVersionInfo("$PWD\build\amdlg.exe").ProductName   # AIModelDownloader
```

找不到 `rc.exe` 时只会没有图标/版本信息，功能照常编译。

## 5. 常见报错对照表

| 现象 | 原因 | 处理 |
| --- | --- | --- |
| 中文注释处报 C2001 / C1060 / 怪异的语法错 | 没加 `/utf-8`（源码按 GBK 解析） | 用 `build.ps1`；手写命令务必带 `/utf-8` |
| 源文件里的中文变成乱码且不可逆 | 用 PowerShell `Set-Content`/`Out-File`/`>` 改过源码 | 只能从 git 恢复；以后只用文本编辑工具改源码 |
| `.ps1` 报语法错、变量莫名丢失、行号错位 | 含中文的 `.ps1` 缺 UTF-8 BOM | 补 BOM：`$b=[IO.File]::ReadAllBytes($f); if($b[0] -ne 0xEF){[IO.File]::WriteAllBytes($f,([byte[]](239,187,191)+$b))}` |
| `fatal error RC1015: cannot open include file 'winver.h'` | `rc.exe` 没在 vcvars 环境里跑 | 用 `build.ps1`（会自动带 vcvars），或先执行 `vcvars64.bat` |
| `error RC2104: undefined keyword 'FILEFLAGMASK'` | `VERSIONINFO` 关键字写错 | 应为 `FILEFLAGS` |
| `LNK1104: 无法打开 build\amdl.exe` | 目标 exe 正在运行 | `Get-Process amdl,amdlg \| Stop-Process -Force` 后重编 |
| `D8003` cl 命令行语法错误 | 传了 `/Fo:"目录\"` | 先 `cd /d <输出目录>` 再用 `/Fe:` |
| `BROWSEINFOW` / `LoadCursorW` 找不到或 ANSI/W 冲突 | 缺 `/DUNICODE /D_UNICODE` | 加上（`build.ps1` 已带） |
| `C3861 TrackPopupMenuW 找不到标识符` | 用了 Win32s 时代的 7 参签名 | 改用 `TrackPopupMenuEx(hMenu, flags, x, y, hwnd, nullptr)` |
| 控制台输出中文乱码 | 代码页不是 UTF-8 | 程序会自动切 65001；重定向输出时用 `--no-ui` |
| 脚本里出现 `UnexpectedToken` | 命令行字符串里写了中文智能引号 | 改用普通引号；PowerShell 会把 “ ” 当定界符 |

## 6. 拿到 exe 直接用

- 两个 exe 都是静态 CRT（`/MT`），**不需要装 VC 运行库**；GUI 版依赖系统 common controls v6（Win10/11 自带）
- 拷走时把 `settings.ini`（exe 同目录）一起拷即可带走设置；不想带走就删掉，程序会退回默认值
- 公司机走代理：`settings.ini` 里 `system_proxy = 1`（跟随系统）或写 `proxy = http://127.0.0.1:7890`
- 离线环境下仍可测：`--help`、`--init`、`--ascii`、`--config` 这些不联网
