$ErrorActionPreference='Stop'
. "$PSScriptRoot\..\packaging\fidelity-evidence.ps1"
$id=[guid]::NewGuid()
$dir=Join-Path $PSScriptRoot "..\build\gate-tests-$($id.ToString('N'))"
New-Item -ItemType Directory -Path $dir | Out-Null
$app=Join-Path $dir 'XsfPDF.exe'
$worker=Join-Path $dir 'XsfPDF.Renderer.exe'
$ref=Join-Path $dir 'reference.exe'
$report=Join-Path $dir 'strict.json'
$package=Join-Path $dir 'packaging'
$build=Join-Path $dir 'build'
$compileGate=Join-Path $package 'fidelity-evidence.ps1'
$compileRef=Join-Path $build 'render_reference.exe'
$handoff=Join-Path $build "compile-$($id.ToString('N')).json"
function Save($e) {
    $e | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $report -Encoding UTF8
}
function Verify { Assert-FidelityEvidence $report $id $app $ref }
function Reject([string]$why) {
    try { Verify } catch { return }
    throw "Fidelity gate accepted $why."
}
try {
    foreach($file in $app,$worker,$ref){[IO.File]::WriteAllText($file,'test binary')}
    Reject 'missing evidence'
    $cases=@('single-native','single-fractional-zoom','continuous-width','continuous-pan','two-up-fit','large-grid',
             '4k-native-tiles','4k-after-budget-change','peer-native','4k-after-budget-restore','4k-after-minimize-restore')
    $samples=@(foreach($case in $cases) {
        @{case=$case;page=1;zoom=1.2;nativeFrameComplete=$true;resolutionLimited=$false;captureWidth=3840;captureHeight=2160;viewWidth=3764;viewHeight=1890
          edgeSamples=900;edgeMeanAbsoluteError=0;badEdgeFraction=0;activeViewers=3}
    })
    $e=@{schema=1;mode='strict';passed=$true;runId=$id.ToString('N');sha256=(Get-FidelityHashes $app $ref);samples=$samples}
    Save $e; Verify
    $e.mode='measure-only';Save $e;Reject 'measure-only evidence';$e.mode='strict'
    $e.runId=[guid]::NewGuid().ToString('N');Save $e;Reject 'a previous run';$e.runId=$id.ToString('N')
    $e.samples=@($samples|Where-Object {$_.case -ne 'peer-native'});Save $e;Reject 'incomplete coverage';$e.samples=$samples
    $samples[1].zoom=1;Save $e;Reject 'integer zoom only';$samples[1].zoom=1.2
    $samples[6].viewWidth=900;Save $e;Reject 'a nominal 4K case';$samples[6].viewWidth=3764
    $samples[6].captureHeight=1080;Save $e;Reject 'an undersized capture of a reported 4K viewport';$samples[6].captureHeight=2160
    $samples[7].activeViewers=1;Save $e;Reject 'no live peer';$samples[7].activeViewers=3
    $samples[7].edgeMeanAbsoluteError=.01;Save $e;Reject 'a stationary pixel regression';$samples[7].edgeMeanAbsoluteError=0
    Save $e; Verify
    foreach($file in $app,$worker,$ref) {
        [IO.File]::WriteAllText($file,'different binary');Reject "a changed $(Split-Path $file -Leaf)"
        [IO.File]::WriteAllText($file,'test binary')
    }
    New-Item -ItemType Directory -Path $package,$build | Out-Null
    Copy-Item -LiteralPath "$PSScriptRoot\..\packaging\fidelity-evidence.ps1" -Destination $compileGate
    Copy-Item -LiteralPath $ref -Destination $compileRef
    Copy-Item -LiteralPath $report -Destination $handoff
    & $compileGate -CompileRun $id -CompilePayload $dir
    $replayed=$true
    try { & $compileGate -CompileRun $id -CompilePayload $dir } catch { $replayed=$false }
    if ($replayed) { throw 'Compiler accepted a replayed receipt.' }
    Write-Host 'PASS strict fidelity gate: run identity, app/helper/oracle hashes, coverage and pixel assertions'
} finally {
    foreach($file in $app,$worker,$ref,$report,$compileGate,$compileRef,$handoff,"$handoff.checking",$package,$build) {
        if(Test-Path -LiteralPath $file){Remove-Item -LiteralPath $file}
    }
    Remove-Item -LiteralPath $dir
}
