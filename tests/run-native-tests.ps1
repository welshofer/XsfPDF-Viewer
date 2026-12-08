param([ValidateSet('Auto','ARM64','x64')][string]$Platform = 'Auto')
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
if ($Platform -eq 'Auto') {
    $stamp = Join-Path $root 'build\winui-bin\.platform'
    if (Test-Path $stamp) { $Platform = (Get-Content -LiteralPath $stamp -Raw).Trim() }
    else { $Platform = if ([System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq [System.Runtime.InteropServices.Architecture]::Arm64) { 'ARM64' } else { 'x64' } }
}
& "$PSScriptRoot\fidelity-gate-tests.ps1"
$vswhere="${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs=& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if(!$vs){throw 'MSVC C++ build tools are required.'}
$vcvars = if ($Platform -eq 'ARM64') { 'vcvarsarm64.bat' } else { 'vcvars64.bat' }
$testObj = "build\test-obj\$Platform"
New-Item -ItemType Directory -Force (Join-Path $root $testObj) | Out-Null
& "$PSScriptRoot\make-fixtures.ps1"
$commands=@(
    "cl /nologo /std:c++20 /EHsc /O2 /MD /W4 /DUNICODE /D_UNICODE /DNOMINMAX /Fo:$testObj\ tests\layout_tests.cpp src\layout.cpp /Fe:build\layout_tests.exe",
    'build\layout_tests.exe',
    "cl /nologo /std:c++20 /EHsc /O2 /MD /W4 /DUNICODE /D_UNICODE /DNOMINMAX /Fo:$testObj\ tests\render_plan_tests.cpp /Fe:build\render_plan_tests.exe",
    'build\render_plan_tests.exe',
    "cl /nologo /std:c++20 /EHsc /O2 /MD /DUNICODE /D_UNICODE /DNOMINMAX /external:I third_party\mupdf\include /external:W0 /Fo:$testObj\ tests\render_reference.cpp /Fe:build\render_reference.exe /link /LIBPATH:third_party\mupdf\platform\win32\$Platform\Release libmupdf.lib user32.lib advapi32.lib",
    "cl /nologo /std:c++20 /EHsc /O2 /MD /W4 /Fo:$testObj\ tests\gesture_tests.cpp /Fe:build\gesture_tests.exe",
    'build\gesture_tests.exe',
    "cl /nologo /std:c++20 /EHsc /O2 /MD /W4 /Fo:$testObj\ tests\comparison_tests.cpp /Fe:build\comparison_tests.exe",
    'build\comparison_tests.exe',
    "cl /nologo /std:c++20 /EHsc /O2 /MD /W4 /DUNICODE /D_UNICODE /DNOMINMAX /Fo:$testObj\ tests\state_tests.cpp src\strings.cpp /Fe:build\state_tests.exe /link user32.lib",
    'build\state_tests.exe build\state-test-history.txt',
    "cl /nologo /std:c++20 /EHsc /O2 /MD /W4 /DUNICODE /D_UNICODE /DNOMINMAX /Fo:$testObj\ tests\folder_batch_tests.cpp src\browser.cpp src\strings.cpp /Fe:build\folder_batch_tests.exe /link user32.lib shlwapi.lib",
    'build\folder_batch_tests.exe',
    "cl /nologo /std:c++20 /EHsc /O2 /MD /W4 /DUNICODE /D_UNICODE /DNOMINMAX /Fo:$testObj\ tests\reader_tests.cpp /Fe:build\reader_tests.exe",
    'build\reader_tests.exe',
    "cl /nologo /std:c++20 /EHsc /O2 /MD /DUNICODE /D_UNICODE /DNOMINMAX /external:I third_party\mupdf\include /external:W0 /Fo:$testObj\ tests\encrypt_fixture.cpp /Fe:build\encrypt_fixture.exe /link /LIBPATH:third_party\mupdf\platform\win32\$Platform\Release libmupdf.lib user32.lib advapi32.lib",
    'build\encrypt_fixture.exe tests\fixtures\Showcase.pdf tests\fixtures\Encrypted.pdf tests\fixtures\Restricted.pdf "tests\fixtures\No print.pdf"',
    "cl /nologo /std:c++20 /EHsc /O2 /MD /W4 /DUNICODE /D_UNICODE /DNOMINMAX /Fo:$testObj\ tests\print_tests.cpp src\renderer_client.cpp src\strings.cpp /Fe:build\winui-bin\print_tests.exe /link user32.lib gdi32.lib psapi.lib advapi32.lib",
    'build\winui-bin\print_tests.exe tests\fixtures',
    "cl /nologo /std:c++20 /EHsc /O2 /MD /W4 /DUNICODE /D_UNICODE /DNOMINMAX /Fo:$testObj\ tests\worker_tests.cpp src\renderer_client.cpp src\strings.cpp /Fe:build\winui-bin\worker_tests.exe /link user32.lib psapi.lib advapi32.lib",
    'build\winui-bin\worker_tests.exe tests\fixtures'
)
$command='call "{0}\VC\Auxiliary\Build\{3}" >nul && cd /d "{1}" && {2}' -f $vs,$root,($commands -join ' && '),$vcvars
& $env:ComSpec /d /c $command
if($LASTEXITCODE){throw "Native upgrade tests ($Platform) failed."}
& "$PSScriptRoot\worker-lifetime.ps1"
