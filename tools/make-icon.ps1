# Draws the AudioSwitch app icon (a speaker with swap arrows) and writes
# assets/AudioSwitch.ico with PNG frames at the sizes Windows asks for.
#   powershell -ExecutionPolicy Bypass -File tools\make-icon.ps1
param(
    [string]$Out = (Join-Path $PSScriptRoot '..\assets\AudioSwitch.ico'),
    [string]$PreviewPng = ''
)

Add-Type -AssemblyName System.Drawing
$ErrorActionPreference = 'Stop'

function New-RoundedRect([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return $p
}

# Everything is drawn on a 256-unit canvas and scaled to the target size.
function Draw-Icon([int]$size) {
    $bmp = New-Object System.Drawing.Bitmap $size, $size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'
    $g.Clear([System.Drawing.Color]::Transparent)
    $s = $size / 256.0
    $g.ScaleTransform($s, $s)

    $small = $size -le 24
    $bg = [System.Drawing.Color]::FromArgb(255, 0, 103, 192)        # #0067C0
    $fg = [System.Drawing.Color]::White

    $tile = New-RoundedRect 12 12 232 232 52
    $g.FillPath((New-Object System.Drawing.SolidBrush $bg), $tile)

    $white = New-Object System.Drawing.SolidBrush $fg
    # Speaker: a box and a cone.
    if ($small) {
        $g.FillRectangle($white, 40, 96, 40, 64)
        $g.FillPolygon($white, [System.Drawing.PointF[]]@(
            (New-Object System.Drawing.PointF 78, 96), (New-Object System.Drawing.PointF 132, 50),
            (New-Object System.Drawing.PointF 132, 206), (New-Object System.Drawing.PointF 78, 160)))
    } else {
        $g.FillPath($white, (New-RoundedRect 44 100 36 56 6))
        $g.FillPolygon($white, [System.Drawing.PointF[]]@(
            (New-Object System.Drawing.PointF 78, 100), (New-Object System.Drawing.PointF 124, 62),
            (New-Object System.Drawing.PointF 124, 194), (New-Object System.Drawing.PointF 78, 156)))
    }

    # Swap arrows: right-pointing on top, left-pointing below.
    $thick = if ($small) { 22 } else { 16 }
    $pen = New-Object System.Drawing.Pen $fg, $thick
    $pen.StartCap = 'Round'; $pen.EndCap = 'Flat'
    $head = if ($small) { 30 } else { 26 }
    $top = 98; $bottom = 158
    $left = if ($small) { 152 } else { 148 }
    $right = 214
    $g.DrawLine($pen, $left, $top, $right - $head + 2, $top)
    $g.FillPolygon($white, [System.Drawing.PointF[]]@(
        (New-Object System.Drawing.PointF ($right + 4), $top),
        (New-Object System.Drawing.PointF ($right - $head), ($top - $head)),
        (New-Object System.Drawing.PointF ($right - $head), ($top + $head))))
    $pen2 = New-Object System.Drawing.Pen $fg, $thick
    $pen2.StartCap = 'Flat'; $pen2.EndCap = 'Round'
    $g.DrawLine($pen2, ($left + $head - 2), $bottom, $right, $bottom)
    $g.FillPolygon($white, [System.Drawing.PointF[]]@(
        (New-Object System.Drawing.PointF ($left - 4), $bottom),
        (New-Object System.Drawing.PointF ($left + $head), ($bottom - $head)),
        (New-Object System.Drawing.PointF ($left + $head), ($bottom + $head))))

    $g.Dispose()
    return $bmp
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$frames = foreach ($size in $sizes) {
    $bmp = Draw-Icon $size
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    , $ms.ToArray()
}

$fs = [System.IO.File]::Create([System.IO.Path]::GetFullPath($Out))
$w = New-Object System.IO.BinaryWriter $fs
$w.Write([UInt16]0); $w.Write([UInt16]1); $w.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $dim = if ($sizes[$i] -ge 256) { 0 } else { $sizes[$i] }
    $w.Write([byte]$dim); $w.Write([byte]$dim); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([UInt16]1); $w.Write([UInt16]32)
    $w.Write([UInt32]$frames[$i].Length); $w.Write([UInt32]$offset)
    $offset += $frames[$i].Length
}
foreach ($f in $frames) { $w.Write($f) }
$w.Close()
Write-Host "Wrote $Out"

if ($PreviewPng) {
    # Every size side by side, magnified 4x, for checking small-size legibility.
    $total = ($sizes | Where-Object { $_ -le 64 } | Measure-Object -Sum).Sum * 4 + 10 * 8
    $sheet = New-Object System.Drawing.Bitmap ([int]($total + 300)), 300
    $g = [System.Drawing.Graphics]::FromImage($sheet)
    $g.Clear([System.Drawing.Color]::FromArgb(255, 32, 32, 32))
    $g.InterpolationMode = 'NearestNeighbor'
    $x = 10
    foreach ($size in $sizes) {
        $bmp = Draw-Icon $size
        $scale = if ($size -le 64) { 4 } else { 1 }
        $g.DrawImage($bmp, $x, 10, $size * $scale, $size * $scale)
        $x += $size * $scale + 10
        $bmp.Dispose()
    }
    $g.Dispose()
    $sheet.Save($PreviewPng)
    Write-Host "Preview $PreviewPng"
}
