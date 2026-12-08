param([string]$OutputDirectory = (Join-Path $PSScriptRoot 'fixtures'))
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $OutputDirectory, (Join-Path $OutputDirectory 'Nested PDFs') | Out-Null
$ascii = [System.Text.Encoding]::ASCII
function Bytes([string]$Text) { return ,$ascii.GetBytes($Text) }
function Write-Pdf([string]$Name, [int]$PageCount, [switch]$Mixed, [switch]$Huge, [switch]$BadBounds, [switch]$Busy, [switch]$Landscape, [switch]$Scan, [switch]$PrintMarks) {
    $objects = [System.Collections.Generic.List[byte[]]]::new()
    function Add-Object([byte[]]$Data) {
        $objects.Add($Data)
        return $objects.Count
    }
    function Add-Text([string]$Text) { return Add-Object (Bytes $Text) }
    function Add-Stream([string]$Dictionary, [byte[]]$Data) {
        $start = Bytes "<< $Dictionary /Length $($Data.Length) >>`nstream`n"
        $end = Bytes "`nendstream"
        $buffer = [byte[]]::new($start.Length + $Data.Length + $end.Length)
        [Array]::Copy($start, 0, $buffer, 0, $start.Length)
        [Array]::Copy($Data, 0, $buffer, $start.Length, $Data.Length)
        [Array]::Copy($end, 0, $buffer, $start.Length + $Data.Length, $end.Length)
        return Add-Object $buffer
    }
    $catalog = Add-Text '<< /Type /Catalog /Pages 2 0 R >>'
    $pages = Add-Text ''
    $font = Add-Text '<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>'
    $bold = Add-Text '<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >>'
    $fontPath = Join-Path $PSScriptRoot '..\third_party\mupdf\resources\fonts\urw\NimbusRoman-Regular.cff'
    $fontStream = Add-Stream '/Subtype /Type1C' ([System.IO.File]::ReadAllBytes($fontPath))
    $descriptor = Add-Text "<< /Type /FontDescriptor /FontName /NimbusRoman-Regular /Flags 32 /FontBBox [-168 -281 1000 1053] /ItalicAngle 0 /Ascent 683 /Descent -217 /CapHeight 662 /StemV 80 /FontFile3 $fontStream 0 R >>"
    $embedded = Add-Text "<< /Type /Font /Subtype /Type1 /BaseFont /NimbusRoman-Regular /FontDescriptor $descriptor 0 R /Encoding /WinAnsiEncoding >>"
    $alpha = Add-Text '<< /Type /ExtGState /ca 0.5 /CA 0.5 >>'
    $image = [System.Text.StringBuilder]::new()
    for ($y = 0; $y -lt 64; $y++) {
        for ($x = 0; $x -lt 64; $x++) {
            [void]$image.Append(('{0:X2}{1:X2}{2:X2}' -f ($x * 4), ($y * 4), 180))
        }
    }
    [void]$image.Append('>')
    $imageId = Add-Stream '/Type /XObject /Subtype /Image /Width 64 /Height 64 /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /ASCIIHexDecode' (Bytes $image.ToString())
    if($Scan) {
        Add-Type -AssemblyName System.Drawing
        $bitmap=[Drawing.Bitmap]::new(1536,2048)
        $graphics=[Drawing.Graphics]::FromImage($bitmap);$graphics.Clear([Drawing.Color]::White)
        $rasterFont=[Drawing.Font]::new('Segoe UI',26)
        $graphics.FillRectangle([Drawing.Brushes]::SteelBlue,80,80,1376,240)
        $graphics.DrawString('Generated scanned-page fixture',$rasterFont,[Drawing.Brushes]::White,110,150)
        for($line=0;$line -lt 28;$line++) {
            $graphics.DrawString("Raster-only line $line - no PDF text layer",$rasterFont,[Drawing.Brushes]::Black,110,(380+$line*48))
        }
        $stream=[IO.MemoryStream]::new()
        $bitmap.Save($stream,[Drawing.Imaging.ImageFormat]::Jpeg)
        $imageId=Add-Stream '/Type /XObject /Subtype /Image /Width 1536 /Height 2048 /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode' $stream.ToArray()
        $stream.Dispose();$rasterFont.Dispose();$graphics.Dispose();$bitmap.Dispose()
    }
    $annotationAppearance = Add-Stream '/Type /XObject /Subtype /Form /BBox [0 0 230 30] /Resources << >>' (Bytes '1 0.85 0 rg 0 0 230 30 re f 0.7 0.5 0 RG 1 w 1 1 228 28 re S')
    $annotation = Add-Text "<< /Type /Annot /Subtype /Square /Rect [45 75 275 105] /F 4 /AP << /N $annotationAppearance 0 R >> >>"
    $widgetAppearance = Add-Stream '/Type /XObject /Subtype /Form /BBox [0 0 225 30] /Resources << /Font << /F1 3 0 R >> >>' (Bytes '0.92 0.98 0.92 rg 0 0 225 30 re f 0.1 0.5 0.1 RG 1 w 1 1 223 28 re S 0.1 0.3 0.1 rg BT /F1 11 Tf 8 10 Td (Existing form appearance) Tj ET')
    $widget = Add-Text "<< /Type /Annot /Subtype /Widget /FT /Tx /T (ExistingField) /V (Existing form appearance) /Rect [315 75 540 105] /F 4 /AP << /N $widgetAppearance 0 R >> >>"
    $pageIds = [System.Collections.Generic.List[string]]::new()
    if ($PrintMarks) {
        $red = Add-Stream '/Type /XObject /Subtype /Form /BBox [0 0 72 72] /Resources << >>' (Bytes '1 0 0 rg 0 0 72 72 re f')
        $printOnly = Add-Text "<< /Type /Annot /Subtype /Square /Rect [72 72 144 144] /F 36 /AP << /N $red 0 R >> >>"
        $viewOnly = Add-Text "<< /Type /Annot /Subtype /Square /Rect [216 72 288 144] /F 0 /AP << /N $red 0 R >> >>"
    }
    for ($p = 0; $p -lt $PageCount; $p++) {
        $width = 612; $height = 792; $extra = ''
        if ($Landscape) { $width = 792; $height = 612 }
        if ($Mixed -and $p % 4 -eq 1) { $width = 792; $height = 612 }
        if ($Mixed -and $p % 4 -eq 2) { $extra = '/Rotate 90' }
        if ($Mixed -and $p % 4 -eq 3) { $extra = '/CropBox [20 30 592 762]' }
        if ($Huge) { $width = 14400; $height = 14400 }
        if ($BadBounds) { $width = 2000000 }
        $color = @('0.04 0.42 0.65', '0.75 0.16 0.22', '0.12 0.52 0.29', '0.45 0.25 0.65')[$p % 4]
        $titleY = $height - 82
        $content = @"
q $color rg 0 0 $width $height re f 1 1 1 rg 24 24 $($width - 48) $($height - 48) re f Q
$color rg 24 $($height - 150) $($width - 48) 126 re f
1 1 1 rg BT /FB 30 Tf 45 $titleY Td (XsfPDF / Page $($p + 1)) Tj ET
BT /F1 12 Tf 45 $($titleY - 30) Td (Native MuPDF + Direct2D - generated rendering fixture) Tj ET
0.12 0.19 0.28 rg
BT /FB 20 Tf 45 $($height - 195) Td (Text, vectors, transparency, image, annotations) Tj ET
BT /FE 17 Tf 45 $($height - 227) Td (Embedded Nimbus Roman: Aa Bb 0123456789 ffi fl) Tj ET
BT /F1 12 Tf 45 $($height - 252) Td (Sharp glyphs at every zoom. Existing content stays intact.) Tj ET
0.05 0.42 0.65 rg 45 305 180 150 re f
q /GS gs 0.9 0.1 0.3 rg 135 260 180 150 re f Q
0.12 0.19 0.28 RG 0.4 w 45 240 m 550 240 l S
q 175 0 0 175 360 280 cm /Im1 Do Q
0.12 0.19 0.28 rg BT /F1 11 Tf 45 210 Td (Left: alpha blend. Right: RGB image. Bottom: annotation + widget.) Tj ET
BT /F1 9 Tf 45 180 Td (Small text: The quick brown fox jumps over the lazy dog. 0123456789.) Tj ET
BT /F1 9 Tf 45 160 Td (This document is locally generated and contains no external links or scripts.) Tj ET
BT /F1 11 Tf 45 45 Td (Page $($p + 1) of $PageCount) Tj ET
"@
        if ($Busy) {
            $drawing = [System.Text.StringBuilder]::new($content)
            [void]$drawing.Append("`nq /GS gs 0.1 0.4 0.7 rg`n")
            for ($i = 0; $i -lt 40000; $i++) {
                [void]$drawing.Append("$((45 + $i * 97 % 500)) $((125 + $i * 53 % 450)) 12 12 re f`n")
            }
            [void]$drawing.Append("Q`n")
            $content = $drawing.ToString()
        }
        if ($Scan) { $content="q $width 0 0 $height 0 0 cm /Im1 Do Q" }
        $annots=if($Scan){''}else{"/Annots [$annotation 0 R $widget 0 R]"}
        if ($PrintMarks) {
            $content="0 1 0 rg 0 $($height-36) 36 36 re f 0 0 1 rg 0 0 36 36 re f"
            $content+=" 0 0 0 rg"
            for ($line=0;$line -lt 8;++$line) {
                # Alternating two-dot rules and gaps at 600 DPI, well below a screen pixel.
                $content+=" $((72+0.48*$line).ToString([cultureinfo]::InvariantCulture)) $($height-3) 0.24 2.4 re f"
            }
            $annots="/Annots [$printOnly 0 R $viewOnly 0 R]"
        }
        $stream = Add-Stream '' (Bytes $content)
        $page = Add-Text "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 $width $height] $extra /Resources << /Font << /F1 $font 0 R /FB $bold 0 R /FE $embedded 0 R >> /ExtGState << /GS $alpha 0 R >> /XObject << /Im1 $imageId 0 R >> >> $annots /Contents $stream 0 R >>"
        $pageIds.Add("$page 0 R")
    }
    $objects[1] = Bytes "<< /Type /Pages /Count $PageCount /Kids [$($pageIds -join ' ')] >>"
    $objects[0] = Bytes "<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [$widget 0 R] >> >>"
    if($PageCount -gt 1) {
        $outlineRoot=Add-Text ''
        $outline=Add-Text "<< /Title (Last page) /Parent $outlineRoot 0 R /Dest [$($pageIds[$PageCount-1]) /Fit] >>"
        $objects[$outlineRoot-1]=Bytes "<< /Type /Outlines /First $outline 0 R /Last $outline 0 R /Count 1 >>"
        $objects[0]=Bytes "<< /Type /Catalog /Pages 2 0 R /Outlines $outlineRoot 0 R /AcroForm << /Fields [$widget 0 R] >> >>"
        $link=Add-Text "<< /Type /Annot /Subtype /Link /Rect [45 710 420 755] /Border [0 0 0] /Dest [$($pageIds[$PageCount-1]) /Fit] >>"
        $external=Add-Text '<< /Type /Annot /Subtype /Link /Rect [45 120 275 145] /A << /S /URI /URI (https://example.invalid/not-opened) >> >>'
        $first=[int]($pageIds[0].Split(' ')[0])-1
        $objects[$first]=Bytes ($ascii.GetString($objects[$first]).Replace("/Annots [$annotation 0 R $widget 0 R]","/Annots [$annotation 0 R $widget 0 R $link 0 R $external 0 R]"))
    }
    $file = [System.IO.File]::Create((Join-Path $OutputDirectory $Name))
    try {
        $bytes = Bytes "%PDF-1.7`n%XsfPDF locally generated fixture`n"
        $file.Write($bytes, 0, $bytes.Length)
        $offsets = [System.Collections.Generic.List[long]]::new()
        for ($i = 0; $i -lt $objects.Count; $i++) {
            $offsets.Add($file.Position)
            $header = Bytes "$($i + 1) 0 obj`n"; $footer = Bytes "`nendobj`n"
            $file.Write($header, 0, $header.Length)
            $file.Write($objects[$i], 0, $objects[$i].Length)
            $file.Write($footer, 0, $footer.Length)
        }
        $xref = $file.Position
        $tail = "xref`n0 $($objects.Count + 1)`n0000000000 65535 f `n"
        foreach ($offset in $offsets) { $tail += $offset.ToString('D10') + " 00000 n `n" }
        $tail += "trailer`n<< /Size $($objects.Count + 1) /Root 1 0 R >>`nstartxref`n$xref`n%%EOF`n"
        $bytes = Bytes $tail; $file.Write($bytes, 0, $bytes.Length)
    } finally { $file.Dispose() }
}
Write-Pdf 'Showcase.pdf' 12 -Mixed
Write-Pdf 'Print marks.pdf' 4 -Mixed -PrintMarks
Write-Pdf 'Landscape.pdf' 28 -Landscape
Write-Pdf 'Second.pdf' 3
Write-Pdf 'Many pages.pdf' 2000
Write-Pdf 'Huge page.pdf' 1 -Huge
Write-Pdf 'Invalid bounds.pdf' 1 -BadBounds
Write-Pdf 'Empty.pdf' 0
Write-Pdf 'Busy vectors.pdf' 1 -Busy
Write-Pdf 'Scanned.pdf' 2 -Scan
Write-Pdf 'Upper.PDF' 2
Write-Pdf 'Mixed.PdF' 2
[IO.File]::WriteAllText((Join-Path $OutputDirectory 'Not-a-PDF.txt'),'This must not appear in the PDF list.')
[System.IO.File]::WriteAllText((Join-Path $OutputDirectory 'Broken.pdf'), 'This is not a PDF.')
$unicodeName = 'Unicode-' + [char]0x65E5 + [char]0x672C + [char]0x8A9E + '.pdf'
Copy-Item (Join-Path $OutputDirectory 'Showcase.pdf') (Join-Path $OutputDirectory $unicodeName) -Force
Copy-Item (Join-Path $OutputDirectory 'Second.pdf') (Join-Path $OutputDirectory 'Nested PDFs\Nested.pdf') -Force
Write-Host "Fixtures ready: $OutputDirectory"
