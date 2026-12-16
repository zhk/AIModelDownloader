# 编译与环境（换机器时看这份）

项目零第三方依赖，只要 Windows 上有 C++20 编译器 + Windows SDK 就能编译。

## 1. 需要什么

| 项目 | 要求 | 说明 |
| --- | --- | --- |
| 操作系统 | Windows 10 / 11 x64 | 运行与编译都是 |
| 编译器（任选其一） | Visual Studio 2019+（“使用 C++ 的桌面开发”工作负载）或 LLVM/clang 14+ | `build.ps1` 会先找 MSVC（vswhere 定位 `vcvars64.bat`），失败自动改用 `clang++` |
| Windows SDK | 10.0.19041+ | 提供 `winhttp.lib`、`bcrypt.lib`、`comctl32.lib` 与 `rc.exe` |
| CMake（可选） | ≥ 3.16 | 只用 CMake 时才需要 |
| Inno Setup（可选） | 6.3+ / 7.x | 只在打安装包（`make-installer.ps1`）时需要 |
| PowerShell | 5.1 或 7.x | 构建与自测脚本 |

不需要：vcpkg、Python、Node、任何 GUI 框架、任何网络库（用系统 WinHTTP）。

## 2. 新机器上手（三步）

```powershell
git clone <本仓库> ; cd AIModelDownloader
.\build.ps1                                  # 或 .\build.ps1 -Clang
.\build.ps1 | Out-Null; .\test-gui.ps1 -InspectOnly   # 冒烟（枚举控件，不联网）
```

输出目录改到别处：`.\build.ps1 -OutDir D:\out`。

## 3. 三种编译方式

```powershell
# A. 脚本（推荐，MSVC 优先，自动 rc 资源）
.\build.ps1 [-Clang] [-Debug] [-OutDir <目录>]

# B. CMake
cmake -S . -B build_cmake
cmake --build build_cmake --config Release    # 产物在 build_cmake\（amdlg.exe）

# C. 手写命令（见 README.md「编译」一节）
```

关键编译期定义：

- 单一目标：`WIN32_LEAN_AND_MEAN`、`NOMINMAX`、`UNICODE`、`_UNICODE`；MSVC 还要 `/utf-8`、`/MT`、`/EHsc`
- 链接库：`winhttp` `bcrypt` `comctl32` `shell32` `user32` `gdi32` `ole32`
- 链接选项：`/SUBSYSTEM:WINDOWS,6.00 /ENTRY:wWinMainCRTStartup`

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

版本号只有一处来源：`res\app.rc` 的 `FILEVERSION`（`1,3,0,0` → 安装包版本 `1.3.0`）。改版本时同步改
`FILEVERSION` / `PRODUCTVERSION` 与 `FileVersion` / `ProductVersion` 字符串，以及 `CHANGELOG.md` 的版本标题。

## 5. 安装包（Inno Setup）

```powershell
.\make-installer.ps1                 # 编译 + 打包 → %TEMP%\opencode\amdl-installer\AIModelDownloader-Setup-<版本>-x64.exe
.\make-installer.ps1 -SkipBuild      # 只打包（exe 已经编译过）
.\make-installer.ps1 -OutDir D:\rel  # 换输出目录
```

- 需要 Inno Setup **6.3+ / 7**（本机 `C:\Program Files\Inno Setup 7`；`iscc.exe` 不在 PATH 时脚本会去
  `%ProgramFiles%` / `%ProgramFiles(x86)%` 下找 `Inno Setup*`）。中文向导需要 Inno 的 `Languages\ChineseSimplified.isl`
  （Inno 7 自带；Inno 6 要自己从 Unofficial translations 下载放进去）
- 暂存目录只放 `amdlg.exe` + `lang\zh-CN.ini` / `lang\en-US.ini`：那两份是**打包时现跑** `amdlg.exe --dump-lang`
  从 `src\i18n.cpp` 的词条表导出的，所以改了文案不用另外维护 ini；`LICENSE` 由 `installer\setup.iss` 直接引用
- 输出不要放进仓库（`build\installer` 也在 `.gitignore` 的 `build*/` 里，但默认仍写到 `%TEMP%`）
- 静默验证安装/卸载（不留垃圾）：

```powershell
$s = "$env:TEMP\opencode\amdl-installer\AIModelDownloader-Setup-1.3.0-x64.exe"
$d = "$env:TEMP\opencode\amdl-installed"
Start-Process $s -Wait -ArgumentList '/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/LANG=english',"/DIR=`"$d`""
Get-Content "$d\settings.ini"     # 全新安装时只有一行 language = en-US
Start-Process "$d\unins000.exe" -Wait -ArgumentList '/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART'
```

## 6. 常见报错对照表

| 现象 | 原因 | 处理 |
| --- | --- | --- |
| 中文注释处报 C2001 / C1060 / 怪异的语法错 | 没加 `/utf-8`（源码按 GBK 解析） | 用 `build.ps1`；手写命令务必带 `/utf-8` |
| 源文件里的中文变成乱码且不可逆 | 用 PowerShell `Set-Content`/`Out-File`/`>` 改过源码 | 只能从 git 恢复；以后只用文本编辑工具改源码 |
| `.ps1` 报语法错、变量莫名丢失、行号错位 | 含中文的 `.ps1` 缺 UTF-8 BOM | 补 BOM：`$b=[IO.File]::ReadAllBytes($f); if($b[0] -ne 0xEF){[IO.File]::WriteAllBytes($f,([byte[]](239,187,191)+$b))}` |
| `fatal error RC1015: cannot open include file 'winver.h'` | `rc.exe` 没在 vcvars 环境里跑 | 用 `build.ps1`（会自动带 vcvars），或先执行 `vcvars64.bat` |
| `error RC2104: undefined keyword 'FILEFLAGMASK'` | `VERSIONINFO` 关键字写错 | 应为 `FILEFLAGS` |
| `LNK1104: 无法打开 build\amdlg.exe` | 目标 exe 正在运行 | `Get-Process amdlg \| Stop-Process -Force` 后重编 |
| `D8003` cl 命令行语法错误 | 传了 `/Fo:"目录\"` | 先 `cd /d <输出目录>` 再用 `/Fe:` |
| `BROWSEINFOW` / `LoadCursorW` 找不到或 ANSI/W 冲突 | 缺 `/DUNICODE /D_UNICODE` | 加上（`build.ps1` 已带） |
| `C3861 TrackPopupMenuW 找不到标识符` | 用了 Win32s 时代的 7 参签名 | 改用 `TrackPopupMenuEx(hMenu, flags, x, y, hwnd, nullptr)` |
| 控制台输出中文乱码 | 代码页不是 UTF-8 | `--help/--init/--list/--info` 会自动切 65001；重定向到文件时按字节写入 |
| 脚本里出现 `UnexpectedToken` | 命令行字符串里写了中文智能引号 | 改用普通引号；PowerShell 会把 “ ” 当定界符 |

## 7. 拿到 exe 直接用

- 单个 exe 是静态 CRT（`/MT`），**不需要装 VC 运行库**；依赖系统 common controls v6（Win10/11 自带）
- 拷走时把 `settings.ini`（exe 同目录）一起拷即可带走设置；不想带走就删掉，程序会退回默认值
- 公司机走代理：`settings.ini` 里 `system_proxy = 1`（跟随系统）或写 `proxy = http://127.0.0.1:7890`
- 离线环境下仍可测：`--help`、`--init`（写 ini）、`--config` 这些不联网
