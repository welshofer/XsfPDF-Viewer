param([string]$Executable = (Join-Path $PSScriptRoot '..\build\winui-bin\XsfPDF.exe'), [switch]$PinchOnly)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type @'
using System;
using System.Text;
using System.Threading;
using System.Runtime.InteropServices;
public static class XsfTouch {
 [StructLayout(LayoutKind.Sequential)] public struct Point { public int X,Y; }
 [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left,Top,Right,Bottom; }
 [StructLayout(LayoutKind.Sequential)] public struct PointerInfo {
   public uint Type,Id,Frame,Flags; public IntPtr Device,Target;
   public Point Pixel,Himetric,PixelRaw,HimetricRaw;
   public uint Time,History; public int InputData; public uint Keys;
   public ulong PerformanceCount; public uint ButtonChange;
 }
 [StructLayout(LayoutKind.Sequential)] public struct TouchInfo {
   public PointerInfo Pointer; public uint Flags,Mask;
   public Rect Contact,ContactRaw; public uint Orientation,Pressure;
 }
 [StructLayout(LayoutKind.Sequential)] public struct CopyData { public IntPtr Kind; public int Length; public IntPtr Text; }
 public delegate bool EnumProc(IntPtr hwnd,IntPtr data);
 [DllImport("user32.dll",SetLastError=true)] public static extern bool InitializeTouchInjection(uint count,uint mode);
 [DllImport("user32.dll",SetLastError=true)] public static extern bool InjectTouchInput(uint count,[In] TouchInfo[] contacts);
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
 [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr value);
 [DllImport("user32.dll")] public static extern IntPtr SendMessageTimeout(IntPtr h,uint m,IntPtr w,IntPtr l,uint flags,uint timeout,out IntPtr result);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] public static extern bool EnumThreadWindows(int tid,EnumProc callback,IntPtr data);
 [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr hwnd,EnumProc callback,IntPtr data);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h,StringBuilder text,int count);
 [DllImport("user32.dll")] public static extern short GetAsyncKeyState(int key);
 public static IntPtr FindWindow(int pid) {
   IntPtr found=IntPtr.Zero;
   foreach(System.Diagnostics.ProcessThread t in System.Diagnostics.Process.GetProcessById(pid).Threads) {
     EnumThreadWindows(t.Id,(w,p)=>{var s=new StringBuilder(256);GetClassName(w,s,256);if(s.ToString()=="WinUIDesktopWin32WindowClass"){found=w;return false;}return true;},IntPtr.Zero);
     if(found!=IntPtr.Zero)break;
   }
   return found;
 }
 public static void Send(IntPtr h,uint m,long w,long l) {
   IntPtr result;
   if(SendMessageTimeout(h,m,(IntPtr)w,(IntPtr)l,2,3000,out result)==IntPtr.Zero)throw new Exception("UI timeout.");
 }
 public static void Open(IntPtr h,string name,int kind=1) {
   var text=Marshal.StringToHGlobalUni(name);var data=Marshal.AllocHGlobal(Marshal.SizeOf(typeof(CopyData)));
   try { Marshal.StructureToPtr(new CopyData{Kind=(IntPtr)kind,Length=(name.Length+1)*2,Text=text},data,false); Send(h,0x4a,0,data.ToInt64()); }
   finally {Marshal.FreeHGlobal(data);Marshal.FreeHGlobal(text);}
 }
 public static IntPtr InputWindow(IntPtr root) {
   IntPtr found=IntPtr.Zero;
   EnumChildWindows(root,(h,d)=>{
     var name=new StringBuilder(256);GetClassName(h,name,256);
     if(name.ToString().Contains("DesktopChildSiteBridge")){found=h;return false;}return true;
   },IntPtr.Zero);
   return found;
 }
 static TouchInfo Touch(uint id,int x,int y,uint flags) {
   return new TouchInfo {
     Pointer=new PointerInfo {Type=2,Id=id,Flags=flags,Pixel=new Point{X=x,Y=y}},
     Mask=7,Contact=new Rect{Left=x-4,Top=y-4,Right=x+4,Bottom=y+4},Orientation=90,Pressure=512
   };
 }
 static void Inject(TouchInfo[] values) {
   if(!InjectTouchInput((uint)values.Length,values))throw new Exception("Touch injection failed: "+Marshal.GetLastWin32Error());
 }
 static void CheckForeground(IntPtr h) {
   if(GetForegroundWindow()!=h)throw new Exception("Test window is not foreground; refusing global touch input.");
 }
 public static void Swipe(IntPtr h,int x0,int y0,int x1,int y1) {
   CheckForeground(h);var values=new[]{Touch(1,x0,y0,0x10006)};Inject(values);
   try {
     for(int i=1;i<=16;i++){Thread.Sleep(16);CheckForeground(h);values[0]=Touch(1,x0+(x1-x0)*i/16,y0+(y1-y0)*i/16,0x20006);Inject(values);}
   } finally {Thread.Sleep(16);values[0].Pointer.Flags=0x40000;Inject(values);}
 }
 public static void Pinch(IntPtr h,int x,int y,int start,int end) {
   CheckForeground(h);var values=new[]{Touch(0,x-start,y,0x10006),Touch(1,x+start,y,0x10006)};
   Inject(new[]{values[0]});bool two=false;
   try {
     Thread.Sleep(20);values[0].Pointer.Flags=0x20006;Inject(values);two=true;
     for(int i=1;i<=20;i++){Thread.Sleep(16);CheckForeground(h);int delta=start+(end-start)*i/20;
       values[0]=Touch(0,x-delta,y,0x20006);values[1]=Touch(1,x+delta,y,0x20006);Inject(values);}
   } finally {
     Thread.Sleep(16);
     if(two){values[0].Pointer.Flags=values[1].Pointer.Flags=0x40000;Inject(values);}
     else {values[0].Pointer.Flags=0x40000;Inject(new[]{values[0]});}
   }
 }
}
'@
[void][XsfTouch]::SetThreadDpiAwarenessContext([IntPtr](-4))
$results=Join-Path $PSScriptRoot 'winui-results'
New-Item -ItemType Directory -Force $results | Out-Null
$diag=Join-Path $results 'touch-live.json'
if(Test-Path "$diag.history"){Remove-Item -LiteralPath "$diag.history"}
$report=[System.Collections.Generic.List[object]]::new()
$settings="$diag.settings"
$hadSettings=Test-Path $settings
$savedSettings=if($hadSettings){[System.IO.File]::ReadAllBytes($settings)}else{$null}
$proc=Start-Process $Executable -ArgumentList "--diagnostics `"$diag`"" -PassThru
$window=[IntPtr]::Zero
function Require([bool]$ok,[string]$reason){if(!$ok){throw $reason}}
function State {
    if($proc.HasExited){throw "XsfPDF exited: $($proc.ExitCode)"}
    [XsfTouch]::Send($window,0x801e,0,0)
    Get-Content $diag -Raw | ConvertFrom-Json
}
function Await([scriptblock]$condition,[string]$name) {
    $deadline=[DateTime]::UtcNow.AddSeconds(20)
    do {$s=State;if(&$condition $s){return $s};Start-Sleep -Milliseconds 80}while([DateTime]::UtcNow -lt $deadline)
    throw "$name timed out: $($s|ConvertTo-Json -Compress)"
}
function Ready {Await {param($s)$s.pages -gt 0 -and !$s.error -and !$s.pendingPaint -and $s.missingVisibleTiles -eq 0} 'Rendering'}
function Cmd([int]$id){[XsfTouch]::Send($window,0x111,$id,0)}
function Record([string]$name,$s){$report.Add([pscustomobject]@{check=$name;state=$s});Write-Host "PASS $name"}
function Named([string]$name) {
    $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty,$name))
}
try {
    Require ($proc.WaitForInputIdle(15000)) 'Application not ready.'
    $deadline=[DateTime]::UtcNow.AddSeconds(20)
    do {
        $proc.Refresh();if($proc.HasExited){throw "XsfPDF exited: $($proc.ExitCode)"}
        $window=[XsfTouch]::FindWindow($proc.Id)
        if($window -ne [IntPtr]::Zero){break}
        Start-Sleep -Milliseconds 100
    }while([DateTime]::UtcNow -lt $deadline)
    Require ($window -ne [IntPtr]::Zero) 'No WinUI window.'
    $root=[System.Windows.Automation.AutomationElement]::FromHandle($window)
    [XsfTouch]::Open($window,(Join-Path $PSScriptRoot 'fixtures\Showcase.pdf'))
    [void](Ready)
    $condition=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty,'PDF reading area')
    $area=$root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$condition)
    Require ($null -ne $area) 'Reading area not accessible.'
    $bounds=$area.Current.BoundingRectangle
    $x=[int]($bounds.Left+$bounds.Width/2);$y=[int]($bounds.Top+$bounds.Height/2)
    $inputWindow=[XsfTouch]::InputWindow($window)
    Require ($inputWindow -ne [IntPtr]::Zero) 'No WinUI native input bridge.'
    Require ([XsfTouch]::GetAsyncKeyState(0x11) -ge 0) 'Release the physical Ctrl key before the synthetic-modifier test.'
    $before=State
    [XsfTouch]::Send($inputWindow,0x20a,(120*65536+8),(($y -shl 16) -bor ($x -band 65535)))
    $after=Await {param($s)$s.wheelZoomEvents -gt $before.wheelZoomEvents -and !$s.pendingPaint} 'Trackpad-style modifier routing'
    Require ($after.zoom -gt $before.zoom -and $after.currentPage -eq $before.currentPage) 'Ctrl-modified trackpad wheel changed pages instead of zooming.'
    Require ($after.wheelZoomEvents -eq $before.wheelZoomEvents+1 -and [math]::Abs($after.zoom/$before.zoom-1.2) -lt 0.02) 'A pinch-wheel event was handled more than once.'
    Record 'Production Ctrl-wheel route zooms without physical Ctrl or page navigation' $after
    Cmd 122;[void](Ready)
    $area.SetFocus()
    [void][XsfTouch]::SetForegroundWindow($window)
    $deadline=[DateTime]::UtcNow.AddSeconds(3)
    while([XsfTouch]::GetForegroundWindow() -ne $window -and [DateTime]::UtcNow -lt $deadline){Start-Sleep -Milliseconds 50}
    Require ([XsfTouch]::GetForegroundWindow() -eq $window) 'Bring the touch-test window to the foreground; no global input was injected.'
    Require ([XsfTouch]::InitializeTouchInjection(10,3)) 'Windows refused touch injection.'
    if(!$PinchOnly) {
    if(!(State).sidebarVisible){Cmd 134;[void](Ready);Start-Sleep -Milliseconds 250}
    $dividerCondition=[System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::AutomationIdProperty,'SidebarDivider')
    $divider=$root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$dividerCondition)
    Require ($null -ne $divider) 'Touch resize divider is not accessible.'
    $divider.SetFocus()
    $r=$divider.Current.BoundingRectangle
    $dx=[int]($r.Left+$r.Width/2);$dy=[int]($r.Top+$r.Height/2)
    $before=State;$delta=if($before.sidebarWidth -gt 400){-120}else{120}
    [XsfTouch]::Swipe($window,$dx,$dy,$dx+$delta,$dy)
    $after=Await {param($s)[math]::Abs($s.sidebarWidth-$before.sidebarWidth) -gt 30 -and !$s.pendingPaint} 'Touch divider drag'
    Require ([math]::Abs(($before.viewWidth-$after.viewWidth)-$delta) -lt 5) 'Touch resizing did not resize the PDF canvas.'
    Record 'Native touch drag resizes the sidebar' $after
    $bounds=$area.Current.BoundingRectangle
    $x=[int]($bounds.Left+$bounds.Width/2);$y=[int]($bounds.Top+$bounds.Height/2)
    [XsfTouch]::Swipe($window,$x+160,$y,$x-160,$y)
    Record 'Touchscreen left swipe advances a single page' (Await {param($s)$s.currentPage -eq 2 -and !$s.pendingPaint} 'Left swipe')
    [XsfTouch]::Swipe($window,$x-160,$y,$x+160,$y)
    Record 'Touchscreen right swipe goes back' (Await {param($s)$s.currentPage -eq 1 -and !$s.pendingPaint} 'Right swipe')
    [XsfTouch]::Swipe($window,$x,$y+150,$x,$y-150)
    Record 'Touchscreen upward swipe turns a fitted page' (Await {param($s)$s.currentPage -eq 2 -and !$s.pendingPaint} 'Up swipe')
    [XsfTouch]::Swipe($window,$x,$y-150,$x,$y+150)
    [void](Await {param($s)$s.currentPage -eq 1 -and !$s.pendingPaint} 'Down swipe')
    Cmd 112;[void](Ready)
    [XsfTouch]::Swipe($window,$x+160,$y,$x-160,$y)
    Record 'Touchscreen swipe advances a whole two-up spread' (Await {param($s)$s.currentPage -eq 3 -and !$s.pendingPaint} 'Spread swipe')
    Cmd 111;[void](Ready);$before=State
    [XsfTouch]::Swipe($window,$x,$y+150,$x,$y-150)
    Record 'Touchscreen continuous scrolling' (Await {param($s)$s.offsetY -gt $before.offsetY+50 -and !$s.pendingPaint} 'Continuous touch scroll')
    Cmd 113;[void](Ready);$before=State
    [XsfTouch]::Swipe($window,$x,$y+150,$x,$y-150)
    Record 'Touchscreen grid scrolling' (Await {param($s)$s.offsetY -gt $before.offsetY+50 -and !$s.pendingPaint} 'Grid touch scroll')
    }
    Cmd 110;Cmd 122;[void](Ready);$before=State
    [XsfTouch]::Pinch($window,$x,$y,65,140)
    $after=Await {param($s)$s.zoom -gt $before.zoom*1.25 -and !$s.pendingPaint} 'Pinch out'
    Require ($after.currentPage -eq $before.currentPage -and $after.touchPinches -gt $before.touchPinches) 'Pinch unexpectedly turned a page.'
    Record 'Native two-finger pinch zooms in without page navigation' $after
    $before=$after
    [XsfTouch]::Pinch($window,$x,$y,140,65)
    $after=Await {param($s)$s.zoom -lt $before.zoom*0.8 -and !$s.pendingPaint} 'Pinch in'
    Require ($after.currentPage -eq $before.currentPage) 'Pinch-in unexpectedly turned a page.'
    Record 'Native two-finger pinch zooms out without page navigation' $after
    Cmd 124;for($i=0;$i -lt 4;$i++){Cmd 121};[void](Ready);$before=State
    [XsfTouch]::Swipe($window,$x+150,$y,$x-150,$y)
    $after=Await {param($s)$s.offsetX -gt $before.offsetX+40 -and !$s.pendingPaint} 'Zoomed touch pan'
    Require ($after.currentPage -eq $before.currentPage) 'Panning a zoomed page changed pages.'
    Record 'Touch pans enlarged page instead of turning it' $after
    [XsfTouch]::Open($window,(Join-Path $PSScriptRoot 'fixtures\Huge page.pdf'))
    Cmd 122;[void](Ready);$before=State
    Require ($before.zoom -lt 0.1) 'Large-page fit did not exercise sub-10% zoom.'
    [XsfTouch]::Pinch($window,$x,$y,140,65)
    $after=Await {param($s)$s.zoom -lt $before.zoom -and !$s.pendingPaint} 'Large-page pinch out'
    Record 'Pinching out on a very large fitted page never zooms in' $after
    if(!$PinchOnly) {
        [XsfTouch]::Open($window,(Join-Path $PSScriptRoot 'fixtures\Second.pdf'));Cmd 122;[void](Ready)
        [XsfTouch]::Open($window,(Join-Path $PSScriptRoot 'fixtures\Landscape.pdf'),5)
        $s=Await {param($s)$s.comparisonSurface.nativeFrameComplete} 'Comparison layout'
        $bar=(Named 'Comparison page scroll').Current.BoundingRectangle
        $cx=[int]($bar.Left-$s.comparisonWidth/2);$cy=[int]($bar.Top+$bar.Height/2)
        $distance=[int]($s.comparisonWidth*0.22)
        [XsfTouch]::Pinch($window,$cx,$cy,[int]($distance/2),$distance)
        $s=Await {param($s)$s.touchPinches -gt $after.touchPinches -and [math]::Abs($s.zoom-$s.comparisonZoom) -lt 0.002 -and $s.comparisonSurface.layoutWidth -gt $s.comparisonWidth} 'Linked pinch from comparison pane'
        [XsfTouch]::Swipe($window,$cx+$distance,$cy,$cx-$distance,$cy)
        Record 'Pan from comparison touch surface synchronizes primary' (Await {param($s)$a=$s.comparisonSurface;$range=$a.layoutWidth-$a.viewWidth;$range -gt 0 -and $s.offsetX -gt 0 -and [math]::Abs($s.offsetX-$a.offsetX/$range*($s.layoutWidth-$s.viewWidth)) -lt 1} 'Linked touch pan')
        $combo=(Named 'Comparison view').GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern);$combo.Expand()
        $deadline=(Get-Date).AddSeconds(3)
        do{$item=Named 'Wipe';if($item){break};Start-Sleep -Milliseconds 50}while((Get-Date)-lt$deadline)
        $item.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
        if($combo.Current.ExpandCollapseState -eq 'Expanded'){$combo.Collapse()}
        [void](Await {param($s)$s.comparisonMode -eq 'Wipe' -and $s.comparisonWidth -eq $s.viewWidth} 'Wipe layout')
        $bounds=$area.Current.BoundingRectangle;$grip=(Named 'Before and after wipe divider').Current.BoundingRectangle
        $cx=[int]($grip.Left+$grip.Width/2);$cy=[int]($grip.Top+$grip.Height/2)
        [XsfTouch]::Swipe($window,$cx,$cy,[int]($bounds.Left+$bounds.Width*0.25),$cy)
        Record 'Touch drags the wipe without panning or turning a page' (Await {param($s)[math]::Abs($s.wipeFraction-0.25) -lt 0.025 -and $s.currentPage -eq 1 -and $s.comparisonPage -eq 1} 'Touch wipe')
    }
    $reportName=if($PinchOnly){'pinch-report.json'}else{'touch-report.json'}
    $report|ConvertTo-Json -Depth 8|Set-Content (Join-Path $results $reportName) -Encoding UTF8
    Write-Host 'Native touch and trackpad-modifier checks passed.'
} finally {
    if(!$proc.HasExited) {
        if($window -ne [IntPtr]::Zero){[void][XsfTouch]::PostMessage($window,0x10,[IntPtr]::Zero,[IntPtr]::Zero)}
        if(!$proc.WaitForExit(10000)){Stop-Process -Id $proc.Id}
    }
    if($hadSettings){[System.IO.File]::WriteAllBytes($settings,$savedSettings)}
    elseif(Test-Path $settings){Remove-Item -LiteralPath $settings}
}
