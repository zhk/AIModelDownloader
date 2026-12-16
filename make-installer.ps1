# 编译 + 打安装包（Inno Setup 6.3+ / 7）。
#   powershell -File make-installer.ps1                 # 编译 + 打包（默认输出到 %TEMP%\opencode\amdl-installer）
#   powershell -File make-installer.ps1 -SkipBuild       # 只打包（已经编译过）
#   powershell -File make-installer.ps1 -OutDir D:\rel    # 换输出目录
#
# 版本号只有一个来源：res\app.rc 的 FILEVERSION（x,y,z,w → x.y.z），改版本只改那里 + CHANGELOG。
# lang\*.ini 不进仓库：暂存目录里的那两份是 `amdlg.exe --dump-lang` 从内置词条表导出的，
# 所以词条表和安装包里的文件不会各写一套、互相漂移。
param(
    [switch]$SkipBuild,
    [string]$OutDir = ''
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$build = Join-Path $root 'build'
$exeName = 'amdlg.exe'

if ($OutDir -eq '') { $OutDir = Join-Path $env:TEMP 'opencode\amdl-installer' }
if ([System.IO.Path]::IsPathRooted($OutDir)) { $out = $OutDir } else { $out = Join-Path $root $OutDir }
$stage = Join-Path $out 'stage'

function Find-Iscc {
    $cmd = Get-Command iscc -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $roots = @("${env:ProgramFiles(x86)}", "$env:ProgramFiles")
    foreach ($r in $roots) {
        if (-not $r -or -not (Test-Path -LiteralPath $r)) { continue }
        $hit = Get-ChildItem -LiteralPath $r -Directory -Filter 'Inno Setup*' -ErrorAction SilentlyContinue |
            Sort-Object Name -Descending |
            ForEach-Object { Join-Path $_.FullName 'ISCC.exe' } |
            Where-Object { Test-Path -LiteralPath $_ } |
            Select-Object -First 1
        if ($hit) { return $hit }
    }
    return $null
}

# 版本号：res\app.rc 里的 FILEVERSION 1,2,0,0 → 1.2.0
$ver = $null
$m = Select-String -Path (Join-Path $root 'res\app.rc') -Pattern '^\s*FILEVERSION\s+([0-9]+)\s*,\s*([0-9]+)\s*,\s*([0-9]+)' |
    Select-Object -First 1
if ($m) { $ver = '{0}.{1}.{2}' -f $m.Matches[0].Groups[1].Value, $m.Matches[0].Groups[2].Value, $m.Matches[0].Groups[3].Value }
if (-not $ver) { throw 'VERSION_NOT_FOUND: res\app.rc 里没找到 FILEVERSION' }
Write-Output "version = $ver"

if (-not $SkipBuild) {
    & (Join-Path $root 'build.ps1')
    if ($LASTEXITCODE -ne 0) { throw 'BUILD_FAILED' }
}
$exe = Join-Path $build $exeName
if (-not (Test-Path -LiteralPath $exe)) { throw "EXE_NOT_FOUND: $exe（先跑 build.ps1，或去掉 -SkipBuild）" }

# 暂存目录只放要安装的东西：exe + lang\*.ini（LICENSE 由 setup.iss 直接引用仓库里的文件）
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $stage | Out-Null
Copy-Item -LiteralPath $exe -Destination $stage -Force
$langDir = Join-Path $stage 'lang'
$dp = Start-Process -FilePath $exe -ArgumentList @('--dump-lang', $langDir) -Wait -PassThru -NoNewWindow
if ($dp.ExitCode -ne 0) { throw "DUMP_LANG_FAILED: exit $($dp.ExitCode)" }
Get-ChildItem -LiteralPath $langDir -Filter '*.ini' | ForEach-Object {
    # 安装包里的词条文件统一 LF + 无 BOM（和仓库其它文本一致）
    $t = [IO.File]::ReadAllText($_.FullName)
    [IO.File]::WriteAllText($_.FullName, ($t -replace "`r`n", "`n"), (New-Object System.Text.UTF8Encoding($false)))
}

$iscc = Find-Iscc
if (-not $iscc) {
    Write-Output @"

ISCC 未找到：请先安装 Inno Setup（6.3 或更新 / 7.x）
  winget install --id JRSoftware.InnoSetup -e
或从 https://jrsoftware.org/isdl.php 下载安装。装好后重跑本脚本。
"@
    exit 1
}
Write-Output "iscc = $iscc"

$languages = Join-Path (Split-Path $iscc) 'Languages'
$zhIsl = Join-Path $languages 'ChineseSimplified.isl'
if (-not (Test-Path -LiteralPath $zhIsl)) {
    throw "缺少 $zhIsl：中文语言文件不在 Inno 的 Languages 目录里（Inno 7 自带；Inno 6 需从 jrsoftware.org 的 Unofficial translations 下载放进 Inno Setup\Languages\）"
}

$iss = Join-Path $root 'installer\setup.iss'
& $iscc $iss "/DMyAppVersion=$ver" "/DMyAppStageDir=$stage" "/DMyAppOutDir=$out"
if ($LASTEXITCODE -ne 0) { throw 'ISCC_FAILED' }

$pkg = Join-Path $out "AIModelDownloader-Setup-$ver-x64.exe"
if (-not (Test-Path -LiteralPath $pkg)) { throw "OUTPUT_NOT_FOUND: $pkg" }
$fi = Get-Item -LiteralPath $pkg
$hash = (Get-FileHash -LiteralPath $pkg -Algorithm SHA256).Hash
Write-Output ''
Write-Output ('SETUP_OK {0}  {1:N0} bytes' -f $fi.FullName, $fi.Length)
Write-Output ('SHA256  {0}' -f $hash)
