param([guid]$CompileRun, [string]$CompilePayload)

function Get-FidelityFileHash([string]$path) {
    # The PowerShell host spawned by ISCC does not always load Get-FileHash.
    $stream=[IO.File]::OpenRead($path)
    try {
        $sha=[Security.Cryptography.SHA256]::Create()
        try { [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','') }
        finally { $sha.Dispose() }
    } finally { $stream.Dispose() }
}

function Get-FidelityHashes([string]$Executable, [string]$Reference) {
    $renderer = Join-Path (Split-Path $Executable -Parent) 'XsfPDF.Renderer.exe'
    if (!(Test-Path -LiteralPath $Reference -PathType Leaf)) {
        throw 'Missing independent reference renderer. Run .\tests\run-native-tests.ps1 first.'
    }
    [ordered]@{
        app       = Get-FidelityFileHash $Executable
        renderer  = Get-FidelityFileHash $renderer
        reference = Get-FidelityFileHash $Reference
    }
}

function Assert-FidelitySample($s) {
    if ($s.nativeFrameComplete -isnot [bool] -or !$s.nativeFrameComplete -or
        $s.resolutionLimited -isnot [bool] -or $s.resolutionLimited -or
        $s.edgeSamples -lt 300 -or $null -eq $s.edgeMeanAbsoluteError -or $s.edgeMeanAbsoluteError -ne 0 -or
        $null -eq $s.badEdgeFraction -or $s.badEdgeFraction -ne 0) {
        throw "Native pixels required for '$($s.case)', page $($s.page): $($s.edgeSamples) edges; mean error $($s.edgeMeanAbsoluteError), bad fraction $($s.badEdgeFraction)."
    }
    if ($s.case -like '4k-*' -and
        ($s.captureWidth -lt 3840 -or $s.captureHeight -lt 2160 -or $s.viewWidth -lt 3700 -or $s.viewHeight -lt 1800)) {
        throw "Not a 4K capture/viewport: $($s.captureWidth)x$($s.captureHeight) / $($s.viewWidth)x$($s.viewHeight)."
    }
    if ($s.case -eq 'single-fractional-zoom' -and $s.zoom -ne 1.2) { throw 'Expected an actual 120% zoom.' }
    if ($s.case -in @('4k-after-budget-change','peer-native') -and $s.activeViewers -lt 2) {
        throw 'Multiple live test viewers required.'
    }
}

function Assert-FidelityEvidence([string]$Path, [guid]$RunId, [string]$Executable, [string]$Reference) {
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { throw "Missing strict pixel report: $Path" }
    $e = Get-Content -LiteralPath $Path -Raw -ErrorAction Stop | ConvertFrom-Json -ErrorAction Stop
    if ($e.schema -ne 1 -or $e.mode -cne 'strict' -or $e.runId -cne $RunId.ToString('N') -or
        $e.passed -isnot [bool] -or !$e.passed) { throw 'Not a passing strict report from this packaging run.' }
    $actual = Get-FidelityHashes $Executable $Reference
    foreach ($key in $actual.Keys) {
        if ($e.sha256.$key -ne $actual[$key]) { throw "Pixel report does not match the $key binary." }
    }
    $required = @('single-native','single-fractional-zoom','continuous-width','continuous-pan','two-up-fit','large-grid',
                  '4k-native-tiles','4k-after-budget-change','peer-native','4k-after-budget-restore','4k-after-minimize-restore')
    foreach ($name in $required) {
        if ($name -notin @($e.samples.case)) { throw "Missing strict pixel comparison: $name." }
    }
    foreach ($sample in $e.samples) { Assert-FidelitySample $sample }
}

if ($PSBoundParameters.ContainsKey('CompileRun')) {
    $ErrorActionPreference = 'Stop'
    $root = Split-Path $PSScriptRoot -Parent
    # Only the packager creates this one-use handoff. An old archived report,
    # or supplying its ID directly to ISCC, cannot authorize another compile.
    $pending = Join-Path $root "build\compile-$($CompileRun.ToString('N')).json"
    $checking = "$pending.checking"
    [IO.File]::Move($pending, $checking)
    try { Assert-FidelityEvidence $checking $CompileRun (Join-Path $CompilePayload 'XsfPDF.exe') "$root\build\render_reference.exe" }
    finally { Remove-Item -LiteralPath $checking }
}
