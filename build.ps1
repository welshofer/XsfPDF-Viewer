param(
    [switch]$DependenciesOnly,
    [switch]$SkipDependencies,
    [switch]$StageOnly,
    [ValidateSet('Auto', 'ARM64', 'x64')][string]$Platform = 'Auto'
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if ($Platform -eq 'Auto') {
    $Platform = if ([System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq [System.Runtime.InteropServices.Architecture]::Arm64) { 'ARM64' } else { 'x64' }
}
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (!(Test-Path $vswhere)) { throw 'Visual Studio 2022 Build Tools with C++ and WinUI build support is required.' }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.ComponentGroup.UWP.VC.BuildTools -property installationPath
if (!$vs) { throw 'Add C++ (v143) Universal Windows Platform tools and .NET WinUI app development build tools using Visual Studio Installer.' }
if (!$SkipDependencies) { & (Join-Path $root 'build-legacy.ps1') -DependenciesOnly -Platform $Platform }
if ($DependenciesOnly) { return }
$stage = Join-Path $root 'build\winui-bin'
$workerObj = Join-Path $root "build\worker-obj\$Platform"
$stampFile = Join-Path $stage '.platform'
if ((Test-Path $stampFile) -and (Get-Content -LiteralPath $stampFile -Raw).Trim() -ne $Platform) {
    Remove-Item -LiteralPath $stage -Recurse -Force
}
New-Item -ItemType Directory -Force $stage, $workerObj | Out-Null
$vcvars = if ($Platform -eq 'ARM64') { 'vcvarsarm64.bat' } else { 'vcvars64.bat' }
$crtSubdir = if ($Platform -eq 'ARM64') { 'arm64' } else { 'x64' }
$worker = 'call "{0}\VC\Auxiliary\Build\{2}" >nul && cd /d "{1}" && rc /nologo /fo build\worker-obj\{3}\XsfPDF.Renderer.res src\XsfPDF.Renderer.rc && cl /nologo /std:c++20 /EHsc /O2 /MD /W4 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DXSF_RENDER_WORKER /external:I third_party\mupdf\include /external:W0 /Fo:build\worker-obj\{3}\ src\renderer.cpp src\renderer_print.cpp src\strings.cpp src\render_worker.cpp build\worker-obj\{3}\XsfPDF.Renderer.res /Fe:"{1}\build\winui-bin\XsfPDF.Renderer.exe" /link /DEBUG /MANIFEST:EMBED /OPT:REF /OPT:ICF /LIBPATH:third_party\mupdf\platform\win32\{3}\Release libmupdf.lib advapi32.lib' -f $vs, $root, $vcvars, $Platform
$workerExe = Join-Path $stage 'XsfPDF.Renderer.exe'
$workerInputs = @('renderer.cpp','renderer_print.cpp','renderer.h','render_types.h','render_protocol.h','tile_shm.h','render_worker.cpp','XsfPDF.Renderer.rc','strings.cpp','layout.h','pdf_stream.h','print_plan.h','file_identity.h') | ForEach-Object { Get-Item (Join-Path "$root\src" $_) }
$newest = ($workerInputs | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1).LastWriteTimeUtc
$platformChanged = !(Test-Path $stampFile) -or ((Get-Content -LiteralPath $stampFile -Raw).Trim() -ne $Platform)
if ($platformChanged -or !(Test-Path $workerExe) -or (Get-Item $workerExe).LastWriteTimeUtc -lt $newest) {
    & $env:ComSpec /d /c $worker
    if ($LASTEXITCODE) { throw "Renderer worker ($Platform) build failed." }
}
& "$vs\MSBuild\Current\Bin\MSBuild.exe" "$root\winui\XsfPDF.vcxproj" /restore /p:Configuration=Release /p:Platform=$Platform /m:2 /nr:false /v:minimal /nologo
if ($LASTEXITCODE) { throw "WinUI ($Platform) build failed." }
$redist = Get-ChildItem "$vs\VC\Redist\MSVC" -Directory | Where-Object { $_.Name -match '^\d+\.' } | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (!$redist) { throw 'Microsoft C++ runtime files were not found.' }
Copy-Item (Join-Path $redist.FullName "$crtSubdir\Microsoft.VC143.CRT\*.dll") $stage -Force
Set-Content -LiteralPath $stampFile -Value $Platform -NoNewline
if ($StageOnly) { Write-Host "Staged ($Platform): $stage\XsfPDF.exe"; return }
New-Item -ItemType Directory -Force "$root\bin" | Out-Null
Get-ChildItem -LiteralPath $stage |
    Where-Object { $_.Name -ne 'startup-error.txt' -and $_.Name -ne '.platform' -and $_.Name -notmatch '(_tests\.exe|\.(pdb|lib|exp))$' } |
    Copy-Item -Destination "$root\bin" -Recurse -Force
Write-Host "Ready ($Platform): $root\bin\XsfPDF.exe"
