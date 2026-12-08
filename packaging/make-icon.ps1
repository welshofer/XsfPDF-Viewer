$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$directory = Join-Path $PSScriptRoot '..\winui\Assets'
New-Item -ItemType Directory -Force $directory | Out-Null

function New-RoundedRectPath([single]$x, [single]$y, [single]$w, [single]$h, [single]$r) {
    $path = [System.Drawing.Drawing2D.GraphicsPath]::new()
    $d = [single][Math]::Min($r * 2.0, [Math]::Min($w, $h))
    $path.AddArc($x, $y, $d, $d, 180, 90)
    $path.AddArc([single]($x + $w - $d), $y, $d, $d, 270, 90)
    $path.AddArc([single]($x + $w - $d), [single]($y + $h - $d), $d, $d, 0, 90)
    $path.AddArc($x, [single]($y + $h - $d), $d, $d, 90, 90)
    $path.CloseFigure()
    return $path
}

function Render-IconBitmap([int]$size) {
    $bitmap = [System.Drawing.Bitmap]::new($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bitmap)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    $s = [single]$size
    $pad = [single]($s * 0.04)
    $box = [single]($s - 2.0 * $pad)
    $tilePath = New-RoundedRectPath $pad $pad $box $box ([single]($s * 0.22))

    # Deep sapphire-to-indigo Fluent gradient tile
    $bgBrush = [System.Drawing.Drawing2D.LinearGradientBrush]::new(
        [System.Drawing.PointF]::new($pad, $pad),
        [System.Drawing.PointF]::new([single]($s - $pad), [single]($s - $pad)),
        [System.Drawing.Color]::FromArgb(255, 37, 99, 235),
        [System.Drawing.Color]::FromArgb(255, 29, 53, 140)
    )
    $g.FillPath($bgBrush, $tilePath)

    # Subtle top-left glass highlight rim
    $rimPen = [System.Drawing.Pen]::new([System.Drawing.Color]::FromArgb(72, 255, 255, 255), [single][Math]::Max(1.0, $s * 0.02))
    $g.DrawPath($rimPen, $tilePath)

    # Back subtle translucent stacked sheet
    $backSheet = New-RoundedRectPath ([single]($s * 0.22)) ([single]($s * 0.20)) ([single]($s * 0.44)) ([single]($s * 0.56)) ([single]($s * 0.06))
    $backBrush = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(65, 255, 255, 255))
    $g.FillPath($backBrush, $backSheet)

    # Crisp front folded document sheet
    $px = [single]($s * 0.27); $py = [single]($s * 0.17); $pw = [single]($s * 0.48); $ph = [single]($s * 0.64)
    $fold = [single]($s * 0.16); $cr = [single]($s * 0.055)
    $docPath = [System.Drawing.Drawing2D.GraphicsPath]::new()
    $docPath.AddArc($px, $py, [single]($cr * 2), [single]($cr * 2), 180, 90)
    $docPath.AddLine([single]($px + $cr), $py, [single]($px + $pw - $fold), $py)
    $docPath.AddLine([single]($px + $pw - $fold), $py, [single]($px + $pw), [single]($py + $fold))
    $docPath.AddLine([single]($px + $pw), [single]($py + $fold), [single]($px + $pw), [single]($py + $ph - $cr))
    $docPath.AddArc([single]($px + $pw - $cr * 2), [single]($py + $ph - $cr * 2), [single]($cr * 2), [single]($cr * 2), 0, 90)
    $docPath.AddArc($px, [single]($py + $ph - $cr * 2), [single]($cr * 2), [single]($cr * 2), 90, 90)
    $docPath.CloseFigure()

    # Soft shadow under document sheet
    $shadowBrush = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(55, 10, 20, 60))
    $g.TranslateTransform([single]($s * 0.015), [single]($s * 0.03))
    $g.FillPath($shadowBrush, $docPath)
    $g.ResetTransform()

    $docBrush = [System.Drawing.Drawing2D.LinearGradientBrush]::new(
        [System.Drawing.PointF]::new($px, $py),
        [System.Drawing.PointF]::new([single]($px + $pw), [single]($py + $ph)),
        [System.Drawing.Color]::FromArgb(255, 255, 255, 255),
        [System.Drawing.Color]::FromArgb(255, 232, 240, 255)
    )
    $g.FillPath($docBrush, $docPath)

    # Dog-ear fold triangle
    $foldPts = [System.Drawing.PointF[]]@(
        [System.Drawing.PointF]::new([single]($px + $pw - $fold), $py),
        [System.Drawing.PointF]::new([single]($px + $pw), [single]($py + $fold)),
        [System.Drawing.PointF]::new([single]($px + $pw - $fold), [single]($py + $fold))
    )
    $foldBrush = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 186, 208, 252))
    $g.FillPolygon($foldBrush, $foldPts)

    # Vibrant coral-red reading ribbon accent
    $ribbonPath = New-RoundedRectPath ([single]($px + $pw * 0.14)) ([single]($py + $ph * 0.16)) ([single]($pw * 0.34)) ([single][Math]::Max(1.5, $ph * 0.10)) ([single][Math]::Max(1.0, $s * 0.025))
    $ribbonBrush = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 239, 68, 68))
    $g.FillPath($ribbonBrush, $ribbonPath)

    # Minimal crisp typography bars (for >= 24px)
    if ($size -ge 24) {
        $lineBrush = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(165, 59, 91, 152))
        $lh = [single][Math]::Max(1.5, $ph * 0.065)
        $r = [single]($lh * 0.5)
        foreach ($row in @(
            @{ y = 0.42; w = 0.72 },
            @{ y = 0.56; w = 0.72 },
            @{ y = 0.70; w = 0.50 }
        )) {
            $lp = New-RoundedRectPath ([single]($px + $pw * 0.14)) ([single]($py + $ph * $row.y)) ([single]($pw * $row.w)) $lh $r
            $g.FillPath($lineBrush, $lp)
            $lp.Dispose()
        }
        $lineBrush.Dispose()
    }

    $ribbonBrush.Dispose(); $ribbonPath.Dispose(); $foldBrush.Dispose()
    $docBrush.Dispose(); $shadowBrush.Dispose(); $docPath.Dispose()
    $backBrush.Dispose(); $backSheet.Dispose(); $rimPen.Dispose()
    $bgBrush.Dispose(); $tilePath.Dispose(); $g.Dispose()
    return $bitmap
}

