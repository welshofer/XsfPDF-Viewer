param(
    [string]$Installer = (Join-Path $PSScriptRoot '..\dist\XsfPDF-2.2.1-x64-Setup.exe'),
    [switch]$RoundTrip
)
$ErrorActionPreference = 'Stop'
$target = Join-Path $env:LOCALAPPDATA 'Programs\XsfPDF'
$registration = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\XsfPDF_is1'
$choice = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\.pdf\UserChoice'
$originalDefault = if(Test-Path $choice){(Get-Item $choice).GetValue('ProgId')}else{''}
if($RoundTrip -and ((Test-Path $registration) -or (Test-Path $target))) {
    throw 'Round-trip testing requires no pre-existing XsfPDF installation. It will not remove an existing installation.'
}
function Require([bool]$Value,[string]$Reason) { if(!$Value){throw $Reason} }
function Install {
    $process = Start-Process $Installer -ArgumentList '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-' -PassThru -Wait
    Require ($process.ExitCode -eq 0) "Installer failed: $($process.ExitCode)"
    Require (Test-Path "$target\XsfPDF.exe") 'Installed executable missing.'
    Require (Test-Path "$target\Microsoft.ui.xaml.dll") 'WinUI runtime missing.'
    Require (Test-Path "$target\XsfPDF.pri") 'Application resources missing.'
    Require (Test-Path "$target\licenses\MuPDF-AGPL-3.0.txt") 'Renderer license notice missing.'
    Require (Test-Path $registration) 'Uninstaller registration missing.'
    $registered = (Get-Item 'HKCU:\Software\RegisteredApplications').GetValue('XsfPDF')
    Require ($registered -eq 'Software\XsfPDF\Capabilities') 'Default Apps registration missing.'
    $association = (Get-Item 'HKCU:\Software\XsfPDF\Capabilities\FileAssociations').GetValue('.pdf')
    Require ($association -eq 'XsfPDF.Document') 'PDF capability missing.'
    $command = (Get-Item 'HKCU:\Software\Classes\XsfPDF.Document\shell\open\command').GetValue('')
    Require ($command -eq ('"' + $target + '\XsfPDF.exe" "%1"')) 'PDF open command is not correctly quoted.'
    $current = if(Test-Path $choice){(Get-Item $choice).GetValue('ProgId')}else{''}
    Require ($current -eq $originalDefault) 'Installer unexpectedly changed the protected PDF default.'
    Write-Host 'PASS per-user installation, runtime, notices, shortcuts registration and PDF capabilities'
}
Install
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'winui-smoke.ps1') -Executable "$target\XsfPDF.exe" -SkipPointerInput
if($LASTEXITCODE){throw 'Installed application UI checks failed.'}
if($RoundTrip) {
    $current = if(Test-Path $choice){(Get-Item $choice).GetValue('ProgId')}else{''}
    Require ($current -eq $originalDefault) 'The default changed during testing; refusing to uninstall the selected application.'
    $uninstaller = Join-Path $target 'unins000.exe'
    Require (Test-Path $uninstaller) 'Expected uninstaller missing.'
    $process = Start-Process $uninstaller -ArgumentList '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART' -PassThru -Wait
    Require ($process.ExitCode -eq 0) "Uninstall failed: $($process.ExitCode)"
    Require (!(Test-Path "$target\XsfPDF.exe")) 'Uninstall left the executable behind.'
    Require (!(Test-Path 'HKCU:\Software\Classes\XsfPDF.Document')) 'Uninstall left its ProgID behind.'
    Require (!(Test-Path 'HKCU:\Software\XsfPDF\Capabilities')) 'Uninstall left its capabilities behind.'
    Require (!(Test-Path $registration)) 'Uninstall registration remained.'
    Write-Host 'PASS clean uninstall of the test installation'
    Install
    Write-Host 'PASS final per-user reinstall'
}
Write-Host "Installed and verified: $target\XsfPDF.exe"
