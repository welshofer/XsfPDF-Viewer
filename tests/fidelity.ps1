param(
    [string]$Executable=(Join-Path $PSScriptRoot '..\build\winui-bin\XsfPDF.exe'),
    [switch]$MeasureOnly,
    [guid]$RunId=[guid]::NewGuid()
)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot '..\packaging\fidelity-evidence.ps1')
$Executable=(Resolve-Path -LiteralPath $Executable).Path
$renderer=Join-Path (Split-Path $Executable -Parent) 'XsfPDF.Renderer.exe'
$referenceExe=Join-Path $PSScriptRoot '..\build\render_reference.exe'
if(!$MeasureOnly){$hashes=Get-FidelityHashes $Executable $referenceExe}
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class FidelityNative {
 [StructLayout(LayoutKind.Sequential)] public struct Rect {public int L,T,R,B;}
 [StructLayout(LayoutKind.Sequential)] struct Data {public IntPtr Kind;public int Size;public IntPtr Text;}
 public delegate bool EnumProc(IntPtr w,IntPtr p);
 [DllImport("user32.dll")] static extern bool EnumThreadWindows(int tid,EnumProc cb,IntPtr p);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr w,System.Text.StringBuilder text,int n);
 public static IntPtr FindWindow(int pid) {
   IntPtr found=IntPtr.Zero;
   foreach(System.Diagnostics.ProcessThread t in System.Diagnostics.Process.GetProcessById(pid).Threads) {
     EnumThreadWindows(t.Id,(w,p)=>{var s=new System.Text.StringBuilder(256);GetClassName(w,s,256);if(s.ToString()=="WinUIDesktopWin32WindowClass"){found=w;return false;}return true;},IntPtr.Zero);
     if(found!=IntPtr.Zero)break;
   }
   return found;
 }
 [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
 [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
 [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h,uint m,IntPtr w,IntPtr l,uint flags,uint timeout,out IntPtr result);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out Rect r);
 [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h,IntPtr dc,uint flags);
 [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h,int command);
 [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h,IntPtr after,int x,int y,int width,int height,uint flags);
 public static void Send(IntPtr h,uint m,int w=0,int l=0) {IntPtr r;if(SendMessageTimeout(h,m,(IntPtr)w,(IntPtr)l,2,3000,out r)==IntPtr.Zero)throw new Exception("Test viewer unresponsive.");}
 public static void Open(IntPtr h,string name) {
   IntPtr p=Marshal.StringToHGlobalUni(name),d=Marshal.AllocHGlobal(Marshal.SizeOf(typeof(Data)));
   try{Marshal.StructureToPtr(new Data{Kind=(IntPtr)1,Size=(name.Length+1)*2,Text=p},d,false);IntPtr r;
     if(SendMessageTimeout(h,0x4a,IntPtr.Zero,d,2,3000,out r)==IntPtr.Zero)throw new Exception("Open timed out.");}
   finally{Marshal.FreeHGlobal(p);Marshal.FreeHGlobal(d);}
 }
 public static Bitmap Capture(IntPtr h) {
   Rect r;GetWindowRect(h,out r);var b=new Bitmap(r.R-r.L,r.B-r.T,PixelFormat.Format32bppArgb);
   using(var g=Graphics.FromImage(b)){var dc=g.GetHdc();try{if(!PrintWindow(h,dc,2))throw new Exception("Window capture failed.");}finally{g.ReleaseHdc(dc);}}
   return b;
 }
 static byte[] Read(Bitmap b) {
   var data=b.LockBits(new Rectangle(0,0,b.Width,b.Height),ImageLockMode.ReadOnly,PixelFormat.Format32bppArgb);
   try{var pixels=new byte[b.Width*b.Height*4];for(int y=0;y<b.Height;y++)Marshal.Copy(IntPtr.Add(data.Scan0,y*data.Stride),pixels,y*b.Width*4,b.Width*4);return pixels;}
   finally{b.UnlockBits(data);}
 }
 public static double[] Compare(Bitmap actual,Bitmap expected,int originX,int originY) {
   var a=Read(actual);var b=Read(expected);
   double best=1e20,bad=1;int bestX=0,bestY=0,count=0;
   for(int dy=-3;dy<=3;dy++)for(int dx=-3;dx<=3;dx++){
     double error=0;int samples=0,mismatches=0;
     for(int y=2;y<expected.Height-2;y++)for(int x=2;x<expected.Width-2;x++){
       int bi=(y*expected.Width+x)*4;
       bool edge=false;
       for(int c=0;c<3;c++)
         edge |= Math.Abs(b[bi+c]-b[bi+4+c])>20 || Math.Abs(b[bi+c]-b[bi+expected.Width*4+c])>20;
       if(!edge)continue;
       int ax=originX+x+dx,ay=originY+y+dy;
       if(ax<0||ay<0||ax>=actual.Width||ay>=actual.Height)continue;
       int ai=(ay*actual.Width+ax)*4;double delta=0;
       for(int c=0;c<3;c++)delta+=Math.Abs(a[ai+c]-b[bi+c])/3.0;
       error+=delta;samples++;if(delta>24)mismatches++;
     }
     if(samples>300 && error/samples<best){best=error/samples;bad=(double)mismatches/samples;bestX=dx;bestY=dy;count=samples;}
   }
   return new double[]{best,bad,bestX,bestY,count};
 }
}
'@
[void][FidelityNative]::SetThreadDpiAwarenessContext([IntPtr](-4))
$runs=Join-Path $PSScriptRoot 'fidelity-results'
New-Item -ItemType Directory -Force $runs|Out-Null
$results=Join-Path $runs $RunId.ToString('N')
# A run cannot overwrite or accidentally consume earlier screenshots/evidence.
New-Item -ItemType Directory $results|Out-Null
$pdfScratch=Join-Path ([IO.Path]::GetTempPath()) ("XsfPDF-fidelity-"+$RunId.ToString('N'))
New-Item -ItemType Directory -Force $pdfScratch|Out-Null
$pdf=Join-Path $pdfScratch 'Sharpness.pdf'
$objects=[Collections.Generic.List[string]]::new()
$objects.Add('<< /Type /Catalog /Pages 2 0 R >>')
$objects.Add('')
$objects.Add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>')
$pages=@()
for($p=0;$p -lt 12;$p++) {
    $content="0 g`n"
    for($row=0;$row -lt 55;$row++){
        $y=765-$row*13
        $content+="BT /F1 7 Tf 28 $y Td (XsfPDF native pixels 0123456789 - sharp small text and fine lines - ABCDEFG) Tj ET`n"
        $content+="0.35 w 28 $($y-3) m 584 $($y-3) l S`n"
    }
    $stream=$objects.Count+1
    $objects.Add("<< /Length $([Text.Encoding]::ASCII.GetByteCount($content)) >>`nstream`n$content" + 'endstream')
    $page=$objects.Count+1
    $objects.Add("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R >> >> /Contents $stream 0 R >>")
    $pages+="$page 0 R"
}
$objects[1]="<< /Type /Pages /Count 12 /Kids [$($pages -join ' ')] >>"
$text="%PDF-1.7`n";$offsets=@()
for($i=0;$i -lt $objects.Count;$i++){$offsets+=[Text.Encoding]::ASCII.GetByteCount($text);$text+="$($i+1) 0 obj`n$($objects[$i])`nendobj`n"}
$xref=[Text.Encoding]::ASCII.GetByteCount($text)
$text+="xref`n0 $($objects.Count+1)`n0000000000 65535 f `n"
foreach($offset in $offsets){$text+=$offset.ToString('D10')+" 00000 n `n"}
$text+="trailer`n<< /Size $($objects.Count+1) /Root 1 0 R >>`nstartxref`n$xref`n%%EOF`n"
[IO.File]::WriteAllText($pdf,$text,[Text.Encoding]::ASCII)
$label=if($MeasureOnly){'measure-only'}else{'strict'}
$viewers=[Collections.Generic.List[object]]::new()
$report=[Collections.Generic.List[object]]::new()
function Start-Viewer([string]$name) {
    $diag=Join-Path $results "$name.json"
    $p=Start-Process $Executable -ArgumentList "--diagnostics `"$diag`"" -PassThru
    $v=[pscustomobject]@{process=$p;hwnd=[IntPtr]::Zero;diag=$diag}
    $viewers.Add($v)
    if(!$p.WaitForInputIdle(15000)){throw 'Test launch timed out.'}
    $deadline=(Get-Date).AddSeconds(20)
    do{$p.Refresh();if($p.HasExited){throw "Test viewer exited: $($p.ExitCode)"};$v.hwnd=[FidelityNative]::FindWindow($p.Id);if($v.hwnd -ne [IntPtr]::Zero){return $v};Start-Sleep -Milliseconds 50}while((Get-Date)-lt$deadline)
    throw 'Test window missing.'
}
function State($v) {
    if($v.process.HasExited){throw "Test viewer exited: $($v.process.ExitCode)"}
    [FidelityNative]::Send($v.hwnd,0x801e)
    Get-Content -LiteralPath $v.diag -Raw|ConvertFrom-Json
}
function Ready($v) {
    $deadline=(Get-Date).AddSeconds(45)
    do {
        $s=State $v
        if($s.error){throw $s.error}
        $refined=if($MeasureOnly){$s.missingVisibleTiles -eq 0}else{$s.nativeFrameComplete}
        if($s.document -eq $pdf -and $s.pages -gt 0 -and !$s.loading -and !$s.pendingPaint -and $refined){return $s}
        Start-Sleep -Milliseconds 50
    }while((Get-Date)-lt$deadline)
    throw "View did not refine: $($s|ConvertTo-Json -Compress -Depth 4)"
}
function Cmd([int]$id){[FidelityNative]::Send($window,0x111,$id)}
function ExpectedScaleKey([string]$name,$s,$v) {
    # Derive the oracle scale from the requested action, fixture dimensions and
    # actual viewport/DPI, not from the viewer's chosen raster resolution.
    $dpi=[FidelityNative]::GetDpiForWindow($v.hwnd)/96.0
    if($dpi -le 0){throw 'Test window DPI unavailable.'}
    $mode='Single'
    $scale=$dpi*96/72
    switch -Wildcard ($name) {
        'single-fractional-zoom' { $scale*=1.2 }
        'continuous-*' { $mode='Scroll';$scale=($s.viewWidth-40*$dpi)/612 }
        'two-up-fit' { $mode='Two-up';$scale=[math]::Min(($s.viewWidth-60*$dpi)/1224,($s.viewHeight-40*$dpi)/792) }
        'large-grid' {
            $mode='Grid'
            # Five zoom-in steps reach the grid's 240% cap.
            $layoutScale=[math]::Floor(2.4*$scale*1024)/1024
            $cell=[math]::Min(440*$dpi,[math]::Max(92*$dpi,180*$layoutScale/(96/72)))
            $scale=[math]::Min($cell/612,1.42*$cell/792)
        }
        '4k-*' { $scale*=[math]::Pow(1.2,5) }
    }
    if($s.mode -ne $mode){throw "Expected $mode layout for $name; saw $($s.mode)."}
    if($mode -eq 'Grid'){return [int][math]::Ceiling($scale*1024-1e-8)}
    return [int][math]::Floor($scale*1024)
}
function CheckPixels([string]$name,$v=$primary) {
    $s=Ready $v;Start-Sleep -Milliseconds 150;$s=Ready $v
    if(!$MeasureOnly -and (Get-Process -Id $s.workerPid -ErrorAction Stop).Path -ne $renderer){throw 'Test loaded a different renderer executable.'}
    $root=[System.Windows.Automation.AutomationElement]::FromHandle($v.hwnd)
    $condition=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty,'PDF reading area')
    $area=$root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$condition)
    if(!$area){throw 'PDF reading area missing.'}
    $screen=$area.Current.BoundingRectangle
    $windowRect=[FidelityNative+Rect]::new();[void][FidelityNative]::GetWindowRect($v.hwnd,[ref]$windowRect)
    $screenshot=[FidelityNative]::Capture($v.hwnd)
    try {
        $screenshot.Save((Join-Path $results "$label-$name.png"),[Drawing.Imaging.ImageFormat]::Png)
        $tested=0
        if(!$MeasureOnly){$oracleKey=ExpectedScaleKey $name $s $v}
        foreach($page in $s.visibleRects) {
            $scaleKey=if($page.scaleKey){[int]$page.scaleKey}else{[int][math]::Ceiling($page.width/612*1024-1e-8)}
            if(!$MeasureOnly -and $scaleKey -ne $oracleKey){throw "Non-native raster scale in $name (key $scaleKey; expected $oracleKey)."}
            $scale=$scaleKey/1024.0
            $left=[int][math]::Ceiling([math]::Max(32*$scale,-$page.x+8))
            $top=[int][math]::Ceiling([math]::Max(40*$scale,-$page.y+8))
            $width=[int][math]::Floor([math]::Min(500,[math]::Min(550*$scale-$left,$s.viewWidth-$page.x-$left-8)))
            $height=[int][math]::Floor([math]::Min(360,[math]::Min(740*$scale-$top,$s.viewHeight-$page.y-$top-8)))
            if($width -lt 100 -or $height -lt 100){continue}
            $reference=Join-Path $results "$label-$name-page$($page.page)-reference.png"
            & $referenceExe $pdf ($page.page-1) $scaleKey $left $top $width $height $reference | Out-Null
            if($LASTEXITCODE){throw 'Native MuPDF reference render failed.'}
            $expected=[Drawing.Bitmap]::new($reference)
            try{$comparison=[FidelityNative]::Compare($screenshot,$expected,[int][math]::Round($screen.Left-$windowRect.L+$page.x+$left),[int][math]::Round($screen.Top-$windowRect.T+$page.y+$top))}
            finally{$expected.Dispose()}
            $result=[pscustomobject]@{
                case=$name; page=$page.page; zoom=$s.zoom
                captureWidth=$screenshot.Width; captureHeight=$screenshot.Height; viewWidth=$s.viewWidth; viewHeight=$s.viewHeight
                expectedScale=$scale; requestedScale=$s.requestedScale; renderScale=$s.renderScale; resolutionLimited=$s.resolutionLimited
                edgeMeanAbsoluteError=$comparison[0]; badEdgeFraction=$comparison[1]; alignmentX=$comparison[2]; alignmentY=$comparison[3]; edgeSamples=$comparison[4]
                cacheBytes=$s.cacheBytes; cacheAllowanceBytes=$s.cacheAllowanceBytes; visibleWorkingSetBytes=$s.visibleWorkingSetBytes; workingSetLimitBytes=$s.workingSetLimitBytes
                nativeFrameComplete=$s.nativeFrameComplete; activeViewers=@($viewers|Where-Object {!$_.process.HasExited}).Count
            }
            $report.Add($result)
            Write-Host "$label $name page $($page.page): edge error=$([math]::Round($comparison[0],3)), bad edges=$([math]::Round(100*$comparison[1],2))%, limited=$($s.resolutionLimited)"
            if(!$MeasureOnly){Assert-FidelitySample $result}
            $tested++
            if($tested -ge 3){break}
        }
        if(!$tested){throw 'No visible text region was compared.'}
    }finally{$screenshot.Dispose()}
}
try {
    $primary=Start-Viewer 'primary'
    $window=$primary.hwnd
    [void][FidelityNative]::ShowWindow($window,3)
    [FidelityNative]::Open($window,$pdf)
    # Zoom commands are disabled until the worker has opened the document.
    $null=Ready $primary
    Cmd 134
    Cmd 124
    CheckPixels 'single-native'
    Cmd 121
    CheckPixels 'single-fractional-zoom'
    Cmd 111
    Cmd 123
    CheckPixels 'continuous-width'
    $beforePan=State $primary
    [FidelityNative]::Send($window,0x20a,-240*65536)
    CheckPixels 'continuous-pan'
    if(!$MeasureOnly -and (State $primary).offsetY -eq $beforePan.offsetY){throw 'Continuous pan did not move the view.'}
    Cmd 112;Cmd 122
    CheckPixels 'two-up-fit'
    Cmd 113
    for($i=0;$i -lt 5;$i++){Cmd 121}
    CheckPixels 'large-grid'
    [void][FidelityNative]::ShowWindow($window,9)
    Start-Sleep -Milliseconds 300
    [void][FidelityNative]::SetWindowPos($window,[IntPtr]::Zero,10,10,3840,2160,0x14)
    Start-Sleep -Milliseconds 300
    Cmd 110;Cmd 124
    for($i=0;$i -lt 5;$i++){Cmd 121}
    $large=Ready $primary
    if(!$MeasureOnly -and ($large.viewWidth -lt 3700 -or $large.viewHeight -lt 1800)){throw "4K surface was not actually created: $($large.viewWidth)x$($large.viewHeight)"}
    CheckPixels '4k-native-tiles'
    if(!$MeasureOnly) {
        # With no other viewers, two windows still get the 32 MiB maximum.
        # A third loaded viewer exercises actual shared-budget pressure.
        foreach($n in 1..2) {
            $peer=Start-Viewer "peer-$n"
            [FidelityNative]::Open($peer.hwnd,$pdf)
            $null=Ready $peer
            [FidelityNative]::Send($peer.hwnd,0x111,124)
            $null=Ready $peer
        }
        CheckPixels 'peer-native' $peer
        $deadline=(Get-Date).AddSeconds(8)
        do {
            $pressure=Ready $primary
            if($pressure.cacheAllowanceBytes -lt $large.cacheAllowanceBytes -or $pressure.cacheAllowanceBytes -eq 8MB){break}
            Start-Sleep -Milliseconds 100
        }while((Get-Date)-lt$deadline)
        if($pressure.cacheAllowanceBytes -ge $large.cacheAllowanceBytes -and $pressure.cacheAllowanceBytes -ne 8MB){throw 'Shared cache allowance did not come under pressure.'}
        CheckPixels '4k-after-budget-change'
        foreach($peer in $viewers | Select-Object -Skip 1) {
            if(![FidelityNative]::PostMessage($peer.hwnd,0x10,[IntPtr]::Zero,[IntPtr]::Zero) -or !$peer.process.WaitForExit(10000)){throw 'Peer test viewer did not exit cleanly.'}
        }
        $deadline=(Get-Date).AddSeconds(8)
        do {
            $restored=Ready $primary
            if($restored.cacheAllowanceBytes -eq $large.cacheAllowanceBytes){break}
            Start-Sleep -Milliseconds 100
        }while((Get-Date)-lt$deadline)
        if($restored.cacheAllowanceBytes -ne $large.cacheAllowanceBytes){throw 'Cache allowance did not return after peers exited.'}
        CheckPixels '4k-after-budget-restore'
        [void][FidelityNative]::ShowWindow($window,6)
        Start-Sleep -Milliseconds 250
        [void][FidelityNative]::ShowWindow($window,9)
        CheckPixels '4k-after-minimize-restore'
    }
}finally{
    foreach($v in $viewers) {
        if(!$v.process.HasExited) {
            if($v.hwnd -ne [IntPtr]::Zero){[void][FidelityNative]::PostMessage($v.hwnd,0x10,[IntPtr]::Zero,[IntPtr]::Zero)}
            if(!$v.process.WaitForExit(10000)){Stop-Process -Id $v.process.Id}
        }
    }
    $report | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $results 'observations.json') -Encoding UTF8
    Remove-Item -LiteralPath $pdfScratch -Recurse -Force -ErrorAction SilentlyContinue
}
# Unlike partial observations, a passing receipt exists only after the whole strict suite completed.
if(!$MeasureOnly) {
    $receipt=Join-Path $results 'strict.json'
    $pending="$receipt.tmp"
    [ordered]@{schema=1;runId=$RunId.ToString('N');mode=$label;passed=$true;completedUtc=[DateTime]::UtcNow.ToString('o');sha256=$hashes;samples=$report} |
        ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $pending -Encoding UTF8
    Assert-FidelityEvidence $pending $RunId $Executable $referenceExe
    Move-Item -LiteralPath $pending -Destination $receipt
}
Write-Host "Pixel fidelity ($label): $results"
