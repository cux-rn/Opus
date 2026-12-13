; SPDX-License-Identifier: GPL-3.0-or-later
; Inno Setup 6 script for the Windows installer. Built by `pwsh tools/package.ps1 -Installer`,
; which passes the packaged folder and the version:
;   ISCC.exe /DSourceDir=<portable folder> /DAppVersion=<x.y.z> /DOutputDir=<folder> tools\installer\opus.iss
; Installs per user by default (no UAC prompt); the dialog offers all users.

#ifndef SourceDir
  #error SourceDir is not defined: run tools/package.ps1 -Installer
#endif
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef OutputDir
  #define OutputDir SourcePath + "..\..\build\dist"
#endif

#define AppName "Opus"
#define AppURL "https://github.com/cux-rn/Opus"
#define AppExeName "Opus.exe"
#define RepoDir SourcePath + "..\.."

[Setup]
; Keep this AppId: it is how Windows recognises an upgrade of the same app.
AppId={{8F6A1D3B-4B9E-4D17-9C8A-5F0B9E42C1A0}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#AppName}
AppPublisherURL={#AppURL}
AppSupportURL={#AppURL}/issues
AppUpdatesURL={#AppURL}/releases
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
AllowNoIcons=yes
LicenseFile={#RepoDir}\LICENSE
OutputDir={#OutputDir}
OutputBaseFilename=Opus-{#AppVersion}-windows-x64-setup
SetupIconFile={#RepoDir}\resources\brand\opus.ico
UninstallDisplayIcon={app}\{#AppExeName}
UninstallDisplayName={#AppName}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
CloseApplications=yes
RestartApplications=no
; Refreshes Explorer after the optional "Open with" registration below.
ChangesAssociations=yes
DisableProgramGroupPage=auto

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"

[CustomMessages]
english.OpenWithTask=Add Opus to "Open with" for audio files
japanese.OpenWithTask=オーディオファイルの「プログラムから開く」に Opus を追加する

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "openwith"; Description: "{cm:OpenWithTask}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#AppName}"; Filename: "{app}\{#AppExeName}"
Name: "{group}\{cm:UninstallProgram,{#AppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExeName}"; Tasks: desktopicon

; "Open with": Opus is offered for these types but never made the default player.
[Registry]
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExeName}"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "{#AppName}"; Flags: uninsdeletekey; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExeName}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#AppExeName},0"; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExeName}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExeName}"" ""%1"""; Tasks: openwith
; The audio types PlaybackController::playDroppedUrls() accepts.
#dim Exts[16] {".mp3", ".flac", ".wav", ".ogg", ".opus", ".m4a", ".aac", ".wma", ".wv", ".ape", ".aiff", ".aif", ".tta", ".mpc", ".dsf", ".dff"}
#define I
#sub EmitExt
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExeName}\SupportedTypes"; ValueType: string; ValueName: "{#Exts[I]}"; ValueData: ""; Tasks: openwith
Root: HKA; Subkey: "Software\Classes\{#Exts[I]}\OpenWithList\{#AppExeName}"; Flags: uninsdeletekey; Tasks: openwith
#endsub
#for {I = 0; I < DimOf(Exts); I++} EmitExt

[Run]
Filename: "{app}\{#AppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(AppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
