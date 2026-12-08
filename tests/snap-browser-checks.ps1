# Invoked by winui-smoke.ps1 -SnapBrowserOnly, using its isolated viewer and UIA helpers.
function Resize-TestWindow([int]$width) {
    Require ([XsfNative]::SetWindowPos($window,[IntPtr]::Zero,0,0,[int]($width*$dpi),[int](660*$dpi),0x16)) 'Test window resize failed.'
}
function Named([string]$name) {
    $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,
        [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty,$name))
}
function WaitName([string]$name) {
    $limit=[DateTime]::UtcNow.AddSeconds(5)
    do{$e=Named $name;if($e){return $e};Start-Sleep -Milliseconds 50}while([DateTime]::UtcNow -lt $limit)
    throw "Accessible element missing: $name"
}
function ClickName([string]$name) {(WaitName $name).GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()}
function CheckSnapControls([string[]]$names) {
    $limit=[DateTime]::UtcNow.AddSeconds(5)
    do {
        $rect=[XsfNative+Rect]::new()
        Require ([XsfNative]::GetWindowRect($window,[ref]$rect)) 'Could not measure the test window.'
        $scale=[XsfNative]::GetDpiForWindow($window)/96.0
        $width=($rect.Right-$rect.Left)/$scale
        Require ([math]::Abs($width-640) -le 1) "Expected a 640-DIP test window, found $width DIPs."
        $bounds=[ordered]@{};$problem=$null
        foreach($name in $names) {
            # Closing the picker temporarily removes the main controls' UIA peers.
            $e=Named $name
            if(!$e){$problem="missing $name";break}
            try{$b=$e.Current.BoundingRectangle;$offscreen=$e.Current.IsOffscreen}
            catch [System.Windows.Automation.ElementNotAvailableException]{$problem="stale peer: $name";break}
            $bounds[$name]=$b.ToString()
            if($offscreen -or $b.Width/$scale -lt 32 -or $b.Height/$scale -lt 32 -or
                $b.Left -lt $rect.Left -or $b.Right -gt $rect.Right -or $b.Top -lt $rect.Top -or $b.Bottom -gt $rect.Bottom) {
                $problem="$name bounds=($b), offscreen=$offscreen";break
            }
        }
        if(!$problem){return [pscustomobject]@{window="$($rect.Left),$($rect.Top)..$($rect.Right),$($rect.Bottom)";dpi=$scale*96;controls=$bounds}}
        Start-Sleep -Milliseconds 50
    }while([DateTime]::UtcNow -lt $limit)
    throw "Compact control not reachable: $problem; window=($($rect.Left),$($rect.Top))..($($rect.Right),$($rect.Bottom)), scale=$scale."
}

