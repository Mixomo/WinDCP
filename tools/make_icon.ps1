# Draws the WinDCP logo: res\windcp.ico (16..256 px), res\windcp-icon.png (512 px) and res\windcp-logo.png
# (mark plus wordmark). Run again after changing the design:  powershell -File tools\make_icon.ps1
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName PresentationCore, PresentationFramework, WindowsBase

$res = Join-Path (Split-Path $PSScriptRoot -Parent) 'res'
New-Item -ItemType Directory -Force $res | Out-Null

function New-Brush([string]$hex) { $b = New-Object Windows.Media.SolidColorBrush ([Windows.Media.ColorConverter]::ConvertFromString($hex)); $b.Freeze(); $b }
$blue  = New-Brush '#FF60CDFF'   # the accent of the interface
$ink   = New-Brush '#FF06131C'   # letters on the accent, as on the buttons
$white = New-Brush '#FFFFFFFF'
$dark  = New-Brush '#FF202021'

$face = New-Object Windows.Media.Typeface (
    (New-Object Windows.Media.FontFamily 'Segoe UI Variable Display, Segoe UI'),
    [Windows.FontStyles]::Normal, [Windows.FontWeights]::Bold, [Windows.FontStretches]::Normal)

function New-Text([string]$s, [double]$em, $brush) {
    New-Object Windows.Media.FormattedText($s, [Globalization.CultureInfo]::InvariantCulture,
        [Windows.FlowDirection]::LeftToRight, $face, $em, $brush, 1.0)
}

# The mark is a film reel: a disc with four holes, one letter in each, and the hub in the middle.
# Small letters for the sizes where a font would only give a blur (3x5 at 16 px, 5x5 at 20 and 24 px).
$tiny = @{
    W = '101','101','101','111','101'
    D = '110','101','101','101','110'
    C = '011','100','100','100','011'
    P = '110','101','110','100','100'
}
$pixels = @{
    W = '10001','10001','10101','11011','10001'
    D = '11110','10001','10001','10001','11110'
    C = '01111','10000','10000','10000','01111'
    P = '11110','10001','11110','10000','10000'
}

function Draw-Mark($dc, [double]$size, [double]$x0, [double]$y0) {
    $letters = 'W','D','C','P'
    $half = $size / 2
    $centre = New-Object Windows.Point ($x0 + $half), ($y0 + $half)
    if ($size -le 24) { $half = ($size - 1) / 2; $centre = New-Object Windows.Point ($x0 + $half), ($y0 + $half) }
    $dc.DrawEllipse($blue, $null, $centre, $half, $half)
    # the holes in a cross, read clockwise: W on top, D right, C below, P left
    if ($size -le 24) {
        # whole pixels around an odd-sized square, so the four arms come out equal; at 16 px there is no room for
        # holes and the letters sit straight on the disc
        $side = $size - 1
        $hole = @{ 16 = 5; 20 = 5; 24 = 7 }[[int]$size]
        $edge = @{ 16 = 0; 20 = 1; 24 = 1 }[[int]$size]
        $font = if ($size -le 20) { $tiny } else { $pixels }
        $mid = ($side - $hole) / 2
        $at = @(@($mid, $edge), @(($side - $edge - $hole), $mid), @($mid, ($side - $edge - $hole)), @($edge, $mid))
        for ($i = 0; $i -lt 4; $i++) {
            $x = $x0 + $at[$i][0]; $y = $y0 + $at[$i][1]
            $rows = $font[$letters[$i]]
            $ox = $x + [Math]::Floor(($hole - $rows[0].Length) / 2); $oy = $y + [Math]::Floor(($hole - 5) / 2)
            $paint = $ink
            if ($size -gt 16) {
                $dc.DrawRoundedRectangle($ink, $null, (New-Object Windows.Rect $x, $y, $hole, $hole), 1.5, 1.5)
                $paint = $white
            } else {
                if ($i -eq 0) { $oy = $y0 + 1 } elseif ($i -eq 2) { $oy = $y0 + 9 } elseif ($i -eq 1) { $ox = $x0 + 11 } else { $ox = $x0 + 1 }
            }
            for ($r = 0; $r -lt 5; $r++) { for ($c = 0; $c -lt $rows[0].Length; $c++) {
                if ($rows[$r][$c] -eq '1') { $dc.DrawRectangle($paint, $null, (New-Object Windows.Rect ($ox + $c), ($oy + $r), 1, 1)) }
            } }
        }
        return
    }
    $far = 0.565 * $half; $radius = 0.365 * $half
    $probe = (New-Text 'W' 100 $white).BuildGeometry((New-Object Windows.Point 0, 0)).Bounds
    $em = 100 * [Math]::Min($radius * 1.55 / $probe.Width, $radius * 1.0 / $probe.Height)
    $arms = @(@(0, -1), @(1, 0), @(0, 1), @(-1, 0))
    for ($i = 0; $i -lt 4; $i++) {
        $x = $centre.X + $arms[$i][0] * $far
        $y = $centre.Y + $arms[$i][1] * $far
        $dc.DrawEllipse($ink, $null, (New-Object Windows.Point $x, $y), $radius, $radius)
        $g = (New-Text $letters[$i] $em $white).BuildGeometry((New-Object Windows.Point 0, 0))
        $b = $g.Bounds
        $dc.PushTransform((New-Object Windows.Media.TranslateTransform ($x - $b.Width / 2 - $b.X), ($y - $b.Height / 2 - $b.Y)))
        $dc.DrawGeometry($white, $null, $g)
        $dc.Pop()
    }
    $dc.DrawEllipse($ink, $null, $centre, 0.11 * $half, 0.11 * $half)
}

