param([switch]$DependenciesOnly, [switch]$SkipDependencies, [ValidateSet('ARM64','x64')][string]$Platform = 'x64')
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$pin = Import-PowerShellDataFile (Join-Path $root 'dependencies.psd1')
$source = Join-Path $root 'third_party\mupdf'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (!(Test-Path $vswhere)) { throw 'Install Visual Studio 2022 Build Tools with Desktop development with C++.' }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'The MSVC compiler and Windows SDK are required.' }
if (!(Test-Path "$source\.git")) {
    & git clone --quiet --branch $pin.MuPdfVersion --depth 1 $pin.MuPdfRepository $source
    if ($LASTEXITCODE) { throw 'MuPDF download failed.' }
}
$commit = & git -C $source rev-parse HEAD
if ($commit -ne $pin.MuPdfCommit) { throw "Unexpected MuPDF revision: $commit. Expected $($pin.MuPdfCommit)." }
if (!$SkipDependencies) {
    & git -C $source submodule update --init --depth 1 --jobs 4
    if ($LASTEXITCODE) { throw 'MuPDF dependency download failed.' }
    $previousCompilerOptions = $env:_CL_
    try {
        $env:_CL_ = "$previousCompilerOptions /FS"
        & "$vs\MSBuild\Current\Bin\MSBuild.exe" "$source\platform\win32\mupdf.sln" /t:libmupdf /nologo /m:2 /nr:false /v:quiet /p:Configuration=Release /p:Platform=$Platform /p:PlatformToolset=v143
        if ($LASTEXITCODE) { throw "MuPDF ($Platform) library build failed." }
    } finally { $env:_CL_ = $previousCompilerOptions }
}
if ($DependenciesOnly) { return }
New-Item -ItemType Directory -Force "$root\build", "$root\bin\legacy" | Out-Null
$command = 'call "{0}\VC\Auxiliary\Build\vcvars64.bat" >nul && cd /d "{1}" && rc /nologo /fo build\XsfPDF.res src\XsfPDF.rc && cl /nologo /std:c++20 /EHsc /O2 /MD /W4 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DXSF_RENDER_WORKER /external:I third_party\mupdf\include /external:W0 /Fo:build\ /Fd:build\XsfPDF.pdb src\main.cpp src\renderer.cpp src\renderer_print.cpp src\strings.cpp src\browser.cpp src\layout.cpp build\XsfPDF.res /Fe:bin\legacy\XsfPDF.exe /link /SUBSYSTEM:WINDOWS /INCREMENTAL:NO /LTCG /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT /LIBPATH:third_party\mupdf\platform\win32\x64\Release libmupdf.lib d2d1.lib dwrite.lib comctl32.lib shlwapi.lib shell32.lib ole32.lib uuid.lib user32.lib gdi32.lib comdlg32.lib windowscodecs.lib psapi.lib advapi32.lib' -f $vs, $root
& $env:ComSpec /d /c $command
if ($LASTEXITCODE) { throw 'XsfPDF compilation failed.' }
# App-local Microsoft runtime: no machine-wide installer or PATH changes.
$redist = Get-ChildItem "$vs\VC\Redist\MSVC" -Directory | Where-Object { $_.Name -match '^\d+\.' } | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (!$redist) { throw 'MSVC redistributable files were not found.' }
$crt = Join-Path $redist.FullName 'x64\Microsoft.VC143.CRT'
Copy-Item "$crt\*.dll" "$root\bin\legacy" -Force
Write-Host "Legacy build: $root\bin\legacy\XsfPDF.exe"
