# test-gui.ps1 - 图形界面自检：控件枚举 / 按钮消息 / 日志窗格 / 保存设置 / 停止+断点续传
# 用法: .\test-gui.ps1                 完整流程（下载->停止->续传->校验）
#       .\test-gui.ps1 -InspectOnly    只枚举控件并打印全部子控件
#       -Shot <png> -SettingsShot <png> -MultiShot <png>  主窗口 / 设置窗口 / 多文件列表截图
#       -ChunkTailShot <png>  下载中把分块列表滚到末尾再截图（看末尾是等待/失败行，完成的不显示）
#       -PerFileTest  按文件停止与取消   -MultiTabTest  多文件时左侧行数 = 右侧 Tab 页数
#       -ResumeTest   停止后选中那一行，[停止]按钮(1400)会变成[继续]，点一下接着传（不用重新添加任务）
#       -HashSkipTest 写法带 #sha256：GUI 也认，本地已有（改过名也一样）就不再下载
#       -StopCancelTest 已经停止（--max-time 到点）的文件也能“取消”：断点当场删掉、按钮变灰
#       -RestartCancelTest 已取消的行可以右键“重新开始 / 清除”（WM_COMMAND 1511 / 1512 同一分支）
#       -ProbeTest    添加下载任务里点“检测资源”先看清单，勾选后只下勾上的文件（全不选会被拦下）
#       -LangTest     界面多语言：英文界面（--lang en-US）文案 / 设置里切回中文立即生效
# 解析中的任务会在左侧模型列表里占一行（正在解析…），整体信息那一行不再显示解析状态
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
  [switch]$StopCancelTest,
  [switch]$RestartCancelTest,
  [switch]$ProbeTest,
  [switch]$MultiTabTest,
  [switch]$ResumeTest,
  [switch]$HashSkipTest,
  [switch]$LangTest,
  [switch]$ResolveRowTest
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
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  // 只按类名找顶层窗口：FindWindowW 的第二个参数在 PowerShell 里传 $null 会变成空串（找不到窗口），
  // 而设置窗/任务窗的标题会跟着界面语言变，不能拿标题当条件。
  // 给了 owner 就只在这个进程里找：同时跑着两个实例时不会抓到别人的窗口。
  public static IntPtr FindByClassFor(string cls, IntPtr owner) {
    uint want = 0;
    if (owner != IntPtr.Zero) GetWindowThreadProcessId(owner, out want);
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, lp) => {
      if (want != 0) {
        uint pid; GetWindowThreadProcessId(h, out pid);
        if (pid != want) return true;
      }
      var sb = new StringBuilder(256);
      GetClassNameW(h, sb, 256);
      if (sb.ToString() == cls) { found = h; return false; }
      return true;
    }, IntPtr.Zero);
    return found;
  }
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int n);
  [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
  [DllImport("user32.dll")] public static extern bool InvalidateRect(IntPtr h, IntPtr r, bool erase);
  [DllImport("user32.dll")] public static extern bool UpdateWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] public static extern bool RedrawWindow(IntPtr h, IntPtr rc, IntPtr hrgn, uint flags);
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
  if ($hwnd -eq [IntPtr]::Zero) { return $out }   # 窗口还没建出来时别去枚举（会枚举到桌面子窗口）
  foreach ($h in [W]::Kids($hwnd)) { $out += [pscustomobject]@{ H = $h; Cls = [W]::Cls($h); Id = [W]::GetDlgCtrlID($h); Text = [W]::Txt($h) } }
  return $out
}

# 等主窗口出现（启动慢/上一实例正在退出时会拿不到句柄，拿不到就往下跑只会得到一堆空控件）
function Wait-MainHwnd([System.Diagnostics.Process]$pr, [int]$maxSec = 15) {
  $end = (Get-Date).AddSeconds($maxSec)
  while ((Get-Date) -lt $end) {
    Start-Sleep -Milliseconds 400
    if ($pr.HasExited) { return [IntPtr]::Zero }
    $h = $pr.MainWindowHandle
    if ($h -ne [IntPtr]::Zero) { return $h }
  }
  return [IntPtr]::Zero
}

# 每一项检查都记账：脚本末尾统一汇总并决定退出码（中途 Write-Host 的输出可能被重定向吞掉，
# 靠这个汇总块才能确定地看到“哪几项没过”）
$script:results = @()
function Check([bool]$ok, [string]$what) {
  $script:results += [pscustomobject]@{ Ok = [bool]$ok; What = $what }
  if ($ok) { "    OK   $what" } else { Write-Host "    FAIL $what" }
}
function Summary-And-Exit {
  Write-Host '=== 结果汇总（每项一行，FAIL 即不符合期望）==='
  foreach ($r in $script:results) { if ($r.Ok) { "  OK   $($r.What)" } else { Write-Host "  FAIL $($r.What)" } }
  $bad = @($script:results | Where-Object { -not $_.Ok }).Count
  Write-Host "共 $(@($script:results).Count) 项检查，$bad 项不符合期望"
  if ($bad -gt 0) { exit 1 }
  exit 0
}

# 取消下载会弹“确认取消”（MB_YESNO，默认按钮在“否”）：自动化里必须点【是】，否则进程不会退出
function Answer-Confirm([string]$title) {
  $deadline = (Get-Date).AddSeconds(6)
  $dlg = [IntPtr]::Zero
  while ((Get-Date) -lt $deadline) {
    $dlg = [W]::FindWindowW('#32770', $title)
    if ($dlg -ne [IntPtr]::Zero) { break }
    Start-Sleep -Milliseconds 200
  }
  if ($dlg -eq [IntPtr]::Zero) { Write-Host "!! 未找到确认对话框: $title"; return $false }
  [W]::PostMessageW($dlg, 0x0111, [IntPtr]6, [IntPtr]::Zero) | Out-Null   # WM_COMMAND IDYES
  "  已确认对话框：$title"
  return $true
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
  # 子控件（Tab/ListView）不会随父窗口的 InvalidateRect 一起刷新，必须显式重绘全部子窗口，
  # 否则 PrintWindow 抓出来的右侧分块区是空白
  [W]::RedrawWindow($hwnd, [IntPtr]::Zero, [IntPtr]::Zero, 0x185) | Out-Null  # INVALIDATE|ERASE|ALLCHILDREN|UPDATENOW
  Start-Sleep -Milliseconds 250
  $bmp = New-Object System.Drawing.Bitmap($w, $h)
  $gr = [System.Drawing.Graphics]::FromImage($bmp)
  $hdc = $gr.GetHdc()
  $ok = [W]::PrintWindow($hwnd, $hdc, 0)
  $gr.ReleaseHdc($hdc)
  if (-not $ok) { $gr.CopyFromScreen([int]$r[0], [int]$r[1], 0, 0, $bmp.Size) }
  $bmp.Save($png, [System.Drawing.Imaging.ImageFormat]::Png)
  $gr.Dispose(); $bmp.Dispose()
  Write-Host "  已截图: $png  ($w x $h)"
}

# 控件 ID -> 含义
$idMap = @{ 1001 = '模型输入框(已停用)'; 1002 = '下载目录'; 1003 = '浏览'; 1004 = '打开目录'; 1010 = '开始下载(已移除)';
  1011 = '停止(已移除)'; 1012 = '清除列表(已移除)'; 1015 = '总进度条(已移除)'; 1016 = '状态栏(已移除)'; 1017 = '文件列表'; 1019 = '日志窗格';
  1028 = '汇总行(速度/大小/数量)';
  1100 = '最近目录'; 1200 = '断点续传'; 1201 = 'sha256校验'; 1202 = '按仓库建子目录'; 1203 = '覆盖已存在'; 1204 = 'sha256台账跳过重复';
  1300 = '站点勾选'; 1400 = '停止/继续（按选中行切换）'; 1401 = '取消'; 1402 = '文件详情Tab';
  1420 = '分块列表(第1页)'; 1450 = '设置-确定'; 1451 = '设置-取消';
  1500 = '添加下载任务'; 1501 = '任务对话框提示'; 1502 = '任务模型输入'; 1503 = '任务-确定并下载'; 1504 = '任务-取消';
  1506 = '任务-检测资源'; 1507 = '任务-检测状态'; 1508 = '任务-资源列表(带勾选)'; 1509 = '任务-全选'; 1510 = '任务-全不选';
  1511 = '右键-重新开始(已取消的行)'; 1512 = '右键-清除(已取消的行)';
  1513 = '设置-界面语言下拉框'; 1514 = '设置-语言标签' }
# 1470 已停用（左侧列表“进度”列改成自绘：上百分比 + 下彩色条，没有控件可枚举）
# 1505 已停用（不再单独放“继续”按钮，1400 会按选中行切成“继续”），编号保留，只作右键菜单命令号
# 1005~1009 参数、1013 保存设置、1014 载入设置都在独立设置窗口里
$idmSettings = 2011

$LVM_GETITEMCOUNT = 0x1004
$PBM_GETPOS = 0x0400

