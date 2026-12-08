param([string]$Executable = (Join-Path $PSScriptRoot '..\bin\legacy\XsfPDF.exe'))
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class ScoutNative {
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct CopyData { public IntPtr Kind; public int Bytes; public IntPtr Data; }
    [DllImport("user32.dll", SetLastError=true)] public static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, IntPtr l, uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, string l);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out Rect r);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out Rect r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int height, uint flags);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr value);
    public static void Open(IntPtr window, string path) {
        IntPtr text = Marshal.StringToHGlobalUni(path);
        IntPtr data = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(CopyData)));
        try {
            var copy = new CopyData { Kind = (IntPtr)1, Bytes = (path.Length+1)*2, Data = text };
            Marshal.StructureToPtr(copy, data, false);
            IntPtr result;
            if (SendMessageTimeout(window, 0x4a, IntPtr.Zero, data, 2, 3000, out result) == IntPtr.Zero)
                throw new Exception("PDF open message timed out.");
        } finally { Marshal.FreeHGlobal(data); Marshal.FreeHGlobal(text); }
    }
}
'@
[void][ScoutNative]::SetThreadDpiAwarenessContext([IntPtr](-4))
$fixtures = Join-Path $PSScriptRoot 'fixtures'
$results = Join-Path $PSScriptRoot 'results'
New-Item -ItemType Directory -Force $results | Out-Null
$diagnostics = Join-Path $results 'live.json'
$report = [System.Collections.Generic.List[object]]::new()
$process = Start-Process -FilePath $Executable -ArgumentList "--diagnostics `"$diagnostics`"" -PassThru
$window = [IntPtr]::Zero
$refreshFile = Join-Path $fixtures 'Refresh test.pdf'
$refreshFolder = Join-Path $fixtures 'Refresh test folder'
$refreshCreated = $false
function Send([IntPtr]$Target, [uint32]$Message, [long]$W = 0, [long]$L = 0) {
    $answer = [IntPtr]::Zero
    if ([ScoutNative]::SendMessageTimeout($Target, $Message, [IntPtr]$W, [IntPtr]$L, 2, 3000, [ref]$answer) -eq [IntPtr]::Zero) {
        throw "UI stopped responding to message $Message."
    }
}
function Snapshot {
    if ($process.HasExited) { throw "XsfPDF exited unexpectedly: $($process.ExitCode)" }
    Send $window (0x8000 + 30)
    return Get-Content $diagnostics -Raw | ConvertFrom-Json
}
function Await([scriptblock]$Condition, [string]$Description, [int]$Seconds = 20) {
    $deadline = [DateTime]::UtcNow.AddSeconds($Seconds)
    do {
        $state = Snapshot
        if (& $Condition $state) { return $state }
        Start-Sleep -Milliseconds 80
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "$Description timed out. State: $($state | ConvertTo-Json -Compress -Depth 4)"
}
function Require([bool]$Condition, [string]$Message) { if (!$Condition) { throw $Message } }
function Record([string]$Name, $State) {
    $report.Add([pscustomobject]@{ check = $Name; state = $State })
    Write-Host "PASS $Name"
}
function Ready { return Await { param($s) !$s.loading -and $s.pages -gt 0 -and !$s.error -and $s.firstPaintMs -gt 0 -and $s.missingVisibleTiles -eq 0 } 'Visible PDF rendering' }
function Open([string]$Name) {
    [ScoutNative]::Open($window, (Join-Path $fixtures $Name))
    return Ready
}
function Command([int]$Id) { Send $window 0x111 $Id }
function TreeChildCount {
    $tree = [ScoutNative]::GetDlgItem($window, 201)
    $selected = [ScoutNative]::SendMessage($tree, 0x110A, [IntPtr]9, [IntPtr]::Zero)
    $child = [ScoutNative]::SendMessage($tree, 0x110A, [IntPtr]4, $selected)
    $count = 0
    while ($child -ne [IntPtr]::Zero) {
        $count++
        $child = [ScoutNative]::SendMessage($tree, 0x110A, [IntPtr]1, $child)
    }
    return $count
}
function Capture([string]$Name) {
    $rect = [ScoutNative+Rect]::new()
    [void][ScoutNative]::GetWindowRect($window, [ref]$rect)
    $image = [System.Drawing.Bitmap]::new($rect.Right - $rect.Left, $rect.Bottom - $rect.Top)
    $graphics = [System.Drawing.Graphics]::FromImage($image)
    $dc = $graphics.GetHdc()
    try { $captured = [ScoutNative]::PrintWindow($window, $dc, 2) }
    finally { $graphics.ReleaseHdc($dc); $graphics.Dispose() }
    Require $captured 'Windows could not capture the actual application surface.'
    $image.Save((Join-Path $results "$Name.png"), [System.Drawing.Imaging.ImageFormat]::Png)
    $colors = 0; $dark = 0; $white = 0
    for ($y = 150; $y -lt $image.Height - 50; $y += 3) {
        for ($x = 340; $x -lt $image.Width - 30; $x += 3) {
            $pixel = $image.GetPixel($x, $y)
            if (($pixel.R -lt 80 -and $pixel.B -gt 110) -or ($pixel.R -gt 150 -and $pixel.G -lt 100)) { $colors++ }
            if ($pixel.R -lt 90 -and $pixel.G -lt 90 -and $pixel.B -lt 90) { $dark++ }
            if ($pixel.R -gt 245 -and $pixel.G -gt 245 -and $pixel.B -gt 245) { $white++ }
        }
    }
    $image.Dispose()
    $minimumText = if ($Name -eq 'grid') { 20 } else { 40 }
    Require ($colors -gt 200 -and $dark -gt $minimumText -and $white -gt 500) "Screenshot $Name does not contain real colored PDF content and text ($colors / $dark / $white)."
    Record "$Name real-window pixel evidence" ([pscustomobject]@{colorSamples=$colors; textSamples=$dark; whiteSamples=$white})
}
try {
    Require ($process.WaitForInputIdle(10000)) 'Application did not become input-ready.'
    $process.Refresh(); $window = $process.MainWindowHandle
    Require ($window -ne [IntPtr]::Zero) 'No native main window was created.'
    [void][ScoutNative]::SetWindowPos($window, [IntPtr]::Zero, 70, 70, 1280, 900, 0x0040)
    $view = [ScoutNative]::GetDlgItem($window, 200)
    Record 'Empty native launch' (Snapshot)
    $folderEdit = [ScoutNative]::GetDlgItem($window, 203)
    [void][ScoutNative]::SendMessage($folderEdit, 0xC, [IntPtr]::Zero, $fixtures)
    Command 104
    $s = Await { param($state) $state.files -ge 8 -and !$state.folderError } 'Filesystem folder enumeration'
    Record 'Asynchronous filesystem folder and PDF list' $s
    $fileCount = $s.files
    $childCount = TreeChildCount
    Require (!(Test-Path $refreshFile) -and !(Test-Path $refreshFolder)) 'Refresh fixture paths already exist; refusing to overwrite.'
    New-Item -ItemType Directory $refreshFolder | Out-Null
    $refreshCreated = $true
    Copy-Item (Join-Path $fixtures 'Second.pdf') $refreshFile
    Command 103
    $s = Await { param($state) $state.files -eq $fileCount + 1 } 'New PDF on refresh'
    Require ((TreeChildCount) -eq $childCount + 1) 'New folder did not appear in the refreshed folder tree.'
    Remove-Item -LiteralPath $refreshFile, $refreshFolder
    $refreshCreated = $false
    Command 103
    $s = Await { param($state) $state.files -eq $fileCount } 'Removed PDF on refresh'
    Require ((TreeChildCount) -eq $childCount) 'Deleted folder remained in the refreshed folder tree.'
    Record 'Refresh reconciles newly added and removed files and folders' $s
    $fileList = [ScoutNative]::GetDlgItem($window, 202)
    # Real native list interaction: select its first row, then navigate to the
    # last PDF. Item-change notifications must open the selected file.
    Send $fileList 0x100 0x24
    $s = Await { param($state) $state.document.EndsWith('Broken.pdf') -and $state.error.Length -gt 0 } 'File-list selection'
    Record 'Native file-list selection opens PDF and exposes file errors' $s
    Send $fileList 0x100 0x23
    $s = Ready
    Require ($s.document -like '*Unicode-*') 'Keyboard PDF browsing did not open the last list item.'
    Record 'Keyboard file browsing opens the current selection' $s
    [void][ScoutNative]::SendMessage($folderEdit, 0xC, [IntPtr]::Zero, (Join-Path $fixtures 'Nested PDFs'))
    Command 104
    $s = Await { param($state) $state.files -eq 1 -and $state.folder.EndsWith('Nested PDFs') } 'Nested folder'
    Record 'Nested directory browsing' $s
    Command 102
    [void](Await { param($state) $state.files -ge 8 -and !$state.folder.EndsWith('Nested PDFs') } 'Parent folder navigation')
    [void][ScoutNative]::SendMessage($folderEdit, 0xC, [IntPtr]::Zero, (Join-Path $fixtures 'Nonexistent directory'))
    Command 104
    Record 'Explicit inaccessible folder error' (Await { param($state) $state.folderError.Length -gt 0 } 'Folder error')
    Command 102
    [void](Await { param($state) $state.files -ge 8 -and !$state.folderError } 'Folder recovery')
    $s = Open 'Showcase.pdf'
    Require ($s.pages -eq 12 -and $s.visiblePages.Count -eq 1) 'Single-page view is incorrect.'
    Record 'Single page with embedded font, RGB image, transparency and annotations' $s
    Capture 'single'
    Command 111
    $s = Ready
    Require ($s.mode -eq 'Scroll' -and $s.layoutHeight -gt $s.viewHeight * 8) 'Continuous layout is incorrect.'
    Send $view 0x115 3
    $s = Ready
    Require ($s.offsetY -gt 0) 'Continuous scrolling did not move.'
    Record 'Continuous scroll with mixed page dimensions' $s
    Capture 'scroll'
    Command 110
    $edit = [ScoutNative]::GetDlgItem($window, 132)
    [void][ScoutNative]::SendMessage($edit, 0xC, [IntPtr]::Zero, '1')
    Command 133
    Command 112
    $s = Ready
    Require ($s.mode -eq 'Two-up' -and $s.visiblePages.Count -eq 2) 'Two-up did not show a spread.'
    Record 'Two-up mixed portrait/landscape spread' $s
    Capture 'two-up'
    Command 113
    $s = Ready
    Require ($s.mode -eq 'Grid' -and $s.visiblePages.Count -ge 6) 'Grid was not populated with thumbnails.'
    Record 'Virtualized page grid' $s
    Capture 'grid'
    Command 110
    Command 124
    for ($i = 0; $i -lt 18; $i++) { Command 121 }
    $s = Ready
    Require ($s.zoom -ge 15.9 -and $s.layoutWidth -gt $s.viewWidth * 5) 'High zoom did not use a large page layout.'
    Require ($s.cacheBytes -le 64MB -and $s.gpuBytes -le 64MB -and $s.rendererBytes -le 256MB) 'Rendering exceeded configured memory budgets.'
    Record '1600 percent zoom uses bounded tiles' $s
    Send $view 0x114 3
    Send $view 0x115 3
    Record 'High-zoom horizontal and vertical panning' (Ready)
    for ($i = 0; $i -lt 30; $i++) { Command 120; if ($i % 2 -eq 0) { Command 121 } }
    Command 122
    Record 'Rapid zoom changes settle to fitted page' (Ready)
    for ($i = 0; $i -lt 30; $i++) {
        $name = if ($i % 2 -eq 0) { 'Showcase.pdf' } else { 'Second.pdf' }
        [ScoutNative]::Open($window, (Join-Path $fixtures $name))
    }
    $s = Ready
    Require ($s.pages -eq 3 -and $s.document.EndsWith('Second.pdf')) 'A stale document replaced the last selected PDF.'
    Record '30 rapid file switches reject stale results' $s
    $unicode = Get-ChildItem $fixtures -Filter 'Unicode-*.pdf' | Select-Object -First 1
    $s = Open $unicode.Name
    Require ($s.pages -eq 12) 'Unicode PDF path failed.'
    Record 'Unicode file path' $s
    $s = Open 'Many pages.pdf'
    Require ($s.pages -eq 2000 -and $s.cachedPages.Count -le 3) 'Large PDF was eagerly rendered.'
    Command 113
    $s = Ready
    Require ($s.cachedPages.Count -lt 40) 'Page grid was not virtualized.'
    [void][ScoutNative]::SendMessage($edit, 0xC, [IntPtr]::Zero, '2000')
    Command 133
    $s = Ready
    Require ($s.currentPage -eq 2000 -and $s.visiblePages -contains 2000) 'Large-document navigation failed.'
    Record '2000-page PDF, lazy grid, direct last-page navigation' $s
    Command 110
    $s = Open 'Huge page.pdf'
    Command 124
    for ($i = 0; $i -lt 16; $i++) { Command 121 }
    $s = Ready
    Require ($s.cacheBytes -le 64MB -and $s.rendererBytes -le 256MB) 'Huge page allocated an unbounded bitmap.'
    Record '200-inch page at high zoom remains tiled' $s
    foreach ($bad in @('Broken.pdf','Empty.pdf','Invalid bounds.pdf','Missing.pdf')) {
        [ScoutNative]::Open($window, (Join-Path $fixtures $bad))
        $s = Await { param($state) !$state.loading -and $state.error.Length -gt 0 } "Error handling for $bad"
        Require ($s.cacheBytes -eq 0) 'An old PDF remained visible after an open failure.'
        Record "Explicit error for $bad" $s
    }
    Command 122
    [void](Open 'Showcase.pdf')
    $before = Snapshot
    for ($i = 0; $i -lt 12; $i++) {
        [void](Open 'Second.pdf')
        [void](Open 'Showcase.pdf')
    }
    $after = Snapshot
    Require ($after.privateBytes -lt $before.privateBytes + 48MB) 'Document switches show excessive retained memory.'
    Require ($after.handles -le $before.handles + 6) 'GDI handles leaked across document switches.'
    Record 'Repeated opens release old documents and graphics resources' $after
    $process.Refresh(); $cpuBefore = $process.TotalProcessorTime.TotalMilliseconds
    Start-Sleep -Seconds 2
    $process.Refresh(); $idleCpu = $process.TotalProcessorTime.TotalMilliseconds - $cpuBefore
    Record 'Idle CPU observation (two seconds, no polling or background indexing)' ([pscustomobject]@{cpuMilliseconds=$idleCpu})
    Command 135
    $s = Await { param($state) $state.pages -eq 0 -and $state.rendererBytes -lt 1MB } 'Document resource release'
    Require ($s.cacheBytes -eq 0 -and $s.gpuBytes -eq 0) 'Close PDF did not empty the image caches.'
    Record 'Close PDF releases renderer store and both image caches' $s
    Send $window 0x10
    Require ($process.WaitForExit(10000)) 'The application did not exit and join its workers.'
    Require ($process.ExitCode -eq 0) 'The application exited with an error.'
    $report.Add([pscustomobject]@{check='Clean process exit'; exitCode=$process.ExitCode})
    $report | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $results 'report.json') -Encoding utf8
    Write-Host "Native UI checks passed. Screenshots and measurements: $results"
} finally {
    if ($refreshCreated) {
        if (Test-Path $refreshFile) { Remove-Item -LiteralPath $refreshFile }
        if (Test-Path $refreshFolder) { Remove-Item -LiteralPath $refreshFolder }
    }
    if (!$process.HasExited) {
        if ($window -ne [IntPtr]::Zero) { [void][ScoutNative]::PostMessage($window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) }
        if (!$process.WaitForExit(10000)) { Stop-Process -Id $process.Id }
    }
}
