; Inno Setup script. Expects /DAppVersion=x.y.z and /DSourceDir=<cmake install prefix>.
#define PluginName "obs-go-grid"

[Setup]
AppId={{6E0D2B52-7C0B-4E58-9B76-0B5D1E0A7A11}
AppName=OBS Baduk Coordinates
AppVersion={#AppVersion}
AppPublisher=Philippe Fanaro
DefaultDirName={commonappdata}\obs-studio\plugins
DisableDirPage=yes
DisableProgramGroupPage=yes
Uninstallable=yes
PrivilegesRequired=admin
ArchitecturesInstallIn64BitMode=x64compatible
ArchitecturesAllowed=x64compatible
OutputBaseFilename={#PluginName}-{#AppVersion}-windows-x64-setup
Compression=lzma2
SolidCompression=yes

[Files]
; OBS 33+ layout: <plugin>\<plugin>.dll next to <plugin>\data.
Source: "{#SourceDir}\{#PluginName}\bin\64bit\{#PluginName}.dll"; DestDir: "{app}\{#PluginName}"; Flags: ignoreversion
Source: "{#SourceDir}\{#PluginName}\data\*"; DestDir: "{app}\{#PluginName}\data"; Flags: recursesubdirs ignoreversion
; Legacy copy so OBS 30.1-32 still loads it. OBS 33+ prefers the new location and skips this one.
Source: "{#SourceDir}\{#PluginName}\bin\64bit\*"; DestDir: "{app}\{#PluginName}\bin\64bit"; Flags: ignoreversion
