param(
    [switch]$SkipAppBuild,
    [ValidateSet('Auto','ARM64','x64')][string]$Platform = 'Auto',
    [switch]$SkipPortable,
    [switch]$SkipInno,
    [string]$CertThumbprint = '',
    [string]$TimestampUrl = 'http://timestamp.digicert.com'
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

function Get-PeArch([string]$Path) {
    $fs = [IO.File]::OpenRead($Path)
    try {
        $br = New-Object IO.BinaryReader($fs)
        $fs.Seek(0x3C, [IO.SeekOrigin]::Begin) | Out-Null
        $peOffset = $br.ReadInt32()
        $fs.Seek($peOffset + 4, [IO.SeekOrigin]::Begin) | Out-Null
        $machine = $br.ReadUInt16()
        switch ($machine) {
            0xAA64 { return 'ARM64' }
            0x8664 { return 'x64' }
            default { throw ("Unsupported PE machine 0x{0:X4} in {1}" -f $machine, $Path) }
        }
    } finally { $fs.Dispose() }
}

if ($Platform -eq 'Auto') {
    $stamp = Join-Path $root 'build\winui-bin\.platform'
    if ($SkipAppBuild -and (Test-Path -LiteralPath $stamp)) {
        $Platform = (Get-Content -LiteralPath $stamp -Raw).Trim()
    } elseif ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64' -or $env:PROCESSOR_ARCHITEW6432 -eq 'ARM64') {
        $Platform = 'ARM64'
    } else {
        $Platform = 'x64'
    }
}

if (!$SkipAppBuild) { & "$root\build.ps1" -SkipDependencies -StageOnly -Platform $Platform }
$stage = Join-Path $root 'build\winui-bin'
$exe = Join-Path $stage 'XsfPDF.exe'
$worker = Join-Path $stage 'XsfPDF.Renderer.exe'
if (!(Test-Path $exe)) { throw "Build the application first with .\build.ps1 -StageOnly -Platform $Platform." }

$actualExeArch = Get-PeArch $exe
$actualWorkerArch = Get-PeArch $worker
if ($actualExeArch -ne $Platform -or $actualWorkerArch -ne $Platform) {
    throw "Architecture mismatch: requested $Platform, but staged XsfPDF.exe=$actualExeArch and XsfPDF.Renderer.exe=$actualWorkerArch."
}
$archTag = $Platform.ToLowerInvariant()

$version = (Get-Item $exe).VersionInfo.FileVersion
if ($version -notmatch '^\d+\.\d+\.\d+(\.\d+)?$') { throw 'The executable has no usable version.' }
. "$root\packaging\fidelity-evidence.ps1"
$runId = [guid]::NewGuid()
$reference = Join-Path $root 'build\render_reference.exe'
$receipt = Join-Path $root "tests\fidelity-results\$($runId.ToString('N'))\strict.json"
Write-Host "Testing staged ($Platform) pixels before packaging: $exe"
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$root\tests\fidelity.ps1" -Executable $exe -RunId $runId
if ($LASTEXITCODE -ne 0) { throw 'Strict fidelity failed. No package was built.' }
Assert-FidelityEvidence $receipt $runId $exe $reference

