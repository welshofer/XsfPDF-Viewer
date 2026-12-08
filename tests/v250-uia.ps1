# Verifies XsfPDF 2.5.0 features via UI Automation, D2D1 draw execution, and diagnostics
# without requiring active DWM swap-chain presentation or global pointer/keyboard injection.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
Add-Type @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class V250Probe {
 [StructLayout(LayoutKind.Sequential)] struct Data { public IntPtr Kind; public int Size; public IntPtr Text; }
 delegate bool EnumProc(IntPtr w, IntPtr p);
 [DllImport("user32.dll")] static extern bool EnumThreadWindows(int tid, EnumProc cb, IntPtr p);
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr w, StringBuilder text, int n);
 [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr w, uint m, IntPtr wp, IntPtr lp, uint flags, uint timeout, out IntPtr reply);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr w, uint m, IntPtr wp, IntPtr lp);
 [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr process);
 public static IntPtr FindWindow(int pid) {
   IntPtr found = IntPtr.Zero;
   foreach (System.Diagnostics.ProcessThread t in System.Diagnostics.Process.GetProcessById(pid).Threads) {
     EnumThreadWindows(t.Id, (w, p) => {
       var s = new StringBuilder(256); GetClassName(w, s, 256);
       if (s.ToString() == "WinUIDesktopWin32WindowClass") { found = w; return false; }
       return true;
     }, IntPtr.Zero);
     if (found != IntPtr.Zero) break;
   }
   return found;
 }
 public static void Send(IntPtr w, uint m, int wp = 0, int lp = 0) {
   IntPtr r;
   if (SendMessageTimeout(w, m, (IntPtr)wp, (IntPtr)lp, 2, 5000, out r) == IntPtr.Zero)
     throw new Exception("Viewer unresponsive on msg " + m);
 }
 public static void Text(IntPtr w, int kind, string text) {
   IntPtr p = Marshal.StringToHGlobalUni(text), d = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(Data)));
   try {
     Marshal.StructureToPtr(new Data { Kind = (IntPtr)kind, Size = (text.Length + 1) * 2, Text = p }, d, false);
     IntPtr r;
     if (SendMessageTimeout(w, 0x4a, IntPtr.Zero, d, 2, 5000, out r) == IntPtr.Zero || r == IntPtr.Zero)
       throw new Exception("Viewer rejected WM_COPYDATA kind=" + kind);
   } finally { Marshal.FreeHGlobal(d); Marshal.FreeHGlobal(p); }
 }
}
'@

