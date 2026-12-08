param([string]$Executable = (Join-Path $PSScriptRoot '..\build\winui-bin\XsfPDF.exe'), [switch]$SkipPointerInput, [switch]$SnapBrowserOnly)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class XsfNative {
 [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left,Top,Right,Bottom; }
 [StructLayout(LayoutKind.Sequential)] public struct Data { public IntPtr Kind; public int Size; public IntPtr Text; }
 [DllImport("user32.dll")] public static extern IntPtr SendMessageTimeout(IntPtr w,uint m,IntPtr p,IntPtr l,uint flags,uint timeout,out IntPtr result);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr w,uint m,IntPtr p,IntPtr l);
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr w,out Rect r);
 [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr w);
 [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr w,IntPtr after,int x,int y,int width,int height,uint flags);
 [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr w,IntPtr dc,uint flags);
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr w);
 [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] public static extern int GetSystemMetrics(int index);
 [DllImport("user32.dll")] public static extern void mouse_event(uint flags,uint x,uint y,uint data,UIntPtr extra);
 [DllImport("user32.dll")] public static extern void keybd_event(byte key,byte scan,uint flags,UIntPtr extra);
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
 public static void MovePointer(int x,int y) {
   int left=GetSystemMetrics(76),top=GetSystemMetrics(77),width=GetSystemMetrics(78),height=GetSystemMetrics(79);
   mouse_event(0xC001,(uint)((x-left)*65535L/(width-1)),(uint)((y-top)*65535L/(height-1)),0,UIntPtr.Zero);
 }
 public static void Text(IntPtr window,int kind,string text) {
   IntPtr p=Marshal.StringToHGlobalUni(text), d=Marshal.AllocHGlobal(Marshal.SizeOf(typeof(Data)));
   try {
     var data=new Data { Kind=(IntPtr)kind, Size=(text.Length+1)*2, Text=p };
     Marshal.StructureToPtr(data,d,false); IntPtr result;
     if(SendMessageTimeout(window,0x4a,IntPtr.Zero,d,2,3000,out result)==IntPtr.Zero)throw new Exception("UI timed out.");
   } finally { Marshal.FreeHGlobal(d);Marshal.FreeHGlobal(p); }
 }
}
'@
[void][XsfNative]::SetThreadDpiAwarenessContext([IntPtr](-4))
$results = Join-Path $PSScriptRoot 'winui-results'
$fixtures = Join-Path $PSScriptRoot 'fixtures'
New-Item -ItemType Directory -Force $results | Out-Null
$diag = Join-Path $results 'live.json'
if($SnapBrowserOnly){$diag=Join-Path $results 'snap-browser.json';Remove-Item -LiteralPath "$diag.settings","$diag.history.prefs" -ErrorAction SilentlyContinue}
Remove-Item -LiteralPath $diag -ErrorAction SilentlyContinue
if(Test-Path "$diag.history"){Remove-Item -LiteralPath "$diag.history"}
$report = [System.Collections.Generic.List[object]]::new()
$settings = "$diag.settings"
$hadSettings = Test-Path $settings
$savedSettings = if($hadSettings){[System.IO.File]::ReadAllBytes($settings)}else{$null}
$proc = Start-Process $Executable -ArgumentList "--diagnostics `"$diag`"" -PassThru
$window = [IntPtr]::Zero
$resizedWidth = $null
function Require([bool]$Value,[string]$Reason) { if (!$Value) { throw $Reason } }
function Send([uint32]$Message,[long]$W=0,[long]$L=0) {
    $r=[IntPtr]::Zero
    if ([XsfNative]::SendMessageTimeout($window,$Message,[IntPtr]$W,[IntPtr]$L,2,3000,[ref]$r) -eq [IntPtr]::Zero) { throw "UI did not respond to $Message." }
}
function State {
    if ($proc.HasExited) { throw "XsfPDF exited: $($proc.ExitCode)" }
    Send (0x8000+30)
    return Get-Content $diag -Raw | ConvertFrom-Json
}
function Await([scriptblock]$Condition,[string]$Name,[int]$Seconds=30) {
    $deadline=[DateTime]::UtcNow.AddSeconds($Seconds)
    do {
        $s=State
        if (& $Condition $s) { return $s }
        Start-Sleep -Milliseconds 80
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "$Name timed out: $($s | ConvertTo-Json -Compress)"
}
function Ready { Await {param($s) $s.pages -gt 0 -and !$s.loading -and !$s.pendingPaint -and !$s.error -and $s.firstPaintMs -gt 0 -and $s.missingVisibleTiles -eq 0 -and $s.nativeFrameComplete} 'Native-resolution PDF rendering' }
function Open([string]$Name) { [XsfNative]::Text($window,1,(Join-Path $fixtures $Name)); Ready }
function Cmd([int]$Id) { Send 0x111 $Id }
function Record([string]$Name,$State) { $report.Add([pscustomobject]@{check=$Name;state=$State}); Write-Host "PASS $Name" }
function Element([string]$Id) {
    $condition=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::AutomationIdProperty,$Id)
    $element=$root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$condition)
    Require ($null -ne $element) "WinUI automation element $Id not found."
    return $element
}
function Invoke([string]$Id) {
    $element=Element $Id
    $pattern=$element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
    $pattern.Invoke()
}
function FocusForPointer($Element) {
    $Element.SetFocus()
    [void][XsfNative]::SetForegroundWindow($window)
    $deadline=[DateTime]::UtcNow.AddSeconds(3)
    while([XsfNative]::GetForegroundWindow() -ne $window -and [DateTime]::UtcNow -lt $deadline){Start-Sleep -Milliseconds 50}
    Require ([XsfNative]::GetForegroundWindow() -eq $window) 'Cannot safely send input to the test window.'
}
function SelectMode([string]$Name) {
    $ids=@{'Single page'='ViewSingle';'Continuous'='ViewScroll';'Two pages'='ViewTwoUp';'Page grid'='ViewGrid'}
    $button=Element $ids[$Name]
    $button.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    $selected=0
    foreach($id in @('ViewSingle','ViewScroll','ViewTwoUp','ViewGrid')) {
        $item=Element $id
        Require ($item.Current.ControlType -eq [System.Windows.Automation.ControlType]::RadioButton) 'View mode lost native radio-button semantics.'
        Require ($item.Current.BoundingRectangle.Width -le (Element 'OpenPdf').Current.BoundingRectangle.Width*1.2) 'Layout icon button is not compact.'
        if($item.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Current.IsSelected){$selected++}
    }
    Require ($selected -eq 1) 'Layout toolbar is not mutually exclusive.'
}
function Capture([string]$Name) {
    [void][XsfNative]::SetForegroundWindow($window)
    Start-Sleep -Milliseconds 250
    $r=[XsfNative+Rect]::new();[void][XsfNative]::GetWindowRect($window,[ref]$r)
    $image=[System.Drawing.Bitmap]::new($r.Right-$r.Left,$r.Bottom-$r.Top)
    $g=[System.Drawing.Graphics]::FromImage($image);$dc=$g.GetHdc()
    try { $ok=[XsfNative]::PrintWindow($window,$dc,2) }
    finally { $g.ReleaseHdc($dc);$g.Dispose() }
    Require $ok 'Real WinUI window capture failed.'
    $image.Save((Join-Path $results "$Name.png"),[System.Drawing.Imaging.ImageFormat]::Png)
    $color=0;$white=0
    for($y=180;$y -lt $image.Height-50;$y+=4) {
        for($x=430;$x -lt $image.Width-30;$x+=4) {
            $p=$image.GetPixel($x,$y)
            if(($p.R -lt 80 -and $p.B -gt 110) -or ($p.R -gt 150 -and $p.G -lt 100)){$color++}
            if($p.R -gt 245 -and $p.G -gt 245 -and $p.B -gt 245){$white++}
        }
    }
    $image.Dispose()
    Require ($color -gt 100 -and $white -gt 400) "$Name did not contain real PDF pixels ($color/$white)."
    Record "$Name real WinUI window pixels" ([pscustomobject]@{coloredSamples=$color;whiteSamples=$white})
}
try {
    Require ($proc.WaitForInputIdle(15000)) 'WinUI did not initialize.'
    $deadline=[DateTime]::UtcNow.AddSeconds(20)
    do { $proc.Refresh();if($proc.HasExited){throw "XsfPDF exited: $($proc.ExitCode)"};$window=[XsfNative]::FindWindow($proc.Id);if($window -ne [IntPtr]::Zero){break};Start-Sleep -Milliseconds 100 } while([DateTime]::UtcNow -lt $deadline)
    Require ($window -ne [IntPtr]::Zero) 'No WinUI desktop window.'
    $root=[System.Windows.Automation.AutomationElement]::FromHandle($window)
    $s=Await {param($s) $s.ui -eq 'WinUI 3' -and $s.frames -gt 0} 'WinUI composition'
    Record 'Actual WinUI 3 shell initialized' $s
    if($SnapBrowserOnly){& "$PSScriptRoot\snap-browser-checks.ps1";return}
    $open=Element 'OpenPdf'
    Require ($open.Current.Name -eq 'Open PDF' -and $open.Current.BoundingRectangle.Width -le $open.Current.BoundingRectangle.Height*1.1) 'Open PDF is not an accessible icon-only button.'
    if(!$s.sidebarVisible){Invoke 'SidebarToggle';[void](Await {param($s)$s.sidebarVisible} 'Show sidebar')}
    $before=State
    Invoke 'SidebarToggle'
    $s=Await {param($s)!$s.sidebarVisible -and $s.viewWidth -gt $before.viewWidth} 'Hide sidebar'
    Require ((Element 'SidebarToggle').Current.Name -eq 'Show file browser') 'Sidebar affordance did not update its accessible label.'
    Record 'Native WinUI sidebar button hides browser and expands canvas' $s
    $hiddenWidth=$s.viewWidth
    Invoke 'SidebarToggle'
    [void](Await {param($s)$s.sidebarVisible -and !$s.pendingPaint -and $s.viewWidth -lt $hiddenWidth} 'Restore browser')
    if (!$SkipPointerInput) {
        Start-Sleep -Milliseconds 250
        $divider=Element 'SidebarDivider'
        FocusForPointer $divider
        $before=State
        $bounds=$divider.Current.BoundingRectangle
        Require ($bounds.Width -gt 0 -and $bounds.Height -gt 60) 'Divider has no usable hit area.'
        $x=[int]($bounds.Left+$bounds.Width/2);$y=[int]($bounds.Top+$bounds.Height/2)
        $dpi=(Element 'OpenPdf').Current.BoundingRectangle.Width/40
        $delta=if($before.sidebarWidth -gt 400){-120}else{120}
        [XsfNative]::MovePointer($x,$y)
        Start-Sleep -Milliseconds 80
        $hit=[System.Windows.Automation.AutomationElement]::FromPoint([System.Windows.Point]::new($x,$y))
        Require ($hit.Current.ProcessId -eq $proc.Id) 'Divider coordinates point outside the test application.'
        [XsfNative]::mouse_event(2,0,0,0,[UIntPtr]::Zero)
        try {
            for($i=1;$i -le 12;$i++){
                Require ([XsfNative]::GetForegroundWindow() -eq $window) 'Divider test lost focus.'
                [XsfNative]::MovePointer([int]($x+$delta*$i/12),$y)
                Start-Sleep -Milliseconds 20
            }
        } finally { [XsfNative]::mouse_event(4,0,0,0,[UIntPtr]::Zero) }
        $expected=$before.sidebarWidth+$delta/$dpi
        $s=Await {param($s)[math]::Abs($s.sidebarWidth-$expected) -lt 3 -and !$s.pendingPaint} 'Sidebar drag resizing'
        Require ([math]::Abs(($before.viewWidth-$s.viewWidth)-$delta) -lt 5) 'The PDF viewport did not resize with the divider.'
        Record 'Native divider drag resizes sidebar and document together' $s
        FocusForPointer $divider
        [XsfNative]::keybd_event(0x27,0,0,[UIntPtr]::Zero)
        [XsfNative]::keybd_event(0x27,0,2,[UIntPtr]::Zero)
        $s=Await {param($s)[math]::Abs($s.sidebarWidth-$expected-16) -lt 3 -and !$s.pendingPaint} 'Keyboard divider resizing'
        $resizedWidth=$s.sidebarWidth
        Require ($s.sidebarWidth -ge 180 -and $s.sidebarWidth -le 600) 'Sidebar escaped its usable bounds.'
        Invoke 'SidebarToggle'
        [void](Await {param($s)!$s.sidebarVisible} 'Hide resized sidebar')
        Invoke 'SidebarToggle'
        $s=Await {param($s)$s.sidebarVisible -and [math]::Abs($s.sidebarWidth-$resizedWidth) -lt 1} 'Restore resized sidebar'
        Record 'Divider supports keyboard access and retains width across hiding' $s
    }
    [XsfNative]::Text($window,2,$fixtures)
    Record 'Native WinUI file browser enumeration' (Await {param($s)$s.files -ge 8 -and !$s.folderError} 'Folder listing')
    $list=Element 'FileList'
    $name=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty,'Second.pdf')
    $row=$list.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$name)
    Require ($null -ne $row) 'Virtualized PDF file row was not exposed.'
    $row.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Record 'Actual WinUI file-list selection opens a PDF' (Await {param($s)$s.document.EndsWith('Second.pdf') -and $s.pages -eq 3 -and !$s.pendingPaint -and $s.missingVisibleTiles -eq 0} 'File selection')
    Record 'Single page rendering' (Open 'Showcase.pdf')
    Capture 'single'
    SelectMode 'Continuous'
    [void](Ready)
    Send 0x20A (-720 * 65536)
    Record 'Continuous scrolling' (Await {param($s)$s.mode -eq 'Scroll' -and $s.offsetY -gt 0 -and $s.missingVisibleTiles -eq 0} 'Scroll')
    Capture 'continuous'
    [XsfNative]::Text($window,3,'1')
    SelectMode 'Two pages'
    $s=Ready;Require ($s.visiblePages.Count -eq 2) 'Two-page layout not visible.'
    Record 'Two-page spread' $s
    Capture 'spread'
    SelectMode 'Page grid'
    $s=Ready;Require ($s.visiblePages.Count -ge 4) 'Page grid not populated.'
    Record 'Virtualized grid' $s
    Capture 'grid'
    if (!$SkipPointerInput) {
    $areaCondition=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty,'PDF reading area')
    $area=$root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$areaCondition)
    Require ($null -ne $area) 'Reading-area focus host missing from accessibility tree.'
    $bounds=$area.Current.BoundingRectangle
    $page=$s.visibleRects | Where-Object { $_.page -eq 2 } | Select-Object -First 1
    $x=[int]($bounds.Left+$page.x+$page.width/2);$y=[int]($bounds.Top+$page.y+$page.height/2)
    $area.SetFocus()
    [void][XsfNative]::SetForegroundWindow($window)
    $focusDeadline=[DateTime]::UtcNow.AddSeconds(2)
    while([XsfNative]::GetForegroundWindow() -ne $window -and [DateTime]::UtcNow -lt $focusDeadline){Start-Sleep -Milliseconds 50}
    Require ([XsfNative]::GetForegroundWindow() -eq $window) 'Cannot safely send pointer input to the test window.'
    [void][XsfNative]::SetCursorPos($x,$y)
    [XsfNative]::mouse_event(2,0,0,0,[UIntPtr]::Zero);[XsfNative]::mouse_event(4,0,0,0,[UIntPtr]::Zero)
    $selected=Await {param($s)$s.currentPage -eq 2 -and !$s.pendingPaint} 'Grid pointer selection'
    Require ([math]::Abs($selected.offsetY-$s.offsetY) -lt 1) 'Selecting a thumbnail unexpectedly scrolled the grid.'
    Start-Sleep -Milliseconds 600
    for($i=0;$i -lt 2;$i++){
        [XsfNative]::mouse_event(2,0,0,0,[UIntPtr]::Zero);[XsfNative]::mouse_event(4,0,0,0,[UIntPtr]::Zero)
        Start-Sleep -Milliseconds 60
    }
    Record 'Real pointer double-click opens the selected grid page' (Await {param($s)$s.mode -eq 'Single' -and $s.currentPage -eq 2 -and !$s.pendingPaint} 'Grid double-click')
    SelectMode 'Page grid'
    [void](Ready)
    } else {
        $report.Add([pscustomobject]@{check='Physical pointer checks';skipped=$true;reason='Explicit non-foreground run; no global mouse input sent.'})
        Write-Host 'SKIP physical pointer checks for this run'
    }
    Cmd 136
    [void](Ready)
    Capture 'alternate-theme'
    SelectMode 'Single page'
    Cmd 124
    for($i=0;$i -lt 18;$i++){Cmd 121;Start-Sleep -Milliseconds 10}
    $s=Ready;Require ($s.zoom -ge 15.9) 'High zoom failed.'
    Require ($s.cacheBytes -le 64MB -and $s.gpuBytes -le 64MB -and $s.rendererBytes -le 256MB) 'Memory budget exceeded.'
    Record '1600 percent bounded tiled zoom' $s
    for($i=0;$i -lt 40;$i++) { Send 0x20A (-120*65536);Start-Sleep -Milliseconds 20 }
    for($i=0;$i -lt 20;$i++) { Cmd 120;Start-Sleep -Milliseconds 20 }
    Cmd 122
    $s=Ready
    Require ($s.inputSamples -ge 30) 'Input latency instrumentation did not observe interactions.'
    Require ($s.inputToFrameP95Ms -lt 100) "Input-to-present-submit p95 exceeded 100 ms: $($s.inputToFrameP95Ms)"
    Record 'Measured zoom and scrolling input-to-present-submit latency' $s
    [XsfNative]::Text($window,1,(Join-Path $fixtures 'Busy vectors.pdf'))
    [void](Await {param($s)$s.pages -eq 1 -and !$s.loading} 'Complex PDF metadata')
    for($i=0;$i -lt 20;$i++){Cmd 121;Start-Sleep -Milliseconds 12;Cmd 120;Start-Sleep -Milliseconds 12}
    Cmd 124
    Record 'Zoom reversals during complex vector rendering settle without lost requests' (Ready)
    for($i=0;$i -lt 30;$i++) {
        $name=if($i%2 -eq 0){'Showcase.pdf'}else{'Second.pdf'}
        [XsfNative]::Text($window,1,(Join-Path $fixtures $name))
    }
    $s=Ready;Require ($s.pages -eq 3) 'Stale document won rapid switching.'
    Record '30 rapid file switches' $s
    [void](Open 'Many pages.pdf')
    SelectMode 'Page grid'
    [void](Ready)
    [XsfNative]::Text($window,3,'2000')
    $s=Ready;Require ($s.currentPage -eq 2000 -and $s.cachedPages.Count -lt 45) 'Large PDF was not virtualized.'
    Record '2000-page grid direct navigation' $s
    $s=Open 'Landscape.pdf'
    $rows=@($s.visibleRects | Group-Object y | Sort-Object {[double]$_.Name})
    Require ($rows.Count -ge 2) 'Landscape grid did not show multiple rows.'
    $bottom=($rows[0].Group | ForEach-Object {$_.y+$_.height} | Measure-Object -Maximum).Maximum
    $gap=$rows[1].Group[0].y-$bottom
    $expectedGap=$rows[0].Group[0].width*44/180
    Require ([math]::Abs($gap-$expectedGap) -lt 1) "Landscape row gap is not caption plus gutter: $gap vs $expectedGap."
    Record 'Landscape rows use actual thumbnail height with a compact gutter' $s
    Capture 'landscape-grid'
    foreach($name in @('Broken.pdf','Empty.pdf','Missing.pdf')) {
        [XsfNative]::Text($window,1,(Join-Path $fixtures $name))
        Record "Explicit error: $name" (Await {param($s)!$s.loading -and $s.error.Length -gt 0} 'File error')
    }
    SelectMode 'Single page'
    [void](Open 'Showcase.pdf')
    $proc.Refresh();$cpu=$proc.TotalProcessorTime.TotalMilliseconds
    Start-Sleep -Seconds 2;$proc.Refresh()
    Record 'Two-second idle CPU observation' ([pscustomobject]@{cpuMilliseconds=$proc.TotalProcessorTime.TotalMilliseconds-$cpu})
    Cmd 135
    Record 'Document resources released' (Await {param($s)$s.pages -eq 0 -and $s.cacheBytes -eq 0 -and $s.gpuBytes -eq 0 -and $s.rendererBytes -lt 1MB} 'Close PDF')
    Send 0x10
    Require ($proc.WaitForExit(10000)) 'WinUI workers did not stop.'
    Require ($proc.ExitCode -eq 0) 'WinUI exited with an error.'
    if($null -ne $resizedWidth) {
        $proc=Start-Process $Executable -ArgumentList "--diagnostics `"$diag`"" -PassThru
        Require ($proc.WaitForInputIdle(15000)) 'Restart did not initialize.'
        $deadline=[DateTime]::UtcNow.AddSeconds(20)
        do {$proc.Refresh();if($proc.HasExited){throw "XsfPDF exited: $($proc.ExitCode)"};$window=[XsfNative]::FindWindow($proc.Id);if($window -ne [IntPtr]::Zero){break};Start-Sleep -Milliseconds 100}while([DateTime]::UtcNow -lt $deadline)
        Require ($window -ne [IntPtr]::Zero) 'No window after restarting.'
        Record 'Sidebar width persists across application restart' (Await {param($s)[math]::Abs($s.sidebarWidth-$resizedWidth) -lt 1 -and $s.frames -gt 0} 'Saved sidebar width')
        Send 0x10
        Require ($proc.WaitForExit(10000) -and $proc.ExitCode -eq 0) 'Restarted application did not close cleanly.'
    }
    $report | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $results 'report.json') -Encoding UTF8
    Write-Host "WinUI checks passed: $results"
} finally {
    if(!$proc.HasExited) {
        if($window -ne [IntPtr]::Zero){[void][XsfNative]::PostMessage($window,0x10,[IntPtr]::Zero,[IntPtr]::Zero)}
        if(!$proc.WaitForExit(10000)){Stop-Process -Id $proc.Id}
    }
    if($hadSettings){[System.IO.File]::WriteAllBytes($settings,$savedSettings)}
    elseif(Test-Path $settings){Remove-Item -LiteralPath $settings}
}