$images = [System.Collections.Generic.List[byte[]]]::new()
$sizes = @(16, 24, 32, 48, 64, 128, 256)
foreach ($size in $sizes) {
    $bitmap = Render-IconBitmap $size
    $stream = [System.IO.MemoryStream]::new()
    $bitmap.Save($stream, [System.Drawing.Imaging.ImageFormat]::Png)
    $images.Add($stream.ToArray())
    if ($size -eq 48) { $bitmap.Save((Join-Path $directory 'Square44x44Logo.png'), [System.Drawing.Imaging.ImageFormat]::Png) }
    if ($size -eq 128) { $bitmap.Save((Join-Path $directory 'StoreLogo.png'), [System.Drawing.Imaging.ImageFormat]::Png) }
    if ($size -eq 256) { $bitmap.Save((Join-Path $directory 'Square150x150Logo.png'), [System.Drawing.Imaging.ImageFormat]::Png) }
    $stream.Dispose(); $bitmap.Dispose()
}

$file = [System.IO.File]::Create((Join-Path $directory 'XsfPDF.ico'))
$writer = [System.IO.BinaryWriter]::new($file)
try {
    $writer.Write([uint16]0); $writer.Write([uint16]1); $writer.Write([uint16]$sizes.Count)
    $offset = 6 + $sizes.Count * 16
    for ($i = 0; $i -lt $sizes.Count; $i++) {
        $dimension = if ($sizes[$i] -eq 256) { 0 } else { $sizes[$i] }
        $writer.Write([byte]$dimension); $writer.Write([byte]$dimension)
        $writer.Write([byte]0); $writer.Write([byte]0)
        $writer.Write([uint16]1); $writer.Write([uint16]32)
        $writer.Write([uint32]$images[$i].Length); $writer.Write([uint32]$offset)
        $offset += $images[$i].Length
    }
    foreach ($image in $images) { $writer.Write($image) }
} finally { $writer.Dispose() }
Write-Output (Join-Path $directory 'XsfPDF.ico')