$payload = Join-Path $root 'build\installer-payload'
$release = Join-Path $root 'dist'
New-Item -ItemType Directory -Force $payload,$release | Out-Null
& robocopy $stage $payload /MIR /NFL /NDL /NJH /NJS /NP /XF *.pdb *.lib *.exp *_tests*.exe startup-error.txt .platform
if ($LASTEXITCODE -ge 8) { throw "Installer payload copy failed: $LASTEXITCODE" }
$licenses = Join-Path $payload 'licenses'
New-Item -ItemType Directory -Force $licenses | Out-Null
Copy-Item "$root\third_party\mupdf\COPYING" "$licenses\MuPDF-AGPL-3.0.txt"
Copy-Item "$root\LICENSE" $licenses
Copy-Item "$root\THIRD_PARTY_NOTICES.md" $licenses
$assets = Get-Content "$root\winui\obj\project.assets.json" -Raw | ConvertFrom-Json
$packageRoot = $assets.packageFolders.PSObject.Properties.Name | Select-Object -First 1
foreach ($package in $assets.libraries.PSObject.Properties) {
    if ($package.Value.type -ne 'package') { continue }
    $folder = Join-Path $packageRoot $package.Value.path.Replace('/','\')
    if (!(Test-Path $folder)) { continue }
    $noticeFiles = Get-ChildItem $folder -File | Where-Object { $_.Name -match '(?i)license|notice|third.party' }
    if ($noticeFiles) {
        $target = Join-Path $licenses ('packages\' + $package.Name.Replace('/','-'))
        New-Item -ItemType Directory -Force $target | Out-Null
        $noticeFiles | Copy-Item -Destination $target
    }
}

$handoff = Join-Path $root "build\compile-$($runId.ToString('N')).json"
$locks = @()
try {
    # Keep the exact verified inputs unchanged until packaging finishes.
    foreach ($file in 'XsfPDF.exe','XsfPDF.Renderer.exe') {
        $locks += [IO.File]::Open((Join-Path $payload $file), 'Open', 'Read', 'Read')
    }

    if (!$SkipPortable) {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $portable = Join-Path $release "XsfPDF-$version-$archTag-Portable.zip"
        if (Test-Path -LiteralPath $portable) { Remove-Item -LiteralPath $portable -Force }
        [System.IO.Compression.ZipFile]::CreateFromDirectory($payload, $portable, [System.IO.Compression.CompressionLevel]::Optimal, $false)
        $pHash = (Get-FileHash $portable -Algorithm SHA256).Hash.ToLowerInvariant()
        [System.IO.File]::WriteAllText("$portable.sha256", "$pHash  $([System.IO.Path]::GetFileName($portable))`n")
        Copy-Item -LiteralPath $receipt -Destination "$portable.fidelity.json"
        Write-Host "Portable ZIP: $portable"
    }

    if (!$SkipInno) {
        $compiler = & "$root\packaging\bootstrap-inno.ps1"
        Copy-Item -LiteralPath $receipt -Destination $handoff
        & $compiler "/DAppVersion=$version" "/DAppArch=$archTag" "/DPayloadDir=$payload" "/DReleaseDir=$release" "/DFidelityRun=$($runId.ToString('N'))" "$root\packaging\XsfPDF.iss"
        if ($LASTEXITCODE) { throw 'Installer compilation failed.' }
    }
} finally {
    foreach ($lock in $locks) { $lock.Dispose() }
    if (Test-Path -LiteralPath $handoff) { Remove-Item -LiteralPath $handoff }
}

if (!$SkipInno) {
    $installer = Join-Path $release "XsfPDF-$version-$archTag-Setup.exe"
    if (!(Test-Path $installer)) { throw 'Installer output was not produced.' }
    if ($CertThumbprint) {
        $signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\arm64\signtool.exe","${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" -ErrorAction SilentlyContinue | Sort-Object FullName -Descending | Select-Object -First 1
        if (!$signtool) { throw 'signtool.exe not found in Windows SDK.' }
        & $signtool.FullName sign /fd SHA256 /sha1 $CertThumbprint /tr $TimestampUrl /td SHA256 $installer
        if ($LASTEXITCODE) { throw 'Code signing failed for Setup executable.' }
    }
    $hash = (Get-FileHash $installer -Algorithm SHA256).Hash.ToLowerInvariant()
    [System.IO.File]::WriteAllText("$installer.sha256", "$hash  $([System.IO.Path]::GetFileName($installer))`n")
    Copy-Item -LiteralPath $receipt -Destination "$installer.fidelity.json"
    Write-Host "Installer: $installer"
}