$dpi=[XsfNative]::GetDpiForWindow($window)/96.0
$scratch=Join-Path ([IO.Path]::GetTempPath()) ("XsfPDF-snap-"+[guid]::NewGuid().ToString('N'))
$large=Join-Path $scratch 'Many folders';$small=Join-Path $scratch 'Other'
$pdf=Join-Path $large 'Read now.PdF'
[void][IO.Directory]::CreateDirectory($large);[void][IO.Directory]::CreateDirectory($small)
try {
    Copy-Item -LiteralPath (Join-Path $fixtures 'Second.pdf') -Destination $pdf
    for($i=1;$i -le 10000;$i++){[void][IO.Directory]::CreateDirectory((Join-Path $large "Folder $i"))}
    Resize-TestWindow 1100
    $wide=Await {param($s)!$s.compactLayout} 'Wide layout'
    if(!$wide.sidebarVisible){Invoke 'SidebarToggle'}
    Resize-TestWindow 640
    $closed=Await {param($s)$s.compactLayout -and !$s.sidebarVisible -and !$s.pendingPaint} 'Compact reader'
    Record 'Primary controls are on-screen in the snapped window' (CheckSnapControls @('Open PDF','Previous page','Next page','Zoom in','Zoom out','Reading tools'))
    Invoke 'ReaderMenu';[void](WaitName 'Page layout');[void](WaitName 'Switch light / dark theme');ClickName 'Find text'
    [void](Element 'FindText')
    Invoke 'SidebarToggle'
    $overlay=Await {param($s)$s.sidebarVisible -and $s.viewWidth -eq $closed.viewWidth} 'Overlay did not preserve the page viewport'
    Record '640-DIP toolbar, accessible overflow, and overlay' $overlay

    $base=$overlay.folderNodes
    [XsfNative]::Text($window,2,$large)
    $early=Await {param($s)$s.folder -eq $large -and $s.files -eq 1 -and $s.folderBatchesQueued -gt 0} 'PDFs before tree completion'
    $list=Element 'FileList'
    $row=$list.FindFirst([System.Windows.Automation.TreeScope]::Descendants,
        [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::NameProperty,'Read now.PdF'))
    Require ($null -ne $row) 'First PDF was not selectable during population.'
    $row.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    $opened=Await {param($s)$s.document -eq $pdf} 'Early PDF selection'
    Require ($opened.folderNodes -lt ($base+10001)) 'PDF opened only after tree completion.'
    [XsfNative]::Text($window,2,$small)
    $switched=Await {param($s)$s.folder -eq $small -and !$s.folderBatchesQueued -and !$s.files} 'Cancel old selection'
    Start-Sleep -Milliseconds 100
    Require ((State).folderNodes -eq $switched.folderNodes) 'Deselected generation continued inserting nodes.'
    [XsfNative]::Text($window,2,$large)
    [void](Await {param($s)$s.files -eq 1 -and $s.folderBatchesQueued -gt 0} 'Resume the partially built parent')
    Cmd 103
    $done=Await {param($s)$s.folderNodes -eq ($base+10002) -and !$s.folderBatchesQueued -and $s.files -eq 1} 'Complete exactly 10,000 unique children after refresh' 180
    Record '10k folders: early PDF open, cancellation and refreshed completion' ([pscustomobject]@{nodesAtOpen=$opened.folderNodes-$base-1;batches=$done.folderBatches})
    [void](Ready)

    Invoke 'SidebarToggle'
    [XsfNative]::Text($window,5,(Join-Path $fixtures 'Second.pdf'))
    [void](Await {param($s)$s.comparisonReady -and !$s.sidebarVisible} 'Compact comparison')
    $picker=(WaitName 'Comparison view').GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern)
    $picker.Expand()
    (WaitName 'Overlay').GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    if($picker.Current.ExpandCollapseState -eq 'Expanded'){$picker.Collapse()}
    [void](Await {param($s)$s.comparisonMode -eq 'Overlay' -and !$s.pendingPaint} 'Applied compact Overlay layout')
    Record 'Compact comparison and search controls are visible together' (CheckSnapControls @('Paired comparison page','Comparison overlay opacity','Close comparison','Previous match','Next match','Cancel search'))
    ClickName 'Close comparison';ClickName 'Next page'
    [void](Await {param($s)!$s.comparisonOpen -and $s.currentPage -eq 2} 'Compact page navigation')
    $initialZoom=(State).zoom;ClickName 'Zoom in'
    Record 'Compact comparison and find controls, real page navigation and zoom' (Await {param($s)$s.zoom -gt $initialZoom} 'Compact zoom')
    Resize-TestWindow 1100
    Record 'Wide pane restored after compact light/explicit dismissal' (Await {param($s)!$s.compactLayout -and $s.sidebarVisible -and $s.preferredSidebarWidth -eq $overlay.preferredSidebarWidth} 'Wide preference')
    [XsfNative]::Text($window,3,'2');[void](Await {param($s)$s.currentPage -eq 2} 'Record page 2')
    Cmd 135;ClickName 'Read now.PdF, Page 2';[void](Await {param($s)$s.pages -gt 0 -and $s.currentPage -eq 2} 'One-click resume')
    Cmd 135
    [IO.File]::AppendAllText($pdf,"`n% modified fixture")
    ClickName 'Read now.PdF, Page 2'
    [void](WaitName 'This PDF changed since you read it. Use Open PDF to open the new version without its old position.')
    [IO.File]::Delete($pdf);ClickName 'Read now.PdF, Page 2'
    [void](WaitName 'This PDF is missing or unavailable. Use Open PDF to locate it, or try again later.')
    ClickName 'Hide Continue Reading'
    Require ($null -eq (Named 'Read now.PdF, Page 2')) 'Hidden history still exposes filenames.'
    Invoke 'ReaderMenu'
    (WaitName 'Show Continue Reading').GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle()
    [void](WaitName 'Read now.PdF, Page 2');ClickName 'Clear reading history'
    Require ($null -eq (Named 'Read now.PdF, Page 2')) 'Clear left a selectable history entry.'
    Record 'One-click history, changed/missing handling, Hide/Show/Clear' (State)
    $report | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $results 'snap-browser-report.json') -Encoding UTF8
} finally {
    [IO.Directory]::Delete($scratch,$true)
}
