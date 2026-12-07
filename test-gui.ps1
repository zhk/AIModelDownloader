# test-gui.ps1 - 图形界面自检：控件枚举 / 按钮消息 / 日志窗格 / 保存设置 / 停止+断点续传
# 用法: .\test-gui.ps1                 完整流程（下载->停止->续传->校验）
#       .\test-gui.ps1 -InspectOnly    只枚举控件并打印全部子控件
#       -Shot <png> -SettingsShot <png> -MultiShot <png>  主窗口 / 设置窗口 / 多文件列表截图
#       -ChunkTailShot <png>  下载中把分块列表滚到末尾再截图（看“完成”的行是否沉底）
#       -PerFileTest  按文件停止与取消   -MultiTabTest  多文件时左侧行数 = 右侧 Tab 页数
param(
  [string]$Exe = '',
  [string]$Tmp = '',
  [string]$Shot = '',
  [string]$SettingsShot = '',
  [string]$MultiShot = '',
  [string]$ChunkTailShot = '',
  [string]$Spec = 'Xenova/bert-base-uncased/onnx/model.onnx',
  [switch]$InspectOnly,
  [switch]$PerFileTest,
  [switch]$MultiTabTest
)
$ErrorActionPreference = 'Stop'
if ($Exe -eq '') { $Exe = Join-Path $PSScriptRoot 'build\amdlg.exe' }
if ($Tmp -eq '') { $Tmp = Join-Path $env:TEMP 'amdl-gui-test' }
New-Item -ItemType Directory -Force -Path $Tmp | Out-Null

Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class W {
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumProc cb, IntPtr lp);
  public delegate bool EnumProc(IntPtr h, IntPtr lp);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextLengthW(IntPtr h);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls, string name);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int n);
  [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
  [DllImport("user32.dll")] public static extern bool InvalidateRect(IntPtr h, IntPtr r, bool erase);
  [DllImport("user32.dll")] public static extern bool UpdateWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  public static string Cls(IntPtr h) { var sb = new StringBuilder(256); GetClassNameW(h, sb, 256); return sb.ToString(); }
  public static string Txt(IntPtr h) { var sb = new StringBuilder(4096); GetWindowTextW(h, sb, 4096); return sb.ToString(); }
  public static int Len(IntPtr h) { return GetWindowTextLengthW(h); }
  public static List<IntPtr> Kids(IntPtr p) { var l = new List<IntPtr>(); EnumChildWindows(p, (h, lp) => { l.Add(h); return true; }, IntPtr.Zero); return l; }
  public static long Send(IntPtr h, uint msg, int w, int l) { return SendMessageW(h, msg, (IntPtr)w, (IntPtr)l).ToInt64(); }
  public static void Click(IntPtr top, int id) { PostMessageW(top, 0x0111, (IntPtr)id, IntPtr.Zero); }   // WM_COMMAND
}
'@

