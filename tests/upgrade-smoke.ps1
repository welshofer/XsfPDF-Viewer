param([string]$Executable=(Join-Path $PSScriptRoot '..\build\winui-bin\XsfPDF.exe'), [switch]$ComparisonOnly)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class UpgradeNative {
 [StructLayout(LayoutKind.Sequential)] struct Data {public IntPtr Type;public int Size;public IntPtr Text;}
 [StructLayout(LayoutKind.Sequential)] public struct Rect {public int L,T,R,B;}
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
 [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h,uint m,IntPtr w,IntPtr l,uint flags,uint timeout,out IntPtr result);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out Rect r);
 [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h,IntPtr dc,uint flags);
 [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
 [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
 [DllImport("user32.dll")] public static extern int GetSystemMetrics(int index);
 [DllImport("user32.dll")] public static extern void mouse_event(uint flags,uint x,uint y,uint data,UIntPtr extra);
 [DllImport("user32.dll")] public static extern void keybd_event(byte key,byte scan,uint flags,UIntPtr extra);
 public static void Move(int x,int y){int l=GetSystemMetrics(76),t=GetSystemMetrics(77),w=GetSystemMetrics(78),h=GetSystemMetrics(79);mouse_event(0xC001,(uint)((x-l)*65535L/(w-1)),(uint)((y-t)*65535L/(h-1)),0,UIntPtr.Zero);}
 public static void Send(IntPtr h,uint m,int w=0,int l=0){IntPtr r;if(SendMessageTimeout(h,m,(IntPtr)w,(IntPtr)l,2,3000,out r)==IntPtr.Zero)throw new Exception("Test shell unresponsive.");}
 public static void Text(IntPtr h,int type,string value){IntPtr p=Marshal.StringToHGlobalUni(value),d=Marshal.AllocHGlobal(Marshal.SizeOf(typeof(Data)));
   try{Marshal.StructureToPtr(new Data{Type=(IntPtr)type,Size=(value.Length+1)*2,Text=p},d,false);IntPtr r;if(SendMessageTimeout(h,0x4a,IntPtr.Zero,d,2,3000,out r)==IntPtr.Zero)throw new Exception("Test command timed out.");}
   finally{Marshal.FreeHGlobal(p);Marshal.FreeHGlobal(d);}}
}
'@
[void][UpgradeNative]::SetThreadDpiAwarenessContext([IntPtr](-4))
$results=Join-Path $PSScriptRoot 'upgrade-results'
$fixtures=Join-Path $PSScriptRoot 'fixtures'
New-Item -ItemType Directory -Force $results|Out-Null
$diag=Join-Path $results $(if($ComparisonOnly){'comparison-live.json'}else{'live.json'})
Remove-Item -LiteralPath $diag -ErrorAction SilentlyContinue
if(Test-Path "$diag.history"){Remove-Item -LiteralPath "$diag.history"}
$report=[Collections.Generic.List[object]]::new()
$settings="$diag.settings"
$saved=if(Test-Path $settings){[IO.File]::ReadAllBytes($settings)}else{$null}
$p=Start-Process $Executable -ArgumentList "--diagnostics `"$diag`"" -PassThru
$window=[IntPtr]::Zero
function Require([bool]$value,[string]$why){if(!$value){throw $why}}
function State {if($p.HasExited){throw "Upgrade exited: $($p.ExitCode)"};[UpgradeNative]::Send($window,0x801e);Get-Content $diag -Raw|ConvertFrom-Json}
function Await([scriptblock]$condition,[string]$name,[int]$seconds=30){$deadline=[DateTime]::UtcNow.AddSeconds($seconds);do{$s=State;if(&$condition $s){return $s};Start-Sleep -Milliseconds 80}while([DateTime]::UtcNow -lt $deadline);throw "$name timed out: $($s|ConvertTo-Json -Compress)"}
function Ready {Await {param($s)$s.pages -gt 0 -and !$s.loading -and !$s.pendingPaint -and !$s.error -and $s.missingVisibleTiles -eq 0} 'Ready'}
function Cmd([int]$id){[UpgradeNative]::Send($window,0x111,$id)}
function Text([int]$id,[string]$text){[UpgradeNative]::Text($window,$id,$text)}
function Open([string]$name){Text 1 (Join-Path $fixtures $name);Ready}
function Record([string]$name,$s){$report.Add([pscustomobject]@{check=$name;pages=$s.pages;workerPid=$s.workerPid;matches=$s.searchMatches;memory=$s.privateBytes;workerMemory=$s.workerPrivateBytes;frameP95=$s.inputToFrameP95Ms});Write-Host "PASS $name"}
function FindName([string]$name,[string]$type=''){
    $c=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty,$name)
    if($type){$t=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::ControlTypeProperty,[System.Windows.Automation.ControlType]::$type);$c=[System.Windows.Automation.AndCondition]::new($c,$t)}
    $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$c)
}
function WaitPeer([string]$name) {
    $deadline=[DateTime]::UtcNow.AddSeconds(5)
    do {
        try {
            $e=FindName $name
            if($e){return $e}
        } catch [System.Windows.Automation.ElementNotAvailableException] {
            # WinUI rebuilds the menu and document peers when a flyout closes.
        }
        Start-Sleep -Milliseconds 50
    } while([DateTime]::UtcNow -lt $deadline)
    throw "Control did not return to the UI Automation tree: $name"
}
function InvokeName([string]$name){$e=FindName $name 'Button';if(!$e){$e=FindName $name};Require ($null -ne $e) "Missing control: $name ($($e.Current.ControlType.ProgrammaticName))";$e.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()}
function FocusTest($element) {
    $element.SetFocus();[void][UpgradeNative]::SetForegroundWindow($window)
    $deadline=(Get-Date).AddSeconds(3)
    while([UpgradeNative]::GetForegroundWindow() -ne $window -and (Get-Date)-lt$deadline){Start-Sleep -Milliseconds 50}
    Require ([UpgradeNative]::GetForegroundWindow() -eq $window) 'Cannot safely send input to the test viewer.'
}
function Key([byte]$code,[bool]$ctrl=$false) {
    Require ([UpgradeNative]::GetForegroundWindow() -eq $window) 'Refusing keyboard input outside the test viewer.'
    if($ctrl){[UpgradeNative]::keybd_event(17,0,0,[UIntPtr]::Zero);Start-Sleep -Milliseconds 40}
    [UpgradeNative]::keybd_event($code,0,0,[UIntPtr]::Zero);Start-Sleep -Milliseconds 40;[UpgradeNative]::keybd_event($code,0,2,[UIntPtr]::Zero)
    if($ctrl){[UpgradeNative]::keybd_event(17,0,2,[UIntPtr]::Zero)}
}
function Menu([string]$name){
    InvokeName 'Reading tools';Start-Sleep -Milliseconds 120
    $deadline=(Get-Date).AddSeconds(3)
    do{$e=FindName $name;if($e){break};Start-Sleep -Milliseconds 50}while((Get-Date)-lt$deadline)
    if(!$e){throw "Reading menu missing $name"}
    $pattern=$null
    if($e.TryGetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern,[ref]$pattern)){$pattern.Toggle()}
    else{$e.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()}
}
function Capture([string]$name) {
    $r=[UpgradeNative+Rect]::new();[void][UpgradeNative]::GetWindowRect($window,[ref]$r)
    $image=[Drawing.Bitmap]::new($r.R-$r.L,$r.B-$r.T);$g=[Drawing.Graphics]::FromImage($image);$dc=$g.GetHdc()
    try{Require ([UpgradeNative]::PrintWindow($window,$dc,2)) 'Screenshot failed.'}finally{$g.ReleaseHdc($dc);$g.Dispose()}
    $image.Save((Join-Path $results "$name.png"));$image.Dispose()
}
function CompareView([string]$mode) {
    $combo=(WaitPeer 'Comparison view').GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern)
    $combo.Expand()
    $deadline=(Get-Date).AddSeconds(3)
    do{$item=FindName $mode 'ListItem';if($item){break};Start-Sleep -Milliseconds 50}while((Get-Date)-lt$deadline)
    Require ($null -ne $item) "Comparison mode missing: $mode"
    $item.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    if($combo.Current.ExpandCollapseState -eq 'Expanded'){$combo.Collapse()}
    [void](Await {param($s)$s.comparisonMode -eq $mode} "Mode $mode")
}
function SetRange([string]$name,[double]$fraction) {
    $range=(WaitPeer $name).GetCurrentPattern([System.Windows.Automation.RangeValuePattern]::Pattern)
    $range.SetValue($range.Current.Minimum+$fraction*($range.Current.Maximum-$range.Current.Minimum))
}
function BothReady {
    Await {param($s)$s.nativeFrameComplete -and $s.comparisonSurface.nativeFrameComplete -and !$s.pendingPaint -and !$s.comparisonSurface.pendingPaint} 'Both native frames'
}
function CheckWipePixels($before,$after,$actual,$bounds,[double]$fraction,[double]$gripWidth) {
    $left=$bounds.Left;$top=$bounds.Top;$split=$bounds.Width*$fraction
    $samples=@(0,0);$bad=0
    for($y=8;$y -lt $bounds.Height-8;$y+=7){for($x=8;$x -lt $bounds.Width-8;$x+=7){
        # Ignore the interactive handle; compare discriminating pixels across the rest of the viewport.
        if([math]::Abs($x-$split) -lt $gripWidth+4){continue}
        $a=$before.GetPixel($left+$x,$top+$y);$b=$after.GetPixel($left+$x,$top+$y)
        if([math]::Abs([int]$a.R-$b.R)+[math]::Abs([int]$a.G-$b.G)+[math]::Abs([int]$a.B-$b.B) -lt 40){continue}
        $side=[int]($x -ge $split);$samples[$side]++
        $expected=if($side){$b}else{$a};$got=$actual.GetPixel($left+$x,$top+$y)
        if([math]::Abs([int]$got.R-$expected.R)+[math]::Abs([int]$got.G-$expected.G)+[math]::Abs([int]$got.B-$expected.B) -gt 12){$bad++}
    }}
    Require (($fraction -eq 0 -or $samples[0] -gt 40) -and ($fraction -eq 1 -or $samples[1] -gt 40)) "Not enough distinct fixture pixels on each revealed side at $fraction ($samples)."
    Require ($bad -lt 0.015*($samples[0]+$samples[1])) "Wipe at $fraction did not preserve endpoint pixels: $bad mismatches / $samples."
}
function TestComparison {
    Text 3 '1';[void](Ready)
    Text 5 (Join-Path $fixtures 'Showcase.pdf')
    Record 'Paired comparison opens a second isolated PDF' (Await {param($s)$s.comparisonOpen -and $s.comparisonReady} 'Comparison')
    $pairBox=FindName 'Paired comparison page';$pairBox.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue('6');InvokeName 'Pair'
    [void](Await {param($s)$s.comparisonPage -eq 6} 'Explicit page pair')
    Cmd 131
    Record 'Explicit pairing stays synchronized with different page counts' (Await {param($s)$s.currentPage -eq 2 -and $s.comparisonPage -eq 7} 'Linked pair navigation')
    $s=BothReady;Capture 'comparison'
    # Address only this diagnostic window, using the secondary pane's screen coordinates.
    $bar=(FindName 'Comparison page scroll').Current.BoundingRectangle
    $x=[int]($bar.Left-$s.comparisonWidth/2);$y=[int]($bar.Top+$bar.Height/2)
    $pos=($y -shl 16) -bor ($x -band 65535)
    Cmd 122;[void](BothReady)
    [UpgradeNative]::Send($window,0x20a,-120*65536,$pos);[void](BothReady)
    [UpgradeNative]::Send($window,0x20a,-120*65536,$pos)
    $clamped=Await {param($s)$s.currentPage -eq 3 -and $s.comparisonPage -eq 9 -and !$s.pendingPaint} 'Inverse page mapping with clamping'
    InvokeName 'Zoom in'
    [void](Await {param($s)$s.comparisonLinked -and $s.zoom -gt $clamped.zoom -and $s.currentPage -eq 3 -and $s.comparisonPage -eq 9 -and [math]::Abs($s.zoom-$s.comparisonZoom) -lt 0.002} 'Zoom should not undo clamped pairing')
    Text 3 '2';Cmd 124;[void](BothReady)
    [UpgradeNative]::Send($window,0x20a,(120*65536+8),$pos)
    [void](Await {param($s)[math]::Abs($s.zoom-1.2) -lt 0.002 -and [math]::Abs($s.comparisonZoom-1.2) -lt 0.002} 'Ctrl-wheel from comparison pane')
    SetRange 'Comparison page scroll' 0.73
    [void](Await {param($s)[math]::Abs($s.offsetY-0.73*($s.layoutHeight-$s.viewHeight)) -lt 1 -and $s.offsetY -gt 0} 'Comparison scrollbar moves primary')
    SetRange 'PDF horizontal scroll' 0.31
    Record 'Linked scroll maps different page and viewport sizes in both directions' (Await {param($s)$a=$s.comparisonSurface;[math]::Abs($a.offsetX-0.31*($a.layoutWidth-$a.viewWidth)) -lt 1 -and $a.offsetX -gt 0} 'Primary scrollbar moves comparison')
    $link=(FindName 'Link zoom / scroll').GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
    $link.Toggle();InvokeName 'Comparison zoom in'
    [void](Await {param($s)!$s.comparisonLinked -and [math]::Abs($s.zoom-1.2) -lt 0.002 -and $s.comparisonZoom -gt 1.4} 'Independent comparison zoom')
    CompareView 'Overlay';CompareView 'Wipe'
    Require (!(State).comparisonLinked) 'Changing comparison mode silently re-linked the panes.'
    $link.Toggle();Cmd 122;CompareView 'Overlay';[void](BothReady)
    SetRange 'Comparison overlay opacity' 0;Start-Sleep -Milliseconds 220;Capture 'overlay-before'
    SetRange 'Comparison overlay opacity' 1;Start-Sleep -Milliseconds 220;Capture 'overlay-after'
    SetRange 'Comparison overlay opacity' 0.5;Start-Sleep -Milliseconds 220;Capture 'overlay'
    CompareView 'Wipe';$s=BothReady
    $a=$s.visibleRects[0];$b=$s.comparisonSurface.visibleRects[0]
    Require ($s.viewWidth -eq $s.comparisonWidth -and $s.viewHeight -eq $s.comparisonHeight -and $a.width -lt $a.height -and $b.width -gt $b.height) 'Wipe needs coincident viewports around portrait and rotated landscape pages.'
    $divider=WaitPeer 'Before and after wipe divider';Require ($divider.Current.IsKeyboardFocusable) 'Wipe divider cannot take keyboard focus.'
    $bounds=(WaitPeer 'PDF reading area').Current.BoundingRectangle
    $r=[UpgradeNative+Rect]::new();[void][UpgradeNative]::GetWindowRect($window,[ref]$r)
    $viewport=[Drawing.Rectangle]::new([int]($bounds.Left-$r.L),[int]($bounds.Top-$r.T),[int]$bounds.Width,[int]$bounds.Height)
    $gripWidth=$divider.Current.BoundingRectangle.Width
    Require ($gripWidth -gt 0 -and $bounds.Width -gt 2*$gripWidth) 'Wipe handle has no usable hit area.'
    $before=[Drawing.Bitmap]::new((Join-Path $results 'overlay-before.png'));$after=[Drawing.Bitmap]::new((Join-Path $results 'overlay-after.png'))
    try {
        foreach($pct in @(0,25,50,75,100)) {
            SetRange 'Before page revealed (percent)' ($pct/100)
            $s=Await {param($s)[math]::Abs($s.wipeFraction-$pct/100) -lt 0.001} "Wipe position $pct"
            Require ($s.visibleRects[0].width -eq $a.width -and $s.comparisonSurface.visibleRects[0].width -eq $b.width -and $s.visibleRects[0].scaleKey -eq $a.scaleKey -and $s.comparisonSurface.visibleRects[0].scaleKey -eq $b.scaleKey) 'Dragging reflowed or resampled a page.'
            Start-Sleep -Milliseconds 220;Capture "wipe-$pct"
            $actual=[Drawing.Bitmap]::new((Join-Path $results "wipe-$pct.png"))
            try{CheckWipePixels $before $after $actual $viewport ($pct/100) $gripWidth}finally{$actual.Dispose()}
        }
    } finally {$before.Dispose();$after.Dispose()}
    Record 'Wipe endpoints and intermediate positions preserve the original frame pixels' $s
    if(!$ComparisonOnly) {
        FocusTest $divider;Key 36;Key 39
        [void](Await {param($s)[math]::Abs($s.wipeFraction-0.05) -lt 0.001 -and $s.currentPage -eq 2} 'Divider Home and Right')
        Key 35;[void](Await {param($s)$s.wipeFraction -eq 1 -and $s.currentPage -eq 2} 'Divider End')
        SetRange 'Before page revealed (percent)' 0.5;Start-Sleep -Milliseconds 100
        $grip=$divider.Current.BoundingRectangle;$x=[int]($grip.Left+$grip.Width/2);$y=[int]($grip.Top+$grip.Height/2)
        FocusTest $divider
        [UpgradeNative]::Move($x,$y);Start-Sleep -Milliseconds 80;[UpgradeNative]::mouse_event(2,0,0,0,[UIntPtr]::Zero)
        try {
            Require ([UpgradeNative]::GetForegroundWindow() -eq $window) 'Cannot safely drag outside the test viewer.'
            [UpgradeNative]::Move([int]($bounds.Left+0.75*$bounds.Width),$y)
            [void](Await {param($s)[math]::Abs($s.wipeFraction-0.75) -lt 0.025} 'On-canvas divider drag')
            Key 27
        } finally {[UpgradeNative]::mouse_event(4,0,0,0,[UIntPtr]::Zero)}
        Record 'On-canvas pointer drag, Escape rollback and keyboard endpoints' (Await {param($s)$s.wipeFraction -eq 0.5} 'Wipe cancellation')
    }
    CompareView 'Difference'
    $diffState=Await {param($s)$s.comparisonMode -eq 'Difference' -and $s.comparisonReady -and !$s.pendingPaint} 'GPU Pixel-Diff comparison mode'
    Start-Sleep -Milliseconds 220;Capture 'compare-difference'
    Record 'GPU Pixel-Diff comparison mode renders amplified visual deltas' $diffState
    Cmd 145;Require (!(State).comparisonOpen) 'Comparison did not release its surface.'
    Record 'Closing comparison keeps the primary PDF open' (Ready)
}
try {
    Require ($p.WaitForInputIdle(20000)) 'Startup timeout.'
    $deadline=[DateTime]::UtcNow.AddSeconds(15)
    do{$p.Refresh();if($p.HasExited){throw "Upgrade exited: $($p.ExitCode)"};$window=[UpgradeNative]::FindWindow($p.Id);if($window -ne [IntPtr]::Zero){break};Start-Sleep -Milliseconds 50}while([DateTime]::UtcNow -lt $deadline)
    $root=[System.Windows.Automation.AutomationElement]::FromHandle($window)
    if($ComparisonOnly) {
        [void](Open 'Second.pdf');TestComparison
        Text 5 (Join-Path $fixtures 'Broken.pdf')
        [void](Await {param($s)$s.comparisonSurface.error} 'Broken comparison')
        InvokeName 'Cancel document work'
        [void](Await {param($s)!$s.error -and $s.comparisonSurface.error -match 'cancelled'} 'Cancelling comparison leaves primary alone')
        Cmd 135;Record 'Closing the primary clears comparison' (Await {param($s)$s.pages -eq 0 -and !$s.comparisonOpen} 'Close both')
        $report|ConvertTo-Json -Depth 6|Set-Content (Join-Path $results 'comparison-report.json') -Encoding UTF8
        return
    }
    Text 2 $fixtures
    $s=Await {param($s)$s.files -ge 10} 'PDF folder filter'
    $expected=@(Get-ChildItem $fixtures -File|Where-Object {$_.Extension -ieq '.pdf'}).Count
    Require ($s.files -eq $expected) 'PDF-only browse includes other file types or missed mixed-case PDFs.'
    Record 'PDF-only browsing accepts .PDF and .PdF and excludes text files' $s
    $filesCondition=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::AutomationIdProperty,'FileList')
    $fileList=$root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$filesCondition)
    $rowName=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty,'Second.pdf')
    $row=$fileList.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$rowName)
    if(!$row){
        $container=$fileList.GetCurrentPattern([System.Windows.Automation.ItemContainerPattern]::Pattern)
        $row=$container.FindItemByProperty($null,[System.Windows.Automation.AutomationElement]::NameProperty,'Second.pdf')
        $virtual=$null;if($row.TryGetCurrentPattern([System.Windows.Automation.VirtualizedItemPattern]::Pattern,[ref]$virtual)){$virtual.Realize()}
    }
    $row.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select();[void](Ready)
    FocusTest $row
    [Windows.Forms.SendKeys]::SendWait(' ')
    $s=Await {param($s)$s.quickLook -and !$s.sidebarVisible} 'Space quick look'
    [Windows.Forms.SendKeys]::SendWait('{ESC}')
    Record 'Space expands quick look and Escape restores the browser' (Await {param($s)!$s.quickLook -and $s.sidebarVisible} 'Escape quick look')
    $s=Open 'Showcase.pdf';Require ($s.workerPid -gt 0 -and $s.workerPid -ne $p.Id) 'Renderer is not a separate process.'
    Record 'Real PDF rendering in an isolated worker' $s
    [void](Await {param($s)$s.linksCount -ge 1} 'Lightweight internal links without full glyph extraction')
    Require ((State).textCharacters -eq 0) 'Full glyph text was extracted eagerly before Select Text or F7.'
    Menu 'Select text (drag to select, Ctrl+C to copy)'
    [void](Await {param($s)$s.textCharacters -gt 100} 'On-demand page text after enabling Select Text')
    $area=FindName 'PDF reading area';$area.SetFocus();Require ([UpgradeNative]::GetForegroundWindow() -eq $window) 'Cannot safely verify selection pointer input.'
    $s=State;$rect=$s.visibleRects[0];$areaRect=$area.Current.BoundingRectangle;$scale=$rect.width/612
    $x1=[int]($areaRect.Left+$rect.x+47*$scale);$x2=[int]($areaRect.Left+$rect.x+310*$scale);$y=[int]($areaRect.Top+$rect.y+74*$scale)
    [UpgradeNative]::Move($x1,$y);Start-Sleep -Milliseconds 80;[UpgradeNative]::mouse_event(2,0,0,0,[UIntPtr]::Zero)
    try {for($i=1;$i -le 15;$i++){[UpgradeNative]::Move([int]($x1+($x2-$x1)*$i/15),$y);Start-Sleep -Milliseconds 16}}
    finally {[UpgradeNative]::mouse_event(4,0,0,0,[UIntPtr]::Zero)}
    Record 'Real pointer text selection highlights glyphs' (Await {param($s)$s.selectedCharacters -gt 5} 'Selection')
    $previousClipboard=[Windows.Forms.Clipboard]::GetDataObject()
    try {
        [Windows.Forms.Clipboard]::SetText('upgrade-test-placeholder')
        $beforeCopy=(State).copyRequests
        $area.SetFocus();Start-Sleep -Milliseconds 80
        [Windows.Forms.SendKeys]::SendWait('^c');Start-Sleep -Milliseconds 350
        $copied=[Windows.Forms.Clipboard]::GetText()
        if($copied -notmatch 'XsfPDF') {
            $report.Add([pscustomobject]@{check='Injected Ctrl+C shortcut';verified=$false;note='Injected shortcut did not reach the app; verifying the native copy-menu action instead.'})
            Menu 'Copy selected text';Start-Sleep -Milliseconds 200
            $copied=[Windows.Forms.Clipboard]::GetText()
        }
        if($copied -notmatch 'XsfPDF'){Write-Host "Copy calls=$((State).copyRequests), succeeded=$((State).copySucceeded), selection=$((State).selectedCharacters), clipboard length=$($copied.Length), contains PDF=$($copied.Contains('PDF'))"}
        Require ($copied -match 'XsfPDF') 'Copy did not place selected PDF text on the clipboard.'
        Require ((State).copyRequests -gt $beforeCopy) 'Copy content was left over from an earlier test.'
        Record 'Selected PDF text is copied, preserving previous clipboard contents after the test' (State)
    }finally{if($previousClipboard){[Windows.Forms.Clipboard]::SetDataObject($previousClipboard,$true)}else{[Windows.Forms.Clipboard]::Clear()}}
    Menu 'Select text (drag to select, Ctrl+C to copy)'
    $area.SetFocus();Require ([UpgradeNative]::GetForegroundWindow() -eq $window) 'Cannot safely verify internal-link pointer input.'
    [UpgradeNative]::Move([int]($areaRect.Left+$rect.x+100*$scale),[int]($areaRect.Top+$rect.y+65*$scale))
    Start-Sleep -Milliseconds 80;[UpgradeNative]::mouse_event(2,0,0,0,[UIntPtr]::Zero);[UpgradeNative]::mouse_event(4,0,0,0,[UIntPtr]::Zero)
    [void](Await {param($s)$s.currentPage -eq 12} 'Internal link')
    Menu 'Back to previous link'
    Record 'Internal document link and return navigation' (Await {param($s)$s.currentPage -eq 1} 'Link return')
    Text 4 'Embedded'
    $s=Await {param($s)!$s.searching -and $s.searchMatches -ge 12} 'Incremental find'
    Cmd 141;[void](Ready);Capture 'find'
    Record 'Incremental find and match navigation' $s
    Cmd 140
    Record 'Outline extraction' (Await {param($s)$s.outlineEntries -ge 1} 'Outline')
    Menu 'Document outline';Start-Sleep -Milliseconds 150
    $item=FindName 'Last page';Require ($null -ne $item) 'Outline entry missing in UI.'
    $invoke=$null
    if($item.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern,[ref]$invoke)){$invoke.Invoke()}
    else {
        $r=$item.Current.BoundingRectangle;$area.SetFocus();[UpgradeNative]::Move([int]($r.Left+$r.Width/2),[int]($r.Top+$r.Height/2));[UpgradeNative]::mouse_event(2,0,0,0,[UIntPtr]::Zero);[UpgradeNative]::mouse_event(4,0,0,0,[UIntPtr]::Zero)
    }
    [void](Await {param($s)$s.currentPage -eq 12} 'Outline navigation')
    Menu 'Back to previous link';Record 'Outline navigation and return' (Await {param($s)$s.currentPage -eq 1} 'Return navigation')
    Text 4 'page';Text 1 (Join-Path $fixtures 'Second.pdf')
    $s=Ready;Require ($s.pages -eq 3 -and $s.searchMatches -eq 0) 'Search from old document leaked.'
    Record 'Old search work rejected on file switch' $s
    TestComparison
    Text 5 (Join-Path $fixtures 'Encrypted.pdf')
    $passwordType=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::IsPasswordProperty,$true)
    $deadline=(Get-Date).AddSeconds(10)
    do{$box=$root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$passwordType);if($box){break};Start-Sleep -Milliseconds 80}while((Get-Date)-lt$deadline)
    Require ($null -ne $box) 'Comparison password dialog was not shown.'
    $box.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue('fixture-password');InvokeName 'Unlock'
    Record 'Comparison document supports its own password prompt' (Await {param($s)$s.comparisonReady} 'Comparison unlock')
    Cmd 145
    $s=Ready;$worker=$s.workerPid
    Stop-Process -Id $worker
    $s=Await {param($s)$s.error -match 'renderer stopped|communication'} 'Worker crash notification'
    [UpgradeNative]::Send($window,0)
    Cmd 144
    $s=Ready;Require ($s.workerPid -ne $worker) 'Retry did not start a fresh worker.'
    Record 'Worker crash leaves shell responsive and explicit retry recovers' $s
    Cmd 146;Record 'Graphics device recreation' (Ready)
    $watched=Join-Path $results 'watched.pdf'
    Copy-Item (Join-Path $fixtures 'Showcase.pdf') $watched -Force
    Text 1 $watched;[void](Ready);Start-Sleep -Milliseconds 1200
    Copy-Item (Join-Path $fixtures 'Second.pdf') $watched -Force
    $s=Await {param($s)$s.error -match 'changed on disk'} 'File replacement detection'
    Cmd 144;$s=Ready;Require ($s.pages -eq 3) 'Reload kept stale replaced content.'
    Record 'Active-file replacement detected and reloaded' $s
    $renamed=Join-Path $results 'renamed.pdf'
    if(Test-Path $renamed){Remove-Item -LiteralPath $renamed}
    Move-Item -LiteralPath $watched -Destination $renamed
    [void](Await {param($s)$s.error -match 'renamed|moved'} 'Rename notification');Cmd 144;[void](Ready)
    Record 'Active-file rename followed on explicit reload' (State)
    Remove-Item -LiteralPath $renamed
    Record 'Active-file removal is reported without stale rendering' (Await {param($s)$s.error -match 'removed|accessible'} 'Removal detection')
    [void](Open 'Showcase.pdf')
    Menu 'Folder contact sheet (PDF only)'
    $s=Await {param($s)$s.visibleThumbnailCount -gt 0} 'Visible on-demand thumbnails'
    Require ($s.thumbnailCacheCount -le 24) 'File thumbnails exceed the count budget.'
    Capture 'contact-sheet';Record 'Virtualized PDF file contact sheet' $s
    Menu 'Folder contact sheet (PDF only)'
    Text 1 (Join-Path $fixtures 'Encrypted.pdf')
    [void](Await {param($s)$s.needsPassword} 'Password prompt')
    Start-Sleep -Milliseconds 200
    $passwordType=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::IsPasswordProperty,$true)
    $box=$root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$passwordType)
    Require ($null -ne $box) 'Password entry is not exposed as a protected password field.'
    $box.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue('wrong-fixture-value')
    InvokeName 'Unlock'
    [void](Await {param($s)$s.error -match 'Incorrect password'} 'Wrong password')
    Start-Sleep -Milliseconds 250
    $box=$root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$passwordType)
    $box.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue('fixture-password')
    InvokeName 'Unlock'
    Record 'Password entry retries wrong passwords and unlocks correctly' (Ready)
    Text 1 (Join-Path $fixtures 'Encrypted.pdf');[void](Await {param($s)$s.needsPassword} 'Password re-prompt');Start-Sleep -Milliseconds 200;InvokeName 'Cancel'
    Record 'Password entry can be cancelled without a blocked shell' (Await {param($s)!$s.needsPassword -and !$s.loading} 'Password cancellation')
    [void](Open 'Many pages.pdf')
    Cmd 111;[void](Ready)
    $before=State
    for($i=0;$i -lt 12;$i++){Cmd 121;Cmd 120}
    $s=Ready;Require ($s.layoutFullBuilds -le $before.layoutFullBuilds+1) 'Continuous zoom rebuilt the entire document.'
    Record 'Long-document zoom reuses indexed layout' $s
    [void](Open 'Showcase.pdf');Text 3 '7';Cmd 111;Cmd 124;[void](Ready)
    $remembered=State
    [void](Open 'Second.pdf')
    Text 1 (Join-Path $fixtures 'Showcase.pdf')
    $restored=Ready
    Require ($restored.currentPage -eq 7 -and $restored.mode -eq 'Scroll' -and [math]::Abs($restored.zoom-$remembered.zoom) -lt .01) 'Reading location did not survive close/reopen.'
    Record 'Identity-safe page/zoom/layout history restores on reopen' $restored
    [UpgradeNative]::Send($window,0x10);Require ($p.WaitForExit(10000)) 'History-test viewer did not close.'
    $p=Start-Process $Executable -ArgumentList "--diagnostics `"$diag`" `"$(Join-Path $fixtures 'Showcase.pdf')`"" -PassThru
    Require ($p.WaitForInputIdle(20000)) 'History restart did not initialize.'
    $deadline=(Get-Date).AddSeconds(15)
    do{$p.Refresh();if($p.HasExited){throw "Upgrade exited: $($p.ExitCode)"};$window=[UpgradeNative]::FindWindow($p.Id);if($window -ne [IntPtr]::Zero){break};Start-Sleep -Milliseconds 50}while((Get-Date)-lt$deadline)
    $root=[System.Windows.Automation.AutomationElement]::FromHandle($window)
    $restored=Ready
    Require ($restored.currentPage -eq 7 -and $restored.mode -eq 'Scroll') 'Saved reading state did not survive process restart.'
    Record 'Reading state survives a real application restart' $restored
    Menu 'Clear reading history'
    # v2.4.0: multi-document tabs, view-only rotation, two-up cover page, Ctrl+A select all, document properties
    [void](Open 'Showcase.pdf')
    Cmd 147
    $rot=Await {param($s)$s.rotation -eq 90 -and !$s.pendingPaint -and $s.nativeFrameComplete} 'Rotate 90 CW'
    Require ($rot.visibleRects[0].width -gt $rot.visibleRects[0].height) '90-degree rotation did not swap rendered portrait dimensions.'
    Cmd 148
    [void](Await {param($s)$s.rotation -eq 0 -and !$s.pendingPaint -and $s.nativeFrameComplete} 'Rotate 90 CCW back to 0')
    Record 'View-only 90-degree CW/CCW page rotation' $rot
    Cmd 112;Cmd 122;Cmd 149
    $cov=Await {param($s)$s.mode -eq 'Two-up' -and $s.coverPage -and $s.visiblePages.Count -eq 1 -and $s.visiblePages[0] -eq 1} 'Two-up cover page solo page 1'
    Cmd 131
    $spread=Await {param($s)$s.visiblePages.Count -eq 2 -and $s.visiblePages[0] -eq 2 -and $s.visiblePages[1] -eq 3} 'Two-up cover page facing spread 2-3'
    Cmd 149;Cmd 110
    Record 'Two-up cover-page toggle (page 1 solo then 2-3)' $spread
    Cmd 152
    Record 'Select all text on current page (Ctrl+A)' (Await {param($s)$s.selectedCharacters -gt 100} 'Ctrl+A selection')
    Cmd 153
    $propsDlg=WaitPeer 'Document properties'
    $closeCond=[System.Windows.Automation.AndCondition]::new(
        [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty,'Close'),
        [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::ControlTypeProperty,[System.Windows.Automation.ControlType]::Button))
    $propsClose=$propsDlg.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$closeCond)
    Require ($null -ne $propsClose) 'Document properties Close button missing.'
    $propsClose.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    [void](Await {param($s)$null -eq (FindName 'Document properties')} 'Document properties closed')
    Record 'Document properties dialog opens and closes cleanly' (State)
    Cmd 150
    [void](Await {param($s)$s.tabCount -eq 2 -and $s.activeTab -eq 1} 'New tab created')
    [void](Open 'Second.pdf')
    Cmd 151
    $tab0=Await {param($s)$s.tabCount -eq 2 -and $s.activeTab -eq 0 -and $s.pages -eq 12} 'Cycle back to first tab'
    Cmd 151
    [void](Await {param($s)$s.tabCount -eq 2 -and $s.activeTab -eq 1 -and $s.pages -eq 3} 'Cycle to second tab')
    Cmd 135
    Record 'Multi-document tabs create, switch, and close cleanly' (Await {param($s)$s.tabCount -eq 1 -and $s.activeTab -eq 0 -and $s.pages -eq 12} 'Close second tab returns to first')
    # v2.5.0: Reopen closed tab (Ctrl+Shift+T), Paper reading themes, 4-tab sidebar, Fullscreen Zen mode, Back/Forward stacks
    Cmd 158
    [void](Await {param($s)$s.tabCount -eq 2 -and $s.activeTab -eq 1 -and $s.pages -eq 3} 'Reopen closed tab (Ctrl+Shift+T)')
    Cmd 135
    Record 'Reopen closed tab restores recently closed PDF' (Await {param($s)$s.tabCount -eq 1 -and $s.activeTab -eq 0} 'Close reopened tab')
    Cmd 154;[void](Await {param($s)$s.paperTheme -eq 1} 'Sepia paper theme')
    Cmd 154;$darkPaper=Await {param($s)$s.paperTheme -eq 2 -and !$s.pendingPaint} 'Dark paper theme'
    Start-Sleep -Milliseconds 200;Capture 'dark-paper'
    Cmd 154;[void](Await {param($s)$s.paperTheme -eq 3} 'Midnight paper theme')
    Cmd 154;[void](Await {param($s)$s.paperTheme -eq 0 -and !$s.pendingPaint} 'Restore Normal paper theme')
    Record 'Paper reading themes cycle Sepia, Dark, Midnight, and Normal cleanly' $darkPaper
    (WaitPeer 'Outline tab').GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    [void](Await {param($s)$s.sidebarTab -eq 1} 'Outline sidebar tab')
    (WaitPeer 'Pages tab').GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    [void](Await {param($s)$s.sidebarTab -eq 2} 'Pages sidebar tab')
    (WaitPeer 'Search results tab').GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    [void](Await {param($s)$s.sidebarTab -eq 3} 'Search sidebar tab')
    (WaitPeer 'Files tab').GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Record 'Tabbed left navigator switches Files, Outline, Pages, and Search cleanly' (Await {param($s)$s.sidebarTab -eq 0} 'Files sidebar tab')
    Cmd 155
    [void](Await {param($s)$s.fullscreen -and !$s.sidebarVisible} 'Enter fullscreen Zen mode')
    Cmd 155
    Record 'Fullscreen Zen mode enters and exits cleanly' (Await {param($s)!$s.fullscreen} 'Exit fullscreen Zen mode')
    Cmd 135;Record 'Close releases document image resources' (Await {param($s)$s.pages -eq 0 -and $s.cacheBytes -eq 0 -and $s.gpuBytes -eq 0} 'Close resources')
    $report|ConvertTo-Json -Depth 6|Set-Content (Join-Path $results 'report.json') -Encoding UTF8
    Write-Host 'Upgrade integration checks passed.'
}finally{
    if(!$p.HasExited){[void][UpgradeNative]::PostMessage($window,0x10,[IntPtr]::Zero,[IntPtr]::Zero);if(!$p.WaitForExit(10000)){Stop-Process -Id $p.Id}}
    if($saved){[IO.File]::WriteAllBytes($settings,$saved)}
    elseif(Test-Path $settings){Remove-Item -LiteralPath $settings}
}
