#define AppName "Dynamic Island Messenger"
#define AppVersion "1.0.0"

[Setup]
AppId={{61D32E05-4C5B-4E0C-99DD-86C1D3950B83}}
AppName={#AppName}
AppVersion={#AppVersion}
DefaultDirName={localappdata}\DynamicIslandMessenger
DefaultGroupName={#AppName}
OutputDir={#OutputRoot}
OutputBaseFilename=DynamicIslandSetup
ArchitecturesInstallIn64BitMode=x64
PrivilegesRequired=lowest
WizardStyle=modern
Uninstallable=yes

[Tasks]
Name: "trustdevcert"; Description: "Trust the self-signed development certificate for this account (required to install the companion MSIX)"; Flags: unchecked

[Files]
Source: "{#OutputRoot}\DynamicIslandCompanion.msix"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#OutputRoot}\DynamicIslandMessenger.cer"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#RepoRoot}\windhawk\DynamicIslandMessenger.wh.cpp"; DestDir: "{userdocs}\DynamicIslandMessenger"; Flags: ignoreversion

[Icons]
Name: "{group}\Windhawk mod source"; Filename: "{userdocs}\DynamicIslandMessenger\DynamicIslandMessenger.wh.cpp"
Name: "{autodesktop}\Windhawk mod source"; Filename: "{userdocs}\DynamicIslandMessenger\DynamicIslandMessenger.wh.cpp"

[Run]
Filename: "{sys}\certutil.exe"; Parameters: "-addstore -f TrustedPeople ""{app}\DynamicIslandMessenger.cer"""; Tasks: trustdevcert; Flags: runhidden waituntilterminated; StatusMsg: "Adding the explicitly selected development certificate..."
Filename: "{app}\DynamicIslandCompanion.msix"; Description: "Open App Installer to install notification companion"; Flags: postinstall shellexec skipifsilent
Filename: "explorer.exe"; Parameters: """{userdocs}\DynamicIslandMessenger"""; Description: "Open the Windhawk mod source folder"; Flags: postinstall shellexec skipifsilent