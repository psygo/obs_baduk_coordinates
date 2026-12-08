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
Source: "{#SourceDir}\{#PluginName}\*"; DestDir: "{app}\{#PluginName}"; Flags: recursesubdirs ignoreversion
