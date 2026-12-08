#ifndef FidelityRun
  #error Run build-installer.ps1 to verify the staged pixels before compiling the installer.
#endif
#ifndef AppVersion
  #define AppVersion "2.5.0"
#endif
#ifndef AppArch
  #define AppArch "x64"
#endif
#if LowerCase(AppArch) == "arm64"
  #define AllowedArch "arm64"
#else
  #define AllowedArch "x64compatible"
#endif
#ifndef PayloadDir
  #define PayloadDir "..\build\installer-payload"
#endif
#ifndef ReleaseDir
  #define ReleaseDir "..\dist"
#endif
#define GateArgs '-NoProfile -ExecutionPolicy Bypass -File "' + AddBackslash(SourcePath) + 'fidelity-evidence.ps1" -CompileRun "' + FidelityRun + '" -CompilePayload "' + PayloadDir + '"'
#if Exec(AddBackslash(SysPath) + "WindowsPowerShell\v1.0\powershell.exe", GateArgs, SourcePath) != 0
  #error Missing, stale, or mismatched strict pixel evidence for this installer payload.
#endif

[Setup]
AppId=XsfPDF
AppName=XsfPDF
AppVersion={#AppVersion}
AppPublisher=welshofer
AppPublisherURL=https://github.com/welshofer/XsfPDF-Viewer
AppSupportURL=https://github.com/welshofer/XsfPDF-Viewer/issues
DefaultDirName={localappdata}\Programs\XsfPDF
DefaultGroupName=XsfPDF
PrivilegesRequired=lowest
ArchitecturesAllowed={#AllowedArch}
ArchitecturesInstallIn64BitMode={#AllowedArch}
MinVersion=10.0.19041
OutputDir={#ReleaseDir}
OutputBaseFilename=XsfPDF-{#AppVersion}-{#AppArch}-Setup
SetupIconFile=..\winui\Assets\XsfPDF.ico
UninstallDisplayIcon={app}\XsfPDF.exe
WizardStyle=modern
DisableProgramGroupPage=yes
Compression=lzma2/max
SolidCompression=yes
CloseApplications=yes
RestartApplications=no
ChangesAssociations=yes

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut"; Flags: unchecked

[Files]
Source: "{#PayloadDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\XsfPDF"; Filename: "{app}\XsfPDF.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\XsfPDF"; Filename: "{app}\XsfPDF.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Classes\XsfPDF.Document"; ValueType: string; ValueName: ""; ValueData: "PDF document"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\XsfPDF.Document"; ValueType: string; ValueName: "FriendlyTypeName"; ValueData: "XsfPDF PDF document"
Root: HKCU; Subkey: "Software\Classes\XsfPDF.Document\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\XsfPDF.exe"",0"
Root: HKCU; Subkey: "Software\Classes\XsfPDF.Document\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\XsfPDF.exe"" ""%1"""
Root: HKCU; Subkey: "Software\Classes\XsfPDF.Document\Application"; ValueType: string; ValueName: "ApplicationName"; ValueData: "XsfPDF"
Root: HKCU; Subkey: "Software\Classes\XsfPDF.Document\Application"; ValueType: string; ValueName: "ApplicationIcon"; ValueData: """{app}\XsfPDF.exe"",0"
Root: HKCU; Subkey: "Software\Classes\.pdf\OpenWithProgids"; ValueType: none; ValueName: "XsfPDF.Document"; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\Classes\Applications\XsfPDF.exe"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "XsfPDF"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\Applications\XsfPDF.exe\SupportedTypes"; ValueType: string; ValueName: ".pdf"; ValueData: ""
Root: HKCU; Subkey: "Software\Classes\Applications\XsfPDF.exe\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\XsfPDF.exe"" ""%1"""
Root: HKCU; Subkey: "Software\XsfPDF\Capabilities"; ValueType: string; ValueName: "ApplicationName"; ValueData: "XsfPDF"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\XsfPDF\Capabilities"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "Fast, read-only PDF browsing with native WinUI controls and MuPDF rendering."
Root: HKCU; Subkey: "Software\XsfPDF\Capabilities"; ValueType: string; ValueName: "ApplicationIcon"; ValueData: """{app}\XsfPDF.exe"",0"
Root: HKCU; Subkey: "Software\XsfPDF\Capabilities\FileAssociations"; ValueType: string; ValueName: ".pdf"; ValueData: "XsfPDF.Document"
Root: HKCU; Subkey: "Software\RegisteredApplications"; ValueType: string; ValueName: "XsfPDF"; ValueData: "Software\XsfPDF\Capabilities"; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\App Paths\XsfPDF.exe"; ValueType: string; ValueName: ""; ValueData: "{app}\XsfPDF.exe"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\App Paths\XsfPDF.exe"; ValueType: string; ValueName: "Path"; ValueData: "{app}"

[Run]
Filename: "{app}\XsfPDF.exe"; Description: "Launch XsfPDF"; Flags: nowait postinstall skipifsilent
Filename: "ms-settings:defaultapps?registeredAppUser=XsfPDF"; Description: "Choose XsfPDF as the default PDF viewer (Windows confirmation)"; Flags: shellexec postinstall skipifsilent unchecked

[UninstallDelete]
Type: files; Name: "{app}\startup-error.txt"