function Get-Kids([IntPtr]$hwnd) {
  $out = @()
  foreach ($h in [W]::Kids($hwnd)) { $out += [pscustomobject]@{ H = $h; Cls = [W]::Cls($h); Id = [W]::GetDlgCtrlID($h); Text = [W]::Txt($h) } }
  return $out
}

Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class G {
  public struct RECT { public int left, top, right, bottom; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  public static int[] Rect(IntPtr h) {
    RECT r;
    if (!GetWindowRect(h, out r)) return new int[0];
    return new int[] { r.left, r.top, r.right, r.bottom };
  }
}
'@
function Save-Shot([IntPtr]$hwnd, [string]$png) {
  [W]::ShowWindow($hwnd, 9) | Out-Null   # SW_RESTORE
  [W]::SetForegroundWindow($hwnd) | Out-Null
  Start-Sleep -Milliseconds 400
  $r = [G]::Rect($hwnd)
  if (-not $r -or $r.Count -lt 4) { Write-Host '  取窗口矩形失败'; return }
  $w = [int]$r[2] - [int]$r[0]; $h = [int]$r[3] - [int]$r[1]
  [W]::InvalidateRect($hwnd, [IntPtr]::Zero, $true); [W]::UpdateWindow($hwnd) | Out-Null
  Start-Sleep -Milliseconds 250
  $bmp = New-Object System.Drawing.Bitmap($w, $h)
  $gr = [System.Drawing.Graphics]::FromImage($bmp)
  $hdc = $gr.GetHdc()
  $ok = [W]::PrintWindow($hwnd, $hdc, 2)  # PW_RENDERFULLCONTENT：窗口被遮挡也能抓到
  $gr.ReleaseHdc($hdc)
  if (-not $ok) { $gr.CopyFromScreen([int]$r[0], [int]$r[1], 0, 0, $bmp.Size) }
  $bmp.Save($png, [System.Drawing.Imaging.ImageFormat]::Png)
  $gr.Dispose(); $bmp.Dispose()
  Write-Host "  已截图: $png  ($w x $h)"
}

# 控件 ID -> 含义
$idMap = @{ 1001 = '模型输入框'; 1002 = '下载目录'; 1003 = '浏览'; 1004 = '打开目录'; 1010 = '开始下载';
  1011 = '停止'; 1012 = '清除列表'; 1015 = '总进度条'; 1016 = '状态栏'; 1017 = '文件列表'; 1019 = '日志窗格';
  1100 = '最近目录'; 1200 = '断点续传'; 1201 = 'sha256校验'; 1202 = '按仓库建子目录'; 1203 = '覆盖已存在';
  1300 = '站点勾选'; 1400 = '停止选中'; 1401 = '取消选中'; 1402 = '文件详情Tab';
  1420 = '分块列表(第1页)'; 1450 = '设置-确定'; 1451 = '设置-取消' }
# 1470 已停用（左侧列表“进度”列改成自绘：上百分比 + 下彩色条，没有控件可枚举）
# 1005~1009 参数、1013 保存设置、1014 载入设置都在独立设置窗口里
$idmSettings = 2011

$LVM_GETITEMCOUNT = 0x1004
$PBM_GETPOS = 0x0400

function Get-SettingsHwnd { return [W]::FindWindowW('AmdlSettingsWindowClass', '设置') }
function Open-Settings([IntPtr]$main) {
  [W]::Click($main, $idmSettings)
  Start-Sleep -Milliseconds 600
  return Get-SettingsHwnd
}
function Close-Settings([IntPtr]$sh, [bool]$commit) {
  if ($sh -eq [IntPtr]::Zero) { return }
  [W]::Click($sh, $(if ($commit) { 1450 } else { 1451 }))
  Start-Sleep -Milliseconds 400
}

if ($InspectOnly) {
  $p = Start-Process -FilePath $Exe -ArgumentList @('--out', $Tmp) -PassThru
  Start-Sleep -Seconds 3
  $hwnd = ([System.Diagnostics.Process]::GetProcessById($p.Id)).MainWindowHandle
  $kids = Get-Kids $hwnd
  $kids | Group-Object Cls | ForEach-Object { "控件类 $($_.Name) x $($_.Count)" } | Sort-Object
  Write-Host '--- 子控件明细 ---'
  foreach ($k in $kids) {
    $name = if ($idMap.ContainsKey($k.Id)) { " $($idMap[$k.Id])" } else { '' }
    "  id=$($k.Id)$name  $($k.Cls)  $($k.Text)"
  }
  $sh = Open-Settings $hwnd
  if ($sh -eq [IntPtr]::Zero) { Write-Host '!! 设置窗口未打开' }
  else {
    Write-Host '--- 设置窗口子控件 ---'
    foreach ($k in (Get-Kids $sh)) {
      $name = if ($idMap.ContainsKey($k.Id)) { " $($idMap[$k.Id])" } else { '' }
      "  id=$($k.Id)$name  $($k.Cls)  $($k.Text)"
    }
    Close-Settings $sh $false
  }
  [W]::Click($hwnd, 2008) | Out-Null  # 视图->清空日志显示（验证菜单消息处理）
  [W]::PostMessageW($hwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null  # WM_CLOSE
  if (-not $p.WaitForExit(20000)) { Stop-Process -Id $p.Id -Force }
  Write-Host "退出码 = $($p.ExitCode)"
  exit 0
}

Remove-Item "$Tmp\*" -Force -Recurse -ErrorAction SilentlyContinue
$cfg = Join-Path $Tmp 'gui-settings.ini'
$spec = 'Xenova/bert-base-uncased/onnx/model.onnx'

Write-Host "=== 1) 启动界面（预填模型，不自动开始） ==="
$p = Start-Process -FilePath $Exe -ArgumentList @($spec, '--out', $Tmp, '--config', $cfg, '-c', '4', '-t', '8', '--exit-done') -PassThru
Start-Sleep -Seconds 3
$hwnd = ([System.Diagnostics.Process]::GetProcessById($p.Id)).MainWindowHandle
$kids = Get-Kids $hwnd
$kids | Group-Object Cls | ForEach-Object { "控件类 $($_.Name) x $($_.Count)" } | Sort-Object
$byId = @{}
foreach ($k in $kids) { if ($k.Id -gt 0) { $byId[$k.Id] = $k.H } }
foreach ($need in @(1001, 1002, 1010, 1011, 1015, 1016, 1017, 1019, 1400, 1401, 1402)) {
  if (-not $byId.ContainsKey($need)) { Write-Host "缺少控件: $need $($idMap[$need])" }
}
# 说明：跨进程读 EDIT 内容会被系统屏蔽（返回空），所以只能确认控件存在
"状态栏初始文本 : " + [W]::Txt($byId[1016])
"未开始下载时: 停止可用=$([W]::IsWindowEnabled($byId[1011])) (期望 False)  开始下载可用=$([W]::IsWindowEnabled($byId[1010])) (期望 True)"
# 验证进度条消息通路（跨进程 PBM_GETPOS 会被系统过滤，通常读回 0，仅作记录）
[W]::Send($byId[1015], 0x0406, 0, 1000) | Out-Null   # PBM_SETRANGE32
[W]::Send($byId[1015], 0x0401, 555, 0) | Out-Null    # PBM_SETPOS
"进度条跨进程回读 = $([int][W]::Send($byId[1015], $PBM_GETPOS, 0, 0))  (跨进程读受限，以截图为准)"

Write-Host "=== 2) 菜单打开设置窗口 → 点击“保存设置” → 确定 ==="
$sh = Open-Settings $hwnd
if ($sh -eq [IntPtr]::Zero) { Write-Host '!! 设置窗口未打开' }
else {
  $setKids = Get-Kids $sh
  $setIds = @{}
  foreach ($k in $setKids) { if ($k.Id -gt 0) { $setIds[$k.Id] = $k.H } }
  foreach ($need in @(1005, 1006, 1007, 1008, 1009, 1013, 1014, 1450, 1451)) {
    if (-not $setIds.ContainsKey($need)) { Write-Host "设置窗口缺少控件: $need $($idMap[$need])" }
  }
  # 设置窗口应居中在主窗口附近，而不是跑到显示器左上角
  $mr = [G]::Rect($hwnd); $sr = [G]::Rect($sh)
  if ($mr.Count -ge 4 -and $sr.Count -ge 4) {
    $mcx = [int](($mr[0] + $mr[2]) / 2); $mcy = [int](($mr[1] + $mr[3]) / 2)
    $scx = [int](($sr[0] + $sr[2]) / 2); $scy = [int](($sr[1] + $sr[3]) / 2)
    "  设置窗位置 ($($sr[0]),$($sr[1])) $($sr[2]-$sr[0])x$($sr[3]-$sr[1])，主窗中心($mcx,$mcy)，中心偏差 $($scx-$mcx), $($scy-$mcy) px  (期望接近 0)"
  } else { Write-Host '!! 取窗口矩形失败' }
  if ($SettingsShot -ne '') { Save-Shot $sh $SettingsShot }
  [W]::Click($sh, 1013)
  Start-Sleep -Milliseconds 800
  Close-Settings $sh $true
}
if (Test-Path $cfg) {
  "已写出: $cfg"
  Get-Content $cfg -Encoding UTF8 | Select-String -Pattern '^(out_dir|threads|chunk_mb|sites|resume|verify_sha256|max_time_sec)\s*=' | ForEach-Object { "  $_" }
} else { Write-Host '!! 未写出配置文件' }

Write-Host "=== 3) 点击“开始下载”，轮询界面状态 ==="
[W]::Click($hwnd, 1010)
$shotDone = $false
for ($i = 0; $i -lt 8; $i++) {  # 16 秒：足够解析+下载中截图，又不至于下载完再点停止
  Start-Sleep -Seconds 2
  $rows = [int][W]::Send($byId[1017], $LVM_GETITEMCOUNT, 0, 0)
  $pos = [int][W]::Send($byId[1015], $PBM_GETPOS, 0, 0)
  $st = [W]::Txt($byId[1016])
  "  t=$($i*2+2)s 文件行=$rows 进度条=$pos/1000"
  "    状态栏: $st"
  # 分块列表是下载时才创建的，$byId 是启动时的快照，必须重新枚举
  $chunkRows = 0
  foreach ($k in (Get-Kids $hwnd)) {
    if ($k.Id -ge 1420 -and $k.Id -lt 1450) {
      $c = [int][W]::Send($k.H, $LVM_GETITEMCOUNT, 0, 0)
      if ($c -gt $chunkRows) { $chunkRows = $c }
    }
  }
  "    下载中: 停止可用=$([W]::IsWindowEnabled($byId[1011])) (期望 True)  开始下载可用=$([W]::IsWindowEnabled($byId[1010])) (期望 False)  分块行=$chunkRows"
  # 下载若干秒后再截图：这样分块列表里既有“下载中/等待”也有“完成”，能看到行是按状态分组的
  if ($Shot -ne '' -and -not $shotDone -and $rows -ge 1 -and $chunkRows -ge 1 -and $i -ge 4) {
    Save-Shot $hwnd $Shot
    if ($ChunkTailShot -ne '') {  # 滚到列表末尾再截一张：完成的分块应在最后面
      foreach ($k in (Get-Kids $hwnd)) {
        if ($k.Id -ge 1420 -and $k.Id -lt 1450) {
          $c = [int][W]::Send($k.H, $LVM_GETITEMCOUNT, 0, 0)
          if ($c -ge 1) { [W]::Send($k.H, 0x1013, $c - 1, 1) | Out-Null }  # LVM_ENSUREVISIBLE
        }
      }
      Start-Sleep -Milliseconds 300
      Save-Shot $hwnd $ChunkTailShot
    }
    $shotDone = $true
  }
}
if ($Shot -ne '' -and -not $shotDone) { Save-Shot $hwnd $Shot }
Write-Host "=== 4) 点击“停止” ==="
[W]::Click($hwnd, 1011)
if (-not $p.WaitForExit(60000)) { Write-Host '超时未退出'; Stop-Process -Id $p.Id -Force }
Write-Host "第一次退出码 = $($p.ExitCode)  (期望 130 = 已取消)"
Get-ChildItem $Tmp | ForEach-Object { "  $($_.Name)  $($_.Length)" }
$stateName = ($spec -split '/')[-1] + '.state'
if (Test-Path "$Tmp\$stateName") {
  $s = Get-Content "$Tmp\$stateName" -Raw
  Write-Host ('  state: ' + $s.Substring(0, [Math]::Min(140, $s.Length)))
}

Write-Host "=== 5) 再次启动，从断点续传至完成 ==="
$p2 = Start-Process -FilePath $Exe -ArgumentList @($spec, '--config', $cfg, '--autostart', '--exit-done') -Wait -PassThru
Write-Host "第二次退出码 = $($p2.ExitCode)  (期望 0)"
Get-ChildItem $Tmp | ForEach-Object { "  $($_.Name)  $($_.Length)" }
$final = Join-Path $Tmp (($spec -split '/')[-1])
if (Test-Path $final) {
  $h = ((certutil -hashfile $final SHA256 | Select-Object -Index 1) -replace ' ', '')
  Write-Host "  最终 sha256: $h"
}
Write-Host '=== 6) 检查自动保存的目录/模型（未点“保存设置”也应写入） ==='
if (Test-Path $cfg) {
  Get-Content $cfg -Encoding UTF8 | Select-String -Pattern '^(out_dir|recent_dirs|last_models)\s*=' | ForEach-Object { "  $_" }
} else { Write-Host '!! 未写出配置文件' }
if ($PerFileTest) {
  Write-Host '=== 7) 按文件停止 / 取消（-PerFileTest）==='
  $pf = Join-Path $Tmp 'perfile'
  New-Item -ItemType Directory -Force -Path $pf | Out-Null
  $pfCfg = Join-Path $pf 'pf.ini'
  $cliExe = Join-Path (Split-Path $Exe) 'amdl.exe'  # --init 是控制台版选项，别用 amdlg.exe 启动残留窗口
  if (Test-Path $cliExe) { & $cliExe --init --config $pfCfg -o $pf -c 4 -t 8 -s hf,hf-mirror,modelscope | Out-Null }
  $fileName = ($spec -split '/')[-1]

  function Wait-LogThenClick([System.Diagnostics.Process]$proc, [string]$outDir, [int]$btnId) {
    $deadline = (Get-Date).AddSeconds(60)
    while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
      Start-Sleep -Milliseconds 500
      if ((Test-Path "$outDir\download.log") -and (Get-Content "$outDir\download.log" -Raw) -match '开始下载') { break }
    }
    if ($proc.HasExited) { "进程提前退出: $($proc.ExitCode)"; return }
    Start-Sleep -Seconds 2
    $hwnd = $proc.MainWindowHandle
    [W]::Click($hwnd, $btnId)
    if (-not $proc.WaitForExit(60000)) { Write-Host '超时未退出'; Stop-Process -Id $proc.Id -Force }
  }

  $p3 = Start-Process -FilePath $Exe -ArgumentList @($spec, '--config', $pfCfg, '--autostart', '--exit-done') -PassThru
  Wait-LogThenClick $p3 $pf 1400
  "停止选中退出码 = $($p3.ExitCode)  (期望 130)"
  "停止后 part=$((Test-Path "$pf\$fileName.part")) state=$((Test-Path "$pf\$fileName.state"))  (期望 True True)"

  # 从头下 + 清空日志，否则“开始下载”会匹配到上一轮的旧日志，点击太早导致按钮未生效
  Remove-Item "$pf\download.log", "$pf\$fileName.part", "$pf\$fileName.state" -Force -ErrorAction SilentlyContinue
  $p4 = Start-Process -FilePath $Exe -ArgumentList @($spec, '--config', $pfCfg, '--autostart', '--exit-done') -PassThru
  Wait-LogThenClick $p4 $pf 1401
  "取消选中退出码 = $($p4.ExitCode)  (期望 130)"
  "取消后 part=$((Test-Path "$pf\$fileName.part")) state=$((Test-Path "$pf\$fileName.state"))  (期望 False False)"
}
if ($MultiTabTest) {
  Write-Host '=== 8) 多文件：左侧行数与右侧 Tab 页数一致 ==='
  $mt = Join-Path $Tmp 'multitab'
  New-Item -ItemType Directory -Force -Path $mt | Out-Null
  $mtCfg = Join-Path $mt 'mt.ini'
  $cliExe2 = Join-Path (Split-Path $Exe) 'amdl.exe'
  if (Test-Path $cliExe2) { & $cliExe2 --init --config $mtCfg -o $mt -c 4 -t 8 -s hf,hf-mirror,modelscope | Out-Null }
  $multiSpec = 'Qwen/Qwen2.5-0.5B-Instruct/*.json'
  $p5 = Start-Process -FilePath $Exe -ArgumentList @($multiSpec, '--config', $mtCfg, '--autostart', '--exit-done') -PassThru
  $deadline2 = (Get-Date).AddSeconds(90)
  $tabs = 0
  $rows = 0
  while ((Get-Date) -lt $deadline2 -and -not $p5.HasExited) {
    Start-Sleep -Milliseconds 500
    $hwnd5 = $p5.MainWindowHandle
    $ids5 = @{}
    foreach ($k in (Get-Kids $hwnd5)) { if ($k.Id -gt 0) { $ids5[$k.Id] = $k.H } }
    if ($ids5.ContainsKey(1402)) {
      $tabs = [int][W]::Send($ids5[1402], 0x1304, 0, 0)  # TCM_GETITEMCOUNT
      $rows = [int][W]::Send($ids5[1017], $LVM_GETITEMCOUNT, 0, 0)
      if ($tabs -ge 2) { break }
    }
  }
  "左侧文件行=$rows  右侧 Tab 页=$tabs  (期望两者相等且 >=2)"
  if ($MultiShot -ne '' -and $rows -ge 2) { Save-Shot $p5.MainWindowHandle $MultiShot }
  if (-not $p5.HasExited) {
    [W]::Click($p5.MainWindowHandle, 1011)
    if (-not $p5.WaitForExit(60000)) { Stop-Process -Id $p5.Id -Force }
  }
}
Write-Host '--- GUI 日志文件 ---'
if (Test-Path "$Tmp\download.log") { Get-Content "$Tmp\download.log" -Encoding UTF8 | Select-Object -Last 14 }