function Get-Png([int]$w, [int]$h, [scriptblock]$paint) {
    $v = New-Object Windows.Media.DrawingVisual
    $dc = $v.RenderOpen()
    & $paint $dc
    $dc.Close()
    $bmp = New-Object Windows.Media.Imaging.RenderTargetBitmap($w, $h, 96, 96, [Windows.Media.PixelFormats]::Pbgra32)
    $bmp.Render($v)
    $enc = New-Object Windows.Media.Imaging.PngBitmapEncoder
    $enc.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create($bmp))
    $ms = New-Object IO.MemoryStream
    $enc.Save($ms)
    , $ms.ToArray()
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
$images = foreach ($n in $sizes) { , (Get-Png $n $n { param($dc) Draw-Mark $dc $n 0 0 }) }

$out = New-Object IO.MemoryStream
$w = New-Object IO.BinaryWriter $out
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $edge = [byte]($sizes[$i] % 256)
    $w.Write($edge); $w.Write($edge); $w.Write([byte]0); $w.Write([byte]0)
    $w.Write([uint16]1); $w.Write([uint16]32)
    $w.Write([uint32]$images[$i].Length); $w.Write([uint32]$offset)
    $offset += $images[$i].Length
}
foreach ($img in $images) { $w.Write([byte[]]$img) }
$w.Flush()
[IO.File]::WriteAllBytes((Join-Path $res 'windcp.ico'), $out.ToArray())

[IO.File]::WriteAllBytes((Join-Path $res 'windcp-icon.png'), (Get-Png 512 512 { param($dc) Draw-Mark $dc 512 0 0 }))
[IO.File]::WriteAllBytes((Join-Path $res 'windcp-logo.png'), (Get-Png 1120 320 {
    param($dc)
    $dc.DrawRectangle($dark, $null, (New-Object Windows.Rect 0, 0, 1120, 320))
    Draw-Mark $dc 224 64 48
    $win = New-Text 'Win' 170 $blue
    $dcp = New-Text 'DCP' 170 $white
    $y = (320 - $win.Height) / 2
    $dc.DrawText($win, (New-Object Windows.Point 344, $y))
    $dc.DrawText($dcp, (New-Object Windows.Point (344 + $win.WidthIncludingTrailingWhitespace), $y))
}))
"written: $res"
