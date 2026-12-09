#ifndef SourceDir
  #define SourceDir "..\dist\ET-Cap-ProV1-Special"
#endif
#ifndef OutputDir
  #define OutputDir "..\dist"
#endif
#ifndef OutputBase
  #define OutputBase "XDCLAB-Pro-Special-Test-Setup-20261209"
#endif
#ifndef IconFile
  #define IconFile "..\resources\icons\app_icon.ico"
#endif

[Setup]
AppId={{3B9E7A42-9C14-4F82-B81D-7E3A54C91F02}
AppName=XDCLAB Eye Tracking Pro
AppVersion=1.0.20261209
AppPublisher=XDCLAB / ZJU Eye Tracking
DefaultDirName={autopf}\XDCLAB Eye Tracking Pro
DefaultGroupName=XDCLAB Eye Tracking Pro
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutputDir}
OutputBaseFilename={#OutputBase}
SetupIconFile={#IconFile}
UninstallDisplayIcon={app}\app\et_cap_qt.exe
Compression=lzma2/normal
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut (XDCLAB Eye Tracking Pro)"; GroupDescription: "Shortcuts:"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

; Exact app-owned obsolete entry points only; also retire them during an in-place upgrade.
[InstallDelete]
Type: files; Name: "{app}\tools\restore_uvc_driver.ps1"
Type: files; Name: "{app}\scripts\restore_uvc_driver.ps1"
Type: files; Name: "{app}\恢复相机原生驱动.bat"
Type: files; Name: "{group}\Restore Native Camera Driver.lnk"

[Icons]
Name: "{autodesktop}\XDCLAB Eye Tracking Pro"; Filename: "{app}\app\et_cap_qt.exe"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\et_cap_qt.exe"; Tasks: desktopicon
Name: "{group}\XDCLAB Eye Tracking Pro"; Filename: "{app}\app\et_cap_qt.exe"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\et_cap_qt.exe"
Name: "{group}\Environment Self-Check"; Filename: "{app}\环境自检.bat"; WorkingDir: "{app}"
Name: "{group}\User Guide"; Filename: "{app}\使用说明.txt"; WorkingDir: "{app}"
Name: "{group}\Uninstall XDCLAB Eye Tracking Pro"; Filename: "{uninstallexe}"

[Run]
Filename: "{app}\app\et_cap_qt.exe"; WorkingDir: "{app}\app"; Description: "Launch XDCLAB Eye Tracking Pro"; Flags: nowait postinstall skipifsilent
