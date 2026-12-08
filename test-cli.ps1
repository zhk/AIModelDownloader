<#
  test-cli.ps1 - 控制台版 amdl.exe 的自动回归测试
  用法:
    .\test-cli.ps1                      基础用例（帮助 / --init / 下载 + sha256 / 跳过 / --list / --info / 失败提示 / --tree）
    .\test-cli.ps1 -ResumeTest          额外做 418 MB 大文件的“中断 -> 续传 -> 校验”（耗流量，约 1~2 分钟）
    .\test-cli.ps1 -Exe <路径> -Tmp <目录>
  退出码: 0 = 全部通过, 1 = 有用例失败
  说明: 所有下载都写到临时目录，不写进仓库。
#>
param(
  [string]$Exe = '',
  [string]$Tmp = '',
  [switch]$ResumeTest
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if ($Exe -eq '') { $Exe = Join-Path $root 'build\amdl.exe' }
if ($Tmp -eq '') { $Tmp = Join-Path $env:TEMP 'amdl-cli-test' }
if (-not (Test-Path $Exe)) { Write-Host "找不到可执行文件: $Exe（先跑 .\build.ps1）"; exit 1 }
New-Item -ItemType Directory -Force -Path $Tmp | Out-Null
Remove-Item "$Tmp\*" -Recurse -Force -ErrorAction SilentlyContinue
# 断言里要匹配中文输出：控制台必须按 UTF-8 解码，否则 amdl 的中文会按 OEM 代码页变成乱码
try { [Console]::OutputEncoding = [Text.Encoding]::UTF8 } catch {}
$OutputEncoding = [Text.Encoding]::UTF8

$failed = @()
function Chk([bool]$ok, [string]$name, [string]$detail = '') {
  if ($ok) { Write-Host "  [通过] $name  $detail" }
  else { $script:failed += $name; Write-Host "  [失败] $name  $detail" -ForegroundColor Red }
}
function Sha([string]$p) {
  if (-not (Test-Path $p)) { return '' }
  ((certutil -hashfile $p SHA256 | Select-Object -Index 1) -replace ' ', '')
}

$tokSha = 'c0382117ea329cdf097041132f6d735924b697924d6f6fc3945713e96ce87539'
$merSha = '599bab54075088774b1733fde865d5bd747cbcc7a547c5bc12610e874e26f5e3'
$onxSha = '92b66126e73e6667ef701c253d0a6be8e6709bb6a03436de226b4f64ff3cbf35'
$dl = Join-Path $Tmp 'dl'

Write-Host "可执行文件: $Exe"
Write-Host "临时目录  : $Tmp"

Write-Host '=== 1) --help ==='
$h = & $Exe --help 2>&1 | Out-String
Chk ($h -match '--threads' -and $h -match '--max-time') '帮助文本包含关键选项'
Chk ($h -match '--sha256' -and $h -match '--no-hash-skip') '帮助文本含 sha256 相关新选项'

Write-Host '=== 2) --init（命令行选项先覆盖再写出）==='
$cfg = Join-Path $Tmp 's.ini'
& $Exe --init --config $cfg -o $dl -c 8 -t 12 -s hf-mirror 2>&1 | Out-Null
$ini = if (Test-Path $cfg) { Get-Content $cfg -Encoding UTF8 -Raw } else { '' }
Chk ($ini -match "(?m)^out_dir = [A-Za-z]:\\") 'out_dir 写成绝对路径'
Chk ($ini -match '(?m)^threads = 12$') 'threads = 12'
Chk ($ini -match '(?m)^chunk_mb = 8$') 'chunk_mb = 8'
Chk ($ini -match '(?m)^sites = hf-mirror$') 'sites = hf-mirror'
Chk ($ini -match '(?m)^recent_dirs =') '含 recent_dirs 键'
Chk ($ini -match '(?m)^last_models =') '含 last_models 键'
Chk ($ini -match '(?m)^hash_skip = 1$') '含 hash_skip = 1（默认开台账跳过）'
Chk ($h -match '\(默认 64\)') '帮助文本里分块默认 64MB'
$defCfg = Join-Path $Tmp 's-default.ini'
& $Exe --init --config $defCfg 2>&1 | Out-Null
$iniDef = if (Test-Path $defCfg) { Get-Content $defCfg -Encoding UTF8 -Raw } else { '' }
Chk ($iniDef -match '(?m)^chunk_mb = 64$') '内置默认 chunk_mb = 64'

Write-Host '=== 3) 下载两个小文件 + sha256 校验 ==='
$out = & $Exe Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json Qwen/Qwen2.5-0.5B-Instruct/merges.txt --config $cfg --no-ui --yes 2>&1 | Out-String
$rc = $LASTEXITCODE
Chk ($rc -eq 0) "退出码 = 0" "实际 $rc"
$s1 = Sha (Join-Path $dl 'tokenizer.json')
$s2 = Sha (Join-Path $dl 'merges.txt')
Chk ($s1 -eq $tokSha) 'tokenizer.json sha256 与基线一致' $s1
Chk ($s2 -eq $merSha) 'merges.txt sha256 与基线一致' $s2
Chk (Test-Path (Join-Path $dl 'download.log')) 'download.log 已生成'

Write-Host '=== 4) 再跑一次应跳过已存在文件 ==='
$out2 = & $Exe Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json --config $cfg --no-ui --yes 2>&1 | Out-String
Chk ($out2 -match '跳过') '输出含“跳过”' ("退出码 " + $LASTEXITCODE)

Write-Host '=== 5) --list / --info 冒烟 ==='
$lst = & $Exe --list Qwen/Qwen2.5-0.5B-Instruct --config $cfg 2>&1 | Out-String
Chk ($LASTEXITCODE -eq 0 -and $lst -match 'tokenizer\.json') '--list 列出仓库文件'
$inf = & $Exe --info Qwen/Qwen2.5-0.5B-Instruct/merges.txt --config $cfg 2>&1 | Out-String
Chk ($LASTEXITCODE -eq 0) '--info 探测成功' ("退出码 " + $LASTEXITCODE)

Write-Host '=== 5b) 纯文件名定位（内置仓库规则）==='
$byName = & $Exe --info fastvideo_fasth3_8step_v2_pruned_int8_convrot.safetensors --config $cfg 2>&1 | Out-String
Chk ($LASTEXITCODE -eq 0 -and $byName -match 'FastVideo/FastVideo-FastH3-Comfy' -and $byName -match '0922785978dc9bfe') '纯文件名定位到仓库与 sha256' ("退出码 " + $LASTEXITCODE)

Write-Host '=== 6) 不存在的文件应报错退出 ==='
$bad = & $Exe Qwen/Qwen2.5-0.5B-Instruct/definitely-not-here.bin --config $cfg --no-ui --yes 2>&1 | Out-String
Chk ($LASTEXITCODE -ne 0) '退出码非 0' ("退出码 " + $LASTEXITCODE)
Chk ($bad -match '未解析到文件|无法下载|不存在') '给出中文错误提示'

Write-Host '=== 7) --tree 按仓库建子目录 ==='
$tdir = Join-Path $Tmp 'tree'
& $Exe Xenova/bert-base-uncased/config.json --tree -o $tdir -c 1 -t 4 --no-ui --yes 2>&1 | Out-Null
Chk ($LASTEXITCODE -eq 0) '退出码 = 0' ("实际 $LASTEXITCODE")
Chk (Test-Path (Join-Path $tdir 'Xenova\bert-base-uncased\config.json')) '文件落在 Xenova\bert-base-uncased\'

Write-Host '=== 8) 自定义站点（site.* 键）==='
$cfg2 = Join-Path $Tmp 'site.ini'
Copy-Item $cfg $cfg2 -Force
Add-Content $cfg2 -Encoding UTF8 "`nsite.mymirror = https://hf-mirror.com/{repo}/resolve/{rev}/{path}"
$sites = & $Exe -s mymirror --info Qwen/Qwen2.5-0.5B-Instruct/merges.txt --config $cfg2 2>&1 | Out-String
Chk ($sites -match 'mymirror') '自定义站点可被解析并使用'

Write-Host '=== 9) sha256 台账：跳过重复下载 / 改名后本地复用 ==='
$hz = Join-Path $Tmp 'hash'
Remove-Item $hz -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $hz | Out-Null
$hzOut = & $Exe 'Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json' -o $hz -c 4 -t 6 --no-ui --yes 2>&1 | Out-String
Chk ($LASTEXITCODE -eq 0) '首次下载退出码 = 0' ("实际 $LASTEXITCODE")
Chk (Test-Path (Join-Path $hz 'sha256.txt')) '下载目录写了台账 sha256.txt'
Chk (Test-Path (Join-Path $hz 'tokenizer.json.sha256.txt')) '文件旁写了 tokenizer.json.sha256.txt'
Rename-Item (Join-Path $hz 'tokenizer.json') 'renamed.json' -Force
$dup = & $Exe 'Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json' -o $hz -c 4 -t 6 --no-ui --yes 2>&1 | Out-String
Chk ($LASTEXITCODE -eq 0 -and $dup -match '跳过\s+Qwen') '改名后下同一个文件应跳过' ("退出码 $LASTEXITCODE")
Chk ($dup -match '硬链接|复制') '跳过靠本地复用（硬链接或复制）'
Chk ((Sha (Join-Path $hz 'tokenizer.json')) -eq $tokSha) '复用出来的文件 sha256 与基线一致'

Write-Host '=== 9b) 写法带 #sha256 / --sha256 / --no-hash-skip ==='
$hz2 = Join-Path $Tmp 'hash2'
Remove-Item $hz2 -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $hz2 | Out-Null
$d1 = & $Exe "Qwen/Qwen2.5-0.5B-Instruct/merges.txt#$merSha" -o $hz2 -c 4 -t 6 --no-ui --yes 2>&1 | Out-String
Chk ($LASTEXITCODE -eq 0 -and $d1 -match '完成\s+Qwen') '带 #sha256 的写法能下载并校验' ("退出码 $LASTEXITCODE")
Rename-Item (Join-Path $hz2 'merges.txt') 'm2.txt' -Force
$d2 = & $Exe "Qwen/Qwen2.5-0.5B-Instruct/merges.txt#$merSha" -o $hz2 -c 4 -t 6 --no-ui --yes 2>&1 | Out-String
Chk ($LASTEXITCODE -eq 0 -and $d2 -match '跳过\s+Qwen') '带 #sha256 且本地已有（改名）应跳过' ("退出码 $LASTEXITCODE")
Rename-Item (Join-Path $hz2 'merges.txt') 'm3.txt' -Force
Remove-Item (Join-Path $hz2 'sha256.txt') -Force -ErrorAction SilentlyContinue
$d3 = & $Exe "Qwen/Qwen2.5-0.5B-Instruct/merges.txt#$merSha" -o $hz2 -c 4 -t 6 --no-ui --yes --no-hash-skip 2>&1 | Out-String
Chk ($LASTEXITCODE -eq 0 -and $d3 -match '完成\s+Qwen' -and $d3 -notmatch '跳过\s+Qwen') '--no-hash-skip 时不做台账比对（重新下载）' ("退出码 $LASTEXITCODE")

if ($ResumeTest) {
  Write-Host '=== 10) 大文件中断 -> 续传 -> 校验（-ResumeTest）==='
  $big = Join-Path $Tmp 'big'
  # 时限压到 4 秒：链路极快时 418MB 也能下完，那就退到 1 秒再制造一次中断
  $mtSec = 4
  & $Exe Xenova/bert-base-uncased/onnx/model.onnx -o $big -c 4 -t 8 --max-time $mtSec --no-ui --yes 2>&1 | Out-Null
  $rc1 = $LASTEXITCODE
  if ($rc1 -eq 0) {
    Remove-Item (Join-Path $big 'model.onnx*') -Force -ErrorAction SilentlyContinue
    Remove-Item (Join-Path $big 'sha256.txt') -Force -ErrorAction SilentlyContinue
    $mtSec = 1
    & $Exe Xenova/bert-base-uncased/onnx/model.onnx -o $big -c 4 -t 8 --max-time $mtSec --no-ui --yes 2>&1 | Out-Null
    $rc1 = $LASTEXITCODE
  }
  Chk ($rc1 -eq 130) "中断后退出码 = 130 (--max-time $mtSec)" ("实际 $rc1")
  Chk (Test-Path (Join-Path $big 'model.onnx.part')) '.part 已保留'
  Chk (Test-Path (Join-Path $big 'model.onnx.state')) '.state 已保留'
  & $Exe Xenova/bert-base-uncased/onnx/model.onnx -o $big -c 4 -t 8 --no-ui --yes 2>&1 | Out-Null
  $rc2 = $LASTEXITCODE
  Chk ($rc2 -eq 0) '续传后退出码 = 0' ("实际 $rc2")
  $s3 = Sha (Join-Path $big 'model.onnx')
  Chk ($s3 -eq $onxSha) 'model.onnx sha256 与基线一致' $s3
}

Write-Host ''
if ($failed.Count -eq 0) {
  Write-Host '全部用例通过' -ForegroundColor Green
  exit 0
} else {
  Write-Host ("失败用例 {0} 个: {1}" -f $failed.Count, ($failed -join '; ')) -ForegroundColor Red
  exit 1
}
