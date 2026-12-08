param(
    [switch]$SkipAppBuild,
    [ValidateSet('Auto','ARM64','x64')][string]$Platform = 'Auto',
    [string]$Publisher = 'CN=XsfPDF',
    [string]$CertThumbprint = '',
    [switch]$CreateSelfSignedCert,
    [string]$TimestampUrl = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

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

function Find-SdkTool([string]$ToolName) {
    $archPref = if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64' -or $env:PROCESSOR_ARCHITEW6432 -eq 'ARM64') { @('arm64','x64') } else { @('x64','arm64') }
    foreach ($a in $archPref) {
        $hit = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\$a\$ToolName" -ErrorAction SilentlyContinue |
            Sort-Object FullName -Descending | Select-Object -First 1
        if ($hit) { return $hit.FullName }
    }
    throw "$ToolName not found in Windows 10/11 SDK."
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
if ($version -notmatch '^(\d+\.\d+\.\d+)(?:\.(\d+))?$') { throw 'The executable has no usable version.' }
$msixVersion = if ($Matches[2]) { "$($Matches[1]).$($Matches[2])" } else { "$($Matches[1]).0" }

# Strictly gate MSIX packaging with a fresh zero-edge-error fidelity run
. "$root\packaging\fidelity-evidence.ps1"
$runId = [guid]::NewGuid()
$reference = Join-Path $root 'build\render_reference.exe'
$receipt = Join-Path $root "tests\fidelity-results\$($runId.ToString('N'))\strict.json"
Write-Host "Testing staged ($Platform) pixels before MSIX packaging: $exe"
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$root\tests\fidelity.ps1" -Executable $exe -RunId $runId
if ($LASTEXITCODE -ne 0) { throw 'Strict fidelity failed. No MSIX was built.' }
Assert-FidelityEvidence $receipt $runId $exe $reference

$makeappx = Find-SdkTool 'makeappx.exe'
$payload = Join-Path $root 'build\msix-payload'
$release = Join-Path $root 'dist'
New-Item -ItemType Directory -Force $payload,$release | Out-Null
& robocopy $stage $payload /MIR /NFL /NDL /NJH /NJS /NP /XF *.pdb *.lib *.exp *_tests*.exe startup-error.txt .platform
if ($LASTEXITCODE -ge 8) { throw "MSIX payload copy failed: $LASTEXITCODE" }

# Copy Fluent MSIX visual assets
$assetsDir = Join-Path $payload 'Assets'
New-Item -ItemType Directory -Force $assetsDir | Out-Null
Copy-Item "$root\winui\Assets\*.png" $assetsDir -Force
Copy-Item "$root\winui\Assets\XsfPDF.ico" $assetsDir -Force

# Copy license notices
$licenses = Join-Path $payload 'licenses'
New-Item -ItemType Directory -Force $licenses | Out-Null
Copy-Item "$root\third_party\mupdf\COPYING" "$licenses\MuPDF-AGPL-3.0.txt"
Copy-Item "$root\LICENSE" $licenses
Copy-Item "$root\THIRD_PARTY_NOTICES.md" $licenses

# Resolve signing certificate subject if signing so Publisher matches cert CN exactly
if ($CreateSelfSignedCert -and !$CertThumbprint) {
    $existing = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $Publisher -and $_.EnhancedKeyUsageList.ObjectId -contains '1.3.6.1.5.5.7.3.3' } | Sort-Object NotAfter -Descending | Select-Object -First 1
    if ($existing) {
        $CertThumbprint = $existing.Thumbprint
        Write-Host "Reusing self-signed code-signing cert: $CertThumbprint ($Publisher)"
    } else {
        $cert = New-SelfSignedCertificate -Type Custom -Subject $Publisher -KeyUsage DigitalSignature -FriendlyName 'XsfPDF Local Signing' -CertStoreLocation 'Cert:\CurrentUser\My' -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3','2.5.29.19={text}')
        $CertThumbprint = $cert.Thumbprint
        Write-Host "Created self-signed code-signing cert: $CertThumbprint ($Publisher)"
    }
}
if ($CertThumbprint) {
    $certObj = Get-ChildItem Cert:\CurrentUser\My,Cert:\LocalMachine\My -ErrorAction SilentlyContinue | Where-Object { $_.Thumbprint -eq $CertThumbprint } | Select-Object -First 1
    if ($certObj) { $Publisher = $certObj.Subject }
}

$manifestTemplate = Get-Content -LiteralPath "$root\packaging\AppxManifest.xml" -Raw
$manifestText = $manifestTemplate.Replace('{{VERSION}}', $msixVersion).Replace('{{ARCH}}', $archTag).Replace('{{PUBLISHER}}', $Publisher)
[System.IO.File]::WriteAllText((Join-Path $payload 'AppxManifest.xml'), $manifestText, [System.Text.UTF8Encoding]::new($false))

$msixPath = Join-Path $release "XsfPDF-$version-$archTag.msix"
if (Test-Path -LiteralPath $msixPath) { Remove-Item -LiteralPath $msixPath -Force }

$locks = @()
try {
    foreach ($file in 'XsfPDF.exe','XsfPDF.Renderer.exe') {
        $locks += [IO.File]::Open((Join-Path $payload $file), 'Open', 'Read', 'Read')
    }
    & $makeappx pack /d $payload /p $msixPath /o
    if ($LASTEXITCODE) { throw "makeappx pack failed: $LASTEXITCODE" }
} finally {
    foreach ($lock in $locks) { $lock.Dispose() }
}

if ($CertThumbprint) {
    $signtool = Find-SdkTool 'signtool.exe'
    $signArgs = @('sign', '/fd', 'SHA256', '/sha1', $CertThumbprint)
    if ($TimestampUrl) { $signArgs += @('/tr', $TimestampUrl, '/td', 'SHA256') }
    $signArgs += $msixPath
    & $signtool @signArgs
    if ($LASTEXITCODE) { throw "signtool failed: $LASTEXITCODE" }
    Write-Host "Signed MSIX with cert $CertThumbprint ($Publisher)"
} else {
    Write-Host "Note: MSIX is unsigned. Pass -CertThumbprint <thumb> (Trusted Signing / EV cert for Smart App Control) or -CreateSelfSignedCert for local dev."
}

$hash = (Get-FileHash $msixPath -Algorithm SHA256).Hash.ToLowerInvariant()
[System.IO.File]::WriteAllText("$msixPath.sha256", "$hash  $([System.IO.Path]::GetFileName($msixPath))`n")
Copy-Item -LiteralPath $receipt -Destination "$msixPath.fidelity.json"
Write-Host "MSIX: $msixPath"