$exe = (Resolve-Path "$PSScriptRoot\..\build\winui-bin\XsfPDF.exe").Path
$fixtures = (Resolve-Path "$PSScriptRoot\fixtures").Path
$runDir = Join-Path "$PSScriptRoot\..\build\v250-uia" ([guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force $runDir | Out-Null
$diag = Join-Path $runDir 'diag.json'
$proc = Start-Process $exe -ArgumentList "--diagnostics `"$diag`"" -PassThru
$window = [IntPtr]::Zero

function Require([bool]$ok, [string]$why) { if (!$ok) { throw $why } }
function State {
    if ($proc.HasExited) { throw "XsfPDF exited early: $($proc.ExitCode)" }
    [V250Probe]::Send($window, 0x801e)
    Get-Content -LiteralPath $diag -Raw | ConvertFrom-Json
}
function Await([scriptblock]$cond, [string]$name, [int]$sec = 25) {
    $limit = [DateTime]::UtcNow.AddSeconds($sec)
    do {
        $s = State
        if (& $cond $s) { return $s }
        Start-Sleep -Milliseconds 70
    } while ([DateTime]::UtcNow -lt $limit)
    throw "$name timed out: $($s | ConvertTo-Json -Compress)"
}
function Cmd([int]$id) { [V250Probe]::Send($window, 0x111, $id) }
function Text([int]$kind, [string]$v) { [V250Probe]::Text($window, $kind, $v) }
function ById([string]$id) {
    $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,
        [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::AutomationIdProperty, $id))
}
function ByName([string]$name) {
    $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,
        [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty, $name))
}
function WaitId([string]$id) {
    $limit = [DateTime]::UtcNow.AddSeconds(8)
    do {
        try { $e = ById $id; if ($e) { return $e } } catch [System.Windows.Automation.ElementNotAvailableException] {}
        Start-Sleep -Milliseconds 60
    } while ([DateTime]::UtcNow -lt $limit)
    throw "Missing AutomationId: $id"
}
function WaitName([string]$name) {
    $limit = [DateTime]::UtcNow.AddSeconds(8)
    do {
        try { $e = ByName $name; if ($e) { return $e } } catch [System.Windows.Automation.ElementNotAvailableException] {}
        Start-Sleep -Milliseconds 60
    } while ([DateTime]::UtcNow -lt $limit)
    throw "Missing Name: $name"
}

try {
    Require ($proc.WaitForInputIdle(15000)) 'Startup timed out.'
    $limit = [DateTime]::UtcNow.AddSeconds(15)
    do {
        $proc.Refresh()
        if ($proc.HasExited) { throw "XsfPDF exited: $($proc.ExitCode)" }
        $window = [V250Probe]::FindWindow($proc.Id)
        if ($window -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 50
    } while ([DateTime]::UtcNow -lt $limit)
    Require ($window -ne [IntPtr]::Zero) 'WinUI window not found.'
    $root = [System.Windows.Automation.AutomationElement]::FromHandle($window)

    # 1. Pre-warmed sandboxed worker alive before opening any PDF
    $init = Await { param($s) $s.ui -eq 'WinUI 3' -and $s.workerPid -gt 0 } 'Pre-warmed worker'
    Require ($init.workerPid -ne $proc.Id) 'Worker must be isolated from shell PID.'
    Write-Host "PASS 1. Pre-warmed ARM64 sandboxed worker alive at startup (workerPid=$($init.workerPid))"

    # 2. Open Showcase.pdf and verify worker rasterizes & D2D1 draws cleanly without error
    $showcase = Join-Path $fixtures 'Showcase.pdf'
    $second = Join-Path $fixtures 'Second.pdf'
    Text 1 $showcase
    $s = Await { param($s) $s.pages -eq 12 -and !$s.loading -and $s.missingVisibleTiles -eq 0 -and $s.nativeTilesDrawn -gt 0 -and $s.linksCount -ge 1 } 'Showcase render'
    Require ($s.error -eq '') "Unexpected error: $($s.error)"
    Require ($s.textCharacters -eq 0) 'Lazy glyph extraction violated on initial open.'
    Write-Host "PASS 2. Showcase.pdf rendered cleanly in worker & D2D1 (nativeTilesDrawn=$($s.nativeTilesDrawn), links=$($s.linksCount), lazy text=0)"

    # 3. Paper reading themes (Sepia, Dark, Midnight, Normal) via D2D1 ColorMatrix
    foreach ($expected in @(1, 2, 3, 0)) {
        Cmd 154
        $ps = Await { param($s) $s.paperTheme -eq $expected -and !$s.pendingPaint } "PaperTheme $expected"
        Require ($ps.error -eq '') "D2D1 paper effect error on theme ${expected}: $($ps.error)"
    }
    Write-Host "PASS 3. Paper reading themes (Sepia / Dark / Midnight / Normal) execute cleanly on D2D1"

    # 4. GPU Pixel-Diff comparison mode + tab-scoped comparison preservation
    Text 5 $second
    $cmp = Await { param($s) $s.comparisonOpen -and $s.comparisonReady -and $s.comparisonSurface.missingVisibleTiles -eq 0 } 'Comparison ready'
    $picker = (WaitName 'Comparison view').GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern)
    $picker.Expand()
    (WaitName 'Difference').GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    if ($picker.Current.ExpandCollapseState -eq 'Expanded') { $picker.Collapse() }
    $diff = Await { param($s) $s.comparisonMode -eq 'Difference' -and !$s.pendingPaint -and $s.comparisonSurface.nativeTilesDrawn -gt 0 } 'Difference mode draw'
    Require ($diff.error -eq '' -and $diff.comparisonSurface.error -eq '') "Difference draw error: $($diff.error) / $($diff.comparisonSurface.error)"
    Write-Host "PASS 4. GPU Pixel-Diff comparison mode (D2D1 Blend + ColorMatrix on shared device) executed cleanly"

    # 5. Tab-scoped comparison survives tab switch + Ctrl+Shift+T reopen closed tab
    Cmd 150
    [void](Await { param($s) $s.tabCount -eq 2 -and $s.activeTab -eq 1 } 'Create tab 2')
    Text 1 $second
    [void](Await { param($s) $s.pages -eq 3 -and $s.missingVisibleTiles -eq 0 } 'Tab 2 render')
    Cmd 151
    $back1 = Await { param($s) $s.activeTab -eq 0 -and $s.pages -eq 12 -and $s.comparisonOpen -and $s.comparisonMode -eq 'Difference' } 'Comparison preserved on Tab 1'
    Cmd 145
    [void](Await { param($s) !$s.comparisonOpen } 'Close comparison')
    Cmd 151
    [void](Await { param($s) $s.activeTab -eq 1 -and $s.pages -eq 3 } 'Switch to tab 2')
    Cmd 135
    [void](Await { param($s) $s.tabCount -eq 1 -and $s.activeTab -eq 0 } 'Close tab 2')
    Cmd 158
    [void](Await { param($s) $s.tabCount -eq 2 -and $s.activeTab -eq 1 -and $s.pages -eq 3 } 'Reopen closed tab')
    Cmd 135
    [void](Await { param($s) $s.tabCount -eq 1 -and $s.activeTab -eq 0 } 'Close reopened tab')
    Write-Host "PASS 5. Tab-scoped comparison persistence & Reopen Closed Tab (Ctrl+Shift+T)"

    # 6. 4-tab sidebar (Files + instant filter, Outline TreeView + Back/Forward, Pages, Search)
    Text 2 $fixtures
    $all = Await { param($s) $s.files -ge 10 } 'Browse fixtures'
    $filter = WaitId 'FileFilter'
    $filter.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue('Showcase')
    [void](Await { param($s) $s.files -eq 1 } 'Instant file filter')
    $filter.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue('')
    [void](Await { param($s) $s.files -eq $all.files } 'Clear file filter')

    (WaitId 'NavOutlineTab').GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    [void](Await { param($s) $s.sidebarTab -eq 1 -and $s.outlineEntries -ge 1 } 'Outline sidebar tab')
    $outlineItem = WaitName 'Last page'
    $inv = $null
    if ($outlineItem.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern, [ref]$inv)) { $inv.Invoke() }
    else { $outlineItem.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select() }
    [void](Await { param($s) $s.currentPage -eq 12 } 'Outline jump to page 12')
    Cmd 156
    [void](Await { param($s) $s.currentPage -eq 1 } 'Back stack returns to page 1')
    Cmd 157
    [void](Await { param($s) $s.currentPage -eq 12 } 'Forward stack returns to page 12')
    Cmd 156
    [void](Await { param($s) $s.currentPage -eq 1 } 'Back to page 1')

    (WaitId 'NavPagesTab').GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    $rail = Await { param($s) $s.railPages -eq 12 -and $s.firstThumbWidth -gt 0 -and $s.firstThumbHeight -gt $s.firstThumbWidth } 'Portrait rail bitmap'
    Cmd 147
    [void](Await { param($s) $s.firstThumbHeight -gt 0 -and $s.firstThumbWidth -gt $s.firstThumbHeight } 'Rotated rail bitmap')
    # Suspend only the thumbnail worker owned by this isolated diagnostics window.
    $owned = Get-CimInstance Win32_Process -Filter "ProcessId=$($rail.railWorkerPid)"
    Require ($owned.ParentProcessId -eq $proc.Id -and $owned.Name -eq 'XsfPDF.Renderer.exe') 'Not the test viewer thumbnail worker.'
    $railProcess = Get-Process -Id $rail.railWorkerPid
    try { Require ([V250Probe]::NtSuspendProcess($railProcess.Handle) -eq 0) 'Could not suspend thumbnail worker.' }
    finally { $railProcess.Dispose() }
    Cmd 148
    [void](Await { param($s) $s.workerPid -eq $rail.workerPid -and $s.generation -eq $rail.generation -and
        (ById 'RetryPageThumbs') -and !(ById 'RetryPageThumbs').Current.IsOffscreen } 'Rail watchdog notice' 12)
    (WaitId 'RetryPageThumbs').GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    [void](Await { param($s) $s.workerPid -eq $rail.workerPid -and $s.generation -eq $rail.generation -and
        $s.railWorkerPid -ne $rail.railWorkerPid -and $s.firstThumbWidth -gt 0 -and $s.firstThumbHeight -gt $s.firstThumbWidth } 'Rail-only retry')
    $replace = [IO.Path]::GetFullPath((Join-Path $runDir 'replace.pdf'))
    Copy-Item $showcase $replace
    Text 1 $replace
    [void](Await { param($s) $s.document -eq $replace -and $s.pages -eq 12 -and $s.firstThumbWidth -gt 0 } 'Original rail')
    Copy-Item $second $replace -Force
    Text 1 $replace
    [void](Await { param($s) $s.pages -eq 3 -and $s.railPages -eq 3 -and $s.firstThumbWidth -gt 0 } 'Same-path replacement rail')
    Text 1 $showcase
    [void](Await { param($s) $s.pages -eq 12 } 'Restore search fixture')
    (WaitId 'NavSearchTab').GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    [void](Await { param($s) $s.sidebarTab -eq 3 } 'Search sidebar tab')
    (WaitId 'NavFilesTab').GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    [void](Await { param($s) $s.sidebarTab -eq 0 } 'Back to Files tab')
    Write-Host "PASS 6. 4-tab sidebar (Files + instant filter, Outline TreeView, Pages, Search) + Back/Forward stacks"

    # 7. Supercharged Find: Match Case & Whole Word
    (WaitId 'FindButton').GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    $findBox = WaitId 'FindText'
    $findBox.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue('embedded')
    $ci = Await { param($s) !$s.searching -and $s.searchMatches -ge 12 } 'Case-insensitive find'
    $windowTransform=$root.GetCurrentPattern([System.Windows.Automation.TransformPattern]::Pattern)
    $bounds=$root.Current.BoundingRectangle
    $windowTransform.Resize($bounds.Width,$bounds.Height+80)
    [void](Await { param($s) [Math]::Abs($s.markerTrackHeight-$ci.markerTrackHeight) -gt 10 -and
        [Math]::Abs($s.lastMarkerTop-($s.markerTrackHeight-16)) -le 1 -and $s.searchMatches -eq $ci.searchMatches } 'Hit markers follow track resize')
    $windowTransform.Resize($bounds.Width,$bounds.Height)
    (WaitId 'FindMatchCase').GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle()
    $mc = Await { param($s) !$s.searching -and $s.searchMatches -lt $ci.searchMatches } 'Match-case narrows hits'
    (WaitId 'FindMatchCase').GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle()
    $findBox.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue('Embed')
    $sub = Await { param($s) !$s.searching -and $s.searchMatches -ge 12 } 'Substring match'
    (WaitId 'FindWholeWord').GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle()
    $ww = Await { param($s) !$s.searching -and $s.searchMatches -eq 0 } 'Whole-word rejects partial match'
    (WaitId 'FindWholeWord').GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle()
    (WaitName 'Cancel search').GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    Write-Host "PASS 7. Find Match Case ($($ci.searchMatches) -> $($mc.searchMatches)) & Whole Word ($($sub.searchMatches) -> $($ww.searchMatches))"

    # 8. Fullscreen Zen mode enter & exit
    Cmd 155
    [void](Await { param($s) $s.fullscreen -and !$s.sidebarVisible } 'Enter fullscreen Zen mode')
    (WaitId 'ExitFullscreen').GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    [void](Await { param($s) !$s.fullscreen -and $s.sidebarVisible } 'Exit fullscreen Zen mode')
    Write-Host "PASS 8. Fullscreen Zen mode (F11) enters and exits via floating pill cleanly"

    # 9. Rotation persistence in reading history
    Cmd 147
    [void](Await { param($s) $s.rotation -eq 90 } 'Rotate 90 CW')
    Text 1 $second
    [void](Await { param($s) $s.pages -eq 3 } 'Switch to Second.pdf')
    Text 1 $showcase
    $restored = Await { param($s) $s.pages -eq 12 -and $s.rotation -eq 90 } 'Rotation persisted across close/reopen'
    Cmd 148
    [void](Await { param($s) $s.rotation -eq 0 } 'Reset rotation to 0')
    Write-Host "PASS 9. View rotation persisted across document close/reopen"

    # 10. Idle CPU & clean resource release + exit
    $proc.Refresh(); $cpu0 = $proc.TotalProcessorTime.TotalMilliseconds
    Start-Sleep -Seconds 2
    $proc.Refresh(); $idleCpu = [math]::Round($proc.TotalProcessorTime.TotalMilliseconds - $cpu0, 1)
    Cmd 135
    [void](Await { param($s) $s.pages -eq 0 -and $s.cacheBytes -eq 0 -and $s.gpuBytes -eq 0 } 'Close releases resources')
    [V250Probe]::Send($window, 0x10)
    Require ($proc.WaitForExit(10000) -and $proc.ExitCode -eq 0) "Unclean exit: $($proc.ExitCode)"
    Write-Host "PASS 10. 2-second idle CPU = ${idleCpu} ms, clean resource release and exit (code 0)"
} finally {
    if (!$proc.HasExited) {
        if ($window -ne [IntPtr]::Zero) { [void][V250Probe]::PostMessage($window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) }
        if (!$proc.WaitForExit(5000)) { Stop-Process -Id $proc.Id -Force }
    }
    Remove-Item -LiteralPath $runDir -Recurse -Force -ErrorAction SilentlyContinue
}
