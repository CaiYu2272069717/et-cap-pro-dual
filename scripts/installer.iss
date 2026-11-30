#ifndef SourceDir
  #define SourceDir "..\dist\ET-Cap-Portable"
#endif
#ifndef OutputDir
  #define OutputDir "..\dist"
#endif
#ifndef OutputBase
  #define OutputBase "XDCLAB-EyeTracking-Setup-20261130"
#endif
#ifndef IconFile
  #define IconFile "..\resources\icons\app_icon.ico"
#endif

[Setup]
AppId={{8F6C2B91-4A1E-4D73-9C25-6E4F12A8B301}
AppName=XDCLAB Eye Tracking
AppVersion=1.0.20261130
AppPublisher=XDCLAB / ZJU Eye Tracking
DefaultDirName={autopf}\XDCLAB Eye Tracking
DefaultGroupName=XDCLAB Eye Tracking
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
Name: "desktopicon"; Description: "Create a desktop shortcut (XDCLAB Eye Tracking)"; GroupDescription: "Shortcuts:"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autodesktop}\XDCLAB Eye Tracking"; Filename: "{app}\app\et_cap_qt.exe"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\et_cap_qt.exe"; Tasks: desktopicon
Name: "{group}\XDCLAB Eye Tracking"; Filename: "{app}\app\et_cap_qt.exe"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\et_cap_qt.exe"
Name: "{group}\XDCLAB Eye Tracking (Pro V1 - 240fps)"; Filename: "{app}\app\et_cap_qt.exe"; Parameters: "--kit prov1"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\et_cap_qt.exe"
Name: "{group}\XDCLAB Eye Tracking (Pro V2 - 240fps)"; Filename: "{app}\app\et_cap_qt.exe"; Parameters: "--kit prov2"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\et_cap_qt.exe"
Name: "{group}\XDCLAB Eye Tracking (Lite 30fps)"; Filename: "{app}\app\et_cap_qt.exe"; Parameters: "--kit lite"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\et_cap_qt.exe"
Name: "{group}\XDCLAB Eye Tracking (Lite 120fps)"; Filename: "{app}\app\et_cap_qt.exe"; Parameters: "--kit lite --lite-120fps"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\et_cap_qt.exe"
Name: "{group}\XDCLAB Eye Tracking (Raw Recording)"; Filename: "{app}\app\et_cap_qt.exe"; Parameters: "--allow-raw-record"; WorkingDir: "{app}\app"; IconFilename: "{app}\app\et_cap_qt.exe"
Name: "{group}\Environment Self-Check"; Filename: "{app}\环境自检.bat"; WorkingDir: "{app}"
Name: "{group}\User Guide"; Filename: "{app}\使用说明.txt"; WorkingDir: "{app}"
Name: "{group}\Uninstall XDCLAB Eye Tracking"; Filename: "{uninstallexe}"

[Run]
Filename: "{app}\app\et_cap_qt.exe"; WorkingDir: "{app}\app"; Description: "Launch XDCLAB Eye Tracking"; Flags: nowait postinstall skipifsilent