function Get-SettingsHwnd([IntPtr]$owner = [IntPtr]::Zero) { return [W]::FindByClassFor('AmdlSettingsWindowClass', $owner) }
function Get-TaskHwnd([IntPtr]$owner = [IntPtr]::Zero) { return [W]::FindByClassFor('AmdlAddTaskWindowClass', $owner) }
# 生成测试用的 settings.ini：amdlg.exe --init 写完就直接退出（不开窗口），必须 -Wait 等它落盘。
# 一律钉住 language = zh-CN：脚本里的断言都是按中文文案写的，而界面的默认值是 auto（跟随系统）
function New-TestIni([string]$ini, [string]$outDir, [int]$chunk, [int]$threads, [string]$sites) {
  $a = @('--init', '--config', $ini, '-o', $outDir, '-c', "$chunk", '-t', "$threads", '-s', $sites, '--lang', 'zh-CN')
  $p = Start-Process -FilePath $Exe -ArgumentList $a -PassThru -Wait
  if ($p.ExitCode -ne 0 -or -not (Test-Path $ini)) { Write-Host "!! --init 失败 (exit $($p.ExitCode)): $ini" }
}
function Open-Settings([IntPtr]$main) {
  [W]::Click($main, $idmSettings)
  Start-Sleep -Milliseconds 600
  return Get-SettingsHwnd $main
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
  [W]::Click($hwnd, 1500)
  Start-Sleep -Milliseconds 500
  $th = Get-TaskHwnd $hwnd
  if ($th -eq [IntPtr]::Zero) { Write-Host '!! 添加下载任务对话框未打开' }
  else {
    Write-Host '--- 添加下载任务窗口子控件 ---'
    foreach ($k in (Get-Kids $th)) {
      $name = if ($idMap.ContainsKey($k.Id)) { " $($idMap[$k.Id])" } else { '' }
      "  id=$($k.Id)$name  $($k.Cls)  $($k.Text)"
    }
    [W]::Click($th, 1504)
    Start-Sleep -Milliseconds 300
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
# 断言都按中文文案写：先生成一份 language = zh-CN 的配置（不然默认 auto 在本机可能是英文）
New-TestIni $cfg $Tmp 4 8 'hf,hf-mirror,modelscope'

Write-Host "=== 1) 启动界面（预填模型，不自动开始） ==="
$p = Start-Process -FilePath $Exe -ArgumentList @($spec, '--out', $Tmp, '--config', $cfg, '-c', '4', '-t', '8', '--exit-done') -PassThru
$hwnd = Wait-MainHwnd $p 15
if ($hwnd -eq [IntPtr]::Zero) { Write-Host '!! 主窗口在 15 秒内没出来（进程可能没起来），后面的检查无法进行'; exit 2 }
$kids = Get-Kids $hwnd
$kids | Group-Object Cls | ForEach-Object { "控件类 $($_.Name) x $($_.Count)" } | Sort-Object
$byId = @{}
foreach ($k in $kids) { if ($k.Id -gt 0) { $byId[$k.Id] = $k.H } }
$needIds = @(1002, 1017, 1019, 1028, 1400, 1401, 1402, 1500)
$missing = @($needIds | Where-Object { -not $byId.ContainsKey($_) })
Check ($missing.Count -eq 0) "主窗口控件齐全 1002/1017/1019/1028/1400/1401/1402/1500，缺 $(@($missing).Count) 个"
Check (-not $byId.ContainsKey(1505)) '没有 1505 独立“继续”按钮（1400 已复用成停止/继续）'
Check (@(@($kids | Where-Object { $_.Cls -eq 'Button' })).Count -eq 6) '主窗口 6 个 Button（浏览/打开目录/最近/添加任务/停止/取消）'
if (-not ($byId.ContainsKey(1017) -and $byId.ContainsKey(1028) -and $byId.ContainsKey(1400))) {
  Write-Host '!! 左侧列表(1017)/汇总行(1028)/停止-继续(1400) 不全，后面的检查无法进行'; exit 2
}
# 说明：跨进程读 EDIT 内容会被系统屏蔽（返回空），所以只能确认控件存在
"汇总行初始文本 : " + [W]::Txt($byId[1028])
$btn0Text = [W]::Txt($byId[1400]); $btn0On = [W]::IsWindowEnabled($byId[1400]); $addOn = [W]::IsWindowEnabled($byId[1500])
"未开始下载时: 1400 按钮文字=[$btn0Text] 可用=$btn0On (期望 [停止] False，无选中行)  添加下载任务可用=$addOn (期望 True)"
Check ($btn0Text -eq '停止' -and -not $btn0On) '未下载时 1400 文字=[停止] 且灰显'
Check $addOn '未下载时 1500 添加下载任务可用'

Write-Host "=== 2) 菜单打开设置窗口 → 点击“保存设置” → 确定 ==="
$sh = Open-Settings $hwnd
if ($sh -eq [IntPtr]::Zero) { Write-Host '!! 设置窗口未打开' }
else {
  $setKids = Get-Kids $sh
  $setIds = @{}
  foreach ($k in $setKids) { if ($k.Id -gt 0) { $setIds[$k.Id] = $k.H } }
  $setMissing = @(@(1005, 1006, 1007, 1008, 1009, 1013, 1014, 1450, 1451) | Where-Object { -not $setIds.ContainsKey($_) })
  foreach ($need in $setMissing) { Write-Host "设置窗口缺少控件: $need $($idMap[$need])" }
  Check ($setMissing.Count -eq 0) '设置窗口控件齐全 1005~1009/1013/1014/1450/1451'
  Check ($setIds.ContainsKey(1204)) '设置窗口有 sha256 台账跳过重复 勾选框 1204'
  # 设置窗口应居中在主窗口附近，而不是跑到显示器左上角
  $mr = [G]::Rect($hwnd); $sr = [G]::Rect($sh)
  if ($mr.Count -ge 4 -and $sr.Count -ge 4) {
    $mcx = [int](($mr[0] + $mr[2]) / 2); $mcy = [int](($mr[1] + $mr[3]) / 2)
    $scx = [int](($sr[0] + $sr[2]) / 2); $scy = [int](($sr[1] + $sr[3]) / 2)
    $dxc = $scx - $mcx; $dyc = $scy - $mcy
    "  设置窗位置 ($($sr[0]),$($sr[1])) $($sr[2]-$sr[0])x$($sr[3]-$sr[1])，主窗中心($mcx,$mcy)，中心偏差 $dxc, $dyc px  (期望接近 0)"
    Check ([Math]::Abs($dxc) -lt 80 -and [Math]::Abs($dyc) -lt 80) '设置窗口居中在主窗口上（中心偏差 < 80px）'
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

Write-Host "=== 3) 打开“添加下载任务”对话框，点“确定并下载” ==="
[W]::Click($hwnd, 1500)
Start-Sleep -Milliseconds 600
$th = Get-TaskHwnd $hwnd
if ($th -eq [IntPtr]::Zero) {
  Write-Host '!! 添加下载任务对话框未打开'
} else {
  $taskIds = @{}
  foreach ($k in (Get-Kids $th)) { if ($k.Id -gt 0) { $taskIds[$k.Id] = $k.H } }
  $taskMissing = @(@(1501, 1502, 1503, 1504, 1506, 1507, 1508, 1509, 1510) | Where-Object { -not $taskIds.ContainsKey($_) })
  foreach ($need in $taskMissing) { Write-Host "任务对话框缺少控件: $need $($idMap[$need])" }
  Check ($taskMissing.Count -eq 0) '添加下载任务对话框控件齐全 1501~1504 / 1506~1510（检测资源 + 资源列表 + 全选/全不选）'
  "任务对话框控件齐全；模型输入框已由命令行预填，点【确定并下载】"
  [W]::Click($th, 1503)
}
Check ($th -ne [IntPtr]::Zero) '点 1500 后“添加下载任务”对话框（AmdlAddTaskWindowClass）能打开'
# 任务刚加入时：解析状态要在左侧模型列表里占一行，整体信息那一行不该出现“正在解析”
$pendingRow = $false; $pendingSummary = $false; $parsingInSummary = $false
for ($j = 0; $j -lt 12; $j++) {
  $rows0 = [int][W]::Send($byId[1017], $LVM_GETITEMCOUNT, 0, 0)
  $st0 = [W]::Txt($byId[1028])
  if ($st0 -match '正在解析') { $parsingInSummary = $true }
  if ($st0 -match '状态见下方列表') {
    $pendingSummary = $true
    if ($rows0 -ge 1) { $pendingRow = $true; "  解析占位行约在 $(($j*4).ToString())00ms 出现: 文件行=$rows0  汇总=[$st0]"; break }
  }
  Start-Sleep -Milliseconds 400
}
"  解析占位行采样: 行出现=$pendingRow  汇总用过[状态见下方列表]=$pendingSummary  汇总里出现[正在解析]=$parsingInSummary (最后一项期望 False；前两项没采到只是解析太快，确定性检查见 -ResolveRowTest)"
Check (-not $parsingInSummary) '整体信息行（1028）不出现“正在解析”'
$shotDone = $false
$sawStopBtn = $false; $maxChunkRows = 0
for ($i = 0; $i -lt 22; $i++) {  # 最多 44 秒：站点列表 API 偶尔要十几秒才解析出来，必须等到真开始下载再点停止
  Start-Sleep -Seconds 2
  $rows = [int][W]::Send($byId[1017], $LVM_GETITEMCOUNT, 0, 0)
  $st = [W]::Txt($byId[1028])
  "  t=$($i*2+2)s 文件行=$rows"
  "    汇总: $st"
  # 分块列表是下载时才创建的，$byId 是启动时的快照，必须重新枚举
  $chunkRows = 0
  foreach ($k in (Get-Kids $hwnd)) {
    if ($k.Id -ge 1420 -and $k.Id -lt 1450) {
      $c = [int][W]::Send($k.H, $LVM_GETITEMCOUNT, 0, 0)
      if ($c -gt $chunkRows) { $chunkRows = $c }
    }
  }
  $btnNote = if ($st -match '状态见下方列表') { '这一拍还在解析：只有占位行，没有可操作文件，灰显是对的' } else { '期望 [停止] True，已自动选中首行' }
  $b1400 = [W]::Txt($byId[1400]); $on1400 = [W]::IsWindowEnabled($byId[1400]); $on1500 = [W]::IsWindowEnabled($byId[1500])
  if ($chunkRows -gt $maxChunkRows) { $maxChunkRows = $chunkRows }
  if ($chunkRows -ge 1 -and $b1400 -eq '停止' -and $on1400) { $sawStopBtn = $true }
  if ($st -match '状态见下方列表' -and $on1400) { $script:parseBtnOn = $true }   # 占位行不该能点停止
  "    下载中: 1400=[$b1400] 可用=$on1400 ($btnNote)  添加下载任务可用=$on1500 (期望 True)  分块行=$chunkRows"
  # 下载若干秒后再截图：这样分块列表里既有“下载中/等待”也有“完成”，能看到行是按状态分组的
  if ($Shot -ne '' -and -not $shotDone -and $rows -ge 1 -and $chunkRows -ge 1 -and $i -ge 4) {
    Save-Shot $hwnd $Shot
    if ($ChunkTailShot -ne '') {  # 滚到列表末尾再截一张：完成的分块已隐藏，末尾应是等待/失败行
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
  # 已经在下载（1400 亮着、分块列表有条目）而且该截的图截完了 → 立刻结束采样去点停止，
  # 别让 418MB 在下限时间里下完（下载完就没有“已停止”可验了）
  if ($sawStopBtn -and ($shotDone -or $Shot -eq '')) { break }
}
if ($Shot -ne '' -and -not $shotDone) { Save-Shot $hwnd $Shot }
Check $sawStopBtn '下载中 1400 文字=[停止] 且可用（自动选中首行）'
Check ($maxChunkRows -ge 1) '下载中右侧分块列表（1420 系列）有条目'
Check (-not $script:parseBtnOn) '解析那一拍（列表里只有占位行）1400 不亮'
Write-Host "=== 4) 点击“停止” ==="
[W]::Click($hwnd, 1400)
if (-not $p.WaitForExit(60000)) { Write-Host '超时未退出'; Stop-Process -Id $p.Id -Force }
Write-Host "第一次退出码 = $($p.ExitCode)  (期望 130 = 已取消)"
Get-ChildItem $Tmp | ForEach-Object { "  $($_.Name)  $($_.Length)" }
$stateName = ($spec -split '/')[-1] + '.state'
if (Test-Path "$Tmp\$stateName") {
  $s = Get-Content "$Tmp\$stateName" -Raw
  Write-Host ('  state: ' + $s.Substring(0, [Math]::Min(140, $s.Length)))
}
Check ($p.ExitCode -eq 130) '主流程：点 1400 停止后退出码 130'
Check ((Test-Path "$Tmp\$(($spec -split '/')[-1]).part") -and (Test-Path "$Tmp\$stateName")) '主流程：停止后 .part 与 .state 都保留'

Write-Host "=== 5) 再次启动，从断点续传至完成 ==="
$p2 = Start-Process -FilePath $Exe -ArgumentList @($spec, '--config', $cfg, '--autostart', '--exit-done') -Wait -PassThru
Write-Host "第二次退出码 = $($p2.ExitCode)  (期望 0)"
Get-ChildItem $Tmp | ForEach-Object { "  $($_.Name)  $($_.Length)" }
$final = Join-Path $Tmp (($spec -split '/')[-1])
$h = ''
if (Test-Path $final) {
  $h = ((certutil -hashfile $final SHA256 | Select-Object -Index 1) -replace ' ', '')
  Write-Host "  最终 sha256: $h"
}
Check ($p2.ExitCode -eq 0) '主流程：第二次启动从断点续传并完成，退出码 0'
Check ($h -eq '92b66126e73e6667ef701c253d0a6be8e6709bb6a03436de226b4f64ff3cbf35') '主流程：418MB model.onnx 的 sha256 与基线一致'
Check ((Test-Path "$Tmp\download.log") -and ((Get-Content "$Tmp\download.log" -Raw) -match '续传: ')) '主流程：日志里有“续传: … 已完成 x/y 块”（不是从头下）'
Write-Host '=== 6) 检查自动保存的目录/模型（未点“保存设置”也应写入） ==='
if (Test-Path $cfg) {
  Get-Content $cfg -Encoding UTF8 | Select-String -Pattern '^(out_dir|recent_dirs|last_models)\s*=' | ForEach-Object { "  $_" }
  $autoSave = Get-Content $cfg -Encoding UTF8 -Raw
  Check ($autoSave -imatch ('out_dir\s*=\s*' + [regex]::Escape($Tmp))) '自动保存：out_dir 就是本次下载目录（没点保存设置也写回）'
  Check ($autoSave -imatch 'last_models\s*=.*model\.onnx') '自动保存：last_models 记下这条写法'
} else { Write-Host '!! 未写出配置文件' }
if ($PerFileTest) {
  Write-Host '=== 7) 按文件停止 / 取消（-PerFileTest）==='
  $pf = Join-Path $Tmp 'perfile'
  New-Item -ItemType Directory -Force -Path $pf | Out-Null
  $pfCfg = Join-Path $pf 'pf.ini'
  New-TestIni $pfCfg $pf 4 8 'hf,hf-mirror,modelscope'
  $fileName = ($spec -split '/')[-1]

  function Wait-LogThenClick([System.Diagnostics.Process]$proc, [string]$outDir, [int]$btnId, [string]$confirmTitle = '') {
    $deadline = (Get-Date).AddSeconds(60)
    while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
      Start-Sleep -Milliseconds 500
      if ((Test-Path "$outDir\download.log") -and (Get-Content "$outDir\download.log" -Raw) -match '开始下载') { break }
    }
    if ($proc.HasExited) { "进程提前退出: $($proc.ExitCode)"; return }
    Start-Sleep -Seconds 2
    $hwnd = $proc.MainWindowHandle
    if ($btnId -eq 1400) {
      # 下载中：复用按钮 1400 应当写“停止”并且可用（停下后同一按钮会变“继续”，见 -ResumeTest）
      $idsW = @{}
      foreach ($k in (Get-Kids $hwnd)) { if ($k.Id -gt 0) { $idsW[$k.Id] = $k.H } }
      if ($idsW.ContainsKey(1400)) {
        $script:pfBtnText = [W]::Txt($idsW[1400]); $script:pfBtnOn = [W]::IsWindowEnabled($idsW[1400])
        "    点停止前: 1400 按钮=[$script:pfBtnText] 可用=$script:pfBtnOn (期望 [停止] True)  汇总行含正在解析=$([W]::Txt($idsW[1028]) -match '正在解析')"
      }
    }
    [W]::Click($hwnd, $btnId)
    if ($confirmTitle -ne '') { Answer-Confirm $confirmTitle }
    if (-not $proc.WaitForExit(60000)) { Write-Host '超时未退出'; Stop-Process -Id $proc.Id -Force }
  }

  $p3 = Start-Process -FilePath $Exe -ArgumentList @($spec, '--config', $pfCfg, '--autostart', '--exit-done') -PassThru
  Wait-LogThenClick $p3 $pf 1400
  "停止按钮退出码 = $($p3.ExitCode)  (期望 130)"
  "停止后 part=$((Test-Path "$pf\$fileName.part")) state=$((Test-Path "$pf\$fileName.state"))  (期望 True True)"
  Check ($script:pfBtnText -eq '停止' -and $script:pfBtnOn) '按文件：下载中 1400 文字=[停止] 且可用'
  Check ($p3.ExitCode -eq 130) '按文件“停止”：退出码 130'
  Check ((Test-Path "$pf\$fileName.part") -and (Test-Path "$pf\$fileName.state")) '按文件“停止”：.part/.state 都保留'

  # 从头下 + 清空日志，否则“开始下载”会匹配到上一轮的旧日志，点击太早导致按钮未生效
  Remove-Item "$pf\download.log", "$pf\$fileName.part", "$pf\$fileName.state" -Force -ErrorAction SilentlyContinue
  $p4 = Start-Process -FilePath $Exe -ArgumentList @($spec, '--config', $pfCfg, '--autostart', '--exit-done') -PassThru
  Wait-LogThenClick $p4 $pf 1401 '确认取消'
  "取消按钮退出码 = $($p4.ExitCode)  (期望 130)"
  "取消后 part=$((Test-Path "$pf\$fileName.part")) state=$((Test-Path "$pf\$fileName.state"))  (期望 False False)"
  Check ($p4.ExitCode -eq 130) '按文件“取消”：退出码 130'
  Check (-not (Test-Path "$pf\$fileName.part") -and -not (Test-Path "$pf\$fileName.state")) '按文件“取消”：.part/.state 已删除'
}
if ($ResumeTest) {
  Write-Host '=== 8) 停止后 1400 按钮变[继续]，点一下从断点接着传（不用重新添加任务）==='
  $rz = Join-Path $Tmp 'resume'
  Remove-Item $rz -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force -Path $rz | Out-Null
  $rzCfg = Join-Path $rz 'rz.ini'
  New-TestIni $rzCfg $rz 4 6 'hf,hf-mirror'
  # 不带动作参数：--max-time 到点引擎自己停，窗口留在界面上，这时才能点“继续”
  $p6 = Start-Process -FilePath $Exe -ArgumentList @($Spec, '--config', $rzCfg, '--autostart', '--max-time', '6') -PassThru
  function Get-Ids6([System.Diagnostics.Process]$pr) {
    $m = @{}
    foreach ($k in (Get-Kids $pr.MainWindowHandle)) { if ($k.Id -gt 0) { $m[$k.Id] = $k.H } }
    return $m
  }
  $dl = (Get-Date).AddSeconds(45)
  $ids6 = @{}
  $onResume = $false
  $btn1 = ''
  while ((Get-Date) -lt $dl -and -not $p6.HasExited) {
    Start-Sleep -Milliseconds 700
    $ids6 = Get-Ids6 $p6
    # 1400 是复用按钮：下载中写“停止”，选中已停止的那一行后写“继续”，这时点它就是从断点接着传
    if ($ids6.ContainsKey(1400) -and [W]::IsWindowEnabled($ids6[1400]) -and [W]::Txt($ids6[1400]) -eq '继续') {
      $onResume = $true
      $btn1 = [W]::Txt($ids6[1400])
      break
    }
  }
  $sum1 = if ($ids6.ContainsKey(1028)) { [W]::Txt($ids6[1028]) } else { '(无汇总行)' }
  "  --max-time 停止后: 1400 文字=[$btn1] 可用=$onResume (期望 [继续] True，选中停止行即可续传)"
  "  汇总行: $sum1   (期望含 已停止 1)"
  Check ($btn1 -eq '继续' -and $onResume) '续传：--max-time 停止后 1400 文字变[继续] 且可用'
  Check ($sum1 -match '已停止 1') '续传：汇总行末尾写“已停止 1”'
  if (-not $onResume) { Write-Host '!! 1400 没有变成“继续”，后面的检查跳过' }
  else {
    [W]::Click($p6.MainWindowHandle, 1400)  # 同一个按钮，这时它是“继续”
    $dl2 = (Get-Date).AddSeconds(30)
    $resumed = $false
    $sum2 = ''
    while ((Get-Date) -lt $dl2) {
      Start-Sleep -Milliseconds 700
      $ids6 = Get-Ids6 $p6
      if (-not $ids6.ContainsKey(1028)) { continue }
      $sum2 = [W]::Txt($ids6[1028])
      if ($sum2 -notmatch '已停止' -and $sum2 -match '下载中 [1-9]') { $resumed = $true; break }
    }
    $rows6 = if ($ids6.ContainsKey(1017)) { [int][W]::Send($ids6[1017], $LVM_GETITEMCOUNT, 0, 0) } else { 0 }
    $btn2 = if ($ids6.ContainsKey(1400)) { [W]::Txt($ids6[1400]) } else { '(无按钮)' }
    "  点[继续]之后: 重新下载中=$resumed (期望 True)  文件行=$rows6 (期望 1，行不会被删掉重建)  1400 文字回到=[$btn2] (期望 停止)"
    "  汇总行: $sum2"
    $lg6 = if (Test-Path "$rz\download.log") { Get-Content "$rz\download.log" -Encoding UTF8 -Raw } else { '' }
    $kResume = ($lg6 -match '继续 \d+ 个任务里的')
    $kPrepare = ($lg6 -match '准备继续')
    $kKeep = ($lg6 -match '已停止，保留断点')
    "  日志: 含[准备继续]=$kPrepare  含[已停止，保留断点]=$kKeep  （菜单 2013 才会写的[继续 N 个任务]=$kResume，按钮走的是单文件续传）"
    $hasPart = Test-Path "$rz\model.onnx.part"
    $hasState = Test-Path "$rz\model.onnx.state"
    "  断点文件: part=$hasPart state=$hasState (期望 True True)"
    Check $resumed '续传：点 1400（继续）之后汇总行重新出现“下载中 1”、没有“已停止”'
    Check ($rows6 -ge 1) '续传：左侧还是那一行，没有被删掉重建'
    Check ($btn2 -eq '停止') '续传：续传开始后 1400 文字回到[停止]'
    Check ($kPrepare -and $kKeep) '续传：日志有[准备继续: … 已完成 x/y 块] 与[已停止，保留断点可续传]'
    Check ($hasPart -and $hasState) '续传：续传过程中断点文件还在'
    # 再停一次：1400 应当又变回“继续”（可以反复续传）
    if ($ids6.ContainsKey(1400) -and [W]::IsWindowEnabled($ids6[1400]) -and [W]::Txt($ids6[1400]) -eq '停止') {
      [W]::Click($p6.MainWindowHandle, 1400)
      $dl3 = (Get-Date).AddSeconds(25)
      $again = $false
      while ((Get-Date) -lt $dl3 -and -not $p6.HasExited) {
        Start-Sleep -Milliseconds 700
        $ids6 = Get-Ids6 $p6
        if ($ids6.ContainsKey(1400) -and [W]::IsWindowEnabled($ids6[1400]) -and [W]::Txt($ids6[1400]) -eq '继续') { $again = $true; break }
      }
      "  第二次停止后: 1400 又变回 [继续] 可用=$again (期望 True，可以反复续传)"
    } else {
      Write-Host '!! 续传后 1400 没有回到“停止”，跳过反复续传的检查'
    }
  }
  if (-not $p6.HasExited) {
    [W]::PostMessageW($p6.MainWindowHandle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null  # WM_CLOSE
    if (-not $p6.WaitForExit(60000)) { Stop-Process -Id $p6.Id -Force }
  }
  $partAfter = Test-Path "$rz\model.onnx.part"
  $stateAfter = Test-Path "$rz\model.onnx.state"
  "  退出码=$($p6.ExitCode)  关闭后 part=$partAfter state=$stateAfter (期望断点还在)"
  Check ($again -eq $true) '续传：第二次停止后 1400 又变回[继续]（可以反复续传）'
  Check ($p6.ExitCode -eq 130) '续传：关闭时退出码 130（有文件被停止）'
  Check ($partAfter -and $stateAfter) '续传：关窗后断点仍在（下次启动还能接着下）'
  Get-Content "$rz\download.log" -Encoding UTF8 | Select-Object -Last 12 | ForEach-Object { "    $_" }
}
if ($StopCancelTest) {
  Write-Host '=== 8b) 已经“停止”的文件也要能“取消”：断点当场删掉、按钮变灰 ==='
  $sc = Join-Path $Tmp 'stopcancel'
  Remove-Item $sc -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force -Path $sc | Out-Null
  $scCfg = Join-Path $sc 'sc.ini'
  New-TestIni $scCfg $sc 4 6 'hf,hf-mirror'
  $scFile = ($Spec -split '/')[-1]
  # --max-time 到点引擎自己停（效果等同用户点“停止”），窗口留在界面上，这时才能对“已停止”的行点“取消”
  $p7 = Start-Process -FilePath $Exe -ArgumentList @($Spec, '--config', $scCfg, '--autostart', '--max-time', '5') -PassThru
  $end7 = (Get-Date).AddSeconds(60)
  $ids7 = @{}
  $stoppedRow = $false
  while ((Get-Date) -lt $end7 -and -not $p7.HasExited) {
    Start-Sleep -Milliseconds 700
    $ids7 = @{}
    foreach ($k in (Get-Kids $p7.MainWindowHandle)) { if ($k.Id -gt 0) { $ids7[$k.Id] = $k.H } }
    if ($ids7.ContainsKey(1400) -and [W]::IsWindowEnabled($ids7[1400]) -and [W]::Txt($ids7[1400]) -eq '继续') { $stoppedRow = $true; break }
  }
  $cancelOn = if ($ids7.ContainsKey(1401)) { [W]::IsWindowEnabled($ids7[1401]) } else { $false }
  $sum7 = if ($ids7.ContainsKey(1028)) { [W]::Txt($ids7[1028]) } else { '(无汇总行)' }
  # .state 是定时存盘（5 秒一次）+ 停止时补一次；`--max-time 5` 时停止那一刻可能刚好在两次存盘之间，
  # 所以这里给断点文件最多 6 秒出现的时间，别把“写盘时序”当成行为错误
  $partBefore = $false
  $stateBefore = $false
  $endSC = (Get-Date).AddSeconds(6)
  while ((Get-Date) -lt $endSC) {
    $partBefore = Test-Path "$sc\$scFile.part"
    $stateBefore = Test-Path "$sc\$scFile.state"
    if ($partBefore -and $stateBefore) { break }
    Start-Sleep -Milliseconds 300
  }
  "  停止之后（1400=[继续]）: 1401 取消可用=$cancelOn (期望 True)  断点 part=$partBefore state=$stateBefore (期望 True True)"
  if (-not ($partBefore -and $stateBefore)) {  # 失败时把目录实际内容打出来，免得只能靠猜
    "  目录 $sc 实际内容: " + ((Get-ChildItem $sc -Recurse -Force -ErrorAction SilentlyContinue | ForEach-Object { "$($_.FullName.Substring($sc.Length + 1))($($_.Length))" }) -join '  ')
  }
  "  汇总行: $sum7   (期望含 已停止 1)"
  Check $stoppedRow '已停止：1400 文字为[继续] 且可用（选中停下的那一行）'
  Check $cancelOn '已停止的行：1401 取消可用（断点还在就能取消）'
  Check ($partBefore -and $stateBefore) '已停止的行：取消之前 .part/.state 还在'
  Check ($sum7 -match '已停止 1') '已停止的行：汇总行写“已停止 1”'

  if (-not ($stoppedRow -and $cancelOn)) { Write-Host '!! “已停止 + 取消可用”不成立，跳过点取消之后的检查' }
  else {
    # 关键：这时文件已经“停止”（--max-time 到点），点“取消”必须能把断点删掉——
    # 要么当场删（没有分块在写），要么由引擎等分块退出后删，但一定是在进程还活着的时候
    [W]::Click($p7.MainWindowHandle, 1401)
    Answer-Confirm '确认取消'
    $end8 = (Get-Date).AddSeconds(12)
    $goneWhileAlive = $false
    while ((Get-Date) -lt $end8) {
      Start-Sleep -Milliseconds 400
      if (-not (Test-Path "$sc\$scFile.part") -and -not (Test-Path "$sc\$scFile.state")) { $goneWhileAlive = -not $p7.HasExited; break }
      if ($p7.HasExited) { break }
    }
    $aliveNote = if ($p7.HasExited) { '进程已退出' } else { '进程还活着' }
    "  点[取消]并确认之后（$aliveNote）: part=$((Test-Path "$sc\$scFile.part")) state=$((Test-Path "$sc\$scFile.state"))  (期望 False False，而且要在进程退出之前就删掉)"
    Check $goneWhileAlive '已停止的行点“取消”：进程还在时断点就被删掉（不是等 run() 收尾）'
    Start-Sleep -Milliseconds 1500  # 界面 250ms 一拍；延迟删除时要等它把状态列/按钮/汇总行刷过来
    $lg7 = if (Test-Path "$sc\download.log") { Get-Content "$sc\download.log" -Encoding UTF8 -Raw } else { '' }
    $deferred = $lg7 -match '有分块还没退出，等它们停下来再删断点'
    "  删除路径: 延迟删除（当时还有分块没退出）=$deferred  日志有[已取消并删除断点]=$($lg7 -match '已取消并删除断点')"
    $ids7 = @{}
    foreach ($k in (Get-Kids $p7.MainWindowHandle)) { if ($k.Id -gt 0) { $ids7[$k.Id] = $k.H } }
    $b1400 = if ($ids7.ContainsKey(1400)) { [W]::Txt($ids7[1400]) } else { '(无按钮)' }
    $on1400 = if ($ids7.ContainsKey(1400)) { [W]::IsWindowEnabled($ids7[1400]) } else { $true }
    $on1401 = if ($ids7.ContainsKey(1401)) { [W]::IsWindowEnabled($ids7[1401]) } else { $true }
    $sum8 = if ($ids7.ContainsKey(1028)) { [W]::Txt($ids7[1028]) } else { '(无汇总行)' }
    "  取消之后: 1400=[$b1400] 可用=$on1400  1401 可用=$on1401 (期望两个都 False：断点已删，只能重新添加任务)"
    "  汇总行: $sum8   (期望不含 已停止)"
    Check ((-not $on1400) -and (-not $on1401)) '已取消的行：1400/1401 都灰显（1400 文字回到停止，且不能点）'
    Check ($sum8 -notmatch '已停止') '已取消的行：汇总行不再写“已停止”'
    $lg7 = if (Test-Path "$sc\download.log") { Get-Content "$sc\download.log" -Encoding UTF8 -Raw } else { '' }
    Check ($lg7 -match '已取消并删除断点') '日志有[已取消并删除断点]'
  }
  if (-not $p7.HasExited) {
    [W]::PostMessageW($p7.MainWindowHandle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null  # WM_CLOSE
    if (-not $p7.WaitForExit(60000)) { Stop-Process -Id $p7.Id -Force }
  }
  "  退出码=$($p7.ExitCode)  关闭后 part=$((Test-Path "$sc\$scFile.part")) state=$((Test-Path "$sc\$scFile.state")) (期望 130 / False False)"
  Check ($p7.ExitCode -eq 130) '已停止后取消：退出码 130'
  Check (-not (Test-Path "$sc\$scFile.part") -and -not (Test-Path "$sc\$scFile.state")) '已停止后取消：关窗之后断点也没有（saveStateAll 不会把 .state 写回来）'
  Get-Content "$sc\download.log" -Encoding UTF8 | Select-Object -Last 12 | ForEach-Object { "    $_" }
}
if ($RestartCancelTest) {
  Write-Host '=== 8c) 已取消的行：右键菜单可以“重新开始 / 清除” ==='
  $cv = Join-Path $Tmp 'cancelrestart'
  Remove-Item $cv -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force -Path $cv | Out-Null
  $cvCfg = Join-Path $cv 'cv.ini'
  New-TestIni $cvCfg $cv 4 6 'hf,hf-mirror'
  $cvFile = ($Spec -split '/')[-1]
  # --max-time 让引擎自己停下来（等同用户点“停止”），然后点“取消”把断点删掉，这一行才变成“已取消”
  $p9 = Start-Process -FilePath $Exe -ArgumentList @($Spec, '--config', $cvCfg, '--autostart', '--max-time', '5') -PassThru
  $hwnd9 = Wait-MainHwnd $p9
  if ($hwnd9 -eq [IntPtr]::Zero) {
    Write-Host '!! 主窗口没起来，跳过“取消后重新开始/清除”用例'
    Check $false '重新开始/清除：主窗口能打开'
  } else {
    function Get-Ids9 { $m = @{}; foreach ($k in (Get-Kids $hwnd9)) { if ($k.Id -gt 0) { $m[$k.Id] = $k.H } }; return $m }
    $end9 = (Get-Date).AddSeconds(60)
    $stopped9 = $false
    while ((Get-Date) -lt $end9 -and -not $p9.HasExited) {
      Start-Sleep -Milliseconds 700
      $m9 = Get-Ids9
      if ($m9.ContainsKey(1400) -and [W]::IsWindowEnabled($m9[1400]) -and [W]::Txt($m9[1400]) -eq '继续') { $stopped9 = $true; break }
    }
    Check $stopped9 '重新开始/清除：先让文件停下来（1400=[继续]）'
    [W]::Click($hwnd9, 1401)
    Answer-Confirm '确认取消'
    $gone9 = $false
    $end10 = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $end10 -and -not $p9.HasExited) {
      Start-Sleep -Milliseconds 400
      if (-not (Test-Path "$cv\$cvFile.part") -and -not (Test-Path "$cv\$cvFile.state")) { $gone9 = $true; break }
    }
    Check $gone9 '重新开始/清除：取消后 .part/.state 已删除'
    Start-Sleep -Milliseconds 1200
    $m9 = Get-Ids9
    $off1400 = -not [W]::IsWindowEnabled($m9[1400])
    $off1401 = -not [W]::IsWindowEnabled($m9[1401])
    "  取消之后: 1400 灰=$off1400  1401 灰=$off1401  (期望 True True)"
    Check ($off1400 -and $off1401) '重新开始/清除：已取消的行 1400/1401 灰显'
    # 重新开始（右键菜单命令号 1511；走同一个 WM_COMMAND 分支，脚本才好触发）
    [W]::Click($hwnd9, 1511)
    $started9 = $false
    $end11 = (Get-Date).AddSeconds(20)
    while ((Get-Date) -lt $end11 -and -not $p9.HasExited) {
      Start-Sleep -Milliseconds 400
      $lg9 = if (Test-Path "$cv\download.log") { Get-Content "$cv\download.log" -Encoding UTF8 -Raw } else { '' }
      if ($lg9 -match '重新开始:' -and (Test-Path "$cv\$cvFile.part")) { $started9 = $true; break }
    }
    $m9 = Get-Ids9
    $btn9 = if ($m9.ContainsKey(1400)) { [W]::Txt($m9[1400]) } else { '(无)' }
    $on1400 = if ($m9.ContainsKey(1400)) { [W]::IsWindowEnabled($m9[1400]) } else { $false }
    "  重新开始之后: 1400=[$btn9] 可用=$on1400  part=$((Test-Path "$cv\$cvFile.part"))  (期望 [停止] / True / True)"
    Check $started9 '重新开始：从零重新开始下载（.part 重新出现，日志有[重新开始]）'
    Check ($btn9 -eq '停止' -and $on1400) '重新开始：那一行又变成下载中（1400=[停止] 可用）'
    # 再取消一次，然后“清除”：文件行从列表里消失（这个任务只剩一行“已取消”的占位行）
    [W]::Click($hwnd9, 1401)
    Answer-Confirm '确认取消'
    $gone9b = $false
    $end12 = (Get-Date).AddSeconds(25)
    while ((Get-Date) -lt $end12 -and -not $p9.HasExited) {
      Start-Sleep -Milliseconds 400
      if (-not (Test-Path "$cv\$cvFile.part") -and -not (Test-Path "$cv\$cvFile.state")) { $gone9b = $true; break }
    }
    Check $gone9b '重新开始后再取消：断点又能删掉'
    [W]::Click($hwnd9, 1512)
    $rows9 = -1
    $end13 = (Get-Date).AddSeconds(10)
    while ((Get-Date) -lt $end13 -and -not $p9.HasExited) {
      Start-Sleep -Milliseconds 400
      $m9 = Get-Ids9
      $lg9 = if (Test-Path "$cv\download.log") { Get-Content "$cv\download.log" -Encoding UTF8 -Raw } else { '' }
      if ($m9.ContainsKey(1017)) { $rows9 = [int][W]::Send($m9[1017], $LVM_GETITEMCOUNT, 0, 0) }
      if (($lg9 -match '已从列表清除') -and $rows9 -eq 0) { break }
    }
    $sum9 = if ($m9.ContainsKey(1028)) { [W]::Txt($m9[1028]) } else { '(无汇总行)' }
    "  清除之后: 左侧行数=$rows9 (期望 0 = 文件行和任务占位行都不留)  汇总行=$sum9"
    Check ($lg9 -match '已从列表清除') '清除：日志有[已从列表清除]'
    Check ($rows9 -eq 0) '清除：文件行消失，任务占位行也不再显示（左侧列表清空）'
    Check ($sum9 -notmatch '已停止') '清除：汇总行不再写“已停止”'
    Check ($sum9 -eq '尚未添加模型') '清除：汇总行回到[尚未添加模型]'
    if (-not $p9.HasExited) {
      [W]::PostMessageW($hwnd9, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
      if (-not $p9.WaitForExit(60000)) { Stop-Process -Id $p9.Id -Force }
    }
    "  退出码=$($p9.ExitCode)  (期望 130)"
    Check ($p9.ExitCode -eq 130) '重新开始/清除：关闭时退出码 130（有被取消的文件）'
    Get-Content "$cv\download.log" -Encoding UTF8 | Select-Object -Last 10 | ForEach-Object { "    $_" }
  }
}
if ($MultiTabTest) {
  Write-Host '=== 9) 多文件：左侧行数与右侧 Tab 页数一致 ==='
  $mt = Join-Path $Tmp 'multitab'
  New-Item -ItemType Directory -Force -Path $mt | Out-Null
  $mtCfg = Join-Path $mt 'mt.ini'
  New-TestIni $mtCfg $mt 4 8 'hf,hf-mirror,modelscope'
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
  Check ($tabs -ge 2 -and $rows -eq $tabs) '多文件：左侧行数 == 右侧 Tab 页数（解析占位行不会多算一行）'
  if ($MultiShot -ne '' -and $rows -ge 2) { Save-Shot $p5.MainWindowHandle $MultiShot }
  if (-not $p5.HasExited) {
    [W]::PostMessageW($p5.MainWindowHandle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null  # WM_CLOSE
    if (-not $p5.WaitForExit(60000)) { Stop-Process -Id $p5.Id -Force }
  }
}
if ($ProbeTest) {
  Write-Host '=== 9b) 添加下载任务里“检测资源”：先看清单、勾选后只下勾上的文件 ==='
  $pb = Join-Path $Tmp 'probe'
  Remove-Item $pb -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force -Path $pb | Out-Null
  $pbCfg = Join-Path $pb 'pb.ini'
  New-TestIni $pbCfg $pb 4 6 'hf,hf-mirror'
  $spec8 = 'Xenova/bert-base-uncased/*.json'
  # 跨进程给 EDIT 写/读文本都不行（SetWindowTextW 到了别的进程的控件上不生效，
  # GetWindowTextW 也读不回来），所以用命令行把写法交给应用自己预填（进程内 SetWindowText）
  $p8 = Start-Process -FilePath $Exe -ArgumentList @($spec8, '--config', $pbCfg) -PassThru
  $hwnd8 = Wait-MainHwnd $p8
  if ($hwnd8 -eq [IntPtr]::Zero) {
    Write-Host '!! 主窗口没起来，跳过检测资源用例'
    Check $false '检测资源：主窗口能打开'
  } else {
    function Get-MainIds8 { $m = @{}; foreach ($k in (Get-Kids $hwnd8)) { if ($k.Id -gt 0) { $m[$k.Id] = $k.H } }; return $m }
    function Get-Rows8 { $m = Get-MainIds8; if ($m.ContainsKey(1017)) { return [int][W]::Send($m[1017], $LVM_GETITEMCOUNT, 0, 0) }; return 0 }
    [W]::Click($hwnd8, 1500)
    Start-Sleep -Milliseconds 700
    $td = Get-TaskHwnd $hwnd8
    Check ($td -ne [IntPtr]::Zero) '检测资源：添加下载任务对话框能打开'
    if ($td -ne [IntPtr]::Zero) {
      $tdIds = @{}
      foreach ($k in (Get-Kids $td)) { if ($k.Id -gt 0) { $tdIds[$k.Id] = $k.H } }
      $probeMissing = @(@(1506, 1507, 1508, 1509, 1510) | Where-Object { -not $tdIds.ContainsKey($_) })
      foreach ($need in $probeMissing) { Write-Host "任务对话框缺少控件: $need $($idMap[$need])" }
      Check ($probeMissing.Count -eq 0) '检测资源：控件齐全（1506 检测 / 1507 状态 / 1508 清单 / 1509 全选 / 1510 全不选）'
      "  写法: $spec8（命令行预填）  点【检测资源】…"
      [W]::Click($td, 1506)
      $dl8 = (Get-Date).AddSeconds(90)
      $n8 = 0
      while ((Get-Date) -lt $dl8 -and -not $p8.HasExited) {
        Start-Sleep -Milliseconds 500
        $n8 = [int][W]::Send($tdIds[1508], $LVM_GETITEMCOUNT, 0, 0)
        if ($n8 -ge 2) { break }
      }
      $st8 = [W]::Txt($tdIds[1507])
      "  检测到 $n8 个文件；状态行: $st8  (期望 >=2，且写 检测到 N 个文件，已勾选 N 个)"
      Check ($n8 -ge 2) '检测资源：清单里列出了解析出来的多个文件'
      Check (($st8 -match "检测到 $n8 个文件") -and ($st8 -match "已勾选 $n8 个")) '检测资源：状态行写“检测到 N 个文件，已勾选 N 个”（默认全勾）'
      # 全不选 → 点确定应被拦下
      [W]::Click($td, 1510)   # 全不选
      Start-Sleep -Milliseconds 400
      $st9 = [W]::Txt($tdIds[1507])
      "  点【全不选】后状态行: $st9  (期望 已勾选 0 个)"
      Check ($st9 -match '已勾选 0 个') '检测资源：全不选后状态行写“已勾选 0 个”'
      [W]::Click($td, 1503)   # 确定并下载
      $box = [IntPtr]::Zero
      $dl9 = (Get-Date).AddSeconds(8)
      while ((Get-Date) -lt $dl9) {
        $box = [W]::FindWindowW('#32770', '提示')
        if ($box -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 200
      }
      if ($box -ne [IntPtr]::Zero) { [W]::PostMessageW($box, 0x0111, [IntPtr]1, [IntPtr]::Zero) | Out-Null }  # IDOK
      Start-Sleep -Milliseconds 700
      $rows9 = Get-Rows8
      $dlgStillOpen = ((Get-TaskHwnd $hwnd8) -ne [IntPtr]::Zero)
      "  一个都没勾时点【确定并下载】: 弹提示框=$($box -ne [IntPtr]::Zero)  对话框还开着=$dlgStillOpen  主列表行数=$rows9  (期望 True True 0)"
      Check (($box -ne [IntPtr]::Zero) -and $dlgStillOpen -and $rows9 -eq 0) '检测资源：一个都没勾时不会开始下载（提示后留在对话框里）'
      # 全选 → 确定 → 按检测结果建任务
      [W]::Click($td, 1509)   # 全选
      Start-Sleep -Milliseconds 400
      $stA = [W]::Txt($tdIds[1507])
      Check ($stA -match "已勾选 $n8 个") '检测资源：全选后状态行又回到“已勾选 N 个”'
      [W]::Click($td, 1503)
      $dlA = (Get-Date).AddSeconds(30)
      $rows8 = 0
      while ((Get-Date) -lt $dlA -and -not $p8.HasExited) {
        Start-Sleep -Milliseconds 500
        $rows8 = Get-Rows8
        if ($rows8 -ge $n8) { break }
      }
      "  点【确定并下载】后主列表行数=$rows8  (期望 $n8)"
      Check ($rows8 -eq $n8) "检测资源：按勾选结果只建了勾选的 $n8 个下载任务"
      $lg8 = if (Test-Path "$pb\download.log") { Get-Content "$pb\download.log" -Encoding UTF8 -Raw } else { '' }
      Check ($lg8 -match '按勾选的 \d+ 个文件添加任务') '检测资源：日志写“按勾选的 N 个文件添加任务”'
      Check ($lg8 -match "按检测结果下载 $n8 个文件") '检测资源：下载走的是检测结果（不再重新解析写法）'
      Start-Sleep -Milliseconds 800
      if (-not $p8.HasExited) {
        [W]::PostMessageW($hwnd8, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null  # WM_CLOSE
        if (-not $p8.WaitForExit(60000)) { Stop-Process -Id $p8.Id -Force }
      }
      "  关闭后退出码=$($p8.ExitCode)  (期望 0 或 130)"
      Check ($p8.ExitCode -eq 0 -or $p8.ExitCode -eq 130) '检测资源：用完能正常关窗退出'
    }
  }
}

if ($HashSkipTest) {
  Write-Host '=== 10) 写法带 #sha256：GUI 也认，本地已有（哪怕改过名）就不再下载 ==='
  $hs = Join-Path $Tmp 'hashskip'
  Remove-Item $hs -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force -Path $hs | Out-Null
  $hsCfg = Join-Path $hs 'hs.ini'
  New-TestIni $hsCfg $hs 4 6 'hf,hf-mirror'
  $tok = 'Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json'
  $p7 = Start-Process -FilePath $Exe -ArgumentList @($tok, '--config', $hsCfg, '--autostart', '--exit-done') -PassThru
  if (-not $p7.WaitForExit(180000)) { Stop-Process -Id $p7.Id -Force }
  $ledger = Test-Path "$hs\sha256.txt"
  $sidecar = Test-Path "$hs\tokenizer.json.sha256.txt"
  "  第一次下载: 退出码=$($p7.ExitCode) (期望 0)  台账 sha256.txt=$ledger  旁边 .sha256.txt=$sidecar (期望 True True)"
  Rename-Item "$hs\tokenizer.json" 'renamed.json' -Force
  $origLen = (Get-Item "$hs\renamed.json").Length
  $sha2 = (Get-FileHash "$hs\renamed.json" -Algorithm SHA256).Hash.ToLower()
  Remove-Item "$hs\download.log" -Force -ErrorAction SilentlyContinue
  $p8 = Start-Process -FilePath $Exe -ArgumentList @(($tok + '#' + $sha2), '--config', $hsCfg, '--autostart', '--exit-done') -PassThru
  if (-not $p8.WaitForExit(180000)) { Stop-Process -Id $p8.Id -Force }
  $lg8 = if (Test-Path "$hs\download.log") { Get-Content "$hs\download.log" -Encoding UTF8 -Raw } else { '' }
  $parts8 = @(Get-ChildItem $hs -Filter '*.part' -ErrorAction SilentlyContinue).Count
  $reused = $lg8 -match '跳过下载，已硬链接|跳过下载，已复制|已存在，跳过'
  $sha2ok = $lg8 -match '按填写的 sha256'
  "  改名后带 #sha256 再跑: 退出码=$($p8.ExitCode) (期望 0)  日志含[按填写的 sha256]=$sha2ok  日志含[跳过/本地复用]=$reused"
  $newLen = (Get-Item "$hs\tokenizer.json" -ErrorAction SilentlyContinue).Length
  "  没有新的 .part 文件=$($parts8 -eq 0) (期望 True)  复用出的文件 $newLen 字节 (期望 $origLen)"
  Check ($p7.ExitCode -eq 0 -and $ledger -and $sidecar) '台账：第一次下载退出码 0，写出 sha256.txt 与 <名>.sha256.txt'
  Check ($p8.ExitCode -eq 0 -and $sha2ok -and $reused) '台账：改名后带 #sha256 再跑退出码 0，日志有[按填写的 sha256] 与[跳过下载，已硬链接…]'
  Check ($parts8 -eq 0 -and $newLen -eq $origLen) '台账：没有新的 .part，复用出的文件字节数与原文件一致'
  ($lg8 -split "`n" | Select-Object -Last 8 | ForEach-Object { "    $_" }) -join "`n"
}
if ($ResolveRowTest) {
  Write-Host '=== 11) 解析中的任务在左侧列表占一行（-ResolveRowTest），整体信息那一行不写正在解析 ==='
  $rs = Join-Path $Tmp 'resolve'
  Remove-Item $rs -Recurse -Force -ErrorAction SilentlyContinue
  New-Item -ItemType Directory -Force -Path $rs | Out-Null
  $rsCfg = Join-Path $rs 'rs.ini'
  New-TestIni $rsCfg $rs 2 4 'hf,hf-mirror'
  # 故意用不存在的仓库：解析要跑几秒（够采样），最后没有文件可下，退出码应为 1
  $badSpec = 'opencode-no-such-org-9x7q/no-such-repo-9x7q/config.json'
  $p9 = Start-Process -FilePath $Exe -ArgumentList @($badSpec, '--config', $rsCfg, '--autostart', '--exit-done') -PassThru
  $sawRow = $false
  $parsingInSummary = $false
  $lastRows = 0
  $sumSeen = ''
  $dlR = (Get-Date).AddSeconds(60)
  while ((Get-Date) -lt $dlR -and -not $p9.HasExited) {
    Start-Sleep -Milliseconds 300
    $idsR = @{}
    foreach ($k in (Get-Kids $p9.MainWindowHandle)) { if ($k.Id -gt 0) { $idsR[$k.Id] = $k.H } }
    if (-not ($idsR.ContainsKey(1017) -and $idsR.ContainsKey(1028))) { continue }
    $r = [int][W]::Send($idsR[1017], $LVM_GETITEMCOUNT, 0, 0)
    $s = [W]::Txt($idsR[1028])
    if ($r -gt $lastRows) { $lastRows = $r }
    if ($s -match '正在解析') { $parsingInSummary = $true }
    if ($s -match '状态见下方列表' -and $r -ge 1 -and $sumSeen -eq '') { $sawRow = $true; $sumSeen = $s }
  }
  if (-not $p9.WaitForExit(90000)) { Write-Host '!! GUI 未退出，强杀'; Stop-Process -Id $p9.Id -Force }
  "  左侧列表出现过[正在解析]占位行=$sawRow (期望 True)  采样到的最多行数=$lastRows (期望 >=1，任务失败后行也留着)"
  "  汇总行当时文本: [$sumSeen]"
  "  汇总行里出现过[正在解析]=$parsingInSummary (期望 False，解析状态只写在列表那一行)"
  "  退出码=$($p9.ExitCode) (期望 1，解析不出文件)"
  if (Test-Path "$rs\download.log") {
    $lg9 = Get-Content "$rs\download.log" -Encoding UTF8 -Raw
    "  日志含[没有解析出可下载]=$($lg9 -match '没有解析出可下载的文件')"
    Check ($lg9 -match '没有解析出可下载的文件') '解析：日志说清“没有解析出可下载的文件”（而不是提示去点“继续”）'
    ($lg9 -split "`n" | Where-Object { $_ -match '解析|没有|失败' } | Select-Object -Last 5 | ForEach-Object { "    $($_.Trim())" }) -join "`n"
  }
  Check $sawRow '解析：左侧列表出现过解析占位行'
  Check (-not $parsingInSummary) '解析：汇总行任何一拍都没有“正在解析”'
  Check ($lastRows -ge 1) '解析：任务失败后那一行还在列表里（状态列改成“解析失败”）'
  Check ($p9.ExitCode -eq 1) '解析：解析不出文件时退出码 1'
}
if ($LangTest) {
  Write-Host '=== 12) 界面多语言（-LangTest）：英文界面 → 设置里切回中文立即生效 ==='
  $lg = Join-Path $Tmp 'lang'
  Remove-Item $lg -Recurse -Force -ErrorAction SilentlyContinue
  # 安装包带的 lang\*.ini 就是这么来的：--dump-lang 从内置词条表导出
  $pd = Start-Process -FilePath $Exe -ArgumentList @('--dump-lang', $lg) -Wait -PassThru
  $zhIni = Join-Path $lg 'zh-CN.ini'
  $enIni = Join-Path $lg 'en-US.ini'
  Check ($pd.ExitCode -eq 0 -and (Test-Path $zhIni) -and (Test-Path $enIni)) '多语言：--dump-lang 导出了 lang\zh-CN.ini + lang\en-US.ini'
  $enText = if (Test-Path $enIni) { Get-Content $enIni -Encoding UTF8 -Raw } else { '' }
  Check ($enText -match 'app\.title = AI Model Multi-Site Downloader' -and $enText -match 'main\.idle = No models added yet') '多语言：导出的 en-US.ini 里是英文词条'

  # 英文界面：--init 时带上 --lang en-US，ini 里就应该写着 language = en-US
  $lgTmp = Join-Path $Tmp 'langdl'
  Remove-Item $lgTmp -Recurse -Force -ErrorAction SilentlyContinue
  $lgCfg = Join-Path $Tmp 'lang-en.ini'
  $pi = Start-Process -FilePath $Exe -ArgumentList @('--init', '--config', $lgCfg, '-o', $lgTmp, '--lang', 'en-US') -Wait -PassThru
  $iniText = if (Test-Path $lgCfg) { Get-Content $lgCfg -Encoding UTF8 -Raw } else { '' }
  Check ($pi.ExitCode -eq 0 -and $iniText -match '(?m)^language = en-US') '多语言：--init --lang en-US 写出的 settings.ini 里 language = en-US'

  $pl = Start-Process -FilePath $Exe -ArgumentList @('--config', $lgCfg) -PassThru
  $hl = Wait-MainHwnd $pl 15
  if ($hl -eq [IntPtr]::Zero) {
    Write-Host '!! 英文界面主窗口没出来'; Check $false '多语言：英文界面能启动'
  } else {
    Start-Sleep -Milliseconds 600
    $titleL = [W]::Txt($hl)
    "  主窗口标题: [$titleL]"
    Check ($titleL -eq 'AI Model Multi-Site Downloader') '多语言：主窗口标题是英文'
    $idsL = @{}
    foreach ($k in (Get-Kids $hl)) { if ($k.Id -gt 0) { $idsL[$k.Id] = $k.H } }
    $sumL = if ($idsL.ContainsKey(1028)) { [W]::Txt($idsL[1028]) } else { '(无汇总行)' }
    $addL = if ($idsL.ContainsKey(1500)) { [W]::Txt($idsL[1500]) } else { '(无按钮)' }
    $browseL = if ($idsL.ContainsKey(1003)) { [W]::Txt($idsL[1003]) } else { '(无按钮)' }
    $stopL = if ($idsL.ContainsKey(1400)) { [W]::Txt($idsL[1400]) } else { '(无按钮)' }
    "  汇总行=[$sumL]  1500=[$addL]  1003=[$browseL]  1400=[$stopL]"
    Check ($sumL -eq 'No models added yet') '多语言：汇总行是英文（No models added yet）'
    Check ($addL -eq '+ Add download task') '多语言：添加任务按钮是英文'
    Check ($browseL -eq 'Browse…') '多语言：浏览按钮是英文'
    Check ($stopL -eq 'Stop') '多语言：停止按钮是英文'

    # 添加下载任务对话框：标题 / 提示 / 全选按钮
    [W]::Click($hl, 1500)
    Start-Sleep -Milliseconds 700
    $thL = Get-TaskHwnd $hl
    if ($thL -eq [IntPtr]::Zero) { Check $false '多语言：任务对话框打开了' }
    else {
      $titleT = [W]::Txt($thL)
      $tIds = @{}
      foreach ($k in (Get-Kids $thL)) { if ($k.Id -gt 0) { $tIds[$k.Id] = $k.H } }
      $probeL = if ($tIds.ContainsKey(1506)) { [W]::Txt($tIds[1506]) } else { '(无按钮)' }
      $allL = if ($tIds.ContainsKey(1509)) { [W]::Txt($tIds[1509]) } else { '(无按钮)' }
      $okL = if ($tIds.ContainsKey(1503)) { [W]::Txt($tIds[1503]) } else { '(无按钮)' }
      "  任务对话框标题=[$titleT]  1506=[$probeL]  1509=[$allL]  1503=[$okL]"
      Check ($titleT -eq 'Add Download Task') '多语言：任务对话框标题是英文'
      Check ($probeL -eq 'Probe' -and $allL -eq 'Select all' -and $okL -eq 'Download') '多语言：检测/全选/确定并下载 都是英文'
      [W]::Click($thL, 1504)
      Start-Sleep -Milliseconds 400
    }

    # 设置窗口：标题、标签、语言下拉框（1513）里切到“中文”，点确定 → 界面立刻变中文
    $shL = Open-Settings $hl
    if ($shL -eq [IntPtr]::Zero) { Check $false '多语言：设置窗口打开了' }
    else {
      $titleS = [W]::Txt($shL)
      $sIds = @{}
      foreach ($k in (Get-Kids $shL)) { if ($k.Id -gt 0) { $sIds[$k.Id] = $k.H } }
      $threadsL = if ($sIds.ContainsKey(1022)) { [W]::Txt($sIds[1022]) } else { '(无标签)' }
      $langLbl = if ($sIds.ContainsKey(1514)) { [W]::Txt($sIds[1514]) } else { '(无标签)' }
      $okS = if ($sIds.ContainsKey(1450)) { [W]::Txt($sIds[1450]) } else { '(无按钮)' }
      "  设置窗口标题=[$titleS]  1022=[$threadsL]  1514=[$langLbl]  1450=[$okS]"
      Check ($titleS -eq 'Settings') '多语言：设置窗口标题是英文'
      Check ($threadsL -eq 'Threads' -and $langLbl -eq 'Language' -and $okS -eq 'OK') '多语言：设置窗口的标签/按钮是英文'
      Check ($sIds.ContainsKey(1513)) '多语言：设置窗口有语言下拉框（1513）'
      if ($sIds.ContainsKey(1513)) {
        $nLang = [int][W]::Send($sIds[1513], 0x0146, 0, 0)   # CB_GETCOUNT
        "  下拉框条目数=$nLang（中文/English 至少 3 项：自动 + 两门语言）"
        Check ($nLang -ge 3) '多语言：语言下拉框至少有 自动/中文/English 三项'
        [W]::Send($sIds[1513], 0x014E, 1, 0) | Out-Null        # CB_SETCURSEL = 1 (zh-CN)
        Start-Sleep -Milliseconds 200
        [W]::Click($shL, 1450)                                 # 确定
        Start-Sleep -Milliseconds 800
      }
    }
    Start-Sleep -Milliseconds 400
    $titleZ = [W]::Txt($hl)
    $idsZ = @{}
    foreach ($k in (Get-Kids $hl)) { if ($k.Id -gt 0) { $idsZ[$k.Id] = $k.H } }
    $sumZ = if ($idsZ.ContainsKey(1028)) { [W]::Txt($idsZ[1028]) } else { '(无汇总行)' }
    $addZ = if ($idsZ.ContainsKey(1500)) { [W]::Txt($idsZ[1500]) } else { '(无按钮)' }
    "  切回中文后 标题=[$titleZ]  汇总行=[$sumZ]  1500=[$addZ]"
    Check ($titleZ -eq 'AI 模型多站点分块下载器') '多语言：设置里选中文后主窗口标题立刻变中文（不用重启）'
    Check ($sumZ -eq '尚未添加模型') '多语言：切回中文后汇总行立刻变中文'
    Check ($addZ -eq '+ 添加下载任务') '多语言：切回中文后按钮文字立刻变中文'
    $iniAfter = if (Test-Path $lgCfg) { Get-Content $lgCfg -Encoding UTF8 -Raw } else { '' }
    Check ($iniAfter -match '(?m)^language = zh-CN') '多语言：选中文后自动保存到 settings.ini（language = zh-CN）'
    [W]::PostMessageW($hl, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null   # WM_CLOSE
    if (-not $pl.WaitForExit(20000)) { Stop-Process -Id $pl.Id -Force }
    "  退出码=$($pl.ExitCode)"
  }
}
Write-Host '--- GUI 日志文件 ---'
if (Test-Path "$Tmp\download.log") { Get-Content "$Tmp\download.log" -Encoding UTF8 | Select-Object -Last 14 }
Summary-And-Exit
