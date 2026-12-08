$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$pin = Import-PowerShellDataFile (Join-Path $PSScriptRoot 'tools.psd1')
$destination = Join-Path $root '.tools\inno'
$compiler = Join-Path $destination 'ISCC.exe'
if (Test-Path $compiler) { Write-Output $compiler; return }
New-Item -ItemType Directory -Force (Join-Path $root '.tools') | Out-Null
$installer = Join-Path $root ".tools\innosetup-$($pin.InnoVersion)-x64.exe"
if (!(Test-Path $installer)) {
    Invoke-WebRequest $pin.InnoUrl -OutFile $installer
}
if ((Get-FileHash $installer -Algorithm SHA256).Hash -ne $pin.InnoSha256) {
    throw 'Inno Setup download does not match the pinned official release checksum.'
}
$signature = Get-AuthenticodeSignature $installer
if ($signature.Status -ne 'Valid') { throw "Inno Setup installer signature is not valid: $($signature.Status)" }
$process = Start-Process $installer -ArgumentList "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER /DIR=`"$destination`" /GROUP=`"XsfPDF build tools`" /NOICONS" -PassThru -Wait
if ($process.ExitCode -ne 0 -or !(Test-Path $compiler)) { throw "Inno Setup tool installation failed: $($process.ExitCode)" }
Write-Output $compiler
