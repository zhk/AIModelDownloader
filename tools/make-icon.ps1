<#
  make-icon.ps1 - 生成 res\app.ico（无外部图像工具，纯 GDI+ 程序化绘制）
  图标含义：蓝色圆角方块 = 下载箭头（多线程下载） + 底部三段不同颜色的进度块（多站点分块）
  用法: .\tools\make-icon.ps1            生成 res\app.ico
        .\tools\make-icon.ps1 -PreviewDir x  额外输出各尺寸 PNG，便于肉眼检查
#>
param(
  [string]$Out = '',
  [string]$PreviewDir = '',
  [int[]]$Sizes = @(16, 20, 24, 32, 48, 64, 128, 256)
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if ($Out -eq '') { $Out = Join-Path $root 'res\app.ico' }
$resDir = Split-Path -Parent $Out
if (-not (Test-Path $resDir)) { New-Item -ItemType Directory -Force -Path $resDir | Out-Null }

Add-Type -AssemblyName System.Drawing

function New-BaseBitmap([int]$S) {
  # 统一在 256 上绘制，再高质量缩小，保证小尺寸也平滑
  $C = 256
  $pf = [System.Drawing.Imaging.PixelFormat]::Format32bppArgb
  $bmp = [System.Drawing.Bitmap]::new($C, $C, $pf)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
  $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
  $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
  $g.Clear([System.Drawing.Color]::Transparent)

  $k = $C / 256.0
  $px = { param($v) [single]($v * $k) }

  # --- 背景：圆角方块 + 垂直渐变 ---
  $m = & $px 14
  $r = & $px 54
  $w = $C - 2 * $m
  $path = New-Object System.Drawing.Drawing2D.GraphicsPath
  $d = 2 * $r
  $path.AddArc([single]$m, [single]$m, [single]$d, [single]$d, 180, 90)
  $path.AddArc([single]($m + $w - $d), [single]$m, [single]$d, [single]$d, 270, 90)
  $path.AddArc([single]($m + $w - $d), [single]($m + $w - $d), [single]$d, [single]$d, 0, 90)
  $path.AddArc([single]$m, [single]($m + $w - $d), [single]$d, [single]$d, 90, 90)
  $path.CloseFigure()

  $top = [System.Drawing.Color]::FromArgb(255, 61, 139, 224)     # #3D8BE0
  $bot = [System.Drawing.Color]::FromArgb(255, 16, 56, 106)      # #10386A
  $p0 = [System.Drawing.PointF]::new(0, 0); $p1 = [System.Drawing.PointF]::new(0, $C)
  $brush = [System.Drawing.Drawing2D.LinearGradientBrush]::new($p0, $p1, $top, $bot)
  $g.FillPath($brush, $path)
  $edge = [System.Drawing.Color]::FromArgb(255, 9, 33, 62)
  $pen = [System.Drawing.Pen]::new($edge, [single](& $px 3))
  $g.DrawPath($pen, $path)
  $brush.Dispose(); $pen.Dispose()

  # 内容裁剪到圆角方块内
  $g.SetClip($path)

  # --- 下载箭头（白色，带一点阴影） ---
  $shaftX0 = & $px 110; $shaftX1 = & $px 146
  $shaftY0 = & $px 46;  $shaftY1 = & $px 140
  $headX0 = & $px 80;   $headX1 = & $px 176
  $headY0 = & $px 136;  $headTip = & $px 202

  $shadow = [System.Drawing.Color]::FromArgb(90, 0, 0, 0)
  $off = [single](& $px 5)

  $pts = @(
    ([System.Drawing.PointF]::new($shaftX0, $shaftY0)),
    ([System.Drawing.PointF]::new($shaftX1, $shaftY0)),
    ([System.Drawing.PointF]::new($shaftX1, $headY0)),
    ([System.Drawing.PointF]::new($headX1, $headY0)),
    ([System.Drawing.PointF]::new((($shaftX0 + $shaftX1) / 2), $headTip)),
    ([System.Drawing.PointF]::new($headX0, $headY0)),
    ([System.Drawing.PointF]::new($shaftX0, $headY0))
  )
  $ptsF = [System.Drawing.PointF[]]$pts
  $st = $g.Save()
  $g.TranslateTransform([single]$off, [single]$off)
  $g.FillPolygon([System.Drawing.SolidBrush]::new($shadow), $ptsF)
  $g.Restore($st) | Out-Null
  $g.FillPolygon([System.Drawing.Brushes]::White, $ptsF)

  # --- 底部三段分块进度（不同颜色 = 不同站点） ---
  $trackX = & $px 52; $trackY = & $px 214; $trackW = $C - 2 * $trackX; $trackH = & $px 26
  $tr = & $px 12
  $tpath = New-Object System.Drawing.Drawing2D.GraphicsPath
  $td = 2 * $tr
  $tpath.AddArc([single]$trackX, [single]$trackY, [single]$td, [single]$td, 180, 90)
  $tpath.AddArc([single]($trackX + $trackW - $td), [single]$trackY, [single]$td, [single]$td, 270, 90)
  $tpath.AddArc([single]($trackX + $trackW - $td), [single]($trackY + $trackH - $td), [single]$td, [single]$td, 0, 90)
  $tpath.AddArc([single]$trackX, [single]($trackY + $trackH - $td), [single]$td, [single]$td, 90, 90)
  $tpath.CloseFigure()
  $g.FillPath([System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(235, 8, 28, 54)), $tpath)

  $gap = & $px 7
  $segY = $trackY + (& $px 4)
  $segH = $trackH - 2 * (& $px 4)
  $s1x = $trackX + (& $px 5);   $s1w = & $px 54
  $s2x = $trackX + (& $px 66);  $s2w = & $px 54
  $s3x = $trackX + (& $px 127); $s3w = & $px 34
  $c1 = [System.Drawing.Color]::FromArgb(255, 247, 199, 66)    # 琥珀
  $c2 = [System.Drawing.Color]::FromArgb(255, 66, 214, 158)    # 青绿
  $c3 = [System.Drawing.Color]::FromArgb(255, 158, 199, 250)   # 浅蓝（表示未完成的分块）
  $segs = @(
    @{ x = $s1x; w = $s1w; c = $c1 },
    @{ x = $s2x; w = $s2w; c = $c2 },
    @{ x = $s3x; w = $s3w; c = $c3 }
  )
  foreach ($seg in $segs) {
    $sb = New-Object System.Drawing.Drawing2D.GraphicsPath
    $sd = [single](& $px 8)
    $sx = [single]$seg.x; $sw = [single]$seg.w
    $sb.AddArc($sx, [single]$segY, $sd, $sd, 180, 90)
    $sb.AddArc(($sx + $sw - $sd), [single]$segY, $sd, $sd, 270, 90)
    $sb.AddArc(($sx + $sw - $sd), [single]($segY + $segH - $sd), $sd, $sd, 0, 90)
    $sb.AddArc($sx, [single]($segY + $segH - $sd), $sd, $sd, 90, 90)
    $sb.CloseFigure()
    $g.FillPath([System.Drawing.SolidBrush]::new($seg.c), $sb)
    $sb.Dispose()
  }
  $tpath.Dispose()
  $path.Dispose()

  $g.Dispose()
  return $bmp
}

function Scale-Bitmap($src, [int]$S) {
  $dst = [System.Drawing.Bitmap]::new($S, $S, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $g = [System.Drawing.Graphics]::FromImage($dst)
  $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
  $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
  $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
  $g.DrawImage($src, ([System.Drawing.Rectangle]::new(0, 0, $S, $S)))
  $g.Dispose()
  return $dst
}

# ---------- ICO 打包 ----------
function Get-DibBytes($bmp) {
  # 32bpp BGRA，自下而上；biHeight = 2*高（含 AND 掩码，掩码全 0 = 用 alpha 通道）
  $w = $bmp.Width; $h = $bmp.Height
  $rect = [System.Drawing.Rectangle]::new(0, 0, $w, $h)
  $data = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
                        [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $stride = [Math]::Abs($data.Stride)
  $buf = New-Object byte[] ($stride * $h)
  [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $buf, 0, $buf.Length)
  $bmp.UnlockBits($data)

  $pxl = New-Object System.Collections.Generic.List[byte]
  for ($y = $h - 1; $y -ge 0; $y--) {
    $pxl.AddRange([byte[]]$buf[($y * $stride)..($y * $stride + $stride - 1)])
  }
  $maskRow = [int]([Math]::Floor(($w + 31) / 32) * 4)
  $mask = New-Object byte[] ($maskRow * $h)

  $hdr = New-Object byte[] 40
  function W32([int]$o, [int]$v) {
    $hdr[$o] = [byte]($v -band 0xFF); $hdr[$o+1] = [byte](($v -shr 8) -band 0xFF)
    $hdr[$o+2] = [byte](($v -shr 16) -band 0xFF); $hdr[$o+3] = [byte](($v -shr 24) -band 0xFF)
  }
  function W16([int]$o, [int]$v) {
    $hdr[$o] = [byte]($v -band 0xFF); $hdr[$o+1] = [byte](($v -shr 8) -band 0xFF)
  }
  W32 0 40; W32 4 $w; W32 8 ($h * 2); W16 12 1; W16 14 32; W32 16 0
  W32 20 $pxl.Count; W32 24 0; W32 28 0; W32 32 0; W32 36 0

  $out = New-Object byte[] ($hdr.Length + $pxl.Count + $mask.Length)
  [Array]::Copy($hdr, 0, $out, 0, $hdr.Length)
  $pxl.CopyTo($out, $hdr.Length)
  $mask.CopyTo($out, $hdr.Length + $pxl.Count)
  return ,$out
}

function Get-PngBytes($bmp) {
  $ms = New-Object System.IO.MemoryStream
  $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
  $b = $ms.ToArray(); $ms.Dispose(); return ,$b
}

$base = New-BaseBitmap 256
if ($PreviewDir -ne '') {
  New-Item -ItemType Directory -Force -Path $PreviewDir | Out-Null
}

$parts = @()
foreach ($s in $Sizes) {
  $b = Scale-Bitmap $base $s
  if ($PreviewDir -ne '') { $b.Save((Join-Path $PreviewDir ("icon_$s.png")), [System.Drawing.Imaging.ImageFormat]::Png) }
  if ($s -ge 256) {
    # 256 用 PNG 压缩（Vista+ 图标标准做法），ICONDIRENTRY 里 biHeight 不翻倍
    $bytes = Get-PngBytes $b
  } else {
    $bytes = Get-DibBytes $b
  }
  $parts += [pscustomobject]@{ Size = $s; Bytes = $bytes }
  $b.Dispose()
}
$base.Dispose()

$fs = [System.IO.File]::Create($Out)
$bw = New-Object System.IO.BinaryWriter($fs)
$bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]$parts.Count)
$off = 6 + 16 * $parts.Count
foreach ($p in $parts) {
  $s = $p.Size
  $bw.Write([byte]($(if ($s -ge 256) { 0 } else { $s })))
  $bw.Write([byte]($(if ($s -ge 256) { 0 } else { $s })))
  $bw.Write([byte]0); $bw.Write([byte]0)
  $bw.Write([uint16]1); $bw.Write([uint16]32)
  $bw.Write([uint32]$p.Bytes.Length); $bw.Write([uint32]$off)
  $off += $p.Bytes.Length
}
foreach ($p in $parts) { $bw.Write([byte[]]$p.Bytes) }
$bw.Flush(); $bw.Close(); $fs.Dispose()

"已生成: $Out  ($((Get-Item $Out).Length) 字节, 尺寸: $($Sizes -join ', '))"
if ($PreviewDir -ne '') { "预览 PNG: $PreviewDir" }
