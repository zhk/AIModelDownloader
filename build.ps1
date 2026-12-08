<#
  build.ps1 - 编译 AI 模型多站点分块下载器（控制台版 amdl.exe + 图形界面版 amdlg.exe）
  需要: Visual Studio (cl.exe) 或 LLVM clang++ + Windows SDK
  用法: .\build.ps1            编译两个版本 (静态 CRT, 单文件 exe)
        .\build.ps1 -Gui       只编译图形界面版
        .\build.ps1 -ConsoleOnly 只编译控制台版
        .\build.ps1 -Clang     使用 clang++
        .\build.ps1 -Debug     调试编译
#>
param(
  [switch]$Debug,
  [switch]$Clang,
  [switch]$Gui,
  [switch]$ConsoleOnly,
  [string]$OutDir = ''
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$srcDir = Join-Path $root 'src'
if ($OutDir -eq '') { $OutDir = Join-Path $root 'build' }
# -OutDir 传相对路径（如 -OutDir build_clang）时必须解析成绝对路径：构建命令里会先 `cd /d <OutDir>`，
# 相对路径会变成 build_clang\build_clang\xxx.exe，rc 报 RC1109、链接报 LNK1104
elseif (-not [IO.Path]::IsPathRooted($OutDir)) { $OutDir = [IO.Path]::GetFullPath((Join-Path $root $OutDir)) }
else { $OutDir = [IO.Path]::GetFullPath($OutDir) }
if (-not (Test-Path $OutDir)) { New-Item -ItemType Directory -Force -Path $OutDir | Out-Null }

function SrcPath([string]$name) { return '"' + (Join-Path $srcDir $name) + '"' }

$core = @('config.cpp', 'download.cpp', 'http.cpp', 'json.cpp', 'log.cpp', 'sites.cpp', 'util.cpp')
$consoleSrc = $core + @('ui.cpp', 'main.cpp')
$guiSrc = $core + @('gui.cpp')

$targets = @()
if (-not $Gui) { $targets += [pscustomobject]@{ Name = 'amdl.exe'; Sources = $consoleSrc; Gui = $false } }
if (-not $ConsoleOnly) { $targets += [pscustomobject]@{ Name = 'amdlg.exe'; Sources = $guiSrc; Gui = $true } }

# 定位 vcvars64.bat（提供 Windows SDK 头文件与库路径）
$vcvars = $null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (Test-Path $vswhere) {
  $install = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
  if ($install) {
    $cand = Join-Path $install 'VC\Auxiliary\Build\vcvars64.bat'
    if (Test-Path $cand) { $vcvars = $cand }
  }
}
if (-not $vcvars) {
  $found = Get-ChildItem 'C:\Program Files*\Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat' -ErrorAction SilentlyContinue |
    Select-Object -First 1
  if ($found) { $vcvars = $found.FullName }
}

# 资源（图标 + 版本信息）：res\app.rc -> app.res，需要 Windows SDK 的 rc.exe
$resDir = Join-Path $root 'res'
$resRc = Join-Path $resDir 'app.rc'
$resIco = Join-Path $resDir 'app.ico'
$resFile = Join-Path $OutDir 'app.res'
$resArg = ''       # cl 用（放在 /link 之前也能识别，cl 会转交链接器）
$resArgPlain = ''  # clang++ 用

function Find-Rc {
  if (Get-Command rc.exe -ErrorAction SilentlyContinue) { return 'rc.exe' }
  $hit = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin\*\x64\rc.exe' -ErrorAction SilentlyContinue |
    Sort-Object FullName -Descending | Select-Object -First 1
  if ($hit) { return '"' + $hit.FullName + '"' }
  return $null
}

function Build-Resource {
  if (-not (Test-Path $resRc)) { Write-Host '未找到 res\app.rc，跳过图标资源' -ForegroundColor Yellow; return }
  if (-not (Test-Path $resIco)) {
    Write-Host '未找到 res\app.ico，先执行: powershell -File tools\make-icon.ps1' -ForegroundColor Yellow; return
  }
  $rcExe = Find-Rc
  if (-not $rcExe) { Write-Host '未找到 rc.exe（Windows SDK），跳过图标资源' -ForegroundColor Yellow; return }
  $newer = (Get-Item $resRc).LastWriteTime -gt (Get-Item $resFile -ErrorAction SilentlyContinue).LastWriteTime
  $newerIco = (Get-Item $resIco).LastWriteTime -gt (Get-Item $resFile -ErrorAction SilentlyContinue).LastWriteTime
  if ((Test-Path $resFile) -and -not $newer -and -not $newerIco) {
    Write-Host '资源已是最新，跳过 rc' -ForegroundColor DarkGray
  } else {
    $cmd = "$rcExe /nologo /fo `"$resFile`" `"$resRc`""
    Write-Host "==> $cmd"
    $prefix = ''
    if ($vcvars) { $prefix = '"' + $vcvars + '" >NUL 2>&1 && ' }
    $prefix += 'cd /d "' + $resDir + '" && '
    & cmd.exe /c ($prefix + $cmd + ' 2>&1') | ForEach-Object { Write-Host $_ }
    if ([int]$LASTEXITCODE -ne 0 -or -not (Test-Path $resFile)) {
      Write-Host '资源编译失败，继续编译（不带图标）' -ForegroundColor Yellow
      return
    }
  }
  # 注意：函数内赋值默认是局部变量，这里必须写到脚本作用域，Build-Msvc/Build-Clang 才看得到
  $script:resArg = '"' + $resFile + '" '
  $script:resArgPlain = '"' + $resFile + '"'
}

function Has-Clang {
  if (Get-Command clang++ -ErrorAction SilentlyContinue) { return $true }
  return (Test-Path 'C:\Program Files\LLVM\bin\clang++.exe')
}
$clangExe = 'clang++'
if (-not (Get-Command clang++ -ErrorAction SilentlyContinue)) {
  if (Test-Path 'C:\Program Files\LLVM\bin\clang++.exe') { $clangExe = '"C:\Program Files\LLVM\bin\clang++.exe"' }
}

$libsMsvc = 'winhttp.lib bcrypt.lib comctl32.lib shell32.lib user32.lib gdi32.lib ole32.lib'
$libsClang = '-lwinhttp -lbcrypt -lcomctl32 -lshell32 -luser32 -lgdi32 -lole32'
$definesMsvc = '/DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE'
$definesClang = '-DWIN32_LEAN_AND_MEAN -DNOMINMAX -DUNICODE -D_UNICODE'

function Invoke-Cmd([string]$cmdLine) {
  Write-Host "==> $cmdLine"
  $prefix = ''
  if ($vcvars) { $prefix = '"' + $vcvars + '" >NUL 2>&1 && ' }
  $prefix += 'cd /d "' + $OutDir + '" && '
  & cmd.exe /c ($prefix + $cmdLine + ' 2>&1') | ForEach-Object { Write-Host $_ }
  return [int]$LASTEXITCODE
}

function Build-Msvc($t) {
  $out = Join-Path $OutDir $t.Name
  $flags = if ($Debug) { '/nologo /std:c++20 /EHsc /utf-8 /Od /Zi /MT /W3 /DDEBUG' } else { '/nologo /std:c++20 /EHsc /utf-8 /O2 /MT /W3 /DNDEBUG' }
  $srcs = ($t.Sources | ForEach-Object { SrcPath $_ }) -join ' '
  $sub = if ($t.Gui) { '/link /SUBSYSTEM:WINDOWS,6.00 /ENTRY:wWinMainCRTStartup ' } else { '/link /SUBSYSTEM:CONSOLE ' }
  $cmd = "cl $flags $definesMsvc /Fe:`"$out`" $srcs $resArg$sub$libsMsvc"
  return Invoke-Cmd $cmd
}

function Build-Clang($t) {
  $out = Join-Path $OutDir $t.Name
  $flags = if ($Debug) { '-std=c++20 -O0 -g -Wall' } else { '-std=c++20 -O2 -DNDEBUG' }
  $srcs = ($t.Sources | ForEach-Object { SrcPath $_ }) -join ' '
  $sub = ''
  if ($t.Gui) { $sub = ' -Xlinker /SUBSYSTEM:WINDOWS,6.00 -Xlinker /ENTRY:wWinMainCRTStartup' }
  $cmd = "$clangExe $flags $definesClang -o `"$out`" $srcs $resArgPlain $libsClang$sub"
  return Invoke-Cmd $cmd
}

Build-Resource

$order = @()
if ($Clang) { $order = @('clang') }
elseif ($vcvars) { $order = @('msvc', 'clang') }
else { $order = @('clang', 'msvc') }

$built = @{}
foreach ($try in $order) {
  if ($try -eq 'clang' -and -not (Has-Clang)) { continue }
  if ($try -eq 'msvc' -and -not $vcvars) { continue }
  $ok = $true
  foreach ($t in $targets) {
    Write-Host "[$try] $($t.Name)" -ForegroundColor Cyan
    $rc = if ($try -eq 'msvc') { Build-Msvc $t } else { Build-Clang $t }
    if ($rc -ne 0 -or -not (Test-Path (Join-Path $OutDir $t.Name))) { $ok = $false; break }
    $built[$t.Name] = $try
  }
  if ($ok) { break }
  if ($try -eq 'msvc' -and (Has-Clang)) { Write-Host 'cl 失败，改用 clang++...' -ForegroundColor Yellow }
}

$fail = @($targets | Where-Object { -not $built.ContainsKey($_.Name) })
if ($fail.Count -eq 0) {
  Write-Host ''
  foreach ($t in $targets) {
    $p = Join-Path $OutDir $t.Name
    Write-Host ("编译成功({0}): {1}" -f $built[$t.Name], $p) -ForegroundColor Green
  }
  exit 0
} else {
  Write-Host ''
  foreach ($t in $fail) { Write-Host ("编译失败: {0}" -f $t.Name) -ForegroundColor Red }
  exit 1
}
